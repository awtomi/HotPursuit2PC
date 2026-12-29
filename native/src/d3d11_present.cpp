// Direct3D 11 presenter (ADR 0013, stage 1): flip-model swap chain on the runtime's window, the PS2 frame drawn through a
// post-processing pixel shader, the settings overlay blended on top. Shaders are compiled at start from the HLSL below
// with d3dcompiler_47.dll (a Windows system DLL), loaded at run time.
#include "present.h"

#include "adapter_pick.h"

#include "gfx_device.h"
#include "gs_gpu.h"
#include "movie_fit.h"
#include "perf.h"
#include "present_hooks.h"
#include "shader_cache.h"
#include "side_bars.h"
#include "stall_record.h"

#include <windows.h>
#include <intrin.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <utility>
#include <string>
#include <thread>
#include <vector>

namespace present {
namespace {

template <class T>
void Release(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

HWND g_hwnd = nullptr;
ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
IDXGISwapChain1* g_swap = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
ID3D11VertexShader* g_vs = nullptr;
ID3D11PixelShader* g_psFrame = nullptr;
ID3D11PixelShader* g_psOverlay = nullptr;
ID3D11PixelShader* g_psFxaa = nullptr;  // optional: without it the anti-aliasing setting does nothing
ID3D11PixelShader* g_psSharp = nullptr;  // optional: without it (or its buffers) the sharpening setting does nothing
ID3D11Buffer* g_sharpCb = nullptr;
ID3D11Texture2D* g_maskTex = nullptr;  // the picture's HUD / text mask (hud_mask.h), kW x kH
ID3D11ShaderResourceView* g_maskSrv = nullptr;
ID3D11SamplerState* g_point = nullptr;
ID3D11SamplerState* g_linear = nullptr;
ID3D11BlendState* g_premul = nullptr;
ID3D11RasterizerState* g_raster = nullptr;
ID3D11Buffer* g_cb = nullptr;
ID3D11Buffer* g_glintCb = nullptr;  // the overlay's lettering glint (ui::Glint)
// Full-screen movies (Draw's fitContent): CSBounds finds the picture's non-black part; its result comes back through a ring
// of staging buffers read without waiting. The part only grows while the movie plays (dark scenes do not shrink it).
ID3D11ComputeShader* g_boundsCs = nullptr;
ID3D11Buffer* g_boundsBuf = nullptr;
ID3D11Buffer* g_slotCb = nullptr;  // CSBounds' columns and black level
ID3D11UnorderedAccessView* g_boundsUav = nullptr;
ID3D11Buffer* g_boundsStaging[3] = {};
bool g_boundsQueued[3] = {};
int g_boundsNext = 0, g_boundsW = 0, g_boundsH = 0;
float g_content[4] = {1, 1, 0, 0};  // x0, y0, x1, y1 of the picture (0..1); empty while x1 <= x0
int g_contentSteady = 0;            // results in a row that left the box as it was (the picture is zoomed to the box from kContentSteady on)
constexpr int kContentSteady = 45;
// Side bars of 4:3 content (CSEdges, CSEdgesFinish, PSBars): optional, without them the bars stay black.
ID3D11ComputeShader* g_barsCs[2] = {};  // CSColumns, CSFindBounds
ID3D11PixelShader* g_psBars = nullptr;
ID3D11PixelShader* g_psBarPass[4] = {};  // PSBarDown, PSBarBlurH, PSBarBlurV, PSBarMix
ID3D11Buffer *g_edgeAcc = nullptr, *g_edgeRes = nullptr, *g_barsCb = nullptr;
ID3D11UnorderedAccessView *g_edgeAccUav = nullptr, *g_edgeResUav = nullptr;
ID3D11ShaderResourceView *g_edgeAccSrv = nullptr, *g_edgeResSrv = nullptr;
ID3D11Buffer* g_barsStaging[3] = {};  // CSFindBounds' result on its way to the CPU (read a frame or two later)
bool g_barsQueued[3] = {};
int g_barsNext = 0;
sidebars::State g_bars;  // which columns are the content (side_bars.h)
constexpr UINT kEdgeAccCount = 32 + 2 * 1024 * 4 + 2 * 1024, kEdgeResCount = 16 + 2 * 1024 * 3;
bool g_tearing = false;
std::atomic<bool> g_tearingPresent{false};  // SetTearingPresent: vsync on, but present with ALLOW_TEARING (>= 240 Hz)
std::atomic<int> g_syncOverride{0};  // SetSyncInterval: Present interval used with vsync on (0 = 1, the default)
std::atomic<bool> g_deviceLost{false};
bool g_waitableWanted = false;
HANDLE g_waitable = nullptr;  // IDXGISwapChain2::GetFrameLatencyWaitableObject (owned by the swap chain)
UINT SwapFlags() {            // creation and ResizeBuffers must agree
  return (g_tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0) | (g_waitableWanted ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT : 0);
}

struct Tex {
  ID3D11Texture2D* tex = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  int w = 0, h = 0;
} g_frame, g_overlay, g_card;
struct Target {  // the anti-aliased picture (PSFxaa's output, the size of the game's picture)
  ID3D11Texture2D* tex = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  int w = 0, h = 0;
} g_aa, g_scaled;  // g_scaled: the scaled picture before sharpening, the size of the window (only while sharpening is on)
// The side bars' tiny pictures (kBarW x kBarH, 16-bit float): 0 the content averaged down, 1 after the horizontal blur, 2 and 3
// the blurred picture eased over the frames (the one that was written last is g_barHist).
constexpr int kBarW = 48, kBarH = 27;
Target g_barTex[4];
int g_barHist = 0;

const char kHlsl[] = R"(
Texture2D src : register(t0);
SamplerState pointS : register(s0);
SamplerState linearS : register(s1);
cbuffer Params : register(b0) {
  float4 srcSize;  // w, h, 1/w, 1/h
  float4 dstSize;  // viewport w, h
  float4 prm;      // filter (0 sharp bilinear, 1 bilinear, 2 nearest), unused, scanline strength, AA split (tests)
};
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V VS(uint id : SV_VertexID) {
  V o;
  o.uv = float2((id << 1) & 2, id & 2);
  o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
  return o;
}
float3 Fetch(float2 uv) {
  // a picture larger than the screen (high internal resolution): the average of its pixels under each screen pixel
  // (bilinear taps spread over the footprint, up to 4 x 4, above 8 times up to 8 x 8: a box filter, so supersampling smooths instead of aliasing)
  const float2 ratio = srcSize.xy / dstSize.xy;
  if (max(ratio.x, ratio.y) > 8.0) {  // 16x on a small window: a bilinear tap covers 2 texels, so ceil(ratio / 2) taps cover all of them
    const float2 taps = ratio > 4.0 ? clamp(ceil(ratio * 0.5), 4.0, 8.0) : clamp(ceil(ratio), 1.0, 4.0);
    const int2 n = (int2)taps;
    float3 sum = 0;
    for (int y = 0; y < n.y; ++y)
      for (int x = 0; x < n.x; ++x)
        sum += src.SampleLevel(linearS, uv + ((float2(x, y) + 0.5) / n - 0.5) * ratio * srcSize.zw, 0).rgb;
    return sum / (n.x * n.y);
  }
  if (max(ratio.x, ratio.y) > 1.05) {
    const int2 n = (int2)clamp(ceil(ratio), 1.0, 4.0);
    float3 sum = 0;
    [unroll] for (int y = 0; y < 4; ++y)
      [unroll] for (int x = 0; x < 4; ++x)
        if (x < n.x && y < n.y) sum += src.SampleLevel(linearS, uv + ((float2(x, y) + 0.5) / n - 0.5) * ratio * srcSize.zw, 0).rgb;
    return sum / (n.x * n.y);
  }
  if (prm.x < 0.5) {  // sharp bilinear: nearest inside each texel, a one-output-pixel blend at its edges
    float2 tex = uv * srcSize.xy;
    float2 scale = max(floor(dstSize.xy * srcSize.zw), 1.0);
    float2 f = frac(tex) - 0.5;
    float2 range = 0.5 - 0.5 / scale;
    f = (f - clamp(f, -range, range)) * scale + 0.5;
    return src.SampleLevel(linearS, (floor(tex) + f) * srcSize.zw, 0).rgb;
  }
  if (prm.x < 1.5) return src.SampleLevel(linearS, uv, 0).rgb;
  return src.SampleLevel(pointS, uv, 0).rgb;
}
// scanlines: brightest at the centre of each source line; faded out below 2.5 output pixels per line (moire)
float3 Scanlines(float3 c, float2 uv, float strength) {
  float amount = strength * saturate(dstSize.y * srcSize.w - 1.5);
  if (amount > 0) {
    float s = 0.5 + 0.5 * cos(6.2831853 * (frac(uv.y * srcSize.y) - 0.5));
    c *= lerp(1.0, s, amount) * (1.0 + 0.25 * amount);
  }
  return saturate(c);
}
float4 PSFrame(V i) : SV_Target { return float4(Scanlines(Fetch(i.uv), i.uv, prm.z), 1); }
// Sharpening (ADR 0053): a second pass over the scaled picture (src, window pixels): each pixel against its four neighbours one
// window pixel away, less where there is little room to black or white (none across a full black-to-white edge), none under
// the HUD / text mask; flat areas come out as they went in. CPU copy for the unit test: hudmask::SharpenValue.
Texture2D hudMask : register(t5);
cbuffer Sharp : register(b4) {
  float4 pxBounds;  // the picture's first and last window pixel: x0, y0, x1, y1 (the black bars never leak in)
  float4 maskMap;   // picture uv -> mask uv: scale xy, offset zw
  float4 sharp;     // strength, scanline strength
};
float4 PSSharpen(V i) : SV_Target {
  const int2 lo = (int2)pxBounds.xy, hi = (int2)pxBounds.zw, p = (int2)i.pos.xy;
  const float3 c = src.Load(int3(p, 0)).rgb;
  const float3 n = src.Load(int3(clamp(p + int2(0, -1), lo, hi), 0)).rgb, s = src.Load(int3(clamp(p + int2(0, 1), lo, hi), 0)).rgb;
  const float3 w = src.Load(int3(clamp(p + int2(-1, 0), lo, hi), 0)).rgb, e = src.Load(int3(clamp(p + int2(1, 0), lo, hi), 0)).rgb;
  const float3 mn = min(c, min(min(n, s), min(w, e))), mx = max(c, max(max(n, s), max(w, e)));
  const float m = hudMask.SampleLevel(linearS, i.uv * maskMap.xy + maskMap.zw, 0).r;
  const float3 k = sharp.x * (1.0 - m) * sqrt(saturate(min(mn, 1.0 - mx) / max(mx, 1.0 / 255)));
  return float4(Scanlines(saturate((c - k * (n + s + w + e)) / (1.0 - 4.0 * k)), i.uv, sharp.y), 1);
}
cbuffer Glint : register(b2) {
  float4 gRect[2];  // text boxes in window pixels: x0, y0, x1, y1
  float4 gPrm;      // sweep progress of box 0 and box 1 (negative: idle), band half width, band lean
  float4 gFade;     // x: how much of the layer is faded away (0 = fully shown; an unwritten buffer = opaque): the startup card's animation
};
// The menu lettering's glint (the game's own menu shine): a leaning band sweeps over each text box and brightens only the bright
// lettering (silver or orange), not the panels, the outline or the strips behind it.
float4 PSOverlay(V i) : SV_Target {
  float4 c = src.SampleLevel(pointS, i.uv, 0);
  [unroll] for (int k = 0; k < 2; ++k) {
    const float ph = k == 0 ? gPrm.x : gPrm.y;
    const float4 r = gRect[k];
    const float2 p = i.pos.xy;
    if (ph >= 0 && gPrm.z > 0.001 && p.x >= r.x && p.x <= r.z && p.y >= r.y && p.y <= r.w && c.a > 0.95) {
      const float pos = p.x + (p.y - (r.y + r.w) * 0.5) * gPrm.w;
      const float center = lerp(r.x - gPrm.z, r.z + gPrm.z, ph);
      float b = saturate(1.0 - abs(pos - center) / gPrm.z);
      b = b * b * (3.0 - 2.0 * b);
      const float lum = dot(c.rgb, float3(0.299, 0.587, 0.114));
      const float mask = max(smoothstep(0.58, 0.70, lum), smoothstep(0.35, 0.55, c.r - c.b));
      c.rgb = lerp(c.rgb, float3(1.0, 0.90, 0.62), b * mask * 0.9);
    }
  }
  return c * (1.0 - gFade.x);  // (premultiplied: the whole colour fades with its alpha)
}
// Anti-aliasing, adapted from NVIDIA FXAA 3.11 by Timothy Lottes (rewritten and modified for this project).
// Copyright (C) 2010, 2011 NVIDIA Corporation; BSD 3-Clause, full text in THIRD_PARTY_NOTICES.md.
// It runs on the game's picture at its own size: where the brightness changes sharply, find the edge's
// direction and how far it runs each way, then sample across it by the pixel's place along the edge (stairs become ramps);
// single-pixel specks get a small blend with their neighbours.
float Luma(float2 uv) { return dot(src.SampleLevel(linearS, uv, 0).rgb, float3(0.299, 0.587, 0.114)); }
float4 PSFxaa(V i) : SV_Target {
  const float2 px = srcSize.zw, uv = i.uv;
  const float3 rgbM = src.SampleLevel(pointS, uv, 0).rgb;
  const float lM = dot(rgbM, float3(0.299, 0.587, 0.114));
  const float lN = Luma(uv + float2(0, -px.y)), lS = Luma(uv + float2(0, px.y));
  const float lW = Luma(uv + float2(-px.x, 0)), lE = Luma(uv + float2(px.x, 0));
  const float lMax = max(lM, max(max(lN, lS), max(lW, lE))), lMin = min(lM, min(min(lN, lS), min(lW, lE)));
  const float range = lMax - lMin;
  if (range < max(0.0312, lMax * 0.125) || (prm.w > 0.5 && uv.x < 0.5)) return float4(rgbM, 1);  // flat: nothing to smooth
  const float lNW = Luma(uv - px), lSE = Luma(uv + px);
  const float lNE = Luma(uv + float2(px.x, -px.y)), lSW = Luma(uv + float2(-px.x, px.y));
  float sub = saturate(abs((2 * (lN + lS + lW + lE) + lNW + lNE + lSW + lSE) / 12 - lM) / range);
  sub = smoothstep(0, 1, sub);
  sub = sub * sub * 0.75;
  const float edgeH = abs(lNW + lNE - 2 * lN) + 2 * abs(lW + lE - 2 * lM) + abs(lSW + lSE - 2 * lS);
  const float edgeV = abs(lNW + lSW - 2 * lW) + 2 * abs(lN + lS - 2 * lM) + abs(lNE + lSE - 2 * lE);
  const bool horz = edgeH >= edgeV;  // the edge runs left-right (it separates this pixel from the one above or below)
  const float l1 = horz ? lN : lW, l2 = horz ? lS : lE;
  const float g1 = abs(l1 - lM), g2 = abs(l2 - lM);
  float across = horz ? px.y : px.x, lEdge, gScaled;
  if (g1 >= g2) { across = -across; lEdge = 0.5 * (l1 + lM); gScaled = 0.25 * g1; }
  else { lEdge = 0.5 * (l2 + lM); gScaled = 0.25 * g2; }
  float2 edge = uv;  // on the edge between the two pixels
  if (horz) edge.y += across * 0.5; else edge.x += across * 0.5;
  const float2 along = horz ? float2(px.x, 0) : float2(0, px.y);
  float2 p1 = edge - along, p2 = edge + along;
  float e1 = Luma(p1) - lEdge, e2 = Luma(p2) - lEdge;
  bool end1 = abs(e1) >= gScaled, end2 = abs(e2) >= gScaled;
  static const float kStep[11] = {1, 1, 1, 1, 1.5, 2, 2, 2, 2, 4, 8};
  [unroll] for (int k = 0; k < 11; ++k) {
    if (!end1) { p1 -= along * kStep[k]; e1 = Luma(p1) - lEdge; end1 = abs(e1) >= gScaled; }
    if (!end2) { p2 += along * kStep[k]; e2 = Luma(p2) - lEdge; end2 = abs(e2) >= gScaled; }
  }
  const float d1 = horz ? uv.x - p1.x : uv.y - p1.y, d2 = horz ? p2.x - uv.x : p2.y - uv.y;
  const bool nearer1 = d1 < d2;
  const float offset = 0.5 - min(d1, d2) / (d1 + d2);
  const bool bends = ((nearer1 ? e1 : e2) < 0) != (lM < lEdge);  // the edge's nearer end bends this pixel's way
  const float amount = max(bends ? offset : 0, sub);
  float2 at = uv;
  if (horz) at.y += amount * across; else at.x += amount * across;
  return float4(src.SampleLevel(linearS, at, 0).rgb, 1);
}
// Full-screen movies: the bounds of the picture's non-black part (every pixel; black = every channel under 3/255, so a dark
// scene's dim pixels count as content), as min x, min y, ~max x, ~max y (all minimums: a buffer clear writes one value to
// every element). Each group reduces in group memory first: one global atomic per group instead of one per pixel.
RWBuffer<uint> bounds : register(u0);
cbuffer Slot : register(b3) { uint4 slot; };  // the columns that count (x0, x1 exclusive), the smallest channel value (0..255) that is not black
groupshared uint groupBounds[4];
[numthreads(16, 16, 1)] void CSBounds(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
  if (gi == 0) groupBounds[0] = groupBounds[1] = groupBounds[2] = groupBounds[3] = 0xFFFFFFFFu;
  GroupMemoryBarrierWithGroupSync();
  uint w, h;
  src.GetDimensions(w, h);
  if (id.x < w && id.y < h && id.x >= slot.x && id.x < slot.y) {
    const float3 c = src.Load(int3(id.xy, 0)).rgb;
    if (max(c.r, max(c.g, c.b)) * 255.0 >= (float)slot.z - 0.5) {
      InterlockedMin(groupBounds[0], id.x);
      InterlockedMin(groupBounds[1], id.y);
      InterlockedMin(groupBounds[2], ~id.x);
      InterlockedMin(groupBounds[3], ~id.y);
    }
  }
  GroupMemoryBarrierWithGroupSync();
  if (gi == 0 && groupBounds[0] != 0xFFFFFFFFu) {
    InterlockedMin(bounds[0], groupBounds[0]);
    InterlockedMin(bounds[1], groupBounds[1]);
    InterlockedMin(bounds[2], groupBounds[2]);
    InterlockedMin(bounds[3], groupBounds[3]);
  }
}
// Side bars of 4:3 content in a 16:9 window ("Side bars: Matched edges", ADR 0019), measured on the GS-pixel grid of the
// picture and painted on the GPU; which columns are the content is decided on the CPU (side_bars.h) from CSFindBounds'
// result, read back a frame or two later, and comes back in `band.zw`:
//   CSColumns     the brightest pixel of each column (rows of `band` only);
//   CSFindBounds  the first and last column that is not black, and how many rows are not black in the columns at 1..3 % and
//                 97..99 % of the width (a race picture fills them; a menu element that slides out to the side does not):
//                 edgeRes[9..13], read back by the CPU;
//   PSBarDown     the content (its columns inside the edges, its rows) averaged into a tiny 48 x 27 picture;
//   PSBarBlurH/V  that picture blurred with a wide Gaussian (no shapes remain);
//   PSBarMix      the blurred picture eased into the one of the previous frames (a few frames per change, a hard cut at
//                 once: `grid.w` 1 starts over from this frame's), so the bars never flicker;
//   PSBars        the bars: the tiny picture mirrored about each content edge (so the colour continues across the seam),
//                 dimmed, a little desaturated, brighter right at the seam, with a trace of noise against banding.
// edgeAcc (cleared every frame): column maximums at 8224 + column, rows that are not black at 9248 + column. edgeRes: [9] first
// content column, [10] last + 1, [11] [12] the rows not black at the left and right side, [13] rows measured (this frame's
// measurement); read back by the CPU.
cbuffer Bars : register(b1) {
  float4 view;    // the picture's viewport in the window: x, y, w, h (window pixels)
  float4 barPrm;  // window width, picture width, picture height, 1 on a front-end screen (the bars continue the picture: no dimming)
  uint4 grid;     // picture pixels per GS pixel, columns, rows, 1: colours start over
  uint4 band;     // rows that count (picture pixels): y0, y1 (exclusive; a movie's rectangle); content columns x0, x1
};
RWBuffer<uint> edgeAcc : register(u1);
RWBuffer<uint> edgeRes : register(u2);
static const uint kColumns = 8224, kCovered = 9248;
uint3 GridTexel(uint2 id, out bool inside) {
  uint w, h;
  src.GetDimensions(w, h);
  const uint2 p = id * grid.x + grid.x / 2;
  inside = p.x < w && p.y < h && p.y >= band.x && p.y < band.y && id.x < 1024;
  return inside ? (uint3)(saturate(src.Load(int3(p, 0)).rgb) * 255 + 0.5) : uint3(0, 0, 0);
}
[numthreads(16, 16, 1)] void CSColumns(uint3 id : SV_DispatchThreadID) {
  bool inside;
  const uint3 v = GridTexel(id.xy, inside);
  if (!inside) return;
  const uint m = max(v.r, max(v.g, v.b));
  InterlockedMax(edgeAcc[kColumns + id.x], m);
  if (m > 12) InterlockedAdd(edgeAcc[kCovered + id.x], 1);
}
[numthreads(1, 1, 1)] void CSFindBounds(uint3 id : SV_DispatchThreadID) {
  const uint cols = min(grid.y, 1024u);
  uint x0 = cols, x1 = 0;
  for (uint x = 0; x < cols; ++x)
    if (edgeAcc[kColumns + x] > 12) {
      x0 = min(x0, x);
      x1 = x + 1;
    }
  edgeRes[9] = x0;
  edgeRes[10] = x1;
  uint l = 0, r = 0;
  for (uint c = cols / 100; c <= cols * 3 / 100; ++c) {
    l = max(l, edgeAcc[kCovered + c]);
    r = max(r, edgeAcc[kCovered + cols - 1 - c]);
  }
  edgeRes[11] = l;
  edgeRes[12] = r;
  edgeRes[13] = (min(band.y, grid.z * grid.x) - band.x + grid.x - 1) / grid.x;
}
static const float2 kSmall = float2(48, 27);  // the tiny picture's size
Texture2D hist : register(t3);                  // the tiny picture of the previous frames (PSBarMix)
// the content's rectangle in the picture (0..1): its edges one GS pixel inside (the outermost column is often half
// blended with the black), its rows
float4 ContentRect() {
  const float gx = grid.x / barPrm.y;
  // (a full-screen movie, barPrm.w 2: one GS column more on each side - at N x its outermost columns blend in the movie
  // player's black separator, a grey line beside the bars)
  const float inset = barPrm.w > 1.5 ? 1.0 / 512 : 0.0;
  return float4((band.z + 1) * gx + inset, (float)band.x / barPrm.z, (band.w - 1) * gx - inset, (float)band.y / barPrm.z);
}
float4 PSBarDown(V i) : SV_Target {
  const float4 r = ContentRect();
  const float2 cell = (r.zw - r.xy) / kSmall;
  const float2 uv0 = r.xy + (floor(i.pos.xy)) * cell;
  float3 sum = 0;
  [unroll] for (int y = 0; y < 8; ++y)
    [unroll] for (int x = 0; x < 8; ++x)
      sum += src.SampleLevel(linearS, uv0 + (float2(x, y) + 0.5) / 8 * cell, 0).rgb;
  return float4(sum / 64, 1);
}
float4 Gauss(float2 pos, float2 dir) {  // 25 taps, sigma 3.5 tiny texels
  float3 sum = 0;
  float wsum = 0;
  [unroll] for (int k = -12; k <= 12; ++k) {
    const float w = exp(-0.5 * k * k / (3.5 * 3.5));
    sum += w * src.SampleLevel(linearS, saturate((pos + 0.5 + dir * k) / kSmall), 0).rgb;
    wsum += w;
  }
  return float4(sum / wsum, 1);
}
float4 PSBarBlurH(V i) : SV_Target { return Gauss(floor(i.pos.xy), float2(1, 0)); }
float4 PSBarBlurV(V i) : SV_Target { return Gauss(floor(i.pos.xy), float2(0, 1)); }
float4 PSBarMix(V i) : SV_Target {
  const int3 p = int3(i.pos.xy, 0);
  const float3 now = src.Load(p).rgb, old = hist.Load(p).rgb;
  const float d = max(abs(now.r - old.r), max(abs(now.g - old.g), abs(now.b - old.b)));
  // a change of a few percent a frame glides in over a few frames; a hard cut (the EA logo's white) arrives at once
  const float a = grid.w != 0 ? 1.0 : lerp(0.10, 1.0, smoothstep(0.30, 0.55, d));
  return float4(lerp(old, now, a), 1);
}
)"
R"(
Texture2D pic : register(t4);  // the picture itself (PSBars: the content's edge columns)
// The mean colour of the content's edge column on one side (a GS pixel and a half inside, the outermost one is often half
// blended) and whether it is (near-)uniform along the whole height: a flat colour (the EA screen's white, a black movie
// border) is continued as it is, without blur, dimming or ramps. xyz the colour, w 1 uniform.
float4 EdgeColour(bool left) {
  const float4 r = ContentRect();
  const float gx = grid.x / barPrm.y;
  const float x = left ? r.x + 0.5 * gx : r.z - 0.5 * gx;
  float3 sum = 0, lo = 1, hi = 0;
  [unroll] for (int k = 0; k < 16; ++k) {
    const float3 c = pic.SampleLevel(linearS, float2(x, lerp(r.y, r.w, (k + 0.5) / 16)), 0).rgb;
    sum += c;
    lo = min(lo, c);
    hi = max(hi, c);
  }
  const float3 d = hi - lo;
  return float4(sum / 16, max(d.r, max(d.g, d.b)) < 8.0 / 255 ? 1 : 0);
}
float4 PSBars(V i) : SV_Target {
  const float2 uv = (i.pos.xy - view.xy) / view.zw;  // in the picture
  const float4 r = ContentRect();
  if (uv.x >= r.x && uv.x <= r.z) discard;
  if (uv.y * barPrm.z < (float)band.x || uv.y * barPrm.z > (float)band.y) discard;
  const bool left = uv.x < r.x;
  const float4 uni = EdgeColour(left);
  float3 over = pic.SampleLevel(linearS, uv, 0).rgb;  // what the picture itself shows here: anchored menu elements drawn past the band
  const bool fe = barPrm.w > 0.5 && barPrm.w < 1.5;  // front end: the bar is the picture's own colour (a seam without a step), any visible element stays
  // (black: the bar; any element: the element, soft at its edges. A movie has no elements past its picture: what the picture shows
  // there is the player's separator and junk, never kept)
  const float keep = barPrm.w > 1.5 ? 0.0 : saturate(max(over.r, max(over.g, over.b)) * (fe ? 127.5 : 6.0));
  if (uni.w > 0.5) return float4(lerp(uni.rgb, over, keep), 1);
  const float width = r.z - r.x;
  const float d = (left ? r.x - uv.x : uv.x - r.z) / width;  // the distance from the seam, in content widths
  float x = frac(d * 0.5) * 2;                                 // mirrored about the edge (folded again past the far edge)
  x = x > 1 ? 2 - x : x;
  const float2 st = float2(left ? x : 1 - x, saturate((uv.y - r.y) / (r.w - r.y)));
  float3 c = src.SampleLevel(linearS, st, 0).rgb;
  // the bar's own width in content widths: 0 at the seam, 1 at the window's edge
  const float edgeX = view.x + (left ? r.x : r.z) * view.z;
  const float t = left ? saturate((edgeX - i.pos.x) / max(edgeX, 1)) : saturate((i.pos.x - edgeX) / max(barPrm.x - edgeX, 1));
  const float luma = dot(c, float3(0.299, 0.587, 0.114));
  if (!fe) {
    c = lerp(luma.xxx, c, 0.75);
    c *= lerp(0.75, 0.40, smoothstep(0.0, 0.35, t));
  }
  c += (frac(sin(dot(i.pos.xy, float2(12.9898, 78.233))) * 43758.5453) - 0.5) / 255;
  return float4(lerp(saturate(c), over, keep), 1);
}
)";

using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT,
                                   ID3DBlob**, ID3DBlob**);

bool Compile(CompileFn /*compile: the cache loads the compiler itself*/, const char* entry, const char* target, ID3DBlob** out) {
  ID3DBlob* errors = nullptr;
  const HRESULT hr = shadercache::Compile(kHlsl, sizeof kHlsl - 1, "present.hlsl", entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, out, &errors);
  if (errors) {
    OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
    errors->Release();
  }
  return SUCCEEDED(hr);
}

bool CreateTargets() {
  ID3D11Texture2D* back = nullptr;
  if (FAILED(g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back)))) return false;
  const HRESULT hr = g_dev->CreateRenderTargetView(back, nullptr, &g_rtv);
  back->Release();
  return SUCCEEDED(hr);
}

bool Upload(Tex& t, const std::uint32_t* pixels, int w, int h) {
  if (t.w != w || t.h != h || !t.tex) {
    Release(t.srv);
    Release(t.tex);
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = static_cast<UINT>(w);
    d.Height = static_cast<UINT>(h);
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DYNAMIC;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &t.tex))) return false;
    if (FAILED(g_dev->CreateShaderResourceView(t.tex, nullptr, &t.srv))) return false;
    t.w = w;
    t.h = h;
  }
  D3D11_MAPPED_SUBRESOURCE m = {};
  if (FAILED(g_ctx->Map(t.tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
  for (int y = 0; y < h; ++y)
    std::memcpy(static_cast<std::uint8_t*>(m.pData) + static_cast<std::size_t>(y) * m.RowPitch, pixels + static_cast<std::size_t>(y) * w,
                static_cast<std::size_t>(w) * 4);
  g_ctx->Unmap(t.tex, 0);
  return true;
}

void ReleaseTarget(Target& t) {
  Release(t.rtv);
  Release(t.srv);
  Release(t.tex);
  t.w = t.h = 0;
}

bool MakeTarget(Target& t, int w, int h) {
  if (t.tex && t.w == w && t.h == h) return true;
  ReleaseTarget(t);
  D3D11_TEXTURE2D_DESC d = {};
  d.Width = static_cast<UINT>(w);
  d.Height = static_cast<UINT>(h);
  d.MipLevels = 1;
  d.ArraySize = 1;
  d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  d.SampleDesc.Count = 1;
  d.Usage = D3D11_USAGE_DEFAULT;
  d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
  if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &t.tex)) || FAILED(g_dev->CreateShaderResourceView(t.tex, nullptr, &t.srv)) ||
      FAILED(g_dev->CreateRenderTargetView(t.tex, nullptr, &t.rtv))) {
    ReleaseTarget(t);
    return false;
  }
  t.w = w;
  t.h = h;
  return true;
}

bool UploadMask(const hudmask::Grid& g) {
  if (!g_maskTex) {
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = hudmask::kW;
    d.Height = hudmask::kH;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DYNAMIC;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &g_maskTex)) || FAILED(g_dev->CreateShaderResourceView(g_maskTex, nullptr, &g_maskSrv))) {
      Release(g_maskSrv);
      Release(g_maskTex);
      return false;
    }
  }
  D3D11_MAPPED_SUBRESOURCE m = {};
  if (FAILED(g_ctx->Map(g_maskTex, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
  for (int y = 0; y < hudmask::kH; ++y)
    std::memcpy(static_cast<std::uint8_t*>(m.pData) + static_cast<std::size_t>(y) * m.RowPitch, g.cell[y], hudmask::kW);
  g_ctx->Unmap(g_maskTex, 0);
  return true;
}

const char* g_shotPath = nullptr;

std::wstring g_screenshotFolder;  // F12: the next Draw saves the picture as a PNG file in this folder

// PNG through the Windows Imaging Component, on its own thread (a 4K picture takes a moment to compress).
void WritePng(std::wstring path, std::uint32_t w, std::uint32_t h, std::vector<std::uint8_t> bgr) {
  const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  IWICImagingFactory* factory = nullptr;
  IWICStream* stream = nullptr;
  IWICBitmapEncoder* encoder = nullptr;
  IWICBitmapFrameEncode* frame = nullptr;
  WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
  const std::wstring partial = path + L".part";
  bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(partial.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
            SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
            SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(w, h)) && SUCCEEDED(frame->SetPixelFormat(&format)) &&
            format == GUID_WICPixelFormat24bppBGR &&
            SUCCEEDED(frame->WritePixels(h, w * 3, static_cast<UINT>(bgr.size()), bgr.data())) && SUCCEEDED(frame->Commit()) &&
            SUCCEEDED(encoder->Commit());
  if (frame) frame->Release();
  if (encoder) encoder->Release();
  if (stream) stream->Release();
  if (factory) factory->Release();
  if (ok) ok = MoveFileExW(partial.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;  // the launcher never sees half a file
  if (!ok) DeleteFileW(partial.c_str());  // our own temporary file
  if (SUCCEEDED(co)) CoUninitialize();
}

void SaveScreenshot(const std::wstring& folder) {
  ID3D11Texture2D* back = nullptr;
  if (FAILED(g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back)))) return;
  D3D11_TEXTURE2D_DESC d = {};
  back->GetDesc(&d);
  d.Usage = D3D11_USAGE_STAGING;
  d.BindFlags = 0;
  d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  d.MiscFlags = 0;
  ID3D11Texture2D* staging = nullptr;
  if (SUCCEEDED(g_dev->CreateTexture2D(&d, nullptr, &staging))) {
    g_ctx->CopyResource(staging, back);
    D3D11_MAPPED_SUBRESOURCE m = {};
    if (SUCCEEDED(g_ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m))) {
      std::vector<std::uint8_t> bgr(static_cast<std::size_t>(d.Width) * d.Height * 3);
      for (std::uint32_t y = 0; y < d.Height; ++y) {
        const std::uint8_t* src = static_cast<const std::uint8_t*>(m.pData) + static_cast<std::size_t>(y) * m.RowPitch;
        std::uint8_t* dst = bgr.data() + static_cast<std::size_t>(y) * d.Width * 3;
        for (std::uint32_t x = 0; x < d.Width; ++x, src += 4, dst += 3) {
          dst[0] = src[0];
          dst[1] = src[1];
          dst[2] = src[2];
        }
      }
      g_ctx->Unmap(staging, 0);
      std::error_code ec;
      std::filesystem::create_directories(folder, ec);
      const std::time_t now = std::time(nullptr);
      std::tm t = {};
      localtime_s(&t, &now);
      wchar_t name[64];
      wcsftime(name, 64, L"Hot Pursuit 2 %Y-%m-%d %H-%M-%S.png", &t);
      std::thread(WritePng, (std::filesystem::path(folder) / name).wstring(), d.Width, d.Height, std::move(bgr)).detach();
    }
    staging->Release();
  }
  back->Release();
}

void SaveBackBuffer(const char* path) {
  ID3D11Texture2D* back = nullptr;
  if (FAILED(g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back)))) return;
  D3D11_TEXTURE2D_DESC d = {};
  back->GetDesc(&d);
  d.Usage = D3D11_USAGE_STAGING;
  d.BindFlags = 0;
  d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  d.MiscFlags = 0;
  ID3D11Texture2D* staging = nullptr;
  if (SUCCEEDED(g_dev->CreateTexture2D(&d, nullptr, &staging))) {
    g_ctx->CopyResource(staging, back);
    D3D11_MAPPED_SUBRESOURCE m = {};
    FILE* f = nullptr;
    if (SUCCEEDED(g_ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m)) ) {
      if (fopen_s(&f, path, "wb") == 0 && f) {
        const std::uint32_t w = d.Width, h = d.Height, size = 54 + w * h * 4, off = 54, dib = 40;
        const std::int32_t negH = -static_cast<std::int32_t>(h);
        std::uint8_t hdr[54] = {'B', 'M'};
        std::memcpy(hdr + 2, &size, 4);
        std::memcpy(hdr + 10, &off, 4);
        std::memcpy(hdr + 14, &dib, 4);
        std::memcpy(hdr + 18, &w, 4);
        std::memcpy(hdr + 22, &negH, 4);
        hdr[26] = 1;
        hdr[28] = 32;
        fwrite(hdr, 1, 54, f);
        for (std::uint32_t y = 0; y < h; ++y) fwrite(static_cast<const std::uint8_t*>(m.pData) + static_cast<std::size_t>(y) * m.RowPitch, 4, w, f);
        fclose(f);
      }
      g_ctx->Unmap(staging, 0);
    }
    staging->Release();
  }
  back->Release();
}

void ReleaseBars() {
  Release(g_barsCb);
  for (ID3D11Buffer*& b : g_barsStaging) Release(b);
  for (bool& q : g_barsQueued) q = false;
  g_bars = {};
  Release(g_edgeResSrv);
  Release(g_edgeResUav);
  Release(g_edgeRes);
  Release(g_edgeAccSrv);
  Release(g_edgeAccUav);
  Release(g_edgeAcc);
  Release(g_psBars);
  for (ID3D11PixelShader*& ps : g_psBarPass) Release(ps);
  for (Target& t : g_barTex) {
    Release(t.rtv);
    Release(t.srv);
    Release(t.tex);
  }
  for (ID3D11ComputeShader*& cs : g_barsCs) Release(cs);
}

// Side bars of 4:3 content: the GS-pixel grid a picture of pw x ph is measured on (picture pixels per GS pixel, columns).
UINT BarsStep(int pw) { return static_cast<UINT>(std::max(1, (pw + 320) / 640)); }
UINT BarsColumns(int pw) { return (static_cast<UINT>(pw) + BarsStep(pw) - 1) / BarsStep(pw); }
bool g_ignoreGrid = false;  // the front end's grid flag is not trusted (during and just after a full-screen movie)
// The measurements that reached the CPU, oldest first, into g_bars. `area0`..`area1`: the columns the content is meant to fill
// (`clamp`: content past them is covered).
// `hold` (the tail of a known full-screen movie, sidebars::TailGone): the measurements are only looked at for the picture going
// black, which ends the hold (returns true); the bars stay exactly where they are meanwhile.
bool ReadBars(int cols, int area0, int area1, bool clamp, bool hold = false) {
  bool fresh = g_bars.fresh, gone = false;
  for (int n = 0; n < 3; ++n) {
    const int k = (g_barsNext + n) % 3;
    if (!g_barsQueued[k]) continue;
    D3D11_MAPPED_SUBRESOURCE m = {};
    if (g_ctx->Map(g_barsStaging[k], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m) != S_OK) break;  // (in order)
    const UINT* r = static_cast<const UINT*>(m.pData);
    const bool full = r[13] > 0 && r[11] * 10 >= r[13] * 3 && r[12] * 10 >= r[13] * 3;  // both sides on 30 % of the rows or more
    if (hold) gone = gone || sidebars::TailGone(static_cast<int>(r[9]), static_cast<int>(r[10]), cols);
    else if (gpu::FrontEndAnchored()) sidebars::Update(g_bars, area0, area1, gpu::FrontEndGridFull() && !g_ignoreGrid, cols, area0, area1, clamp);  // (the elements drawn past the band are anchored ones, not content)
    else sidebars::Update(g_bars, static_cast<int>(r[9]), static_cast<int>(r[10]), full, cols, area0, area1, clamp);
    fresh = fresh || g_bars.fresh;
    g_ctx->Unmap(g_barsStaging[k], 0);
    g_barsQueued[k] = false;
  }
  g_bars.fresh = fresh;
  return gone;
}
void ForgetBars() {
  for (bool& q : g_barsQueued) q = false;
  g_bars = {};
}
// `bandY0`..`bandY1` are the rows that count (0..1 of the picture's height: a movie's rectangle), `vp` the picture's
// viewport in the window. Measures the picture on the GPU (the CPU reads the content's columns later), then paints the bars
// where g_bars says there are some.
void DrawBars(ID3D11ShaderResourceView* picture, int pw, int ph, float bandY0, float bandY1, const D3D11_VIEWPORT& vp, int cw, int ch, bool movie) {
  const UINT step = BarsStep(pw);
  const UINT cols = BarsColumns(pw), rows = (static_cast<UINT>(ph) + step - 1) / step;
  const auto at = [ph](float f) { return static_cast<UINT>(std::clamp(f, 0.0f, 1.0f) * static_cast<float>(ph) + 0.5f); };
  D3D11_MAPPED_SUBRESOURCE m = {};
  if (FAILED(g_ctx->Map(g_barsCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
  struct {
    float view[4], prm[4];
    UINT grid[4], band[4];
  } c = {{vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height},
         {static_cast<float>(cw), static_cast<float>(pw), static_cast<float>(ph), movie ? 2.0f : gpu::FrontEndAnchored() ? 1.0f : 0.0f},
         {step, cols, rows, g_bars.fresh ? 1u : 0u},
         {at(bandY0), at(bandY1), static_cast<UINT>(g_bars.x0), static_cast<UINT>(g_bars.x1)}};
  static_assert(sizeof c == 64, "Bars constant buffer");
  std::memcpy(m.pData, &c, sizeof c);
  g_ctx->Unmap(g_barsCb, 0);
  g_bars.fresh = false;
  const UINT zero[4] = {};
  g_ctx->ClearUnorderedAccessViewUint(g_edgeAccUav, zero);
  ID3D11UnorderedAccessView* uavs[2] = {g_edgeAccUav, g_edgeResUav};
  ID3D11UnorderedAccessView* noUav[2] = {};
  ID3D11ShaderResourceView* noSrv[2] = {};
  g_ctx->CSSetShaderResources(0, 1, &picture);
  g_ctx->CSSetConstantBuffers(1, 1, &g_barsCb);
  g_ctx->CSSetUnorderedAccessViews(1, 2, uavs, nullptr);
  const UINT gx = (std::min<UINT>(cols, 1024) + 15) / 16, gy = (rows + 15) / 16;
  const UINT groups[2][2] = {{gx, gy}, {1, 1}};
  for (int k = 0; k < 2; ++k) {  // (D3D11 orders the passes' buffer writes)
    g_ctx->CSSetShader(g_barsCs[k], nullptr, 0);
    g_ctx->Dispatch(groups[k][0], groups[k][1], 1);
  }
  g_ctx->CSSetShaderResources(0, 1, noSrv);
  g_ctx->CSSetUnorderedAccessViews(1, 2, noUav, nullptr);
  if (!g_barsQueued[g_barsNext]) {  // this frame's measurement, for the CPU
    const D3D11_BOX box = {0, 0, 0, 64, 1, 1};
    g_ctx->CopySubresourceRegion(g_barsStaging[g_barsNext], 0, 0, 0, 0, g_edgeRes, 0, &box);
    g_barsQueued[g_barsNext] = true;
    g_barsNext = (g_barsNext + 1) % 3;
  }
  if (!g_bars.on) return;
  // the tiny pictures: content averaged down, blurred both ways, eased into the previous frames'
  g_ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
  g_ctx->PSSetConstantBuffers(1, 1, &g_barsCb);
  const D3D11_VIEWPORT tiny = {0, 0, static_cast<float>(kBarW), static_cast<float>(kBarH), 0, 1};
  g_ctx->RSSetViewports(1, &tiny);
  const int cur = 2 + (g_barHist ^ 1), old = 2 + g_barHist;  // (hist ping-pong)
  const auto pass = [&](int ps, ID3D11ShaderResourceView* in, Target& out) {
    ID3D11ShaderResourceView* none = nullptr;
    g_ctx->PSSetShaderResources(0, 1, &none);
    g_ctx->OMSetRenderTargets(1, &out.rtv, nullptr);
    g_ctx->PSSetShader(g_psBarPass[ps], nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &in);
    g_ctx->Draw(3, 0);
  };
  pass(0, picture, g_barTex[0]);
  pass(1, g_barTex[0].srv, g_barTex[1]);
  pass(2, g_barTex[1].srv, g_barTex[0]);
  g_ctx->PSSetShaderResources(3, 1, &g_barTex[old].srv);
  pass(3, g_barTex[0].srv, g_barTex[cur]);
  g_barHist ^= 1;
  g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
  ID3D11ShaderResourceView* none = nullptr;
  g_ctx->PSSetShaderResources(3, 1, &none);
  // the bars
  const D3D11_VIEWPORT whole = {0, 0, static_cast<float>(cw), static_cast<float>(ch), 0, 1};
  g_ctx->RSSetViewports(1, &whole);
  g_ctx->PSSetShader(g_psBars, nullptr, 0);
  g_ctx->PSSetShaderResources(0, 1, &g_barTex[cur].srv);
  g_ctx->PSSetShaderResources(4, 1, &picture);
  g_ctx->Draw(3, 0);
  g_ctx->PSSetShaderResources(0, 1, &none);
  g_ctx->PSSetShaderResources(4, 1, &none);
}

}  // namespace
}  // namespace present

namespace gfx {
std::recursive_mutex& Lock() {
  static std::recursive_mutex m;
  return m;
}
namespace {
std::atomic<int> g_levelFound{-1};
char g_adapterName[200] = {};  // the adapter of the shared device (written once under the creation mutex, before Device() returns)
// D3D_FEATURE_LEVEL_x_y as a code: 11_0 = 110, 11_1 = 111, 10_1 = 101, 10_0 = 100, 9_3 = 93 (gfx_device.h)
int LevelCode(D3D_FEATURE_LEVEL l) {
  switch (l) {
    case D3D_FEATURE_LEVEL_12_2: return 122;
    case D3D_FEATURE_LEVEL_12_1: return 121;
    case D3D_FEATURE_LEVEL_12_0: return 120;
    case D3D_FEATURE_LEVEL_11_1: return 111;
    case D3D_FEATURE_LEVEL_11_0: return 110;
    case D3D_FEATURE_LEVEL_10_1: return 101;
    case D3D_FEATURE_LEVEL_10_0: return 100;
    case D3D_FEATURE_LEVEL_9_3: return 93;
    case D3D_FEATURE_LEVEL_9_2: return 92;
    default: return 91;
  }
}
// What the GPU gives when 11_0 is not available: ask for the best level it has (no list).
int ProbeLevel() {
  ID3D11Device* probe = nullptr;
  ID3D11DeviceContext* pc = nullptr;
  D3D_FEATURE_LEVEL got = {};
  int code = 0;
  if (SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &probe, &got, &pc))) code = LevelCode(got);
  if (pc) pc->Release();
  if (probe) probe->Release();
  return code;
}
}  // namespace
int FeatureLevelFound() { return g_levelFound; }
const char* AdapterName() { return g_adapterName; }
bool Device(ID3D11Device** dev, ID3D11DeviceContext** ctx) {
  static std::mutex creating;
  static ID3D11Device* s_dev = nullptr;
  static ID3D11DeviceContext* s_ctx = nullptr;
  static bool tried = false;
  std::lock_guard<std::mutex> lock(creating);
  if (!tried) {
    tried = true;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    const char* fake = std::getenv("HP2_FAKE_FL");  // development: pretend the GPU gives only this level (101 = 10.1; 0 = none)
    if (fake) {
      g_levelFound = std::atoi(fake);
    } else {
      IDXGIAdapter1* pick = gpuadapter::HighPerformance();  // high-performance GPU first; a failure falls back to the default adapter
      if (pick) {
        DXGI_ADAPTER_DESC1 ad = {};
        pick->GetDesc1(&ad);
        char name[128] = {};
        WideCharToMultiByte(CP_UTF8, 0, ad.Description, -1, name, sizeof name - 1, nullptr, nullptr);
        if (SUCCEEDED(D3D11CreateDevice(pick, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2, D3D11_SDK_VERSION,
                                        &s_dev, nullptr, &s_ctx)) ||
            SUCCEEDED(D3D11CreateDevice(pick, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels + 1, 1, D3D11_SDK_VERSION,
                                        &s_dev, nullptr, &s_ctx))) {
          std::snprintf(g_adapterName, sizeof g_adapterName, "%s (high-performance adapter, %u MB VRAM)", name,
                        static_cast<unsigned>(ad.DedicatedVideoMemory >> 20));
        } else {
          s_dev = nullptr;
          s_ctx = nullptr;
        }
        pick->Release();
      }
      if (!s_dev && FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2, D3D11_SDK_VERSION,
                                             &s_dev, nullptr, &s_ctx)) &&
          FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels + 1, 1,
                                   D3D11_SDK_VERSION, &s_dev, nullptr, &s_ctx))) {
        s_dev = nullptr;
        s_ctx = nullptr;
        g_levelFound = ProbeLevel();  // (L11: the player is told why the game runs on the software renderer)
      }
      if (s_dev && !g_adapterName[0]) std::snprintf(g_adapterName, sizeof g_adapterName, "default adapter");
    }
    ID3D11Multithread* mt = nullptr;  // (each call locked inside too: resource creation from both threads)
    if (s_ctx && SUCCEEDED(s_ctx->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&mt)))) {
      mt->SetMultithreadProtected(TRUE);
      mt->Release();
    }
  }
  if (!s_dev) return false;
  s_dev->AddRef();
  s_ctx->AddRef();
  *dev = s_dev;
  *ctx = s_ctx;
  return true;
}
}  // namespace gfx

namespace present {

void RequestShot(const char* path) { g_shotPath = path; }
void RequestScreenshot(const wchar_t* folder) { g_screenshotFolder = folder; }

void AddNote(const char* text);

bool Init(HWND__* window) {
  g_hwnd = window;
  HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
  const auto compile = compiler ? reinterpret_cast<CompileFn>(reinterpret_cast<void*>(GetProcAddress(compiler, "D3DCompile"))) : nullptr;
  if (!compile) return false;

  if (!gfx::Device(&g_dev, &g_ctx)) return false;  // (shared with the GPU renderer of the GS)
  shadercache::SetDevice(g_dev);                   // (compiled shaders are kept between runs: shader_cache.h)
  std::lock_guard<std::recursive_mutex> gfxLock(gfx::Lock());
  IDXGIDevice* dxgiDev = nullptr;
  IDXGIAdapter* adapter = nullptr;
  IDXGIFactory2* factory = nullptr;
  bool ok = SUCCEEDED(g_dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDev)));
  if (ok) {  // GPU scheduling priority (-7..7; above 0 needs privileges: the result is logged once) + the adapter that was chosen
    char note[320];
    const char* prEnv = std::getenv("HP2_GPU_PRIORITY");  // development: A/B switch (0 = leave the default)
    const INT prWant = prEnv ? std::atoi(prEnv) : 7;
    const HRESULT pr = prWant ? dxgiDev->SetGPUThreadPriority(prWant) : S_OK;
    std::snprintf(note, sizeof note, "GPU adapter: %s; SetGPUThreadPriority(%d) -> 0x%08lX", gfx::AdapterName(), static_cast<int>(prWant),
                  static_cast<unsigned long>(pr));
    AddNote(note);
  }
  ok = ok && SUCCEEDED(dxgiDev->GetAdapter(&adapter)) &&
            SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory)));
  if (ok) {
    IDXGIFactory5* f5 = nullptr;
    if (SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory5), reinterpret_cast<void**>(&f5)))) {
      BOOL allow = FALSE;
      g_tearing = SUCCEEDED(f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof allow)) && allow;
      f5->Release();
    }
    DXGI_SWAP_CHAIN_DESC1 sd = {};
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    const bool vsyncOn = ui::Load().vsync != 0;  // (Settings + HP2_VSYNC; the menu can change it later, the buffer count stays)
    sd.BufferCount = (g_tearing && !vsyncOn) ? 3 : 2;
    if (!vsyncOn && !g_tearing) AddNote("Swap chain: vsync is off but the system has no ALLOW_TEARING support: presents will still wait for the display");
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    g_waitableWanted = std::getenv("HP2_NO_WAITABLE") == nullptr;
    sd.Flags = SwapFlags();
    ok = SUCCEEDED(factory->CreateSwapChainForHwnd(g_dev, window, &sd, nullptr, nullptr, &g_swap));
    if (ok) factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
    if (ok && g_waitableWanted) {  // at most two pictures queued; the presenter waits for a slot before it takes the graphics lock
      IDXGISwapChain2* sc2 = nullptr;
      if (SUCCEEDED(g_swap->QueryInterface(__uuidof(IDXGISwapChain2), reinterpret_cast<void**>(&sc2)))) {
        UINT latency = 1;  // HP2_FRAME_LATENCY 1..3
        if (const char* e = std::getenv("HP2_FRAME_LATENCY")) latency = static_cast<UINT>(std::clamp(std::atoi(e), 1, 3));
        if (SUCCEEDED(sc2->SetMaximumFrameLatency(latency))) g_waitable = sc2->GetFrameLatencyWaitableObject();
        sc2->Release();
      }
    }
  }
  Release(factory);
  Release(adapter);
  Release(dxgiDev);
  if (!ok || !CreateTargets()) {
    Shutdown();
    return false;
  }

  {  // movie bounds (optional: without them movies keep the picture's own fit)
    ID3DBlob* cs = nullptr;
    if (Compile(compile, "CSBounds", "cs_5_0", &cs) && SUCCEEDED(g_dev->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, &g_boundsCs))) {
      D3D11_BUFFER_DESC bd = {};
      bd.ByteWidth = 16;
      bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
      D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
      ud.Format = DXGI_FORMAT_R32_UINT;
      ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
      ud.Buffer.NumElements = 4;
      bool made = SUCCEEDED(g_dev->CreateBuffer(&bd, nullptr, &g_boundsBuf)) &&
                  SUCCEEDED(g_dev->CreateUnorderedAccessView(g_boundsBuf, &ud, &g_boundsUav));
      bd.BindFlags = 0;
      bd.Usage = D3D11_USAGE_STAGING;
      bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      for (ID3D11Buffer*& b : g_boundsStaging) made = made && SUCCEEDED(g_dev->CreateBuffer(&bd, nullptr, &b));
      bd.ByteWidth = 16;
      bd.Usage = D3D11_USAGE_DYNAMIC;
      bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
      made = made && SUCCEEDED(g_dev->CreateBuffer(&bd, nullptr, &g_slotCb));
      if (!made) Release(g_boundsCs);
    }
    Release(cs);
  }
  {  // side bars of 4:3 content (optional)
    static const char* const kEntries[2] = {"CSColumns", "CSFindBounds"};
    static const char* const kPasses[4] = {"PSBarDown", "PSBarBlurH", "PSBarBlurV", "PSBarMix"};
    bool made = true;
    for (int k = 0; k < 4 && made; ++k) {  // the tiny pictures and the passes that make them
      ID3DBlob* ps = nullptr;
      made = Compile(compile, kPasses[k], "ps_5_0", &ps) &&
             SUCCEEDED(g_dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &g_psBarPass[k]));
      Release(ps);
      D3D11_TEXTURE2D_DESC d = {};
      d.Width = kBarW;
      d.Height = kBarH;
      d.MipLevels = 1;
      d.ArraySize = 1;
      d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
      d.SampleDesc.Count = 1;
      d.Usage = D3D11_USAGE_DEFAULT;
      d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
      Target& t = g_barTex[k];
      made = made && SUCCEEDED(g_dev->CreateTexture2D(&d, nullptr, &t.tex)) && SUCCEEDED(g_dev->CreateShaderResourceView(t.tex, nullptr, &t.srv)) &&
             SUCCEEDED(g_dev->CreateRenderTargetView(t.tex, nullptr, &t.rtv));
    }
    for (int k = 0; k < 2 && made; ++k) {
      ID3DBlob* cs = nullptr;
      made = Compile(compile, kEntries[k], "cs_5_0", &cs) &&
             SUCCEEDED(g_dev->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, &g_barsCs[k]));
      Release(cs);
    }
    ID3DBlob* ps = nullptr;
    made = made && Compile(compile, "PSBars", "ps_5_0", &ps) &&
           SUCCEEDED(g_dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &g_psBars));
    Release(ps);
    for (int k = 0; k < 2 && made; ++k) {
      const UINT count = k == 0 ? kEdgeAccCount : kEdgeResCount;
      ID3D11Buffer*& buf = k == 0 ? g_edgeAcc : g_edgeRes;
      D3D11_BUFFER_DESC bd = {};
      bd.ByteWidth = count * 4;
      bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
      D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
      ud.Format = DXGI_FORMAT_R32_UINT;
      ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
      ud.Buffer.NumElements = count;
      D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
      sd.Format = DXGI_FORMAT_R32_UINT;
      sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
      sd.Buffer.NumElements = count;
      made = SUCCEEDED(g_dev->CreateBuffer(&bd, nullptr, &buf)) &&
             SUCCEEDED(g_dev->CreateUnorderedAccessView(buf, &ud, k == 0 ? &g_edgeAccUav : &g_edgeResUav)) &&
             SUCCEEDED(g_dev->CreateShaderResourceView(buf, &sd, k == 0 ? &g_edgeAccSrv : &g_edgeResSrv));
    }
    if (made) {
      D3D11_BUFFER_DESC cb = {};
      cb.ByteWidth = 64;
      cb.Usage = D3D11_USAGE_DYNAMIC;
      cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
      made = SUCCEEDED(g_dev->CreateBuffer(&cb, nullptr, &g_barsCb));
      D3D11_BUFFER_DESC sb = {};
      sb.ByteWidth = 64;
      sb.Usage = D3D11_USAGE_STAGING;
      sb.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      for (ID3D11Buffer*& b : g_barsStaging) made = made && SUCCEEDED(g_dev->CreateBuffer(&sb, nullptr, &b));
    }
    if (!made) ReleaseBars();
  }
  {  // anti-aliasing (optional)
    ID3DBlob* ps = nullptr;
    if (Compile(compile, "PSFxaa", "ps_5_0", &ps)) g_dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &g_psFxaa);
    Release(ps);
  }
  {  // sharpening (optional)
    ID3DBlob* ps = nullptr;
    if (Compile(compile, "PSSharpen", "ps_5_0", &ps)) g_dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &g_psSharp);
    Release(ps);
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 48;  // cbuffer Sharp
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(g_dev->CreateBuffer(&bd, nullptr, &g_sharpCb))) g_sharpCb = nullptr;
  }
  ID3DBlob *vs = nullptr, *psF = nullptr, *psO = nullptr;
  ok = Compile(compile, "VS", "vs_5_0", &vs) && Compile(compile, "PSFrame", "ps_5_0", &psF) && Compile(compile, "PSOverlay", "ps_5_0", &psO) &&
       SUCCEEDED(g_dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &g_vs)) &&
       SUCCEEDED(g_dev->CreatePixelShader(psF->GetBufferPointer(), psF->GetBufferSize(), nullptr, &g_psFrame)) &&
       SUCCEEDED(g_dev->CreatePixelShader(psO->GetBufferPointer(), psO->GetBufferSize(), nullptr, &g_psOverlay));
  Release(vs);
  Release(psF);
  Release(psO);
  if (ok) {
    D3D11_SAMPLER_DESC s = {};
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.MaxLOD = D3D11_FLOAT32_MAX;
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    ok = SUCCEEDED(g_dev->CreateSamplerState(&s, &g_point));
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    ok = ok && SUCCEEDED(g_dev->CreateSamplerState(&s, &g_linear));
    D3D11_BLEND_DESC b = {};
    b.RenderTarget[0].BlendEnable = TRUE;
    b.RenderTarget[0].SrcBlend = b.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    b.RenderTarget[0].DestBlend = b.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    b.RenderTarget[0].BlendOp = b.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    b.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ok = ok && SUCCEEDED(g_dev->CreateBlendState(&b, &g_premul));
    D3D11_RASTERIZER_DESC r = {};
    r.FillMode = D3D11_FILL_SOLID;
    r.CullMode = D3D11_CULL_NONE;
    ok = ok && SUCCEEDED(g_dev->CreateRasterizerState(&r, &g_raster));
    D3D11_BUFFER_DESC cb = {};
    cb.ByteWidth = 48;
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ok = ok && SUCCEEDED(g_dev->CreateBuffer(&cb, nullptr, &g_cb));
    cb.ByteWidth = 64;  // the glint (12 floats) + the layer fade (4): 16-byte aligned
    ok = ok && SUCCEEDED(g_dev->CreateBuffer(&cb, nullptr, &g_glintCb));
  }
  if (!ok) Shutdown();
  return ok;
}

void Shutdown() {
  std::lock_guard<std::recursive_mutex> gfxLock(gfx::Lock());
  Release(g_frame.srv);
  Release(g_frame.tex);
  Release(g_overlay.srv);
  Release(g_overlay.tex);
  Release(g_card.srv);
  Release(g_card.tex);
  g_card.w = g_card.h = 0;
  ReleaseTarget(g_aa);
  Release(g_psFxaa);
  ReleaseTarget(g_scaled);
  Release(g_maskSrv);
  Release(g_maskTex);
  Release(g_sharpCb);
  Release(g_psSharp);
  ReleaseBars();
  Release(g_cb);
  Release(g_glintCb);
  for (ID3D11Buffer*& b : g_boundsStaging) Release(b);
  Release(g_boundsUav);
  Release(g_boundsBuf);
  Release(g_slotCb);
  Release(g_boundsCs);
  Release(g_raster);
  Release(g_premul);
  Release(g_linear);
  Release(g_point);
  Release(g_psOverlay);
  Release(g_psFrame);
  Release(g_vs);
  Release(g_rtv);
  Release(g_swap);
  g_waitable = nullptr;
  if (g_ctx) g_ctx->ClearState();
  Release(g_ctx);
  Release(g_dev);
}

void Resize() {
  if (!g_swap) return;
  std::lock_guard<std::recursive_mutex> gfxLock(gfx::Lock());
  ReleaseTarget(g_scaled);  // (made again at the window's new size by the next Draw that sharpens)
  g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
  Release(g_rtv);
  const HRESULT hr = g_swap->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, SwapFlags());
  if (FAILED(hr)) {  // (the old buffers stay and are still drawn to)
    char t[64];
    std::snprintf(t, sizeof t, "ResizeBuffers failed: 0x%08lX", static_cast<unsigned long>(hr));
    AddNote(t);
  }
  CreateTargets();
}

std::mutex g_notesMutex;  // the window thread appends, the main thread drains
std::string g_notes;
void AddNote(const char* text) {
  std::lock_guard<std::mutex> lk(g_notesMutex);
  if (!g_notes.empty()) g_notes += "; ";
  g_notes += text;
}
std::string TakeNotes() {
  std::lock_guard<std::mutex> lk(g_notesMutex);
  return std::exchange(g_notes, std::string());
}
void Note(const char* text) { AddNote(text); }
void SetSyncInterval(int interval) { g_syncOverride.store(interval, std::memory_order_relaxed); }
void SetTearingPresent(bool on) { g_tearingPresent.store(on, std::memory_order_relaxed); }
bool TearingSupported() { return g_tearing; }
bool DeviceLost() { return g_deviceLost.load(); }

namespace {
std::mutex g_hzMutex;
HMONITOR g_hzMonitor = nullptr;
double g_hzValue = 0.0;
ULONGLONG g_hzStamp = 0;
bool g_hzDirty = true;
}  // namespace
void InvalidateRefreshHz() {
  std::lock_guard<std::mutex> lk(g_hzMutex);
  g_hzDirty = true;
}
double RefreshHz() {
  HWND wnd = g_hwnd;
  if (!wnd) return 0.0;
  HMONITOR mon = MonitorFromWindow(wnd, MONITOR_DEFAULTTONEAREST);
  std::lock_guard<std::mutex> lk(g_hzMutex);
  const ULONGLONG now = GetTickCount64();
  if (!g_hzDirty && mon == g_hzMonitor && now - g_hzStamp < 1000) return g_hzValue;
  double hz = 0.0;
  MONITORINFOEXW mi = {};
  mi.cbSize = sizeof mi;
  if (mon && GetMonitorInfoW(mon, &mi)) {
    DEVMODEW dm = {};
    dm.dmSize = sizeof dm;
    if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) hz = static_cast<double>(dm.dmDisplayFrequency);
  }
  g_hzMonitor = mon;
  g_hzValue = hz;
  g_hzStamp = now;
  g_hzDirty = false;
  return hz;
}

void WaitForFrameSlot(unsigned ms) {
  if (g_waitable) WaitForSingleObjectEx(g_waitable, ms, TRUE);
}

// GPU time of the presenter's own pass (development, stutter.log): a disjoint + two timestamps around the draws of Draw, read back a few
// calls later without waiting. The device is the GS renderer's, so this is the part of the GPU frame that belongs to the presenter.
struct PassTimer {
  ID3D11Query *disjoint = nullptr, *begin = nullptr, *end = nullptr;
  bool closed = false;
};
PassTimer g_passTimers[4];
int g_passTimerCur = 0;
bool g_timerBroken = false;  // a query could not be created: the timer stays off
bool PassTimerBegin() {  // (gfx lock held)
  static const bool off = std::getenv("HP2_NO_GPU_TIMER") != nullptr;
  if (off || !g_dev || g_timerBroken) return false;
  if (!g_passTimers[0].disjoint) {
    D3D11_QUERY_DESC qd = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    D3D11_QUERY_DESC ts = {D3D11_QUERY_TIMESTAMP, 0};
    for (PassTimer& t : g_passTimers) {
      g_dev->CreateQuery(&qd, &t.disjoint);
      g_dev->CreateQuery(&ts, &t.begin);
      g_dev->CreateQuery(&ts, &t.end);
      if (!t.disjoint || !t.begin || !t.end) {
        for (PassTimer& r : g_passTimers) {  // release everything made so far (no half-built set)
          if (r.disjoint) r.disjoint->Release();
          if (r.begin) r.begin->Release();
          if (r.end) r.end->Release();
          r = PassTimer();
        }
        g_timerBroken = true;
        return false;
      }
    }
  }
  PassTimer& cur = g_passTimers[g_passTimerCur];
  if (cur.closed) return false;  // the slot still waits for its result
  g_ctx->Begin(cur.disjoint);
  g_ctx->End(cur.begin);
  return true;
}
void PassTimerEnd() {  // (gfx lock held; only after a PassTimerBegin that returned true)
  PassTimer& cur = g_passTimers[g_passTimerCur];
  g_ctx->End(cur.end);
  g_ctx->End(cur.disjoint);
  cur.closed = true;
  g_passTimerCur = (g_passTimerCur + 1) % 4;
  for (PassTimer& t : g_passTimers) {
    if (!t.closed) continue;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
    if (g_ctx->GetData(t.disjoint, &dj, sizeof dj, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
    UINT64 a = 0, b = 0;
    if (g_ctx->GetData(t.begin, &a, sizeof a, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
        g_ctx->GetData(t.end, &b, sizeof b, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
      continue;
    t.closed = false;
    if (!dj.Disjoint && dj.Frequency && b >= a) {
      perf::Add(perf::g.presentGpuMicros, static_cast<std::uint64_t>(static_cast<double>(b - a) * 1.0e6 / static_cast<double>(dj.Frequency)));
      perf::Add(perf::g.presentGpuFrames, 1);
    }
  }
}

namespace {
std::atomic<float> g_pictureRect[4];  // PictureRect: x, y, w, h of the picture in the client area (w 0: none yet)

// A Present hook (present_hooks.h: an overlay that draws from inside Present on the immediate context). Looked for at the first
// present and every 120 after (overlays hook late): a known overlay module, IDXGISwapChain::Present (vtable slot 8) living
// outside the system's dxgi.dll (a vtable hook or a proxy dxgi.dll), or its first instruction patched to jump elsewhere. Once
// seen it stays seen; noted once in the log.
std::atomic<bool> g_hookSeenShared{false};  // mirror of the detector's latch, read by PresentHookSeen() (the detector runs in Draw)
bool DetectPresentHook() {
  static bool seen = false;
  static unsigned calls = 0;
  if (seen || (calls++ % 120) != 0 || !g_swap) return seen;
  char why[200] = {};
  for (const wchar_t* m : presenthook::kOverlayModules)
    if (GetModuleHandleW(m)) {
      std::snprintf(why, sizeof why, "overlay module %ls", m);
      break;
    }
  if (!why[0]) {
    void* const* vt = *reinterpret_cast<void* const* const*>(g_swap);
    void* present = vt[8];
    HMODULE mod = nullptr;
    wchar_t path[MAX_PATH] = {}, sys[MAX_PATH] = {};
    const bool inModule = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                             static_cast<LPCWSTR>(present), &mod) != 0;
    if (inModule) GetModuleFileNameW(mod, path, MAX_PATH);
    const UINT sysLen = GetSystemDirectoryW(sys, MAX_PATH);
    if (!inModule) std::snprintf(why, sizeof why, "Present outside any module");
    else if (sysLen == 0 || _wcsnicmp(path, sys, sysLen) != 0) std::snprintf(why, sizeof why, "Present in %ls", path);
    else if (presenthook::LooksPatched(static_cast<const std::uint8_t*>(present))) std::snprintf(why, sizeof why, "Present patched (inline hook)");
  }
  if (why[0]) {
    seen = true;
    char note[260];
    std::snprintf(note, sizeof note, "a Present hook (%s): the swap chain presents inside the graphics lock", why);
    AddNote(note);
  }
  g_hookSeenShared = seen;
  return seen;
}
}
bool PresentHookSeen() { return g_hookSeenShared.load(std::memory_order_relaxed); }
bool PictureRect(float out[4]) {
  for (int i = 0; i < 4; ++i) out[i] = g_pictureRect[i].load();
  return out[2] > 0.f && out[3] > 0.f;
}

void Draw(const std::uint32_t* frame, int frameW, int frameH, bool frameChanged, const std::uint32_t* overlay, int overlayW, int overlayH,
          bool overlayChanged, const ui::Settings& s, void* gpuFrame, int gpuW, int gpuH, int movie, std::uint32_t movieSector, const Layer* card,
          const hudmask::Shot* shot) {
  if (!g_swap || !g_rtv) return;
  stall::Scope lockHold(stall::Site::WinLock);
  std::unique_lock<std::recursive_mutex> gfxLock(gfx::Lock());  // (the GS thread's renderer uses the same context)
  lockHold.Stop();
  stall::Scope drawHold(stall::Site::WinDraw);
  const std::uint64_t heldT0 = __rdtsc();
  bool heldCounted = false;
  struct HeldTimer {
    std::uint64_t t0;
    bool* counted;
    void Stop() {
      if (!*counted) perf::Add(perf::g.presenterLock, __rdtsc() - t0);
      *counted = true;
    }
    ~HeldTimer() { Stop(); }
  } heldTimer{heldT0, &heldCounted};
  RECT rc = {};
  GetClientRect(g_hwnd, &rc);
  const int cw = rc.right - rc.left, ch = rc.bottom - rc.top;
  if (cw <= 0 || ch <= 0) return;
  static int filmHold = 0;  // presents left without sharpening after any film (its last picture stays up)
  const bool filmShown = hudmask::FilmHold(filmHold, movie != 0);
  if (frame && frameW > 0 && frameH > 0 && (frameChanged || !g_frame.tex)) Upload(g_frame, frame, frameW, frameH);
  if (overlay && overlayChanged) Upload(g_overlay, overlay, overlayW, overlayH);
  if (card && card->pixels && card->w > 0 && card->h > 0 && (card->changed || !g_card.tex)) Upload(g_card, card->pixels, card->w, card->h);

  const bool passTimed = PassTimerBegin();
  const float black[4] = {0, 0, 0, 1};
  g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
  g_ctx->ClearRenderTargetView(g_rtv, black);
  g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  g_ctx->IASetInputLayout(nullptr);
  g_ctx->RSSetState(g_raster);
  g_ctx->VSSetShader(g_vs, nullptr, 0);
  ID3D11SamplerState* samplers[2] = {g_point, g_linear};
  g_ctx->PSSetSamplers(0, 2, samplers);
  g_ctx->PSSetConstantBuffers(0, 1, &g_cb);

  // the picture: the GPU renderer's copy of the shown target, or the software GS's frame uploaded above
  ID3D11ShaderResourceView* const picture = gpuFrame ? static_cast<ID3D11ShaderResourceView*>(gpuFrame) : g_frame.srv;
  const int pw = gpuFrame ? gpuW : g_frame.w, ph = gpuFrame ? gpuH : g_frame.h;
  const float* fit = nullptr;  // the picture's part that fills the window (full-screen movies)
  static int boundsMovie = 0;
  // The game's two movies are known by their AVI's sector (movie_fit.h): their place in the frame is exact from the first
  // frame on, with nothing to measure and nothing that settles later (ADR 0022). Only in the 16:9 picture (the 4:3 area).
  const moviefit::Movie* known = movie && s.aspect == 0 && picture && pw > 0 && ph > 0 ? moviefit::Find(movieSector) : nullptr;
  float knownBox[4] = {};
  if (known) {
    moviefit::Fractions(known->area, knownBox);
    if (known->kind == moviefit::Kind::Letterbox) fit = knownBox;
  }
  if (picture && pw > 0 && ph > 0 && movie && g_boundsCs && !known) {
    if (pw != g_boundsW || ph != g_boundsH || movie != boundsMovie) {  // another movie or picture size: start over
      boundsMovie = movie;
      for (bool& q : g_boundsQueued) q = false;  // (results of the previous movie are dropped)
      g_content[0] = g_content[1] = 1;
      g_content[2] = g_content[3] = 0;
      g_contentSteady = 0;
      g_boundsW = pw;
      g_boundsH = ph;
    }
    for (int k = 0; k < 3; ++k) {  // results of earlier frames that are ready
      if (!g_boundsQueued[k]) continue;
      D3D11_MAPPED_SUBRESOURCE m = {};
      if (g_ctx->Map(g_boundsStaging[k], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m) != S_OK) continue;
      const std::uint32_t* b = static_cast<const std::uint32_t*>(m.pData);
      if (b[0] != 0xFFFFFFFFu && b[1] != 0xFFFFFFFFu) {  // (else nothing but black yet)
        const float box[4] = {static_cast<float>(b[0]) / static_cast<float>(pw), static_cast<float>(b[1]) / static_cast<float>(ph),
                              std::min(static_cast<float>(~b[2] + 1) / static_cast<float>(pw), 1.0f),
                              std::min(static_cast<float>(~b[3] + 1) / static_cast<float>(ph), 1.0f)};
        const bool empty = g_content[2] <= g_content[0];
        const float before[4] = {g_content[0], g_content[1], g_content[2], g_content[3]};
        g_content[0] = empty ? box[0] : std::min(g_content[0], box[0]);
        g_content[1] = empty ? box[1] : std::min(g_content[1], box[1]);
        g_content[2] = empty ? box[2] : std::max(g_content[2], box[2]);
        g_content[3] = empty ? box[3] : std::max(g_content[3], box[3]);
        // the box counts as settled once it has not grown for a while (a dark opening or a scene with black at its edge
        // must not make a movie zoom in on part of its picture)
        if (g_content[0] != before[0] || g_content[1] != before[1] || g_content[2] != before[2] || g_content[3] != before[3]) g_contentSteady = 0;
        else ++g_contentSteady;
      }
      g_ctx->Unmap(g_boundsStaging[k], 0);
      g_boundsQueued[k] = false;
    }
    const int k = g_boundsNext;
    if (!g_boundsQueued[k]) {  // this frame's bounds (read in a later frame)
      const UINT reset[4] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
      g_ctx->ClearUnorderedAccessViewUint(g_boundsUav, reset);
      D3D11_MAPPED_SUBRESOURCE sm = {};
      if (SUCCEEDED(g_ctx->Map(g_slotCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &sm))) {
        constexpr std::uint32_t level = 3;  // (3/255: a dark scene's dim pixels count as picture)
        const std::uint32_t v[4] = {s.aspect == 0 ? static_cast<std::uint32_t>(pw / 8) : 0u,
                                    s.aspect == 0 ? static_cast<std::uint32_t>(pw - pw / 8) : static_cast<std::uint32_t>(pw), static_cast<std::uint32_t>(level), 0};
        std::memcpy(sm.pData, v, sizeof v);
        g_ctx->Unmap(g_slotCb, 0);
      }
      g_ctx->CSSetConstantBuffers(3, 1, &g_slotCb);
      g_ctx->CSSetShader(g_boundsCs, nullptr, 0);
      g_ctx->CSSetShaderResources(0, 1, &picture);
      g_ctx->CSSetUnorderedAccessViews(0, 1, &g_boundsUav, nullptr);
      g_ctx->Dispatch(static_cast<UINT>((pw + 15) / 16), static_cast<UINT>((ph + 15) / 16), 1);
      ID3D11ShaderResourceView* noSrv = nullptr;
      ID3D11UnorderedAccessView* noUav = nullptr;
      g_ctx->CSSetShaderResources(0, 1, &noSrv);
      g_ctx->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
      g_ctx->CopyResource(g_boundsStaging[k], g_boundsBuf);
      g_boundsQueued[k] = true;
      g_boundsNext = (k + 1) % 3;
    }
    static const bool boundsLog = std::getenv("HP2_MOVIE_BOX_LOG") != nullptr;  // development
    static int logged = 0;
    static float loggedBox[5] = {};
    const float cw0 = g_content[2] - g_content[0], ch0 = g_content[3] - g_content[1];
    // zoom only on a settled box that is a real part of the picture (all of it: nothing to enlarge; any growth keeps the
    // picture whole again until the box settles; the box never shrinks)
    if (g_contentSteady >= kContentSteady && cw0 > 0.25f && ch0 > 0.25f && cw0 * ch0 < 0.97f) fit = g_content;
    if (boundsLog && logged < 2000 && (std::memcmp(loggedBox, g_content, sizeof g_content) != 0 || loggedBox[4] != (fit ? 1.0f : 0.0f)))
      if (FILE* f = std::fopen(".cache/native/movie_box.txt", logged++ == 0 ? "w" : "a")) {  // (when the box or the zoom changes)
        std::fprintf(f, "movie %d picture %dx%d content %.5f %.5f %.5f %.5f steady %d zoom %d\n", movie, pw, ph, g_content[0], g_content[1], g_content[2],
                     g_content[3], g_contentSteady, fit ? 1 : 0);
        std::fclose(f);
        std::memcpy(loggedBox, g_content, sizeof g_content);
        loggedBox[4] = fit ? 1.0f : 0.0f;
      }
  } else if (!movie) {
    g_content[0] = g_content[1] = 1;
    g_content[2] = g_content[3] = 0;
    g_contentSteady = 0;
    for (bool& q : g_boundsQueued) q = false;
  }
  if (picture && pw > 0 && ph > 0) {
    // destination rectangle: the PS2 picture is 4:3 whatever its pixel size, or 16:9 with the game's widescreen patches
    // (ADR 0015: the game then draws a wider view into the same frame, shown here at its real shape)
    float vw = static_cast<float>(cw), vh = static_cast<float>(ch);
    if (s.aspect == 0 || s.aspect == 1) {
      const float shape = s.aspect == 0 ? 16.0f / 9.0f : 4.0f / 3.0f;
      if (vw / vh > shape) vw = vh * shape; else vh = vw / shape;
    } else if (s.aspect == 2) {
      const int k = std::max(1, std::min(cw / pw, ch / ph));
      vw = static_cast<float>(pw * k);
      vh = static_cast<float>(ph * k);
    }
    D3D11_VIEWPORT vp = {std::floor((static_cast<float>(cw) - vw) / 2), std::floor((static_cast<float>(ch) - vh) / 2), vw, vh, 0, 1};
    if (fit && (s.aspect == 0 || s.aspect == 1)) {  // the rectangle at its own shape, as large as the window allows, centred
      const float shape = s.aspect == 0 ? 16.0f / 9.0f : 4.0f / 3.0f;  // the whole picture's
      // (no rounding: the box's centre lands on the window's centre exactly; the picture is sampled at the pixel centres anyway)
      const moviefit::Viewport fv = moviefit::FitBox(fit, shape, static_cast<float>(cw), static_cast<float>(ch));
      vw = fv.w;
      vh = fv.h;
      vp = {fv.x, fv.y, vw, vh, 0, 1};
    }
    // Side bars (Matched edges): the 4:3 content of a 16:9 picture (the front end, which the game squeezes into the middle
    // of the frame, ADR 0015: its columns 1/8..7/8) or of a full-screen movie; filled only while the picture has black bars
    // at its sides. Content the game drew a few columns off-centre is moved to the middle (side_bars.h).
    const bool knownFull = known && known->kind == moviefit::Kind::Fullscreen;
    static bool forcedBars = false;
    static int holdForced = 0;  // presents left after a known full-screen movie in which its bars must be confirmed by the picture
    // The tail of a known full-screen movie (sidebars::TailGone): presents left in which the bars, the shift and the movie's look are
    // held while the game fades out the last picture. HP2_MOVIE_TAIL=0 turns it off (the bars were re-measured at once).
    static int tail = 0;
    static const bool tailOn = [] { const char* e = std::getenv("HP2_MOVIE_TAIL"); return !e || std::atoi(e) != 0; }();
    // (a known letterbox movie fills the width; the front end's grid drawn out to the edges covers them: no bars, nothing to forget.
    // During and just after a full-screen movie the grid flag is not trusted: the movie's own full-height layers set it.)
    g_ignoreGrid = forcedBars || holdForced > 0 || tail > 0;
    const bool bars = s.sideBars == 1 && g_psBars && (fit || s.aspect == 0) && !(known && !knownFull) && (knownFull || g_ignoreGrid || !gpu::FrontEndGridFull());
    if (bars) {
      const int cols = static_cast<int>(BarsColumns(pw));
      if (knownFull) {  // the EA logo: its columns and the shift that puts it where the game meant it are known, flat bars at once
        const int x0 = static_cast<int>(std::lround(knownBox[0] * static_cast<float>(cols))), x1 = static_cast<int>(std::lround(knownBox[2] * static_cast<float>(cols)));
        if (!forcedBars || !g_bars.on || g_bars.cols != cols) {
          g_bars = {};
          g_bars.fresh = true;
        }
        g_bars.on = true;
        g_bars.cols = cols;
        g_bars.x0 = x0;
        g_bars.x1 = x1;
        g_bars.shift = (cols - cols / 8) - x1;  // (the game drew it that many columns left of its area)
        forcedBars = true;
        holdForced = 0;
        tail = 0;
      } else {
        // The movie is over: the bars stay where they were for the picture that follows (the front end, with the same columns),
        // which is measured from scratch; forgetting them at once showed the window's black sides until the read-back adopted new
        // ones (2-3 frames). If the new picture does not confirm them within 30 presents they go. Before that, while the movie's
        // last picture is still up (its fade), nothing about them changes (tail).
        const auto release = [] {
          g_bars.seen = 0;
          g_bars.cand0 = g_bars.cand1 = 0;
          g_bars.full = 0;
          holdForced = 30;
        };
        if (forcedBars) {
          forcedBars = false;
          if (tailOn) tail = sidebars::kTailMax;
          else release();
        }
        if (tail > 0) {
          if (ReadBars(cols, cols / 8, cols - cols / 8, !fit, true) || --tail == 0) {
            tail = 0;
            release();
          }
        } else {
          ReadBars(cols, cols / 8, cols - cols / 8, !fit);  // (a movie's content is never covered)
          if (holdForced > 0 && --holdForced == 0 && g_bars.on && g_bars.seen < sidebars::kAdopt) ForgetBars();
        }
      }
      if (g_bars.on && g_bars.shift)
        vp.TopLeftX += std::round(static_cast<float>(g_bars.shift) * static_cast<float>(BarsStep(pw)) * vp.Width / static_cast<float>(pw));
    } else {
      if (g_bars.on || g_bars.cols) ForgetBars();
      forcedBars = false;
      holdForced = 0;
      tail = 0;
    }
    if (static const bool barsLog = std::getenv("HP2_BARS_LOG") != nullptr; barsLog)  // development: the side bars' state per present
      if (FILE* f = std::fopen(".cache/native/bars_log.txt", "a")) {
        std::fprintf(f, "bars=%d known=%d full=%d on=%d x0=%d x1=%d shift=%d seen=%d full=%d forced=%d hold=%d tail=%d grid=%d fe=%d fit=%d movie=%d\n", bars ? 1 : 0,
                     known ? (knownFull ? 2 : 1) : 0, knownFull ? 1 : 0, g_bars.on ? 1 : 0, g_bars.x0, g_bars.x1, g_bars.shift, g_bars.seen, g_bars.full, forcedBars ? 1 : 0,
                     holdForced, tail, gpu::FrontEndGridFull() ? 1 : 0, gpu::FrontEndAnchored() ? 1 : 0, fit ? 1 : 0, movie);
        std::fclose(f);
      }
    g_ctx->RSSetViewports(1, &vp);
    g_pictureRect[0] = vp.TopLeftX; g_pictureRect[1] = vp.TopLeftY; g_pictureRect[2] = vp.Width; g_pictureRect[3] = vp.Height;
    // Sharpening (ADR 0053): only the GPU renderer's picture with its mask, never a film (or just after one) or a menu screen. Anything
    // that cannot be made leaves the plain path below, so the picture still shows.
    static const float kScan[3] = {0.0f, 0.35f, 0.7f};
    const float scan = kScan[std::min(s.scanlines, 2)];
    bool sharpening = false;
    if (s.sharpen <= 0) {
      ReleaseTarget(g_scaled);
    } else if (gpuFrame && shot && shot->sharpen && !filmShown && g_psSharp && g_sharpCb) {
      // the window pixels whose centres the picture covers
      const float x0 = std::max(std::ceil(vp.TopLeftX - 0.5f), 0.0f), y0 = std::max(std::ceil(vp.TopLeftY - 0.5f), 0.0f);
      const float x1 = std::min(std::ceil(vp.TopLeftX + vp.Width - 0.5f) - 1.0f, static_cast<float>(cw - 1));
      const float y1 = std::min(std::ceil(vp.TopLeftY + vp.Height - 0.5f) - 1.0f, static_cast<float>(ch - 1));
      D3D11_MAPPED_SUBRESOURCE sm = {};
      if (x1 >= x0 && y1 >= y0 && MakeTarget(g_scaled, cw, ch) && UploadMask(shot->grid) &&
          SUCCEEDED(g_ctx->Map(g_sharpCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &sm))) {
        static const float kStrength[4] = {0.0f, 0.08f, 0.125f, 0.18f};
        const float v[12] = {x0, y0, x1, y1,
                             shot->w / hudmask::kFrameW, shot->h / hudmask::kFrameH, shot->x / hudmask::kFrameW, shot->y / hudmask::kFrameH,
                             kStrength[std::min(s.sharpen, 3)], scan, 0, 0};
        std::memcpy(sm.pData, v, sizeof v);
        g_ctx->Unmap(g_sharpCb, 0);
        sharpening = true;
      }
    }
    D3D11_MAPPED_SUBRESOURCE m = {};
    if (SUCCEEDED(g_ctx->Map(g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
      const float p[12] = {static_cast<float>(pw), static_cast<float>(ph), 1.0f / static_cast<float>(pw),
                           1.0f / static_cast<float>(ph), vw, vh, 0, 0, static_cast<float>(s.filter), 0,
                           sharpening ? 0.0f : scan, s.antialias == 2 ? 1.0f : 0.0f};  // (scanlines after sharpening; HP2_AA=2: right half only)
      std::memcpy(m.pData, p, sizeof p);
      g_ctx->Unmap(g_cb, 0);
    }
    g_ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    ID3D11ShaderResourceView* shown = picture;
    ID3D11ShaderResourceView* none = nullptr;
    if (s.antialias && g_psFxaa && MakeTarget(g_aa, pw, ph)) {  // edges smoothed at the picture's own size, then scaled as usual
      const D3D11_VIEWPORT whole = {0, 0, static_cast<float>(pw), static_cast<float>(ph), 0, 1};
      g_ctx->OMSetRenderTargets(1, &g_aa.rtv, nullptr);
      g_ctx->RSSetViewports(1, &whole);
      g_ctx->PSSetShader(g_psFxaa, nullptr, 0);
      g_ctx->PSSetShaderResources(0, 1, &picture);
      g_ctx->Draw(3, 0);
      g_ctx->PSSetShaderResources(0, 1, &none);
      g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
      g_ctx->RSSetViewports(1, &vp);
      shown = g_aa.srv;
    }
    if (sharpening) g_ctx->OMSetRenderTargets(1, &g_scaled.rtv, nullptr);  // (same viewport: the same window pixels)
    g_ctx->PSSetShader(g_psFrame, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &shown);
    g_ctx->Draw(3, 0);
    g_ctx->PSSetShaderResources(0, 1, &none);  // (g_aa is a render target again next frame)
    if (sharpening) {
      g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
      g_ctx->PSSetShader(g_psSharp, nullptr, 0);
      g_ctx->PSSetConstantBuffers(4, 1, &g_sharpCb);
      g_ctx->PSSetShaderResources(0, 1, &g_scaled.srv);
      g_ctx->PSSetShaderResources(5, 1, &g_maskSrv);
      g_ctx->Draw(3, 0);
      g_ctx->PSSetShaderResources(0, 1, &none);  // (the GS thread shares the context)
      g_ctx->PSSetShaderResources(5, 1, &none);
    }
    if (bars) DrawBars(shown, pw, ph, fit ? fit[1] : 0.0f, fit ? fit[3] : 1.0f, vp, cw, ch, movie != 0 || tail > 0);
  }
  if (card && card->opacity > 0.0f && g_card.srv && g_card.w == card->w && g_card.h == card->h) {
    // The startup controls card: its own texture at real size, drawn 1:1 through a viewport of its own size (point sampling = sharp);
    // the fade goes in the shared constant buffer's last register (the glint idle).
    D3D11_VIEWPORT vp = {static_cast<float>(card->x), static_cast<float>(card->y + card->offsetY), static_cast<float>(card->w),
                         static_cast<float>(card->h), 0, 1};
    g_ctx->RSSetViewports(1, &vp);
    g_ctx->OMSetBlendState(g_premul, nullptr, 0xFFFFFFFF);
    g_ctx->PSSetShader(g_psOverlay, nullptr, 0);
    D3D11_MAPPED_SUBRESOURCE cm = {};
    ID3D11Buffer* cardCb = nullptr;
    if (g_glintCb && SUCCEEDED(g_ctx->Map(g_glintCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &cm))) {
      const float p[16] = {0, 0, 0, 0, 0, 0, 0, 0, -1.0f, -1.0f, 0, 0, 1.0f - std::clamp(card->opacity, 0.0f, 1.0f), 0, 0, 0};
      std::memcpy(cm.pData, p, sizeof p);
      g_ctx->Unmap(g_glintCb, 0);
      cardCb = g_glintCb;
    }
    g_ctx->PSSetConstantBuffers(2, 1, &cardCb);
    g_ctx->PSSetShaderResources(0, 1, &g_card.srv);
    g_ctx->Draw(3, 0);
  }
  if (overlay && g_overlay.srv && g_overlay.w == cw && g_overlay.h == ch) {
    D3D11_VIEWPORT vp = {0, 0, static_cast<float>(cw), static_cast<float>(ch), 0, 1};
    g_ctx->RSSetViewports(1, &vp);
    g_ctx->OMSetBlendState(g_premul, nullptr, 0xFFFFFFFF);
    g_ctx->PSSetShader(g_psOverlay, nullptr, 0);
    // The glint buffer is rewritten every frame: when there is nothing to animate both phases are idle (-1), so a band from an
    // earlier frame never stays frozen on the lettering. If the buffer cannot be written, b2 is unbound (zeros: band width 0,
    // which the shader treats as idle).
    ui::Glint gl = {};
    const bool glintOn = ui::GlintNow(cw, ch, gl);
    D3D11_MAPPED_SUBRESOURCE gm = {};
    ID3D11Buffer* glintCb = nullptr;
    if (g_glintCb && SUCCEEDED(g_ctx->Map(g_glintCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &gm))) {
      const float p[16] = {gl.rect[0][0], gl.rect[0][1], gl.rect[0][2], gl.rect[0][3], gl.rect[1][0], gl.rect[1][1],
                           gl.rect[1][2], gl.rect[1][3], glintOn ? gl.phase[0] : -1.0f, glintOn ? gl.phase[1] : -1.0f,
                           gl.halfWidth, gl.slant, 0.0f, 0.0f, 0.0f, 0.0f};  // (the last four: nothing faded)
      std::memcpy(gm.pData, p, sizeof p);
      g_ctx->Unmap(g_glintCb, 0);
      glintCb = g_glintCb;
    }
    g_ctx->PSSetConstantBuffers(2, 1, &glintCb);
    g_ctx->PSSetShaderResources(0, 1, &g_overlay.srv);
    g_ctx->Draw(3, 0);
  }
  if (g_shotPath) {
    SaveBackBuffer(g_shotPath);
    g_shotPath = nullptr;
  }
  if (!g_screenshotFolder.empty()) {
    SaveScreenshot(g_screenshotFolder);
    g_screenshotFolder.clear();
  }
  if (passTimed) PassTimerEnd();
  // A Present hook (an overlay) may take the window's size from the viewport it finds: leave the whole back buffer bound, not the
  // last layer's own viewport (the dev HUD's at 1080p, 1527,18 375x111, matches the -1152x93 an overlay showed).
  const D3D11_VIEWPORT whole = {0, 0, static_cast<float>(cw), static_cast<float>(ch), 0, 1};
  g_ctx->RSSetViewports(1, &whole);
  if (static const bool stateLog = std::getenv("HP2_PRESENT_STATE_LOG") != nullptr; stateLog) {  // development: what a hook finds
    static char last[96] = {};
    char note[96] = {};
    D3D11_VIEWPORT now = {};
    UINT n = 1;
    g_ctx->RSGetViewports(&n, &now);
    std::snprintf(note, sizeof note, "present state: viewport %.0f,%.0f %.0fx%.0f, client %dx%d", now.TopLeftX, now.TopLeftY, now.Width, now.Height, cw, ch);
    if (std::strcmp(last, note) != 0) std::memcpy(last, note, sizeof note), AddNote(note);
  }
  // The swap chain's Present (it can block on the GPU or the compositor) runs outside the graphics lock, so the GS thread's batches are
  // not held up behind it; the device is multithread-protected and only this thread presents or resizes. Not with a Present hook
  // (an overlay drawing on the immediate context from inside Present, present_hooks.h): the lock is then kept across Present.
  // HP2_PRESENT_IN_LOCK=1 always inside, =0 always outside (development: the race the hook check prevents).
  static const int forced = [] { const char* e = std::getenv("HP2_PRESENT_IN_LOCK"); return e ? (std::atoi(e) != 0 ? 1 : 0) : -1; }();
  const bool inLock = presenthook::KeepLock(forced, DetectPresentHook());
  if (!inLock) {
    g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
    heldTimer.Stop();
    gfxLock.unlock();
  }
  drawHold.Stop();
  stall::Scope presentHold(stall::Site::WinPresent);
  const std::uint64_t swapT0 = __rdtsc();
  LARGE_INTEGER presentQ0 = {}, presentQ1 = {};
  QueryPerformanceCounter(&presentQ0);
  const int syncOverride = g_syncOverride.load(std::memory_order_relaxed);
  // Vsync on at >= 240 Hz (pacing::UseTearingPresent, decided once per second by the window thread): Present(0, ALLOW_TEARING) paced
  // by the deadline grid; the swap chain already has ALLOW_TEARING whenever the system supports it (SwapFlags), so no recreation.
  const bool tearingPresent = s.vsync && g_tearing && g_tearingPresent.load(std::memory_order_relaxed);
  const HRESULT presentHr = tearingPresent ? g_swap->Present(0, DXGI_PRESENT_ALLOW_TEARING)
                            : s.vsync     ? g_swap->Present(syncOverride > 0 ? static_cast<UINT>(syncOverride) : 1u, 0)
                                          : g_swap->Present(0, g_tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
  presentHold.Stop();
  if (presentHr == DXGI_ERROR_DEVICE_REMOVED || presentHr == DXGI_ERROR_DEVICE_RESET) {
    g_deviceLost = true;
    InvalidateRefreshHz();  // the display mode may have changed with the reset
  }
  if (FAILED(presentHr)) {
    static bool failedLogged = false, removedLogged = false;
    char note[160];
    if (!failedLogged) {
      failedLogged = true;
      std::snprintf(note, sizeof note, "IDXGISwapChain::Present failed, HRESULT 0x%08X", static_cast<unsigned>(presentHr));
      AddNote(note);
    }
    if ((presentHr == DXGI_ERROR_DEVICE_REMOVED || presentHr == DXGI_ERROR_DEVICE_RESET) && !removedLogged && g_dev) {
      removedLogged = true;
      std::snprintf(note, sizeof note, "device removed/reset, GetDeviceRemovedReason 0x%08X", static_cast<unsigned>(g_dev->GetDeviceRemovedReason()));
      AddNote(note);
    }
  }
  QueryPerformanceCounter(&presentQ1);
  perf::presentRing.Push(static_cast<std::uint64_t>(presentQ1.QuadPart - presentQ0.QuadPart));
  perf::swaps.Push(static_cast<std::uint64_t>(presentQ0.QuadPart));
  perf::Add(perf::g.swapPresent, __rdtsc() - swapT0);
  perf::Add(perf::g.presents, 1);
}

}  // namespace present
