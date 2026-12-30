// GPU renderer of the GS command stream (ADR 0014). See gs_gpu.h.
//
// Targets: one texture per GS frame buffer (page, width in 64-pixel units, 32/16-bit class), RGBA8 holding the GS's 8-bit
// values (alpha raw: 0x80 = 128/255). Depth: 32-bit float per (Z page, size), Z / 2^32 (Z24 values exact). Vertices keep
// GS pixel coordinates; the vertex shader shifts them half a pixel so that Direct3D's pixel centres fall on the GS's
// integer sample positions. Pixel rules (texture function, wrap modes, alpha test) run in the pixel shader with integer
// texel addressing. Blending: the shader computes the source part of ((A - B) * C >> 7) + D and outputs C (0..128 scale ->
// 0..1) as the second source; the destination part is fixed-function (SRC1_ALPHA factors, add/subtract).
#include "gs_gpu.h"
#include "gs_lowres.h"
#include "present_repeat.h"
#include "prim_fast.h"
#include "scale_hold.h"

#include "channel_copy.h"
#include "colorpack.h"
#include "gfx_device.h"
#include "gs_blend.h"
#include "gs_scale.h"
#include "hw_budget.h"
#include "hwinfo.h"
#include "mouse_nav.h"
#include "overlay.h"
#include "perf.h"
#include "screen_state.h"
#include "shader_cache.h"
#include "stall_record.h"
#include "texture_pack.h"
#include "texture_trim.h"
#include "upscale.h"
#include "sharp_art.h"
#include "glyph_shape.h"
#include "glyph_space.h"
#include "userdata.h"
#include "game_paths.h"

#include <windows.h>
#include <intrin.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <set>
#include <unordered_set>

namespace gs { bool Widescreen(); }  // (gs.h: whether the picture is 16:9)

namespace gpu {
void GpuTimerOpen();  // (defined with the GPU timer below)
extern bool g_gpuTimerWantOpen;
namespace {

using u32 = std::uint32_t;
using u64 = std::uint64_t;

// The game's own log (<data>\<exe stem>.log, the file main.cpp writes): the late diagnostics that bypass the main loop append to it.
std::wstring GameLogPath() {
  wchar_t self[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, self, MAX_PATH);
  return (userdata::Root() / gamepaths::LogFileName(std::filesystem::path(self).stem().wstring())).wstring();
}

template <class T>
void Release(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

const char kHlsl[] = R"(
cbuffer C : register(b0) {
  float4 target;  // target width, height (internal pixels), internal scale, blending rounds down (0 no, 1 yes, 2 right half)
  uint4 texi;     // tme, fst, tfx, tcc
  uint4 wrap;     // wms, wmt, bilinear, source conversion (1 CT16 target, 2 CT24 view of a CT32 target, 3 T8H view: alpha through Pal, 4..7 channel copy)
  uint4 region;   // minu, maxu, minv, maxv
  float4 texs;    // texture width, height, scale of the source (targets: internal scale), haze cut (0 no, 1 yes, 2 right half)
  uint4 atest;    // ate, atst, aref, passed (0 every pixel, 1 passing only, 2 failing only)
  int4 blend;     // blending on, coefficient of C in the source part, constant of the source part, C (0 As, 1 Ad, 2 FIX)
  float4 blendf;  // FIX / 128, TA0, TA1, AEM
  uint4 misc;     // FBA, 16-bit target, source part is C (reverse subtract), source is a GPU target (alpha stored as a / 128)
  float4 hd;      // texture pack replacement (ADR 0018): times the texture's size (0: none), last mip level, anisotropic taps (negative: the GPU's sampler, L10), HUD sharp bilinear (1 on)
  float4 ink0;    // glyph sampling: outline ink rgb (0..255), opaque alpha (GS units)
  float4 ink1;    // glyph sampling: fill ink rgb, mode (0 off, 1 two inks, 2 alpha cut only, 3 UI art)
  uint4 dither;   // DIMX entries 0..7, entries 8..15 (4 bits each), dither on (DTHE and a 16-bit target)
  uint4 wide;     // ADR 0043: x the drawn target stores alpha / 255 (not / 128), y the sampled target does
  float4 fontc;   // x: 0 off; sharp font (reports 93, 106) 1 cell-exact + 2 sharp cut + 4 smooth kernel; 8 + texup::ArtKind sharp HUD art (107, icons 115)
                  // y the atlas's opaque alpha (GS units); font: z largest quad, w even letters (ADR 0054; 0: none): distance samples a texel
                  // + outline width / 16; art: z, w two colours, r + 256 g + 65536 b
};
Texture2D<float> G : register(t3);  // even letters: signed distances (glyphs::EncodeDistance)
Texture2D<float4> F : register(t2);  // sharp font cells (texup::BuildFontCells) or a sharp HUD art helper (texup::BuildArt)
Texture2D<float4> T : register(t0);
Texture2D<float4> Pal : register(t1);  // 256 x 1: the palette of a T8H view of a target (ADR 0047)
struct VIn { float2 xy : POSITION; float z : DEPTH; float4 c : COLOR; float3 stq : TEXCOORD0; float2 uv : TEXCOORD1; float4 lim : TEXCOORD2; };
struct VOut { float4 pos : SV_Position; noperspective float4 c : COLOR; noperspective float3 stq : TEXCOORD0; noperspective float2 uv : TEXCOORD1; nointerpolation float4 lim : TEXCOORD2; };
VOut VS(VIn i) {
  VOut o;
  float2 p = (i.xy * target.z + 0.5) / target.xy;
  o.pos = float4(p.x * 2 - 1, 1 - p.y * 2, i.z, 1);
  o.c = i.c;
  o.stq = i.stq;
  o.uv = i.uv;
  o.lim = i.lim;
  return o;
}
int WrapC(int v, int size, uint mode, int mn, int mx) {
  if (mode == 0) return v & (size - 1);
  if (mode == 1) return clamp(v, 0, size - 1);
  if (mode == 2) return clamp(v, mn, mx);
  return (v & mn) | mx;
}
float4 Texel(int2 p) {
  int tw = int(texs.x), th = int(texs.y);
  p.x = WrapC(p.x, tw, wrap.x, int(region.x), int(region.y)) & (tw - 1);
  p.y = WrapC(p.y, th, wrap.y, int(region.z), int(region.w)) & (th - 1);
  float4 t = floor(T.Load(int3(p, 0)) * 255.0 + 0.5);
  return t;
}
float4 Converted(float4 t) {  // CT16 / CT24 views
  if (wrap.w == 1) {  // CT16 target: 5-bit colour, alpha bit through TEXA
    t.rgb = floor(t.rgb / 8) * 8;
    t.a = t.a >= 128 ? blendf.z : ((blendf.w != 0 && all(t.rgb == 0)) ? 0 : blendf.y);
  } else if (wrap.w == 2) {  // CT24: alpha from TEXA
    t.a = (blendf.w != 0 && all(t.rgb == 0)) ? 0 : blendf.y;
  } else if (wrap.w == 3) {
    t = floor(Pal.Load(int3(int(t.a), 0, 0)) * 255.0 + 0.5);
  } else if (wrap.w >= 4) {  // two channels of the source (bit 0: B and A) as two of the drawn target (bit 1)
    const float2 v = (wrap.w & 1) != 0 ? t.ba : t.rg;
    t = (wrap.w & 2) != 0 ? float4(0, 0, v) : float4(v, 0, 0);
  }
  return t;
}
// A GPU target as texture, on its own (internal resolution) grid: GS texel coordinate u lands on fine coordinate
// (u - 0.5) * N + 0.5, so the game's u = x + 0.5 copies stay exact 1:1 copies at any resolution.
float4 TargetTexel(int2 p) {
  int2 size = int2(texs.xy * texs.z);
  float4 raw = T.Load(int3(clamp(p, int2(0, 0), size - 1), 0));
  float4 t = floor(raw * 255.0 + 0.5);
  t.a = floor(raw.a * (wide.y != 0 ? 255.0 : 128.0) + 0.5);  // (targets keep alpha / 128; wide-alpha targets / 255)
  return Converted(t);
}
// A texture pack's replacement (ADR 0018): T holds the texture at hd.x times its size, with mip levels down to its own size.
// Wrapping works on the GS texel a fine texel belongs to (clamps directly on the fine grid); filtering is bilinear on the
// fine grid, trilinear between levels by the pixel's footprint.
int HdWrap(int p, int k, int size, uint mode, int mn, int mx) {
  if (mode == 1) return clamp(p, 0, size * k - 1);
  if (mode == 2) return clamp(p, mn * k, mx * k + k - 1);
  // k is a power of two (ReplacementScale: 1, 2, 4, 8 or 16, then halved per level), so the GS texel's floor division by k is an
  // arithmetic shift and the rest a mask: the same texel as the integer division before (perf round 3; test_perf_guard checks it)
  const int sh = int(firstbitlow(uint(k)));
  int g = p >> sh;
  if ((size & (size - 1)) != 0) {  // non-power-of-two size: a mask would be wrong, wrap by modulo
    g = (mode == 0) ? (g % size + size) % size : WrapC(g, size, mode, mn, mx);
    g = (g % size + size) % size;
    return (g << sh) | (p & (k - 1));
  }
  return (WrapC(g, size, mode, mn, mx) & (size - 1)) << sh | (p & (k - 1));
}
float4 HdTexel(int2 p, int k, int level) {
  return T.Load(int3(HdWrap(p.x, k, int(texs.x), wrap.x, int(region.x), int(region.y)),
                     HdWrap(p.y, k, int(texs.y), wrap.y, int(region.z), int(region.w)), level));
}
float4 HdBilinear(float2 st, int level) {
  const int k = int(hd.x) >> level;
  const float2 f = st * k - 0.5, fl = floor(f), w = f - fl;
  const int2 p = int2(fl);
  const float4 a = HdTexel(p, k, level), b = HdTexel(p + int2(1, 0), k, level), c = HdTexel(p + int2(0, 1), k, level), d = HdTexel(p + int2(1, 1), k, level);
  float4 r = lerp(lerp(a, b, w.x), lerp(c, d, w.x), w.y);
  const float4 bw4 = float4((1 - w.x) * (1 - w.y), w.x * (1 - w.y), (1 - w.x) * w.y, w.x * w.y);  // S1: premultiplied colour
  const float4 pa = float4(a.a, b.a, c.a, d.a) * bw4;
  const float ps = pa.x + pa.y + pa.z + pa.w;
  if (texi.w != 0 && ps > 1e-5) r.rgb = (pa.x * a.rgb + pa.y * b.rgb + pa.z * c.rgb + pa.w * d.rgb) / ps;
  return r;
}
SamplerState HdRR : register(s0);  // the GPU's own filter (hd.z < 0, perf round 3 L10): u/v wrap, clamp
SamplerState HdRC : register(s1);
SamplerState HdCR : register(s2);
SamplerState HdCC : register(s3);
float4 HdHardware(float2 st, float2 dx, float2 dy) {  // mipmapped (anisotropic) sampling of the replacement; REPEAT/CLAMP only
  const float2 n = 1.0 / texs.xy;
  const float2 gx = dx * exp2(ink0.x) * n, gy = dy * exp2(ink0.x) * n;  // (the asphalt LOD bias, as in HdSample)
  float4 h;
  if (wrap.x == 0 && wrap.y == 0) h = T.SampleGrad(HdRR, st * n, gx, gy);
  else if (wrap.x == 0) h = T.SampleGrad(HdRC, st * n, gx, gy);
  else if (wrap.y == 0) h = T.SampleGrad(HdCR, st * n, gx, gy);
  else h = T.SampleGrad(HdCC, st * n, gx, gy);
  return floor(h * 255.0 + 0.5);
}
float4 HdSample(float2 st, float2 dx, float2 dy) {
  // Anisotropic: the pixel's footprint is an ellipse (ground at a grazing angle is long and thin). The level follows the SHORT
  // axis (an isotropic filter takes the long one and blurs the road into the distance), and up to hd.z taps along the long axis
  // cover the rest (ADR 0023).
  const float bias = exp2(ink0.x);  // asphalt LOD bias (3D draws; 0 elsewhere): the footprint scales by 2^bias, hd.x stays the integer texel scale
  const float2 gx = dx * hd.x * bias, gy = dy * hd.x * bias;  // fine texels per pixel
  const float lx = length(gx), ly = length(gy);
  const float lmaj = max(lx, ly), lmin = max(min(lx, ly), 1e-6);
  const float taps = clamp(ceil(lmaj / lmin - 0.01), 1.0, max(abs(hd.z), 1.0));
  const float lod = clamp(log2(max(lmaj / taps, 1e-6)), 0, hd.y);
  const float2 major = lx >= ly ? dx : dy;
  const int l0 = int(lod);
  const float mixLevel = (l0 < int(hd.y) && lod > l0) ? lod - l0 : 0.0;
  float4 sum = 0;
  [loop] for (int i = 0; i < int(taps); ++i) {
    const float2 p = st + major * ((i + 0.5) / taps - 0.5);
    float4 t = HdBilinear(p, l0);
    if (mixLevel > 0) t = lerp(t, HdBilinear(p, l0 + 1), mixLevel);
    sum += t;
  }
  return floor(sum / taps * 255.0 + 0.5);
}
)" R"(  // (a second literal piece: MSVC caps one at 16 KB)
// Text edge reconstruction (text sharpness B2, ADR 0027) for a magnified 1x glyph texture, on the sharp-bit primitives (hd.w != 0) of the
// CPU-sampled 1x path. Inputs: the four texels of the bilinear footprint (straight colour, alpha in GS units), the smooth bilinear
// weights wb, t = the sharp sample as it stands, fw = texels per internal pixel, sharpW = hd.w (the HUD blend, internal pixels). No
// derivatives: the footprint comes from the known texel scale, so it is valid under any branch. Where the footprint holds an edge (alpha
// range at least ~0.35 of its peak) both the silhouette and the colour are LEVEL SETS of the smooth bilinear field cut by a smoothstep
// about one output pixel wide (a sharpened per-axis weight, as before, draws a staircase on every diagonal): the silhouette is the
// smooth alpha around half of the local peak; the colour is the smooth luminance between the footprint's darkest and brightest visible
// texel (the fill/outline boundary), the alpha-weighted blend where the footprint is one ink, so the colour of transparent texels never
// bleeds in (no halo). Elsewhere (soft gradients, interiors, not magnified): t unchanged.
float4 ReconstructTextEdge(float4 t00, float4 t10, float4 t01, float4 t11, float2 wb, float2 fw, float sharpW, float4 t) {
  const float4 a = float4(t00.a, t10.a, t01.a, t11.a);
  const float peak = max(max(a.x, a.y), max(a.z, a.w));
  const float range = peak - min(min(a.x, a.y), min(a.z, a.w));
  const float texels = max(fw.x, fw.y);  // texels per internal pixel: below 1 the texture is magnified
  if (texels >= 1.0 || peak < 1.0 || range < 0.35 * peak) return t;
  const float4 bw = float4((1 - wb.x) * (1 - wb.y), wb.x * (1 - wb.y), (1 - wb.x) * wb.y, wb.x * wb.y);
  // smooth coverage of the footprint's strongest alpha, but never relative to less than 100 (GS units, 128 = opaque): the faint ramp
  // texels of an outline's antialiasing are not a shape of their own (they drew crisp dashes outside the outline)
  const float opq = max(peak, 100.0);
  const float cover = dot(bw, a) / opq;
  // (sharpW is tuned for a 4K picture: about a quarter of it is one output pixel in internal pixels at 4x..8x)
  const float width = clamp(0.5 * texels * max(1.0, sharpW * 0.25), 0.02, 0.5);
  const float edge = smoothstep(0.5 - width, 0.5 + width, cover);
  const float4 cw = bw * a;  // colour weights: the smooth weights times alpha (premultiplied blend)
  const float cs = cw.x + cw.y + cw.z + cw.w;
  if (cs < 1e-4) return t;
  const float3 smoothRgb = (cw.x * t00.rgb + cw.y * t10.rgb + cw.z * t01.rgb + cw.w * t11.rgb) / cs;
  const float3 lum = float3(0.299, 0.587, 0.114);
  const float4 L = float4(dot(t00.rgb, lum), dot(t10.rgb, lum), dot(t01.rgb, lum), dot(t11.rgb, lum));
  const float4 hidden = step(a, 0.5 * peak.xxxx) * 1.0e4;  // (texels that are mostly transparent do not vote)
  const float4 Lv = L + hidden, Lh = L - hidden;
  float lo = Lv.x, hi = Lh.x;
  float3 cLo = t00.rgb, cHi = t00.rgb;
  if (Lv.y < lo) { lo = Lv.y; cLo = t10.rgb; }
  if (Lv.z < lo) { lo = Lv.z; cLo = t01.rgb; }
  if (Lv.w < lo) { lo = Lv.w; cLo = t11.rgb; }
  if (Lh.y > hi) { hi = Lh.y; cHi = t10.rgb; }
  if (Lh.z > hi) { hi = Lh.z; cHi = t01.rgb; }
  if (Lh.w > hi) { hi = Lh.w; cHi = t11.rgb; }
  float3 rgb = smoothRgb;
  if (hi - lo >= 120.0) {  // (a footprint with a true ink pair: a lesser spread is antialiasing ramp texels next to an ink, left smooth)
    const float s = saturate((dot(smoothRgb, lum) - lo) / (hi - lo));
    rgb = lerp(cLo, cHi, smoothstep(0.5 - width, 0.5 + width, s));
  }
  return float4(floor(rgb + 0.5), floor(min(opq * edge, peak) + 0.5));
}
// Glyph sampling (text sharpness v3): a 4 x 4 cubic B-spline (C2: no texel-shaped isolines) field of the alpha, capped at the glyph's
// opaque alpha (ink0.w, GS units) and cut by a smoothstep about one output pixel wide; the colour is the position between the two inks
// (ink1.w == 1) cut the same way, or the alpha-weighted B-spline mean (ink1.w == 2). Taps clamp to r (the quad's texel range): nothing of
// the texture beyond the picture is read. GlyphSampleCpu (upscale.cpp) mirrors this line by line.
float4 BS(float t) {
  const float t2 = t * t, t3 = t2 * t, s = 1 - t;
  return float4(s * s * s, 3 * t3 - 6 * t2 + 4, -3 * t3 + 3 * t2 + 3 * t + 1, t3) / 6;
}
float4 GlyphSample(float2 st, float2 fw, int4 r) {
  const float2 f = st - 0.5;
  const float2 fl = floor(f), fr = f - fl;
  const int2 b = int2(fl) - 1;
  const float4 wx = BS(fr.x), wy = BS(fr.y);
  const float3 d = ink1.rgb - ink0.rgb;
  const float dd = max(dot(d, d), 1.0);
  float A = 0, Sw = 0, S = 0;
  float3 C = 0;
  [unroll] for (int j = 0; j < 4; ++j) {
    [unroll] for (int i = 0; i < 4; ++i) {
      const int2 p = clamp(b + int2(i, j), r.xy, r.zw);
      const float4 t = Texel(p);
      const float wa = wx[i] * wy[j] * min(t.a, ink0.w);
      A += wa;
      Sw += wa;
      S += wa * saturate(dot(t.rgb - ink0.rgb, d) / dd);
      C += wa * t.rgb;
    }
  }
  if (Sw < 1e-3) return 0;
  const float hw = clamp(0.375 * max(fw.x, fw.y) * max(1.0, hd.w * 0.25), 0.01, 0.45);
  // (solid fill / square corners: the cut at 0.47 instead of 0.5: kGlyphCut in upscale.cpp)
  const float cov = smoothstep(0.47 - hw, 0.47 + hw, A / ink0.w);
  const float3 rgb = ink1.w == 1 ? lerp(ink0.rgb, ink1.rgb, smoothstep(0.5 - hw, 0.5 + hw, S / Sw)) : C / Sw;
  return float4(floor(rgb + 0.5), floor(cov * ink0.w + 0.5));
}
)" R"(  // (a third literal piece)
// UI art (mode 3: logos, button legends), UiArtSampleCpu (upscale.cpp) mirrors this line by line: Catmull-Rom alpha and colour held to the
// central 2x2 texels, a crisp B-spline cut where the local alpha contrast is high, a crisp local two-tone where the taps are bimodal.
float4 CR(float t) {
  const float t2 = t * t, t3 = t2 * t;
  return float4(-t3 + 2 * t2 - t, 3 * t3 - 5 * t2 + 2, -3 * t3 + 4 * t2 + t, t3 - t2) * 0.5;
}
float4 UiArtSample(float2 st, float2 fw, int4 r) {
  const float2 f = st - 0.5;
  const float2 fl = floor(f), fr = f - fl;
  const int2 b = int2(fl) - 1;
  const float4 bx = BS(fr.x), by = BS(fr.y), cx = CR(fr.x), cy = CR(fr.y);
  const float3 lumw = float3(0.299, 0.587, 0.114);
  const float op = ink0.w;
  float a[16], L[16], wb[16], wc[16];
  float3 c[16];
  [unroll] for (int j = 0; j < 4; ++j) {
    [unroll] for (int i = 0; i < 4; ++i) {
      const int k = j * 4 + i;
      const float4 t = Texel(clamp(b + int2(i, j), r.xy, r.zw));
      a[k] = min(t.a, op);
      c[k] = t.rgb;
      L[k] = dot(t.rgb, lumw);
      wb[k] = bx[i] * by[j];
      wc[k] = cx[i] * cy[j];
    }
  }
  float aS = 0, aC = 0;
  [unroll] for (int k = 0; k < 16; ++k) { aS += wb[k] * a[k]; aC += wc[k] * a[k]; }
  if (aS < 1e-3 * op) return 0;
  float amin = a[5], amax = a[5];
  amin = min(min(amin, a[6]), min(a[9], a[10]));
  amax = max(max(amax, a[6]), max(a[9], a[10]));
  aC = clamp(aC, amin, amax);
  const float hw = clamp(0.375 * max(fw.x, fw.y) * max(1.0, hd.w * 0.25), 0.01, 0.45);
  const float e = (amax - amin) / op;
  const float cut = smoothstep(0.5 - hw, 0.5 + hw, aS / op) * op;
  const float alpha = lerp(aC, cut, smoothstep(0.6, 0.9, e));
  float3 cn = 1.0e9, cxm = -1.0e9;
  float3 cn2 = 1.0e9, cxm2 = -1.0e9;
  const int cen[4] = {5, 6, 9, 10};
  [unroll] for (int q = 0; q < 4; ++q) {
    const int k = cen[q];
    cn2 = min(cn2, c[k]);
    cxm2 = max(cxm2, c[k]);
    if (a[k] >= 0.06 * op) { cn = min(cn, c[k]); cxm = max(cxm, c[k]); }
  }
  if (cn.x > 1.0e8) { cn = cn2; cxm = cxm2; }
  float sb = 0, sc = 0, m = 0;
  float3 cbs = 0, ccr = 0;
  [unroll] for (int k = 0; k < 16; ++k) {
    const float wab = wb[k] * a[k], wac = wc[k] * a[k];
    sb += wab; sc += wac; m += wab * L[k];
    cbs += wab * c[k]; ccr += wac * c[k];
  }
  m /= sb;
  cbs /= sb;
  const float3 cC = abs(sc) > 0.05 * sb ? clamp(ccr / sc, cn, cxm) : cbs;
  float sh = 0, sl = 0, Lh = 0, Ll = 0, vtot = 0;
  float3 ch = 0, cl = 0;
  [unroll] for (int k = 0; k < 16; ++k) {
    const float wab = wb[k] * a[k];
    vtot += wab * (L[k] - m) * (L[k] - m);
    if (L[k] >= m) { sh += wab; Lh += wab * L[k]; ch += wab * c[k]; }
    else { sl += wab; Ll += wab * L[k]; cl += wab * c[k]; }
  }
  float3 rgb = cC;
  if (sh > 1e-4 * sb && sl > 1e-4 * sb) {
    Lh /= sh; Ll /= sl;
    float vin = 0;
    [unroll] for (int k = 0; k < 16; ++k) {
      const float g = L[k] >= m ? Lh : Ll;
      vin += wb[k] * a[k] * (L[k] - g) * (L[k] - g);
    }
    const float bimod = vtot > 1e-3 * sb ? 1.0 - vin / vtot : 0.0;
    const float k2 = (Lh - Ll) / 255.0;
    const float sm = smoothstep(0.5 - hw, 0.5 + hw, (m - Ll) / max(Lh - Ll, 1.0));
    const float blend = smoothstep(0.25, 0.5, k2) * smoothstep(0.7, 0.9, bimod);
    rgb = lerp(cC, lerp(cl / sl, ch / sh, sm), blend);
  }
  return float4(floor(clamp(rgb, 0, 255) + 0.5), floor(clamp(alpha, 0, 255) + 0.5));
}
)" R"(  // (a further literal piece)
// Sharp font (reports 93, 119), texup::FontSharpSample line by line: Catmull-Rom (smooth: B-spline along straight edges) coverage and fill of the glyph's own cell only, each cut
// by a smoothstep; 0.65 coverage, 0.50 fill, greys 0 (outline) and 222 (fill).
float4 FontSharp(float2 st, int cell, float hw, bool smooth) {
  const float2 f = st - 0.5;
  const float2 fl = floor(f), fr = f - fl;
  const int2 b = int2(fl) - 1;
  const float4 wx = CR(fr.x), wy = CR(fr.y);
  const float2 q2 = fr * fr, q3 = q2 * fr, m1 = 1 - fr;  // the cubic B-spline's weights at the same texels
  const float4 sx = float4(m1.x * m1.x * m1.x, 3 * q3.x - 6 * q2.x + 4, -3 * q3.x + 3 * q2.x + 3 * fr.x + 1, q3.x) / 6;
  const float4 sy = float4(m1.y * m1.y * m1.y, 3 * q3.y - 6 * q2.y + 4, -3 * q3.y + 3 * q2.y + 3 * fr.y + 1, q3.y) / 6;
  float A = 0, Fi = 0, B = 0, Gi = 0;
  [unroll] for (int j = 0; j < 4; ++j) {
    [unroll] for (int i = 0; i < 4; ++i) {
      const float4 t = floor(F.Load(int3(b + int2(i, j), 0)) * 255.0 + 0.5);  // (outside the atlas: 0, cell 0)
      if (int(t.g) == cell) {
        const float wa = wx[i] * wy[j] * (t.a / 255.0), wb = sx[i] * sy[j] * (t.a / 255.0);
        A += wa;
        Fi += wa * saturate(t.r / 222.0);
        B += wb;
        Gi += wb * saturate(t.r / 222.0);
      }
    }
  }
  if (smooth) {
    const float m = saturate((max(abs(A - B), abs(Fi - Gi)) - 0.10) / 0.12);
    A = lerp(B, A, m);
    Fi = lerp(Gi, Fi, m);
  }
  const float cov = smoothstep(0.65 - hw, 0.65 + hw, A);
  if (cov <= 0) return 0;
  const float fill = smoothstep(0.50 - hw, 0.50 + hw, saturate(Fi / max(A, 0.02)));
  const float g = floor(222.0 * fill + 0.5);
  return float4(g, g, g, floor(cov * fontc.y + 0.5));
}
// Sharp HUD art, texup::ArtSample line by line. Line (fontc.x 8): B-spline coverage (a) and fill (r) of the original texels, each cut
// by a smoothstep. Shape (9) and Paint (10): the signed distance in r (8 field texels per texel), g 255 where Paint counts.
// Frame (11): r the outline's distance, b the inner edge's, g the line's grey; fontc.z the glass's alpha.
float4 ArtSpline(float t) {
  const float t2 = t * t, t3 = t2 * t;
  return float4((1 - t) * (1 - t) * (1 - t), 3 * t3 - 6 * t2 + 4, -3 * t3 + 3 * t2 + 3 * t + 1, t3) / 6.0;
}
float4 ArtSharp(float2 st, float4 today, float hw) {
  uint aw, ah;
  F.GetDimensions(aw, ah);
  const int2 hi = int2(aw, ah) - 1;
  if (fontc.x == 12) {  // button icons (report 115): the mean of four bilinear taps; a helper alpha of 0 leaves today's
    if (F.Load(int3(clamp(int2(floor(st * 4.0)), 0, hi), 0)).a == 0) return today;
    const float off = 0.25 * hw / 0.6;
    float4 sum = 0;
    [unroll] for (int k = 0; k < 4; ++k) {
      const float2 f = (st + float2((k & 1) != 0 ? off : -off, (k & 2) != 0 ? off : -off)) * 4.0 - 0.5;
      const float2 fl = floor(f), fr = f - fl;
      const int2 p = int2(fl);
      const float4 top = lerp(F.Load(int3(clamp(p, 0, hi), 0)), F.Load(int3(clamp(p + int2(1, 0), 0, hi), 0)), fr.x);
      const float4 bottom = lerp(F.Load(int3(clamp(p + int2(0, 1), 0, hi), 0)), F.Load(int3(clamp(p + int2(1, 1), 0, hi), 0)), fr.x);
      sum += 0.25 * 255.0 * lerp(top, bottom, fr.y);
    }
    return float4(floor(sum.rgb + 0.5), floor(smoothstep(-hw, hw, (sum.a - 128.0) / 64.0) * fontc.y + 0.5));
  }
  float cov = 0, mixv = 1;
  if (fontc.x == 11) {
    const float2 f = st * 8.0 - 0.5;
    const float2 fl = floor(f), fr = f - fl;
    const int2 p = int2(fl);
    const float3 c00 = F.Load(int3(clamp(p, 0, hi), 0)).rgb, c10 = F.Load(int3(clamp(p + int2(1, 0), 0, hi), 0)).rgb;
    const float3 c01 = F.Load(int3(clamp(p + int2(0, 1), 0, hi), 0)).rgb, c11 = F.Load(int3(clamp(p + int2(1, 1), 0, hi), 0)).rgb;
    const float3 v = lerp(lerp(c00, c10, fr.x), lerp(c01, c11, fr.x), fr.y) * 255.0;
    const float outer = smoothstep(-hw, hw, (v.r - 128.0) / 64.0), inner = smoothstep(-hw, hw, (v.b - 128.0) / 64.0);
    const float ln = max(outer - inner, 0.0) * fontc.y, alpha = ln + inner * fontc.z;
    if (alpha <= 0) return 0;
    const float g = floor(v.g * ln / alpha + 0.5);
    return float4(g, g, g, floor(alpha + 0.5));
  }
  if (fontc.x == 8) {
    const float2 f = st - 0.5;
    const float2 fl = floor(f), fr = f - fl;
    const int2 b = int2(fl) - 1;
    const float4 wx = ArtSpline(fr.x), wy = ArtSpline(fr.y);
    float A = 0, Fi = 0;
    [unroll] for (int j = 0; j < 4; ++j) {
      [unroll] for (int i = 0; i < 4; ++i) {
        const float4 t = F.Load(int3(clamp(b + int2(i, j), 0, hi), 0));
        const float wa = wx[i] * wy[j] * t.a;
        A += wa;
        Fi += wa * t.r;
      }
    }
    cov = smoothstep(0.5 - hw, 0.5 + hw, A);
    mixv = smoothstep(0.5 - hw, 0.5 + hw, saturate(Fi / max(A, 0.02)));
  } else {
    if (fontc.x == 10 && F.Load(int3(clamp(int2(floor(st * 8.0)), 0, hi), 0)).g < 0.5) return today;
    const float2 f = st * 8.0 - 0.5;
    const float2 fl = floor(f), fr = f - fl;
    const int2 p = int2(fl);
    const float r00 = F.Load(int3(clamp(p, 0, hi), 0)).r, r10 = F.Load(int3(clamp(p + int2(1, 0), 0, hi), 0)).r;
    const float r01 = F.Load(int3(clamp(p + int2(0, 1), 0, hi), 0)).r, r11 = F.Load(int3(clamp(p + int2(1, 1), 0, hi), 0)).r;
    cov = smoothstep(-hw, hw, (lerp(lerp(r00, r10, fr.x), lerp(r01, r11, fr.x), fr.y) * 255.0 - 128.0) / 64.0);
    mixv = fontc.x == 9 ? 1.0 : cov;
  }
  const uint lo = uint(fontc.z), hc = uint(fontc.w);
  const float3 rgb = floor(lerp(float3(lo & 255, (lo >> 8) & 255, lo >> 16), float3(hc & 255, (hc >> 8) & 255, hc >> 16), mixv) + 0.5);
  if (fontc.x == 10) return float4(rgb, today.a);
  return float4(rgb, floor(cov * fontc.y + 0.5));
}
)" R"(
// Even letters (ADR 0054): the letter's edge and, a constant distance further out, its outline's, each one output pixel wide. st: samples
// of the distance texture; 0 beyond it, where the letter is far away.
float GlyphDistance(int2 p) { return G.Load(int3(p, 0)) * 4.0 - 3.0; }
float4 GlyphShape(float2 st, float2 fw) {
  const float samples = floor(fontc.w), outline = frac(fontc.w) * 16.0;
  const float2 f = st - 0.5, fl = floor(f), w = f - fl;
  const int2 p = int2(fl);
  const float d = lerp(lerp(GlyphDistance(p), GlyphDistance(p + int2(1, 0)), w.x), lerp(GlyphDistance(p + int2(0, 1)), GlyphDistance(p + int2(1, 1)), w.x), w.y);
  const float ppt = samples / sqrt(fw.x * fw.y);  // output pixels a texel
  const float g = floor(222.0 * saturate(d * ppt + 0.5) + 0.5);
  // Few pixels a texel: up to half a pixel more outline, so two neighbours' outlines meet instead of leaving a grey line of background.
  // (The distances end 3 texels out: no wider than what leaves nothing there, or the whole quad would show.)
  const float seal = max(min(0.5 * saturate((1.9 - ppt) / 0.3), (3.0 - outline) * ppt - 0.55), 0.0);
  return float4(g, g, g, floor(saturate((d + outline) * ppt + 0.5 + seal) * fontc.y + 0.5));
}
struct POut { float4 c : SV_Target0; float4 f : SV_Target1; };
POut PS(VOut i) {
  float4 c = floor(i.c);
  float haloF = 1.0;  // SoftHalo (dither.w): smooth radial falloff from the texture-space distance to the centre
  if (texi.x != 0) {
    float2 st = texi.y != 0 ? i.uv : (i.stq.z != 0 ? i.stq.xy / i.stq.z * texs.xy : float2(0, 0));
    const float2 dx = ddx(st), dy = ddy(st);  // (before any branch on the pixel)
    const float2 own = st;  // (the pixel's coordinate before the clamp: the sharp font reads it)
    st = clamp(st, i.lim.xy, i.lim.zw);  // (flat 2D quads: no sample beyond where the 1x GS's edge pixels sample)
    if (dither.w != 0) {
      const float hd0 = length(st / texs.xy - float2(0.5, 0.5)) * 2.0;
      haloF = pow(clamp(1.0 - hd0, 0.0, 1.0), 2.5);
    }
    float4 t;
    const bool even = fontc.w != 0 && fontc.x < 8 && i.lim.z < -1000.0;  // gpuscale::ShowsEvenLetter (SettleText marks the quad)
    if (even) {
      t = GlyphShape(own, max(float2(abs(dx.x) + abs(dy.x), abs(dx.y) + abs(dy.y)), 1e-4));
    } else if (misc.w != 0) {
      float2 U = (st - 0.5) * texs.z + 0.5;
      if (wrap.z != 0) {
        float2 f = U - 0.5;
        float2 fl = floor(f);
        int2 p = int2(fl);
        float2 w = floor((f - fl) * 256) / 256;
        t = floor(lerp(lerp(TargetTexel(p), TargetTexel(p + int2(1, 0)), w.x), lerp(TargetTexel(p + int2(0, 1)), TargetTexel(p + int2(1, 1)), w.x), w.y));
      } else {
        t = TargetTexel(int2(floor(U)));
      }
    } else if (hd.w != 0 && ink1.w != 0 && hd.x == 0) {  // glyph texture: B-spline field cut about one output pixel wide
      const float2 gfw = max(float2(abs(dx.x) + abs(dy.x), abs(dx.y) + abs(dy.y)), 1e-4);
      const int4 gr = int4(floor(i.lim.xy - 0.5), ceil(i.lim.zw - 0.5));
      t = ink1.w == 3 ? UiArtSample(st, gfw, gr) : GlyphSample(st, gfw, gr);
    } else if (hd.x > 0) {
      if (hd.z < 0 && wrap.x <= 1 && wrap.y <= 1) t = HdHardware(st, dx, dy);  // (L10; region wraps keep the shader's filter)
      else t = HdSample(st, dx, dy);
    } else if (wrap.z != 0) {
      float2 f = st - 0.5;
      float2 fl = floor(f);
      int2 p = int2(fl);
      float2 w = floor((f - fl) * 256) / 256;
      const float2 wb = w;  // (the smooth bilinear weights, for the edge reconstruction)
      const float2 fw = max(float2(abs(dx.x) + abs(dy.x), abs(dx.y) + abs(dy.y)), 1e-4);  // texels per output pixel
      if (hd.w != 0) {  // HUD, sharp bilinear: nearest inside a texel, a blend hd.w output pixels wide at the texel boundaries
        w = saturate((w - 0.5) * max(1.0 / (fw * hd.w), 1.0) + 0.5);  // (hd.w output pixels wide: 1 is nearest-like blocky, larger rounds text smoothly)
      }
      const float4 t00 = Texel(p), t10 = Texel(p + int2(1, 0)), t01 = Texel(p + int2(0, 1)), t11 = Texel(p + int2(1, 1));
      t = floor(lerp(lerp(t00, t10, w.x), lerp(t01, t11, w.x), w.y));
      if (hd.w == 0 && texi.w != 0) {  // S1 (ADR 0024): premultiplied colour, so a transparent texel's hidden colour never darkens an edge
        const float4 bw4 = float4((1 - w.x) * (1 - w.y), w.x * (1 - w.y), (1 - w.x) * w.y, w.x * w.y);
        const float4 pa = float4(t00.a, t10.a, t01.a, t11.a) * bw4;
        const float ps = pa.x + pa.y + pa.z + pa.w;
        if (ps > 1e-4) t.rgb = floor((pa.x * t00.rgb + pa.y * t10.rgb + pa.z * t01.rgb + pa.w * t11.rgb) / ps);
      }
      if (hd.w != 0) t = ReconstructTextEdge(t00, t10, t01, t11, wb, fw, hd.w, t);
    } else {
      t = Texel(int2(floor(st)));
    }
    if (fontc.x >= 8) {  // sharp HUD art (texup::ArtPixel); the footprint is each texel axis's whole gradient, so a turning quad stays calm
      const float2 afw = max(float2(length(float2(dx.x, dy.x)), length(float2(dx.y, dy.y))), 1e-4);
      const float apx = 1.0 / max(afw.x, afw.y);  // internal pixels per texel
      const float sw = fontc.x == 8 ? smoothstep(0.8, 1.0, apx) : smoothstep(1.4, 1.8, apx);  // (8: the maps' lines, 3 texels wide and more)
      if (sw > 0) {
        const float4 s = ArtSharp(own, t, clamp(0.6 * max(afw.x, afw.y), 0.02, 0.45));
        const float a0 = t.a * (1 - sw), a1 = s.a * sw, a = a0 + a1;
        t = a > 0 ? float4(floor((t.rgb * a0 + s.rgb * a1) / a + 0.5), floor(a + 0.5)) : float4(0, 0, 0, 0);
      }
    }
    if (fontc.x != 0 && fontc.x < 8 && !even) {  // sharp font, texup::FontSharpPixel: today's sample above, cell-exact and / or replaced by the cut
      const float2 ffw = max(float2(abs(dx.x) + abs(dy.x), abs(dx.y) + abs(dy.y)), 1e-4);
      const float2 size = i.lim.zw - i.lim.xy;
      if (all(size <= fontc.z)) {
        const int2 mid = int2(clamp((i.lim.xy + i.lim.zw) * 0.5, 0.0, 4095.0));  // (past a narrower atlas: Load gives cell 0)
        const int cell = int(floor(F.Load(int3(mid, 0)).g * 255.0 + 0.5));
        if (cell != 0) {
          const int mode = int(fontc.x);
          // cell-exact (texup::FontCellOwns): nothing of a neighbouring cell, in today's sample too
          if ((mode & 1) != 0 && (int(floor(F.Load(int3(int2(floor(own + float2(-0.25, 0.0))), 0)).g * 255.0 + 0.5)) != cell ||
                                  int(floor(F.Load(int3(int2(floor(own + float2(0.25, 0.0))), 0)).g * 255.0 + 0.5)) != cell))
            t = float4(0, 0, 0, 0);
          const float fw = (mode & 2) != 0 ? smoothstep(1.4, 1.8, 1.0 / max(ffw.x, ffw.y)) : 0.0;
          if (fw > 0) {
            // past the quad's 1x sample positions the glyph's own texels are read, not its last column repeated
            const bool smooth = (mode & 4) != 0 && F.Load(int3(mid, 0)).b < 0.5;  // (b: texup::MarkPlainCells)
            const float4 s = FontSharp(own, cell, clamp((smooth ? 0.45 : 0.6) * max(ffw.x, ffw.y), 0.02, 0.45), smooth);
            const float sw = any(own != st) ? 1.0 : fw;
            const float a0 = t.a * (1 - sw), a1 = s.a * sw, a = a0 + a1;
            t = a > 0 ? float4(floor((t.rgb * a0 + s.rgb * a1) / a + 0.5), floor(a + 0.5)) : float4(0, 0, 0, 0);
          }
        }
      }
    }
    float4 r;
    if (texi.z == 0) {
      r.rgb = min(floor(t.rgb * c.rgb / 128), 255);
      r.a = texi.w != 0 ? min(floor(t.a * c.a / 128), 255) : c.a;
    } else if (texi.z == 1) {
      r.rgb = t.rgb;
      r.a = texi.w != 0 ? t.a : c.a;
    } else {
      r.rgb = min(floor(t.rgb * c.rgb / 128) + c.a, 255);
      r.a = texi.w != 0 ? min(t.a + c.a, 255) : c.a;
    }
    // Optional (default off, ADR 0023): the final alpha (texture * vertex) of a smoke puff's haze counts as transparent when it is
    // at most 3/128, where the GS blend contributes (almost) nothing anyway. It acts after the modulation (a texel of 4 under a
    // vertex alpha of 128 still blends on the GS) and never on HD-sampled textures (texs.w: 1 yes, 0 no, 2 right half).
    if (blend.x != 0 && texi.w != 0 && hd.x == 0 && r.a <= 3 && (texs.w == 1 || (texs.w == 2 && i.pos.x > target.x * 0.5))) r.a = 0;
    c = r;
  } else {
    c = clamp(c, 0, 255);
  }
  if (atest.x != 0) {
    float ref = float(atest.z);
    bool passed = true;
    switch (atest.y) {
      case 0: passed = false; break;
      case 2: passed = c.a < ref; break;
      case 3: passed = c.a <= ref; break;
      case 4: passed = c.a == ref; break;
      case 5: passed = c.a >= ref; break;
      case 6: passed = c.a > ref; break;
      case 7: passed = c.a != ref; break;
      default: passed = true; break;
    }
    if (atest.w == 1 && !passed) discard;
    if (atest.w == 2 && passed) discard;
  }
  float k = blend.w == 0 ? c.a / 128 : (blend.w == 2 ? blendf.x : 1.0);
  float sc = misc.z != 0 ? k : float(blend.y) * k + float(blend.z);
  float3 rgb = blend.x != 0 ? c.rgb * sc : c.rgb;
  // The GS blends in integers and rounds down: ((A - B) * C >> 7) + D. The GPU rounds the blended value to the nearest
  // step, so a faint layer (a smoke sheet's alpha-4 background) added a step where the GS adds nothing, and dozens of
  // overlapping particles showed their square outlines. 0.49 of a step taken off the source part (added where it is
  // subtracted) turns that rounding into the GS's floor. Not with Ad factors (the source part is scaled by the table).
  if (blend.x != 0 && blend.w != 1 && (target.w == 1 || (target.w == 2 && i.pos.x > target.x * 0.5)))
    rgb += misc.z != 0 ? 0.49 : -0.49;
  if (misc.y != 0 && blend.x == 0) {
    if (dither.z != 0) {  // DIMX: the entry of the GS pixel (x & 3, y & 3), -4..3, added before the cut to 5 bits
      uint2 gp = uint2(i.pos.xy / target.z);
      uint idx = ((gp.y & 3) << 2) | (gp.x & 3);
      int e = int(((idx < 8 ? dither.x : dither.y) >> ((idx & 7) * 4)) & 7);
      rgb = clamp(rgb + float(e >= 4 ? e - 8 : e), 0, 255);
    }
    rgb = floor(rgb / 8) * 8;
  }
  float a = c.a;
  if (misc.x != 0 && a < 128) a += 128;
  if (dither.w != 0) { rgb *= haloF; a *= haloF; }
  POut o;
  // (targets keep alpha / 128: DEST_ALPHA is then Ad's 0..128 scale; a wide-alpha target keeps the whole byte, a / 255)
  o.c = float4(rgb / 255, saturate(a / (wide.x != 0 ? 255.0 : 128.0)));
  o.f = float4(0, 0, 0, k);
  return o;
}
)";

struct Consts {
  float target[4];
  u32 texi[4];
  u32 wrap[4];
  u32 region[4];
  float texs[4];
  u32 atest[4];
  std::int32_t blend[4];
  float blendf[4];
  u32 misc[4];
  float hd[4];
  float ink0[4];
  float ink1[4];
  u32 dither[4];
  u32 wide[4];
  float fontc[4];
};
using gpuscale::kFontMenuBit;
using gpuscale::kHudSharpBit;
struct GpuVertex {
  float x, y, z, r, g, b, a, s, t, q, u, v;
  float lim[4];  // bilinear sample limits in texels (u min, v min, u max, v max): see Limits; kEvenLetter: see SettleText
};
using gpuscale::kEvenLetter;  // all of lim, on a quad that shows the distance texture (the shader's `even`)

struct Target {
  u32 page = 0, fbw = 0;
  bool is16 = false;
  int w = 0, h = 0;  // GS pixels
  int usedRows = 0;  // rows drawn or uploaded so far (the GS memory the target stands for)
  int rows = 0;      // rows the texture holds (GS pixels; InitialRows, grown by GrowTarget up to h)
  ID3D11Texture2D* tex = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  u64 drawSerial = 1;       // bumped by each draw / upload into it (ReadColor: what GS memory holds is current when readSerial equals it)
  u64 lastDraw = 0;         // g_drawSerial of the last one: which of two targets over the same GS memory is newer
  u64 readSerial = 0;
  u64 readClock = ~0ull;    // g_clock of the last colour read-back (one per target per refresh)
  unsigned streak = 0;      // read-backs in a row at most 4 refreshes apart (ReadColor throttles a picture drawn anew every refresh)
  u64 lastGen = 0;          // generation of lastPx: bumped only when lastPx is assigned from a real read-back (ColorRead::gen)
  std::shared_ptr<const std::vector<u32>> lastPx;  // last successful colour read-back (served again by the same-refresh throttle instead of stale memory); freed with the target
  int lastRows = 0;
  bool wideAlpha = false;   // ADR 0043: alpha stored as a / 255 (a draw read its alpha byte as a palette index); SetAlphaRange converts
  u64 indexedClock = 0;     // g_clock of the last such indexed read (kIndexedHold)
  bool alphaCopied = false; // its alpha bytes came from CopyChannel: complete before the indexed read, so no hold is needed (ADR 0047)
  u64 lowresClock = 0;      // g_clock + 1 of the last low-resolution batch (its alpha was not written: AlphaReadLater)
  u64 lastUsed = 0;         // g_clock of the last draw, sample, upload, read or picture (FreeIdleTargets)
  bool idleRead = false;    // FreeIdleTargets: its write-back is on the way
};
struct Depth {
  u32 page = 0;
  int w = 0, h = 0;
  int rows = 0;  // rows the texture holds (at least those of the targets drawn with it; GrowDepth)
  ID3D11Texture2D* tex = nullptr;
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;  // (R32_FLOAT view for ReadDepth)
};
struct GpuTexture {
  std::shared_ptr<const u32[]> keep;  // (the decoded buffer stays allocated while it is cached here: its address is the key)
  ID3D11Texture2D* tex = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  u64 used = 0;
  // texture pack (ADR 0018): the replacement drawn instead (owned by g_hdTextures), its Consts::hd; a load in progress
  u64 hash = 0;
  u32 w = 0, h = 0;
  ID3D11ShaderResourceView* hdSrv = nullptr;
  float hd[4] = {};
  bool pending = false;
  u64 youngSince = 0;     // g_clock + 1 of the first Select Car draw of this texture (gpuscale::HoldYoungOriginal)
  u64 pendingSince = 0;   // g_clock + 1 of the first draw that found the replacement still loading (Select Car hold, gpuscale::HoldPendingHd)
  bool dumpWait = false;  // dump mode: not written yet (texpack::Dump is asked again at each use)
  // ADR 0026: a texture smaller than its GS texture is found by the hash of its picture (crop key): hash/w/h above are then the
  // crop's, padW x padH the GS texture's, cropKeep the cropped texels; fullHash/fullW/fullH always name the whole GS texture.
  u32 padW = 0, padH = 0;
  std::shared_ptr<const u32[]> cropKeep;
  u64 fullHash = 0;
  u32 fullW = 0, fullH = 0;
  bool glyph = false;     // ADR 0027: in the pack's glyph list (fullHash or, for a crop, the picture's hash), or classified by content
  float ink[8] = {};      // glyph inks: outline rgb, opaque alpha (GS units), fill rgb, mode (0 none, 1 two inks, 2 alpha cut only)
  bool glyphChecked = false;
  bool artChecked = false;  // (FindArt has looked at it)
  std::uint8_t sharpFont = 0;  // reports 93, 100: 1 + index into texup::kSharpFonts (by exact content hash), 0: not one of them
  bool autoWait = false;  // real-time method: not started yet (texpack::AutoRequest is asked again at each use)
  std::uint8_t sign = 0;  // report 108: 0 not looked at, 1 the wrong-way sign, 2 another texture
  std::uint8_t table = 0;  // Select Car's empty turntable: 0 not looked at, 1 it is, 2 another texture
};
struct HdTexture {  // a replacement on the GPU, kept for the rest of the run (by texel hash: re-decoded textures share it)
  ID3D11Texture2D* tex = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  float hd[4] = {};
  u64 bytes = 0;
};

// Everything a batch shares; primitives with an equal key are drawn together.
struct Key {
  Target* rt = nullptr;
  Depth* ds = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  bool palette = false;  // (Pal is g_palSrv: a change of palette flushes)
  bool srvIsRt = false;  // (sampling the target being drawn: copied first)
  std::uint8_t font = 0;  // (sharp font: 1 + the atlas whose cells are bound at t2)
  Consts c = {};
  u32 srcBlend = 0, destBlend = 0, op = 0, writeMask = 0;
  u32 depthFunc = 0;  // 0 off, else D3D11_COMPARISON_*
  bool depthWrite = false;
  bool frontEnd = false;  // (automatic HD filter: q decides per primitive, FrontEndTaps; not part of SameKey, which sees its result)
  u32 failPass = 0;   // second pass for failing pixels: 0 none, 1 colour only (no depth), 2 depth only, 3 RGB only
  D3D11_RECT scissor = {};
  // profiler only (HP2_GPU_PROFILE; not part of SameKey): the first primitive's TEX0 / TEST / FRAME psm / primitive type
  u64 tex0 = 0, test = 0;
  u32 fpsm = 0, primType = 0;
  bool tme = false, fromTarget = false;
};
bool SameKey(const Key& a, const Key& b) {
  return a.rt == b.rt && a.ds == b.ds && a.srv == b.srv && a.palette == b.palette && a.srvIsRt == b.srvIsRt && a.font == b.font && std::memcmp(&a.c, &b.c, sizeof a.c) == 0 &&
         a.srcBlend == b.srcBlend && a.destBlend == b.destBlend && a.op == b.op && a.writeMask == b.writeMask && a.depthFunc == b.depthFunc &&
         a.depthWrite == b.depthWrite && a.failPass == b.failPass && a.scissor.left == b.scissor.left && a.scissor.top == b.scissor.top &&
         a.scissor.right == b.scissor.right && a.scissor.bottom == b.scissor.bottom;
}

std::atomic<bool> g_hudEdges{false};  // SetHudEdges
std::atomic<int> g_aniso{16};         // SetAnisotropy
int g_hdFilter = gpuscale::kHdFilterAuto;  // SetHdFilter (GS thread)
// L10: the four wrap combinations (s0 u/v repeat, s1 repeat/clamp, s2 clamp/repeat, s3 clamp/clamp) per anisotropy, made on first use
struct HdSamplerSet {
  ID3D11SamplerState* s[4] = {};
} g_hdSamplers[17];
std::atomic<bool> g_letterboxWide{false};  // SetLetterboxWide
// SetScreenName: the game's own current screen (0: none known). Written and read by the drawing thread (the GS thread; the
// game's thread with HP2_GS_ASYNC=0), in order with the primitives; atomic for ScreenHash, read by the game's thread.
std::atomic<std::uint32_t> g_screenHash{0};
std::atomic<bool> g_screenPause{false};
std::atomic<bool> g_screenAfterRace{false};  // (results, rewards, autosave: menus, whatever they draw)
int g_scale = 1;       // internal resolution (Graphics Settings; SetScale applies it between frames)
bool g_active = false;  // the renderer draws (SetActive: the Renderer setting or HP2_GPU)
constexpr int kTargetHeight = 1024;
// Video memory of targets (stutter-cache round): a target stands for 1024 GS rows, but the game's frame buffers and render
// textures use at most 448-512 of them. A full-height target at 16x is 10240 x 16384 pixels (671 MB, and its depth buffer as
// much again): the race's 10 targets and 8 depth buffers were ~11 GB, more than a 12 GB laptop GPU holds, and the driver paged
// them (Present blocked 10-50 ms per refresh with the 3D engine 30-45 % busy). So a texture starts with InitialRows rows and
// grows (GrowTarget / GrowDepth) when a draw, an upload or the picture reaches further. HP2_TARGET_ROWS=n starts at n rows
// (1024: the full height from the start, the behaviour before).
int InitialRows() {
  static const int rows = [] {
    const char* e = std::getenv("HP2_TARGET_ROWS");
    const int v = e ? std::atoi(e) : 0;
    return v <= 0 ? 512 : std::clamp(v, 64, kTargetHeight);
  }();
  return rows;
}
int RowsFor(int need) { return std::min(kTargetHeight, (need + 63) / 64 * 64); }
u64 g_targetGrowths = 0, g_depthGrowths = 0;
// Internal resolution limits (ADR 0020): a target is (fbw * 64) x 1024 GS pixels times the scale, at most 16384 pixels per side. A
// scale that does not fit, or whose allocation fails, lowers the scale of every target (they sample each other) to the next one
// that does, once per requested scale; the notes go to <exe>.log via TakeScaleNotes (main.cpp, every refresh).
int g_cap = 1 << 20;     // highest scale allowed after a fallback (until the requested scale changes)
int g_wanted = 0;        // the scale SetScale was last asked for
std::string g_scaleNotes;
std::mutex g_scaleNotesMutex;  // GS thread appends, main thread drains
void AddScaleNote(const std::string& n) {
  std::lock_guard<std::mutex> lk(g_scaleNotesMutex);
  if (!g_scaleNotes.empty()) g_scaleNotes += "; ";
  g_scaleNotes += n;
}
// HP2_BUSTED_LOG state: verbose window after a screen change, one-shot target-list / PPM requests set by SetScreenName, served by the GS thread
std::atomic<std::uint64_t> g_bustedVerboseUntil{0};  // g_clock until which colorread/colortex/into352 are not throttled
std::mutex g_bustedMutex;
std::deque<std::string> g_bustedRing;  // the latest 200 lines once a cap is hit
std::atomic<bool> g_bustedTargetDump{false};
std::atomic<unsigned> g_bustedPpmForce{0};  // bit0: page 0, bit1: page 352
void DiagNote(const char* format, ...) {  // UI diagnostics (ui-text / prompt-cand / title-tr) go to the game log through the scale notes
  char text[512];
  va_list args;
  va_start(args, format);
  std::vsnprintf(text, sizeof text, format, args);
  va_end(args);
  AddScaleNote(text);
}
void Flush();
// gfx::Lock for the GS thread's work; a long wait for it is named in the stall record.
struct GsLockGuard {
  GsLockGuard() {
    const stall::Scope wait(stall::Site::GsLock);
    gfx::Lock().lock();
  }
  // Flush: `t0` is the clock it has read before; `t1` gets the one after the lock. The record uses the same two.
  GsLockGuard(std::uint64_t t0, std::uint64_t& t1) {
    stall::Scope wait(stall::Site::GsLock, stall::At{t0});
    gfx::Lock().lock();
    t1 = __rdtsc();
    wait.Stop(stall::At{t1});
  }
  ~GsLockGuard() { gfx::Lock().unlock(); }
  GsLockGuard(const GsLockGuard&) = delete;
  GsLockGuard& operator=(const GsLockGuard&) = delete;
};
ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;

// Per-batch GPU cost profiler (HP2_GPU_PROFILE=1; off = one cached bool test per batch). A timestamp query after each flushed batch /
// read-back / present copy inside the GPU timer's frame interval: an item's cost is the gap to the previous timestamp. Results are
// read back a few frames later with DO_NOT_WAIT (never stalls). Frames over 40 ms log one "gpuprof:" line (300 lines at most); at exit
// the top 10 keys by cumulative ms go to <exe>.log.
namespace prof {
enum Cat { kOpaque, kAlpha, kFullSprite, kTexTarget, kPost, kReadback, kCats };
const char* const kCatName[kCats] = {"opaque", "alpha-blend", "fullscreen-sprite", "texture-from-target", "post/present", "readbacks"};
struct Info {
  int cat = kPost;
  u64 pixels = 0;
  u32 prims = 0, fbp = 0, fbw = 0, fpsm = 0, tbp = 0, tbw = 0, tpsm = 0;
  bool tme = false, zte = false, ate = false, abe = false, sampledTarget = false;
  std::string KeyText() const {
    char b[200];
    if (cat == kPost || cat == kReadback) return kCatName[cat];
    std::snprintf(b, sizeof b, "fb=(%u,%u,%02X) tex0=(%u,%u,%02X) zte=%d ate=%d abe=%d target-sampled=%d %s", fbp, fbw, fpsm, tme ? tbp : 0u, tme ? tbw : 0u,
                  tme ? tpsm : 0u, zte, ate, abe, sampledTarget, kCatName[cat]);
    return b;
  }
};
struct Item {
  ID3D11Query* q = nullptr;
  Info info;
};
struct Slot {
  ID3D11Query* disjoint = nullptr;
  std::vector<Item> items;
  bool closed = false;
};
struct Total {
  double ms = 0;
  u64 pixels = 0, count = 0;
};
Slot g_slots[6];
int g_cur = 0;
bool g_open = false;
std::vector<ID3D11Query*> g_pool;
std::mutex g_statMutex;
std::map<std::string, Total> g_totals;
int g_lines = 0;
bool Enabled() {
  static const bool on = [] { const char* e = std::getenv("HP2_GPU_PROFILE"); return e && std::atoi(e) != 0; }();
  return on;
}
ID3D11Query* Take() {
  if (!g_pool.empty()) {
    ID3D11Query* q = g_pool.back();
    g_pool.pop_back();
    return q;
  }
  D3D11_QUERY_DESC ts = {D3D11_QUERY_TIMESTAMP, 0};
  ID3D11Query* q = nullptr;
  g_dev->CreateQuery(&ts, &q);
  return q;
}
void Mark(const Info& info) {  // (gfx lock held)
  if (!g_open) return;
  Slot& s = g_slots[g_cur];
  if (s.items.size() >= 4000) return;
  ID3D11Query* q = Take();
  if (!q) return;
  g_ctx->End(q);
  s.items.push_back({q, info});
}
void Open() {  // (gfx lock held, from GpuTimerOpen)
  if (!Enabled() || !g_dev || !g_ctx) return;
  Slot& s = g_slots[g_cur];
  if (s.closed || g_open) return;
  if (!s.disjoint) {
    D3D11_QUERY_DESC qd = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    g_dev->CreateQuery(&qd, &s.disjoint);
    if (!s.disjoint) return;
  }
  g_ctx->Begin(s.disjoint);
  Info start;
  start.cat = kPost;
  g_open = true;
  Mark(start);  // item 0: the interval's start (its own cost is never counted)
}
void Poll();
void Close() {  // (gfx lock held, from GpuTimerFrameEnd: the frame's last timestamp, then read back what is ready)
  if (!Enabled()) return;
  if (g_open) {
    Info post;
    post.cat = kPost;
    Mark(post);
    g_ctx->End(g_slots[g_cur].disjoint);
    g_slots[g_cur].closed = true;
    g_open = false;
    g_cur = (g_cur + 1) % 6;
  }
  Poll();
}
void Recycle(Slot& s) {
  for (Item& it : s.items) g_pool.push_back(it.q);
  s.items.clear();
  s.closed = false;
}
void Write(const std::string& text) {
  if (FILE* f = _wfopen(GameLogPath().c_str(), L"ab")) {
    std::fputs(text.c_str(), f);
    std::fclose(f);
  }
}
void ExitDump() {
  std::lock_guard<std::mutex> lk(g_statMutex);
  std::vector<std::pair<std::string, Total>> v(g_totals.begin(), g_totals.end());
  std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second.ms > b.second.ms; });
  std::string out = "gpuprof: exit top batches by cumulative ms\n";
  for (std::size_t i = 0; i < v.size() && i < 10; ++i) {
    char b[120];
    std::snprintf(b, sizeof b, "gpuprof: [%zu] ms=%.1f n=%llu pixels=%llu ", i + 1, v[i].second.ms, static_cast<unsigned long long>(v[i].second.count),
                  static_cast<unsigned long long>(v[i].second.pixels));
    out += b + v[i].first + "\n";
  }
  Write(out);
}
void Poll() {
  static bool hooked = false;
  if (!hooked) {
    hooked = true;
    std::atexit(ExitDump);
  }
  for (Slot& s : g_slots) {
    if (!s.closed) continue;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
    if (g_ctx->GetData(s.disjoint, &dj, sizeof dj, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
    std::vector<UINT64> ts(s.items.size());
    bool ok = !dj.Disjoint && dj.Frequency && s.items.size() > 1;
    for (std::size_t i = 0; ok && i < s.items.size(); ++i)
      if (g_ctx->GetData(s.items[i].q, &ts[i], sizeof(UINT64), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) ok = false;
    if (ok) {
      const double toMs = 1000.0 / static_cast<double>(dj.Frequency);
      const double frameMs = ts.back() >= ts.front() ? static_cast<double>(ts.back() - ts.front()) * toMs : 0.0;
      std::vector<std::pair<double, std::size_t>> cost;
      double share[kCats] = {};
      {
        std::lock_guard<std::mutex> lk(g_statMutex);
        for (std::size_t i = 1; i < s.items.size(); ++i) {
          const double ms = ts[i] >= ts[i - 1] ? static_cast<double>(ts[i] - ts[i - 1]) * toMs : 0.0;
          const Info& inf = s.items[i].info;
          cost.push_back({ms, i});
          share[inf.cat] += ms;
          Total& t = g_totals[inf.KeyText()];
          t.ms += ms;
          t.pixels += inf.pixels;
          ++t.count;
        }
      }
      if (frameMs > 40.0 && g_lines < 300) {
        ++g_lines;
        std::sort(cost.begin(), cost.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        std::string line;
        char b[320];
        std::snprintf(b, sizeof b, "gpuprof: frame_ms=%.1f batches=%zu top:", frameMs, s.items.size() - 2);
        line = b;
        for (std::size_t i = 0; i < cost.size() && i < 5; ++i) {
          const Info& inf = s.items[cost[i].second].info;
          std::snprintf(b, sizeof b, " [%zu] ms=%.1f pixels=%llu prims=%u ", i + 1, cost[i].first, static_cast<unsigned long long>(inf.pixels), inf.prims);
          line += b + inf.KeyText() + ";";
        }
        line += " share:";
        for (int c = 0; c < kCats; ++c) {
          std::snprintf(b, sizeof b, " %s=%.0f%%", kCatName[c], frameMs > 0 ? share[c] * 100.0 / frameMs : 0.0);
          line += b;
        }
        AddScaleNote(line);
      }
    }
    Recycle(s);
  }
}
}  // namespace prof

constexpr std::size_t kMaxVertices = 1 << 16;

bool g_tried = false, g_ok = false;
std::string g_error;  // why the renderer is unavailable
// ReadDepth: a compute shader gathers the rectangle's Z values (one sample per GS pixel) into a small buffer read back.
const char kReadHlsl[] = R"(
Texture2D<float> depth : register(t0);
RWBuffer<uint> zout : register(u0);
cbuffer P : register(b0) { uint4 rect; uint4 scale; };  // x, y, w, h (GS pixels); internal scale
[numthreads(8, 8, 1)] void CS(uint3 id : SV_DispatchThreadID) {
  if (id.x >= rect.z || id.y >= rect.w) return;
  const uint n = scale.x;
  const float v = depth.Load(int3((rect.x + id.x) * n + n / 2, (rect.y + id.y) * n + n / 2, 0));
  zout[id.y * rect.z + id.x] = (uint)min(v * 4294967296.0, 4294967040.0);  // (depth is stored as Z / 2^32)
}
)";
// ReadColor: the same gather for a colour target (RGBA8 at the internal scale), one sample per GS pixel packed r | g << 8 | b << 16 | a << 24
// with alpha in GS units (targets keep alpha / 128).
const char kReadColorHlsl[] = R"(
Texture2D<float4> src : register(t0);
RWBuffer<uint> pout : register(u0);
cbuffer P : register(b0) { uint4 rect; uint4 scale; };  // x, y, w, h (GS pixels); internal scale
[numthreads(8, 8, 1)] void CS(uint3 id : SV_DispatchThreadID) {
  if (id.x >= rect.z || id.y >= rect.w) return;
  const uint n = scale.x;
  const float4 v = src.Load(int3((rect.x + id.x) * n + n / 2, (rect.y + id.y) * n + n / 2, 0));
  const uint4 c = (uint4)min(floor(v * float4(255.0, 255.0, 255.0, scale.y != 0 ? 255.0 : 128.0) + 0.5), 255.0);  // scale.y: wide-alpha target (ADR 0043)
  pout[id.y * rect.z + id.x] = c.x | (c.y << 8) | (c.z << 16) | (c.w << 24);
}
)";
ID3D11ComputeShader* g_readColorCs = nullptr;
// SetAlphaRange (ADR 0043): a pass over a whole target that re-encodes its alpha from a copy of it (colour is masked off).
// Narrow: a / 255 -> a / 128, saturating above 0x80. Wide: a / 128 -> a / 255.
const char kAlphaHlsl[] = R"(
Texture2D<float4> src : register(t0);
float4 VS(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0, 1); }
float4 PSNarrow(float4 pos : SV_Position) : SV_Target { return float4(0, 0, 0, saturate(floor(src.Load(int3(pos.xy, 0)).a * 255 + 0.5) / 128)); }
float4 PSWide(float4 pos : SV_Position) : SV_Target { return float4(0, 0, 0, floor(src.Load(int3(pos.xy, 0)).a * 128 + 0.5) / 255); }
)";
ID3D11VertexShader* g_alphaVs = nullptr;
ID3D11PixelShader *g_alphaNarrowPs = nullptr, *g_alphaWidePs = nullptr;
// Refreshes a target stays wide after its last indexed read although an Ad blend arrives (about half a second: the two frame
// buffers take turns, so each is read every few refreshes while the effect runs).
constexpr u64 kIndexedHold = 30;
u64 g_drawSerial = 1;  // any draw or upload into any target (a memoised answer that came from a colour read-back is only good while it stays)
ID3D11ComputeShader* g_readCs = nullptr;
ID3D11Buffer *g_readCb = nullptr, *g_readBuf = nullptr;
ID3D11UnorderedAccessView* g_readUav = nullptr;
UINT g_readSize = 0;  // elements in g_readBuf and each slot's staging buffer
// Depth read-backs without waiting for the GPU: each request is copied into the next staging buffer of a ring, and the
// answer is the newest earlier copy of the same rectangle the GPU has finished (one to a few frames old: the game only dims
// the sun's glare by it). Waiting for this frame's copy stalled the GS thread for the GPU's whole frame, every frame.
struct ReadSlot {
  ID3D11Buffer* staging = nullptr;
  bool queued = false;
  std::uint64_t serial = 0, key = 0;
};
ReadSlot g_readSlots[4];
std::uint64_t g_readSerial = 0, g_lastKey = 0;
std::vector<std::uint32_t> g_lastDepth;  // the newest answer that came back, for g_lastKey
ID3D11VertexShader* g_vs = nullptr;
ID3D11PixelShader* g_ps = nullptr;
ID3D11InputLayout* g_layout = nullptr;
ID3D11Buffer* g_vb = nullptr;
ID3D11Buffer* g_cb = nullptr;
// Ring buffers (HP2_GPU_RING=0 keeps the per-batch/per-draw DISCARD maps): vertices append into a big buffer, per-draw
// constants go to 256-byte slots of a second buffer selected with VSSetConstantBuffers1 (offsetting needs D3D11.1).
constexpr std::size_t kVbRingVertices = 8 * kMaxVertices;
constexpr UINT kCbSlotBytes = 256, kCbRingBytes = 4u << 20, kCbSlots = kCbRingBytes / kCbSlotBytes;
static_assert(sizeof(Consts) <= kCbSlotBytes, "Consts must fit one constant-buffer slot");
ID3D11Buffer* g_cbRing = nullptr;
ID3D11DeviceContext1* g_ctx1 = nullptr;
std::size_t g_vbPos = 0;      // next free vertex in g_vb
UINT g_cbSlot = 0;            // next free slot in g_cbRing
bool g_cbHaveLast = false;    // g_cbLast holds the Consts of slot g_cbSlot - 1 (current ring generation)
Consts g_cbLast;
bool g_ringVb = false;        // vertex ring in use
bool g_ringReported = false;
ID3D11RasterizerState* g_raster = nullptr;
std::map<u64, ID3D11BlendState*> g_blends;
std::map<u64, ID3D11DepthStencilState*> g_depths;
std::vector<Target*> g_targets;
std::vector<Depth*> g_depthBuffers;
std::unordered_map<const u32*, GpuTexture> g_textures;
std::unordered_map<u64, std::array<float, 8>> g_glyphInks;  // glyph inks by texel content hash (text sharpness v3: a re-uploaded texture is not classified again)
std::unordered_map<u64, HdTexture> g_hdTextures;
std::FILE* HudLogFile();  // (defined below, in the second unnamed namespace block)
bool FeActive();
std::unordered_set<u64> g_hdFailed;  // replacements whose upload failed: not decoded again at every use
u64 g_hdBytes = 0;
u64 g_hdUploads = 0, g_hdUploadNs = 0, g_hdUploadMaxNs = 0;  // replacement uploads since the last perf line (GS thread)
u64 g_clock = 0;
// Change counters for the per-primitive memos (GpuTexture in gs.cpp, Add): bumped wherever what they remember can change.
u64 g_targetEpoch = 1;    // targets / depth buffers created or dropped, a target covering more rows
u64 g_texturesEpoch = 1;  // g_textures entries created, erased or given another replacement
textrim::Queue<const u32*> g_trim;  // textures not used for a while, listed once there are too many; their decoded buffers go with them
bool IdleTexture(const GpuTexture& e) { return g_clock - e.used > 120; }
void TrimTextures() {  // between frames: one slice of them
  if (g_trim.Empty()) return;
  const std::size_t gone = g_trim.Step(g_textures, textrim::kSlice, IdleTexture, [](GpuTexture& e) {
    Release(e.srv);  // (a replacement stays in g_hdTextures)
    Release(e.tex);
  });
  if (gone) ++g_texturesEpoch;
}
// Texture pack uploads by outcome (reported with the stats), and HP2_TEX_TRACE=1: game texture slots whose texels went
// from a texture with a replacement to a near copy without one (or back) - textures that would switch between the HD and
// the original look while the game draws the same thing.
struct PackCounts {
  u64 hd = 0, loading = 0, none = 0;
} g_pack, g_packReported;
struct SlotTrace {
  u64 hash = 0;
  bool hd = false;
  std::shared_ptr<const u32[]> pix;
  u32 w = 0, h = 0;
};
std::unordered_map<u64, SlotTrace> g_slotTrace;
u64 g_nearFlips = 0;
std::string g_traceNotes;
// The palette of the T8H views of targets (ADR 0047): 256 x 1, rewritten when a draw brings another one.
ID3D11Texture2D* g_palTex = nullptr;
ID3D11ShaderResourceView* g_palSrv = nullptr;
std::shared_ptr<const u32[]> g_palNow;
// Sharp font (reports 93, 100): the cells texture of each small font atlas, made at its first draw and kept (like the device).
// t2 helpers: the sharp fonts' cells, then the sharp HUD art's (Key.font = 1 + index).
ID3D11ShaderResourceView* g_fontSrv[texup::kSharpFontCount + texup::kSharpArtCount] = {};
static_assert(texup::kSharpFontCount + texup::kSharpArtCount <= 64);
texup::FromNextFrame g_helperOn;  // (by t2 slot)
float g_fontOpaque[texup::kSharpFontCount] = {};  // each atlas's opaque alpha, GS units
struct ArtConsts { float mode, opaque, dark, light; };  // (the colours packed as fontc.z / w take them)
ArtConsts g_artConsts[texup::kSharpArtCount] = {};
// The helpers are built on a thread below normal priority and uploaded by the GS thread, one a refresh; both are kept for the run
// (under 40 MB if every one is seen: a second race builds nothing).
texup::HelperBuilder& Helpers() {  // (never destroyed: the process's exit ends the thread)
  static auto* builder = new texup::HelperBuilder(texup::kSharpFontCount + texup::kSharpArtCount, [] {
    hw::NameThread(L"texhelper");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  });
  return *builder;
}
// Replays and frame dumps wait for the thread, so that their pictures do not depend on its speed. HP2_HELPER_WAIT=0 / 1 decides
// otherwise (0 for a timing run that is a replay).
bool HelperWait() {
  static const bool wait = [] {
    if (const char* v = std::getenv("HP2_HELPER_WAIT")) return std::atoi(v) != 0;
#ifdef HP2_AUTOPILOT
    if (std::getenv("HP2_REPLAY") != nullptr) return true;  // (replay is a test-build feature: the name stays out of the shipped program)
#endif
    return std::getenv("HP2_DUMP_EVERY") != nullptr || std::getenv("HP2_TEX_SYNC") != nullptr;
  }();
  return wait;
}
// Whether t2 slot `slot` can be drawn with; uploads it when the thread has finished it. False: draw as before.
bool HelperReady(int slot) {
  if (g_helperOn.On(slot)) return true;
  static u64 uploadClock = ~u64{0};
  const bool wait = HelperWait();
  if (g_helperOn.Has(slot)) return wait;  // (waited for, it was there at the frame's first draw with it)
  if (!wait && uploadClock == g_clock) return false;
  texup::Helper h;
  if (!Helpers().Take(slot, h, wait)) return false;
  uploadClock = g_clock;
  D3D11_TEXTURE2D_DESC d = {};
  d.Width = h.w;
  d.Height = h.h;
  d.MipLevels = d.ArraySize = 1;
  d.Format = h.bpp == 1 ? DXGI_FORMAT_R8_UNORM : h.bpp == 2 ? DXGI_FORMAT_R8G8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
  d.SampleDesc.Count = 1;
  d.Usage = D3D11_USAGE_IMMUTABLE;
  d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  const D3D11_SUBRESOURCE_DATA data = {h.bytes.data(), h.w * h.bpp, 0};
  const GsLockGuard lock;
  ID3D11Texture2D* t = nullptr;
  const bool made = SUCCEEDED(g_dev->CreateTexture2D(&d, &data, &t));
  const bool ok = made && SUCCEEDED(g_dev->CreateShaderResourceView(t, nullptr, &g_fontSrv[slot]));
  if (made) Release(t);  // (the view keeps it)
  if (!ok) {
    Helpers().Fail(slot);
    return false;
  }
  g_helperOn.Loaded(slot);
  if (slot < texup::kSharpFontCount) g_fontOpaque[slot] = h.opaque;
  else g_artConsts[slot - texup::kSharpFontCount] = {h.mode, h.opaque, h.dark, h.light};
  if (slot < texup::kSharpFontCount) DiagNote("sharp font: cells of atlas %016llX made", static_cast<unsigned long long>(texup::kSharpFonts[slot].hash));
  else DiagNote("sharp art: %016llX made", static_cast<unsigned long long>(texup::kSharpArt[slot - texup::kSharpFontCount].hash));
  return wait;
}
bool FontCutOn() { static const bool on = [] { const char* v = std::getenv("HP2_FONT_SHARP"); return !v || std::atoi(v) != 0; }(); return on; }
// ---- even letters (ADR 0054): the outlines and distances of glyph_shape.h, made on threads of their own ----
struct EvenFont {
  std::shared_ptr<glyphs::FontData> data;  // (written by the job, read here only once the helper has been taken)
  ID3D11Texture2D* tex = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  std::vector<std::uint8_t> bytes;         // the distances still to be uploaded
  u32 w = 0, h = 0, row = 0;               // rows uploaded
};
EvenFont g_even[texup::kSharpFontCount];
texup::FromNextFrame g_evenOn;  // (by font: TextSharp and the key ask at different moments of a triangle, and get one answer a frame)
std::atomic<const std::uint8_t*> g_guestRam{nullptr};
std::atomic<std::size_t> g_guestRamBytes{0};
static_assert(glyphs::kFontCount == texup::kSharpFontCount);
constexpr int kFittedFont = 2;  // 1B3F: fitted to the atlas for minutes at its first use ever, so it has a thread of its own
// HP2_GLYPH_SHAPES=0: the letters as before (the atlas's own, cut sharp). HP2_GLYPH_SPACING=0: even letters at the game's places.
bool EvenLettersOn() { static const bool on = [] { const char* v = std::getenv("HP2_GLYPH_SHAPES"); return !v || std::atoi(v) != 0; }(); return on; }
bool EvenSpacingOn() { static const bool on = [] { const char* v = std::getenv("HP2_GLYPH_SPACING"); return !v || std::atoi(v) != 0; }(); return on; }
texup::HelperBuilder& EvenBuilder(int font) {  // (never destroyed: the process's exit ends the threads)
  const auto lowest = [] {
    hw::NameThread(L"glyphshape");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
  };
  static auto* faces = new texup::HelperBuilder(texup::kSharpFontCount, lowest);
  static auto* fitted = new texup::HelperBuilder(texup::kSharpFontCount, lowest);
  return font == kFittedFont ? *fitted : *faces;
}
// Asks for the even letters of atlas `font`, once.
void RequestEvenLetters(const Texture& tex, int font) {
  EvenFont& e = g_even[font];
  if (!EvenLettersOn() || e.data) return;
  const std::uint8_t* ram = g_guestRam.load();
  const std::size_t bytes = g_guestRamBytes.load();
  if (!ram) return;
  e.data = std::make_shared<glyphs::FontData>();
  EvenBuilder(font).Request(font, [pix = tex.pix, w = tex.w, h = tex.h, font, ram, bytes, data = e.data](texup::Helper& out) {
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<glyphs::TableGlyph> table;
    if (!glyphs::FindTable(ram, bytes, glyphs::kFontSpecs[font].tableId, w, h, table)) return false;
    std::uint32_t opaque = 0;
    const std::size_t n = static_cast<std::size_t>(w) * h;
    const std::vector<std::uint32_t> cells = texup::BuildFontCells(std::vector<std::uint32_t>(pix.get(), pix.get() + n), w, h, texup::kSharpFonts[font].row, opaque);
    if (cells.empty()) return false;
    // The fitted outlines are made from the player's own disc and stay in the player's own data folder.
    const std::filesystem::path file = userdata::Root() / L"cache" / L"letters.bin";
    glyphs::Store store;
    store.load = [&](std::vector<std::uint8_t>& b) { return userdata::ReadWholeFile(file, b); };
    store.save = [&](const std::vector<std::uint8_t>& b) { userdata::AtomicWrite(file, b.data(), b.size()); };
    glyphs::Texture t;
    if (!glyphs::BuildFont(font, cells, w, h, table, store, *data, t)) return false;
    out.w = t.w;
    out.h = t.h;
    out.bpp = 1;
    out.opaque = static_cast<float>(opaque);
    out.mode = static_cast<float>(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());  // (for the log)
    out.bytes = std::move(t.bytes);
    return true;
  });
}
// Whether atlas `font` can be drawn with even letters. Its texture goes up in bands, at most one a refresh, so that no frame carries a
// whole one (up to some 20 MB).
bool EvenReady(int font) {
  EvenFont& e = g_even[font];
  if (g_evenOn.On(font)) return true;
  if (!e.data || g_evenOn.Has(font)) return false;
  static u64 bandClock = ~u64{0};
  const bool wait = HelperWait();
  if (!wait && bandClock == g_clock) return false;
  if (!e.tex) {
    texup::Helper h;
    if (!EvenBuilder(font).Take(font, h, wait)) return false;
    bandClock = g_clock;
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = h.w;
    d.Height = h.h;
    d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const GsLockGuard lock;
    if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &e.tex)) || FAILED(g_dev->CreateShaderResourceView(e.tex, nullptr, &e.srv))) {
      Release(e.tex);
      e.tex = nullptr;
      e.data.reset();  // (not tried again: the builder's slot stays taken)
      return false;
    }
    e.w = h.w;
    e.h = h.h;
    e.bytes = std::move(h.bytes);
    DiagNote("even letters: atlas %016llX, %d letters, %ux%u, made in %.0f ms", static_cast<unsigned long long>(texup::kSharpFonts[font].hash), e.data->fitted, h.w, h.h,
             static_cast<double>(h.mode));
    if (!wait) return false;
  }
  constexpr u32 kBandBytes = 512u << 10;
  bandClock = g_clock;
  const GsLockGuard lock;
  do {
    const u32 rows = std::min(e.h - e.row, std::max(1u, kBandBytes / e.w));
    const D3D11_BOX box = {0, e.row, 0, e.w, e.row + rows, 1};
    g_ctx->UpdateSubresource(e.tex, 0, &box, e.bytes.data() + static_cast<std::size_t>(e.row) * e.w, e.w, 0);
    e.row += rows;
  } while (wait && e.row < e.h);
  if (e.row < e.h) return false;
  std::vector<std::uint8_t>().swap(e.bytes);
  g_evenOn.Loaded(font);
  return false;
}
bool FontCellOn() { static const bool on = [] { const char* v = std::getenv("HP2_FONT_CELL"); return !v || std::atoi(v) != 0; }(); return on; }
// State.test bits the GS does not have: a channel copy (CopyChannel), from B and A, to B and A
constexpr u64 kChannelCopy = 1ull << 60, kChannelFromHigh = 1ull << 59, kChannelToHigh = 1ull << 58;
ID3D11Texture2D* g_copyTex = nullptr;  // a copy of a target sampled while being drawn
ID3D11ShaderResourceView* g_copySrv = nullptr;
int g_copyW = 0, g_copyH = 0;

Key g_key;
std::vector<GpuVertex> g_verts;
// Text (ADR 0054): the letters of the line being drawn, as they lie in g_verts. A line ends at the next one, or when the batch is drawn;
// SettleText then puts its letters in their places, all in g_verts, so nothing is held back and the drawing order never changes.
struct TextLetter {
  float gx0 = 0, gx1 = 0;                  // the quad as the game drew it, GS pixels
  float x0 = 0, x1 = 0, y0 = 0, y1 = 0;    // and after the 16:9 placement (the rows of the whole letter)
  float cut0 = -1e9f, cut1 = 1e9f;         // the rows shown of a letter cut at the top or bottom
  int shape = -1;
  int n = 0;                               // vertices noted
  u32 vert[6] = {};
  std::uint8_t corner[6] = {};             // 1 right, 2 bottom
};
struct TextLine {
  int font = -1;
  float gy0 = 0, gy1 = 0;
  bool fst = false;
  float tw = 0, th = 0;                    // the texture's size, for STQ
  std::vector<TextLetter> letters;
};
TextLine g_text;
struct {  // the letter ReadLetter found, for AddText (not a local: every 3D triangle would pay for clearing it)
  TextLetter letter;
  float gy0 = 0, gy1 = 0, tw = 0, th = 0;
  bool fst = false;
} g_letter;
int g_textFont = 0;  // (set by TextSharp for each primitive: 1 + the font atlas it shows, 0 none)
void SettleText();

// presentation: three rotating copies of the shown rectangle; the window thread takes the newest
struct Picture {
  ID3D11Texture2D* tex = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  int w = 0, h = 0;  // texture size (GS pixels x internal resolution)
  hudmask::Shot shot;  // its HUD / text mask (under g_pictureMutex)
};
Picture g_pictures[3];
// The sharpening mask (ADR 0053, GS thread): collected only while g_maskOn.
bool g_maskOn = false;
hudmask::Collector g_masks;
int g_maskFrames = 0;  // pictures taken in a row that were no menu screen: sharpened from the second on
int g_newest = -1, g_next = 0;
std::mutex g_pictureMutex;
bool g_pictureShown = false;  // the last refresh's picture came from a GPU target (GS thread)
scalehold::Hold g_hold;       // after a change of scale: that picture stays until the game has redrawn (scale_hold.h)

struct Counters {
  u64 targetsDropped = 0, prims = 0, batches = 0, textureUploads = 0, targetsCreated = 0, feedbackCopies = 0, approximations = 0, uploads = 0, presents = 0,
      readbacks = 0, alphaConversions = 0, channelCopies = 0, lowresBatches = 0, lowresTriangles = 0, lowresSkipped = 0, lowresAlphaBlend = 0, lowresAlphaSampled = 0, lowresAlphaRead = 0, feedbackPixels = 0;  // feedbackPixels: pixels copied by the self-sampling copies (fill/bandwidth cost estimate)
} g_count, g_reported;
std::map<u64, u64> g_approxAlpha;
std::map<std::string, u64> g_notes;  // unimplemented features met (Note)  // ALPHA register values that were approximated (diagnostic)

using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

std::set<u64> g_psoSeen;      // state combos drawn (this run and earlier ones, pso_seen.bin)
bool g_psoDirty = false;      // g_psoSeen changed since the last write
ULONGLONG g_psoLastWrite = 0;
bool g_prewarming = false;    // PrewarmStates is creating states (not counted as lazy creations)
void PrewarmStates();

bool Init() {
  g_tried = true;
  if (!gfx::Device(&g_dev, &g_ctx)) {
    g_error = "no Direct3D 11 device";
    return false;
  }
  HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
  const auto compile = compiler ? reinterpret_cast<CompileFn>(reinterpret_cast<void*>(GetProcAddress(compiler, "D3DCompile"))) : nullptr;
  if (!compile) {
    g_error = "d3dcompiler_47.dll not found";
    return false;
  }
  shadercache::SetDevice(g_dev);  // (compiled shaders are kept between runs: shader_cache.h)
  ID3DBlob *vs = nullptr, *ps = nullptr, *err = nullptr;
  bool ok = SUCCEEDED(shadercache::Compile(kHlsl, sizeof kHlsl - 1, "gs_gpu", "VS", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, &vs, &err));
  if (err) {
    g_error = std::string("vertex shader: ") + static_cast<const char*>(err->GetBufferPointer());
    Release(err);
  }
  ok = ok && SUCCEEDED(shadercache::Compile(kHlsl, sizeof kHlsl - 1, "gs_gpu", "PS", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, &ps, &err));
  if (err) {
    g_error += std::string(" pixel shader: ") + static_cast<const char*>(err->GetBufferPointer());
    Release(err);
  }
  ID3DBlob* cs = nullptr;  // (ReadDepth's; without it the sun test reads GS memory)
  if (ok && SUCCEEDED(shadercache::Compile(kReadHlsl, sizeof kReadHlsl - 1, "gs_read", "CS", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, &cs, &err))) {
    g_dev->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, &g_readCs);
    ID3DBlob* cc = nullptr;
    if (SUCCEEDED(shadercache::Compile(kReadColorHlsl, sizeof kReadColorHlsl - 1, "gs_read_color", "CS", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, &cc, &err)))
      g_dev->CreateComputeShader(cc->GetBufferPointer(), cc->GetBufferSize(), nullptr, &g_readColorCs);
    Release(cc);
    D3D11_BUFFER_DESC cd = {};
    cd.ByteWidth = 32;
    cd.Usage = D3D11_USAGE_DYNAMIC;
    cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    g_dev->CreateBuffer(&cd, nullptr, &g_readCb);
  }
  Release(cs);
  if (ok) {  // (SetAlphaRange's; without them the encoding changes with no conversion)
    const auto blob = [&](const char* entry, const char* model) {
      ID3DBlob* out = nullptr;
      if (FAILED(shadercache::Compile(kAlphaHlsl, sizeof kAlphaHlsl - 1, "gs_alpha", entry, model, D3DCOMPILE_OPTIMIZATION_LEVEL3, &out, &err))) Release(out);
      return out;
    };
    if (ID3DBlob* b = blob("VS", "vs_5_0")) {
      g_dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_alphaVs);
      Release(b);
    }
    if (ID3DBlob* b = blob("PSNarrow", "ps_5_0")) {
      g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_alphaNarrowPs);
      Release(b);
    }
    if (ID3DBlob* b = blob("PSWide", "ps_5_0")) {
      g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_alphaWidePs);
      Release(b);
    }
  }
  Release(err);
  std::lock_guard<std::recursive_mutex> lock(gfx::Lock());
  ok = ok && SUCCEEDED(g_dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &g_vs)) &&
       SUCCEEDED(g_dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &g_ps));
  const D3D11_INPUT_ELEMENT_DESC layout[] = {
      {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"DEPTH", 0, DXGI_FORMAT_R32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0},
  };
  ok = ok && SUCCEEDED(g_dev->CreateInputLayout(layout, 6, vs->GetBufferPointer(), vs->GetBufferSize(), &g_layout));
  Release(vs);
  Release(ps);
  D3D11_BUFFER_DESC b = {};
  static const bool ringWanted = [] { const char* e = std::getenv("HP2_GPU_RING"); return !(e && std::atoi(e) == 0); }();
  g_ringVb = ringWanted;
  b.ByteWidth = static_cast<UINT>((ringWanted ? kVbRingVertices : kMaxVertices) * sizeof(GpuVertex));
  b.Usage = D3D11_USAGE_DYNAMIC;
  b.BindFlags = D3D11_BIND_VERTEX_BUFFER;
  b.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  ok = ok && SUCCEEDED(g_dev->CreateBuffer(&b, nullptr, &g_vb));
  b.ByteWidth = sizeof(Consts);
  b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  ok = ok && SUCCEEDED(g_dev->CreateBuffer(&b, nullptr, &g_cb));
  g_vbPos = 0;
  if (ringWanted && ok && SUCCEEDED(g_ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&g_ctx1)))) {
    D3D11_FEATURE_DATA_D3D11_OPTIONS opt = {};
    if (SUCCEEDED(g_dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &opt, sizeof opt)) && opt.ConstantBufferOffsetting &&
        opt.MapNoOverwriteOnDynamicConstantBuffer) {
      b.ByteWidth = kCbRingBytes;
      if (FAILED(g_dev->CreateBuffer(&b, nullptr, &g_cbRing))) g_cbRing = nullptr;
    }
    if (!g_cbRing) Release(g_ctx1);
  }
  g_cbSlot = 0;
  g_cbHaveLast = false;
  D3D11_RASTERIZER_DESC r = {};
  r.FillMode = D3D11_FILL_SOLID;
  r.CullMode = D3D11_CULL_NONE;
  r.ScissorEnable = TRUE;
  r.DepthClipEnable = FALSE;
  ok = ok && SUCCEEDED(g_dev->CreateRasterizerState(&r, &g_raster));
  if (!ok && g_error.empty()) g_error = "creating the shaders, layout or buffers failed";
  if (ok) PrewarmStates();
  return ok;
}

// Combos (blend factors/op, write mask, blend on, depth func, depth write) drawn so far, kept in cache\pso_seen.bin between runs.
u64 PsoKey(u32 src, u32 dst, u32 op, u32 mask, bool on, u32 func, bool zw) {
  return static_cast<u64>(src & 0xFF) | (static_cast<u64>(dst & 0xFF) << 8) | (static_cast<u64>(op & 0xFF) << 16) | (static_cast<u64>(mask & 0xF) << 24) |
         (static_cast<u64>(on) << 28) | (static_cast<u64>(func & 0xFF) << 32) | (static_cast<u64>(zw) << 40);
}
void NotePso(u32 src, u32 dst, u32 op, u32 mask, bool on, u32 func, bool zw) {
  static u64 last = ~0ull;
  const u64 key = PsoKey(src, dst, op, mask, on, func, zw);
  if (key == last) return;
  last = key;
  if (g_psoSeen.insert(key).second) g_psoDirty = true;
}
std::wstring PsoSeenPath() { return (userdata::Root() / L"cache" / L"pso_seen.bin").wstring(); }
constexpr u32 kPsoMagic = 0x314F5350;  // "PSO1"
constexpr u32 kPsoMaxKeys = 4096;      // (also D3D11's limit of unique state objects per kind)
// A key PsoKey can make: no stray bits, D3D11_BLEND 0..19 (0 = default), D3D11_BLEND_OP 0..5, D3D11_COMPARISON_FUNC 0..8.
bool PsoKeyValid(u64 key) {
  if (key & ~(((1ull << 29) - 1) | (0x1FFull << 32))) return false;
  const u64 src = key & 0xFF, dst = (key >> 8) & 0xFF, op = (key >> 16) & 0xFF, func = (key >> 32) & 0xFF;
  return src <= D3D11_BLEND_INV_SRC1_ALPHA && dst <= D3D11_BLEND_INV_SRC1_ALPHA && op <= D3D11_BLEND_OP_MAX && func <= D3D11_COMPARISON_ALWAYS;
}
void PsoSeenLoad() {
  std::FILE* f = _wfopen(PsoSeenPath().c_str(), L"rb");
  if (!f) return;
  u32 head[2] = {};
  if (std::fread(head, sizeof head, 1, f) == 1 && head[0] == kPsoMagic && head[1] <= kPsoMaxKeys) {
    std::vector<u64> v(head[1]);
    if (v.empty() || std::fread(v.data(), sizeof(u64), v.size(), f) == v.size())
      for (const u64 key : v)
        if (PsoKeyValid(key)) g_psoSeen.insert(key);  // (a damaged file must not create bogus D3D11 states)
  }
  std::fclose(f);
}
// Written only when the set changed (at most every 10 s; called from the video-memory sampling on the GS thread).
void PsoSeenFlush() {
  if (!g_psoDirty) return;
  const ULONGLONG now = GetTickCount64();
  if (g_psoLastWrite != 0 && now - g_psoLastWrite < 10000) return;
  g_psoLastWrite = now;
  g_psoDirty = false;
  const std::wstring path = PsoSeenPath(), tmp = path + L".part";
  CreateDirectoryW((userdata::Root() / L"cache").wstring().c_str(), nullptr);
  std::FILE* f = _wfopen(tmp.c_str(), L"wb");
  if (!f) return;
  std::vector<u64> v(g_psoSeen.begin(), g_psoSeen.end());
  if (v.size() > kPsoMaxKeys) v.resize(kPsoMaxKeys);  // (a longer file would be refused whole by PsoSeenLoad)
  const u32 head[2] = {kPsoMagic, static_cast<u32>(v.size())};
  const bool ok = std::fwrite(head, sizeof head, 1, f) == 1 && (v.empty() || std::fwrite(v.data(), sizeof(u64), v.size(), f) == v.size());
  std::fclose(f);
  if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(tmp.c_str());  // (our own temporary file)
}

ID3D11BlendState* BlendState(u32 srcBlend, u32 destBlend, u32 op, u32 writeMask, bool on) {
  const u64 key = (static_cast<u64>(on) << 40) | (static_cast<u64>(srcBlend) << 24) | (static_cast<u64>(destBlend) << 16) |
                  (static_cast<u64>(op) << 8) | writeMask;
  auto& s = g_blends[key];
  if (!s) {
    D3D11_BLEND_DESC d = {};
    auto& t = d.RenderTarget[0];
    t.BlendEnable = on;
    t.SrcBlend = static_cast<D3D11_BLEND>(srcBlend ? srcBlend : D3D11_BLEND_ONE);
    t.DestBlend = static_cast<D3D11_BLEND>(destBlend ? destBlend : D3D11_BLEND_ZERO);
    t.BlendOp = static_cast<D3D11_BLEND_OP>(op ? op : D3D11_BLEND_OP_ADD);
    t.SrcBlendAlpha = D3D11_BLEND_ONE;  // the stored alpha is the source's (the GS does not blend alpha)
    t.DestBlendAlpha = D3D11_BLEND_ZERO;
    t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    t.RenderTargetWriteMask = static_cast<UINT8>(writeMask);
    g_dev->CreateBlendState(&d, &s);
    if (!g_prewarming) perf::Add(perf::g.stateCreates, 1);
  }
  return s;
}
ID3D11DepthStencilState* DepthState(u32 func, bool write) {
  const u64 key = (static_cast<u64>(func) << 1) | (write ? 1 : 0);
  auto& s = g_depths[key];
  if (!s) {
    D3D11_DEPTH_STENCIL_DESC d = {};
    d.DepthEnable = func != 0;
    d.DepthWriteMask = write ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    d.DepthFunc = static_cast<D3D11_COMPARISON_FUNC>(func ? func : D3D11_COMPARISON_ALWAYS);
    g_dev->CreateDepthStencilState(&d, &s);
    if (!g_prewarming) perf::Add(perf::g.stateCreates, 1);
  }
  return s;
}

// Creates the blend / depth states of every valid ALPHA combination and issues one tiny draw per combo (the ones seen in earlier
// runs first) into an 8x8 target, so the driver compiles its pipeline states at start instead of during the first race frames.
// Bounded to kPrewarmBudgetMs; any failure just stops it. Runs inside Init (graphics lock held).
void PrewarmStates() {
  g_prewarming = true;
  LARGE_INTEGER f, t0, now;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&t0);
  auto elapsedMs = [&] {
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart - t0.QuadPart) * 1000.0 / static_cast<double>(f.QuadPart);
  };
  constexpr double kPrewarmBudgetMs = 800.0;
  int drawn = 0, seenDrawn = 0;
  ID3D11Texture2D *rt = nullptr, *dt = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11DepthStencilView* dsv = nullptr;
  try {
    PsoSeenLoad();
    struct Combo { u32 src, dst, op, mask; bool on; u32 func; bool zw; };
    std::vector<Combo> order;
    std::set<u64> queued;
    auto add = [&](const Combo& c) {
      if (queued.insert(PsoKey(c.src, c.dst, c.op, c.mask, c.on, c.func, c.zw)).second) order.push_back(c);
    };
    for (const u64 key : g_psoSeen)
      add({static_cast<u32>(key & 0xFF), static_cast<u32>((key >> 8) & 0xFF), static_cast<u32>((key >> 16) & 0xFF), static_cast<u32>((key >> 24) & 0xF),
           ((key >> 28) & 1) != 0, static_cast<u32>((key >> 32) & 0xFF), ((key >> 40) & 1) != 0});
    const std::size_t nSeen = order.size();
    // every distinct (source factor, dest factor, op) the ALPHA register can map to (FIX is a constant: low 8 bits are enough)
    std::set<std::array<u32, 3>> triples;
    for (u64 a = 0; a < 256; ++a) {
      const gsblend::BlendKey bk = gsblend::MapAlpha(true, a);
      triples.insert({bk.srcBlend, bk.destBlend, bk.op});
    }
    const gsblend::BlendKey off = gsblend::MapAlpha(false, 0);
    static const u32 kFuncs[5] = {0, D3D11_COMPARISON_NEVER, D3D11_COMPARISON_ALWAYS, D3D11_COMPARISON_GREATER_EQUAL, D3D11_COMPARISON_GREATER};
    static const u32 kMasks[3] = {0xF, 0x7, 0x0};
    for (const u32 func : kFuncs)
      for (const bool zw : {false, true}) {
        if (func == 0 && zw) continue;
        DepthState(func, zw);
      }
    for (const u32 m : kMasks) {
      BlendState(off.srcBlend, off.destBlend, off.op, m, false);
      for (const auto& t : triples) BlendState(t[0], t[1], t[2], m, true);
    }
    // then the draws: the usual combos (opaque and every blend with colour writes, depth off / GE+write / GE)
    for (const u32 func : kFuncs)
      for (const bool zw : {false, true}) {
        if (func == 0 && zw) continue;
        add({off.srcBlend, off.destBlend, off.op, 0xF, false, func, zw});
      }
    for (const auto& t : triples) {
      add({t[0], t[1], t[2], 0xF, true, 0, false});
      add({t[0], t[1], t[2], 0xF, true, D3D11_COMPARISON_GREATER_EQUAL, true});
      add({t[0], t[1], t[2], 0xF, true, D3D11_COMPARISON_GREATER_EQUAL, false});
    }
    for (const u32 m : {0x7u, 0x0u}) add({off.srcBlend, off.destBlend, off.op, m, false, 0, false});

    D3D11_TEXTURE2D_DESC d = {};
    d.Width = d.Height = 8;
    d.MipLevels = d.ArraySize = 1;
    d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    bool ready = SUCCEEDED(g_dev->CreateTexture2D(&d, nullptr, &rt)) && rt && SUCCEEDED(g_dev->CreateRenderTargetView(rt, nullptr, &rtv)) && rtv;
    d.Format = DXGI_FORMAT_R32_TYPELESS;  // as the game's depth buffers: D32_FLOAT view
    d.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
    dv.Format = DXGI_FORMAT_D32_FLOAT;
    dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    ready = ready && SUCCEEDED(g_dev->CreateTexture2D(&d, nullptr, &dt)) && dt && SUCCEEDED(g_dev->CreateDepthStencilView(dt, &dv, &dsv)) && dsv;
    if (ready) {
      static const GpuVertex tri[3] = {{0, 0, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0, 0, 1, 0, 0, {0, 0, 8, 8}},
                                       {16, 0, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0, 0, 1, 0, 0, {0, 0, 8, 8}},
                                       {0, 16, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0, 0, 1, 0, 0, {0, 0, 8, 8}}};
      D3D11_MAPPED_SUBRESOURCE m = {};
      ready = SUCCEEDED(g_ctx->Map(g_vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
      if (ready) {
        std::memcpy(m.pData, tri, sizeof tri);
        g_ctx->Unmap(g_vb, 0);
      }
    }
    if (ready) {
      Consts c = {};
      c.target[0] = c.target[1] = 8.0f;
      c.target[2] = 1.0f;
      c.target[3] = 1.0f;
      c.atest[3] = 1;
      const float clear[4] = {};
      g_ctx->ClearRenderTargetView(rtv, clear);
      g_ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 0.0f, 0);
      D3D11_VIEWPORT vp = {0, 0, 8, 8, 0, 1};
      const D3D11_RECT sc = {0, 0, 8, 8};
      const UINT stride = sizeof(GpuVertex), offset = 0;
      g_ctx->RSSetViewports(1, &vp);
      g_ctx->RSSetScissorRects(1, &sc);
      g_ctx->RSSetState(g_raster);
      g_ctx->IASetVertexBuffers(0, 1, &g_vb, &stride, &offset);
      g_ctx->IASetInputLayout(g_layout);
      g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      g_ctx->VSSetShader(g_vs, nullptr, 0);
      g_ctx->PSSetShader(g_ps, nullptr, 0);
      g_ctx->VSSetConstantBuffers(0, 1, &g_cb);
      g_ctx->PSSetConstantBuffers(0, 1, &g_cb);
      ID3D11ShaderResourceView* none = nullptr;
      g_ctx->PSSetShaderResources(0, 1, &none);
      for (std::size_t i = 0; i < order.size() && elapsedMs() < kPrewarmBudgetMs; ++i) {
        const Combo& cb = order[i];
        c.blend[0] = cb.on ? 1 : 0;
        D3D11_MAPPED_SUBRESOURCE cm = {};
        if (FAILED(g_ctx->Map(g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &cm))) break;
        std::memcpy(cm.pData, &c, sizeof c);
        g_ctx->Unmap(g_cb, 0);
        g_ctx->OMSetRenderTargets(1, &rtv, cb.func ? dsv : nullptr);
        g_ctx->OMSetBlendState(BlendState(cb.src, cb.dst, cb.op, cb.mask, cb.on), nullptr, 0xFFFFFFFF);
        g_ctx->OMSetDepthStencilState(DepthState(cb.func, cb.zw), 0);
        g_ctx->Draw(3, 0);
        ++drawn;
        if (i < nSeen) ++seenDrawn;
      }
      g_ctx->Flush();
      ID3D11RenderTargetView* noRt = nullptr;
      g_ctx->OMSetRenderTargets(1, &noRt, nullptr);
    }
  } catch (...) {
  }
  Release(dsv);
  Release(dt);
  Release(rtv);
  Release(rt);
  g_cbHaveLast = false;
  g_prewarming = false;
  char line[200];
  std::snprintf(line, sizeof line, "gpu: state prewarm %zu blend + %zu depth states, %d draws (%d from earlier runs), %.1f ms", g_blends.size(), g_depths.size(), drawn,
                seenDrawn, elapsedMs());
  AddScaleNote(line);
}

bool WideAlphaEnabled() {  // HP2_WIDE_ALPHA=0 disables ADR 0043
  static const bool on = [] { const char* e = std::getenv("HP2_WIDE_ALPHA"); return !(e && e[0] == '0'); }();
  return on;
}
Target* FindTarget(u32 page, u32 fbw, bool is16) {
  for (Target* t : g_targets)
    if (t->page == page && t->fbw == fbw && t->is16 == is16) {
      t->lastUsed = g_clock;
      return t;
    }
  return nullptr;
}
int TextureLimit() { return g_dev && g_dev->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_0 ? gpuscale::kLimit11 : gpuscale::kLimit10; }
void DropForScale() {  // DropAll for a new internal resolution: the picture on screen is kept meanwhile
  DropAll();
  g_hold.Start(g_pictureShown && g_newest >= 0);
}
// Every target at a lower scale (they are recreated as the game draws): the pending batch first.
void LowerScale(int to, const char* why) {
  char line[200];
  std::snprintf(line, sizeof line, "gpu: %dx %s, using %dx", g_scale, why, to);
  AddScaleNote(line);
  Flush();
  DropForScale();
  g_scale = to;
  g_cap = to;
}
Target* GetTarget(u32 page, u32 fbw, bool is16) {
  if (Target* t = FindTarget(page, fbw, is16)) return t;
  const int w = static_cast<int>(std::max<u32>(fbw, 1) * 64);
  if (const int fit = gpuscale::Fit(g_scale, static_cast<int>(fbw), kTargetHeight, TextureLimit()); fit != g_scale) {
    char why[100];
    std::snprintf(why, sizeof why, "does not fit (fbw %u: %d px wide)", fbw, w * g_scale);
    LowerScale(fit, why);
  }
  if (BustedOn()) {
    std::string fbws;
    for (const Target* o : g_targets)
      if (o->page == page) fbws += (fbws.empty() ? "" : ",") + std::to_string(o->fbw) + (o->is16 ? "(16)" : "(32)");
    if (!fbws.empty()) {
      static std::uint64_t lastMs = 0;
      static int n = 0;
      const std::uint64_t ms = BustedMs();
      if (n < 40 || ms - lastMs >= 1000) {
        ++n;
        lastMs = ms;
        BustedLine(5, "target-dup: page=%u new fbw=%u is16=%d existing fbws=<%s>", page, fbw, is16 ? 1 : 0, fbws.c_str());
      }
    }
  }
  if (BustedOn() && (g_clock < g_bustedVerboseUntil.load() || fbw <= 16)) {
    static std::size_t newTotal = 0;
    if (newTotal < 400) {
      ++newTotal;
      BustedLine(5, "target-new: clk=%u page=%u fbw=%u is16=%d scale=%u total=%zu", static_cast<unsigned>(g_clock), page, fbw, is16 ? 1 : 0,
                 static_cast<unsigned>(g_scale), newTotal);
    }
  }
  auto* t = new Target;
  t->page = page;
  t->fbw = fbw;
  t->is16 = is16;
  t->w = w;
  t->h = kTargetHeight;
  static const bool rowsForced = std::getenv("HP2_TARGET_ROWS") != nullptr;
  t->rows = rowsForced ? InitialRows() : gpuscale::InitialTargetRows(fbw, is16, InitialRows());
  t->lastUsed = g_clock;
  const stall::Scope targetHold(stall::Site::GsTargetCreate);
  for (;;) {  // (a failed allocation steps the scale down; at 1x the target stays empty: the caller draws nothing)
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = static_cast<UINT>(t->w * g_scale);
    d.Height = static_cast<UINT>(t->rows * g_scale);
    d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    t->tex = nullptr;
    // (sequenced: argument evaluation order is unspecified, the object test must see the call's result)
    HRESULT hr = g_dev->CreateTexture2D(&d, nullptr, &t->tex);
    bool ok = gpuscale::Allocated(hr, t->tex != nullptr);
    if (ok) {
      hr = g_dev->CreateRenderTargetView(t->tex, nullptr, &t->rtv);
      ok = gpuscale::Allocated(hr, t->rtv != nullptr);
    }
    if (ok) {
      hr = g_dev->CreateShaderResourceView(t->tex, nullptr, &t->srv);
      ok = gpuscale::Allocated(hr, t->srv != nullptr);
    }
    if (ok) break;
    std::fprintf(stderr, "gpu: target %dx%d allocation failed (hr=0x%08lX)\n", static_cast<int>(d.Width), static_cast<int>(d.Height), static_cast<unsigned long>(hr));
    Release(t->srv);
    Release(t->rtv);
    Release(t->tex);
    if (g_scale <= 1) {
      delete t;
      return nullptr;
    }
    LowerScale(gpuscale::Lower(g_scale), "allocation failed");
  }
  const float zero[4] = {0, 0, 0, 0};
  if (t->rtv) g_ctx->ClearRenderTargetView(t->rtv, zero);
  if (page == 352 || page == 0) {
    BustedLine(1, "target-life: create page=%u fbw=%u is16=%d rows=%d scale=%d; clear to 0,0,0,0 (GetTarget)", page, fbw, is16 ? 1 : 0, t->rows, g_scale);
  }
  g_targets.push_back(t);
  ++g_targetEpoch;
  ++g_count.targetsCreated;
  return t;
}
// A target is about to hold rows beyond its texture (`need` GS rows): a taller texture, with what the old one held copied over
// (the pending batch is drawn first). False: the allocation failed; the target keeps its rows (the scale steps down next frame).
bool GrowTarget(Target* t, int need) {
  need = std::min(need, t->h);
  if (need <= t->rows || !t->tex) return true;
  Flush();
  const int rows = std::max(RowsFor(need), std::min(t->h, RowsFor(t->rows + t->rows / 2)));
  D3D11_TEXTURE2D_DESC d = {};
  t->tex->GetDesc(&d);
  d.Height = static_cast<UINT>(rows * g_scale);
  const GsLockGuard lock;
  ID3D11Texture2D* tex = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  bool ok = SUCCEEDED(g_dev->CreateTexture2D(&d, nullptr, &tex)) && tex;
  ok = ok && SUCCEEDED(g_dev->CreateRenderTargetView(tex, nullptr, &rtv)) && rtv;
  ok = ok && SUCCEEDED(g_dev->CreateShaderResourceView(tex, nullptr, &srv)) && srv;
  if (!ok) {
    Release(srv);
    Release(rtv);
    Release(tex);
    if (g_scale > 1 && g_cap >= g_scale) {
      g_cap = gpuscale::Lower(g_scale);
      AddScaleNote("gpu: " + std::to_string(g_scale) + "x target growth failed, using " + std::to_string(g_cap) + "x");
    }
    return false;
  }
  const float zero[4] = {0, 0, 0, 0};
  g_ctx->ClearRenderTargetView(rtv, zero);
  const D3D11_BOX box = {0, 0, 0, d.Width, static_cast<UINT>(t->rows * g_scale), 1};
  g_ctx->CopySubresourceRegion(tex, 0, 0, 0, 0, t->tex, 0, &box);
  Release(t->srv);
  Release(t->rtv);
  Release(t->tex);
  t->tex = tex;
  t->rtv = rtv;
  t->srv = srv;
  t->rows = rows;
  ++g_targetEpoch;
  ++g_targetGrowths;
  return true;
}
// The depth texture and its views at `rows` (z->rows set; false: allocation or a view failed, nothing kept).
bool MakeDepthTexture(Depth* z, int rows) {
  D3D11_TEXTURE2D_DESC d = {};
  d.Width = static_cast<UINT>(z->w * g_scale);
  d.Height = static_cast<UINT>(rows * g_scale);
  d.MipLevels = d.ArraySize = 1;
  d.Format = DXGI_FORMAT_R32_TYPELESS;  // depth view D32_FLOAT, shader view R32_FLOAT (ReadDepth)
  d.SampleDesc.Count = 1;
  d.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
  D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
  dv.Format = DXGI_FORMAT_D32_FLOAT;
  dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
  D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
  sv.Format = DXGI_FORMAT_R32_FLOAT;
  sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
  sv.Texture2D.MipLevels = 1;
  ID3D11Texture2D* tex = nullptr;
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  bool ok = SUCCEEDED(g_dev->CreateTexture2D(&d, nullptr, &tex)) && tex;
  ok = ok && gpuscale::Allocated(g_dev->CreateDepthStencilView(tex, &dv, &dsv), dsv != nullptr);
  ok = ok && gpuscale::Allocated(g_dev->CreateShaderResourceView(tex, &sv, &srv), srv != nullptr);
  if (!ok) {
    Release(srv);
    Release(dsv);
    Release(tex);
    return false;
  }
  g_ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 0.0f, 0);
  Release(z->srv);
  Release(z->dsv);
  Release(z->tex);
  z->tex = tex;
  z->dsv = dsv;
  z->srv = srv;
  z->rows = rows;
  return true;
}
// A depth buffer drawn with a target taller than it: a taller texture. Depth-stencil resources can only be copied whole, so the
// new one starts cleared (the far value): only the first frame that draws below the old rows loses the depth drawn before it
// in that frame (counted: "depth regrown" in the video memory line). The pending batch is drawn first.
void GrowDepth(Depth* z, int need) {
  need = std::min(need, z->h);
  if (need <= z->rows || !z->tex) return;
  Flush();
  const GsLockGuard lock;
  if (MakeDepthTexture(z, RowsFor(need))) {
    ++g_targetEpoch;
    ++g_depthGrowths;
  }
}
Depth* GetDepth(u32 page, int w, int h, int rows) {
  for (Depth* z : g_depthBuffers)
    if (z->page == page && z->w == w && z->h == h) return z;
  auto* z = new Depth;
  z->page = page;
  z->w = w;
  z->h = h;
  z->rows = std::min(h, std::max(rows, InitialRows()));
  D3D11_TEXTURE2D_DESC d = {};
  d.Width = static_cast<UINT>(w * g_scale);
  d.Height = static_cast<UINT>(z->rows * g_scale);
  d.MipLevels = d.ArraySize = 1;
  d.Format = DXGI_FORMAT_R32_TYPELESS;  // depth view D32_FLOAT, shader view R32_FLOAT (ReadDepth)
  d.SampleDesc.Count = 1;
  d.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
  if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &z->tex))) z->tex = nullptr;  // (no depth test for now; the next frame's SetScale steps down)
  D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
  dv.Format = DXGI_FORMAT_D32_FLOAT;
  dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
  D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
  sv.Format = DXGI_FORMAT_R32_FLOAT;
  sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
  sv.Texture2D.MipLevels = 1;
  bool zok = z->tex != nullptr;
  if (zok) {  // (sequenced, see GetTarget; a failed view: as a failed texture)
    HRESULT hr = g_dev->CreateDepthStencilView(z->tex, &dv, &z->dsv);
    zok = gpuscale::Allocated(hr, z->dsv != nullptr);
    if (zok) {
      hr = g_dev->CreateShaderResourceView(z->tex, &sv, &z->srv);
      zok = gpuscale::Allocated(hr, z->srv != nullptr);
    }
    if (!zok) std::fprintf(stderr, "gpu: depth view failed (hr=0x%08lX)\n", static_cast<unsigned long>(hr));
  }
  if (z->tex && !zok) {
    Release(z->srv);
    Release(z->dsv);
    Release(z->tex);
  }
  if (!z->tex && g_scale > 1) {
    g_cap = gpuscale::Lower(g_scale);
    AddScaleNote("gpu: " + std::to_string(g_scale) + "x depth allocation failed, using " + std::to_string(g_cap) + "x");
  }
  if (z->dsv) g_ctx->ClearDepthStencilView(z->dsv, D3D11_CLEAR_DEPTH, 0.0f, 0);
  g_depthBuffers.push_back(z);
  ++g_targetEpoch;
  return z;
}
// A texture pack replacement for a cached texture: already on the GPU, ready to upload, or still loading (asked again at
// the texture's next use).
void Replace(GpuTexture& e) {
  ++g_texturesEpoch;
  e.pending = false;
  if (static const std::vector<std::uint64_t> skip = [] {  // HP2_TEX_SKIP=<hex hashes, comma separated> (diagnosis: no replacement for these, full or short hash)
        std::vector<std::uint64_t> v;
        if (const char* e = std::getenv("HP2_TEX_SKIP")) {
          for (const char* q = e; *q;) {
            char* end = nullptr;
            const auto h = std::strtoull(q, &end, 16);
            if (end == q) { ++q; continue; }
            v.push_back(static_cast<std::uint64_t>(h));
            q = end;
          }
        }
        return v;
      }(); !skip.empty() && (std::find(skip.begin(), skip.end(), static_cast<std::uint64_t>(e.hash)) != skip.end() || std::find(skip.begin(), skip.end(), static_cast<std::uint64_t>(e.fullHash)) != skip.end()))
    return;
  const auto have = g_hdTextures.find(e.hash);
  if (have == g_hdTextures.end()) {
    if (g_hdFailed.count(e.hash)) return;
    std::unique_ptr<texpack::Image> img;
    const auto found = texpack::Find(e.hash, e.w, e.h, e.cropKeep ? e.cropKeep : e.keep, img, e.padW, e.padH);
    if (found == texpack::Found::Pending) e.pending = true;
    if (found != texpack::Found::Ready) return;
    HdTexture hd;
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = img->w;
    d.Height = img->h;
    d.MipLevels = img->levels;
    d.ArraySize = 1;
    const bool bc7 = img->format == 1;  // (the prepared cache's BC7 blocks, ADR 0024; sampled like RGBA8)
    d.Format = bc7 ? DXGI_FORMAT_BC7_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data[16] = {};
    std::size_t at = 0;
    for (u32 l = 0; l < img->levels && l < 16; ++l) {
      const u32 lw = std::max(1u, img->w >> l), lh = std::max(1u, img->h >> l);
      data[l] = {img->texels.data() + at, bc7 ? (lw + 3) / 4 * 16 : lw * 4, 0};
      at += bc7 ? static_cast<std::size_t>((lw + 3) / 4) * ((lh + 3) / 4) * 4 : static_cast<std::size_t>(lw) * lh;
    }
    if (static_cast<int>(img->w) > TextureLimit() || static_cast<int>(img->h) > TextureLimit()) {  // too big for this GPU: rejected once
      g_hdFailed.insert(e.hash);
      return;
    }
    stall::Scope hdHold(stall::Site::GsHdCreate);
    const auto upload0 = std::chrono::steady_clock::now();  // (GS thread time of the upload, ADR 0024 measurements)
    if (SUCCEEDED(g_dev->CreateTexture2D(&d, data, &hd.tex))) g_dev->CreateShaderResourceView(hd.tex, nullptr, &hd.srv);
    const u64 uploadNs = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - upload0).count());
    hdHold.Stop();
    ++g_hdUploads;
    perf::Add(perf::g.hdUploadNs, uploadNs);
    g_hdUploadNs += uploadNs;
    g_hdUploadMaxNs = std::max(g_hdUploadMaxNs, uploadNs);
    hd.hd[0] = static_cast<float>(img->scale);
    hd.hd[1] = static_cast<float>(img->levels - 1);
    hd.bytes = static_cast<u64>(at) * 4;
    if (!hd.srv) {
      Release(hd.tex);
      g_hdFailed.insert(e.hash);
      return;
    }
    g_hdBytes += hd.bytes;
    g_hdTextures.emplace(e.hash, hd);
    e.hdSrv = hd.srv;
    std::memcpy(e.hd, hd.hd, sizeof e.hd);
    return;
  }
  e.hdSrv = have->second.srv;
  std::memcpy(e.hd, have->second.hd, sizeof e.hd);
}

// Video memory the texture pack's replacements may take (L3, hw_budget.h): a share of the adapter's memory, HP2_HD_BUDGET_MB=n
// overrides it, 0 = no limit (the behaviour before the budget: replacements stay for the whole run). The player's choice
// ([memory] hd_vram_mb in hp2native.ini, 0 = Auto) is clamped by hw::ResolveHdBudget; the environment wins over the ini.
u64 HdBudget() {
  static const u64 budget = [] {
    if (const char* e = std::getenv("HP2_HD_BUDGET_MB")) return static_cast<u64>(std::max(0ll, std::atoll(e))) << 20;
    const u64 setting = GetPrivateProfileIntW(L"memory", L"hd_vram_mb", 0, ui::IniPath().c_str());
    u64 dedicated = 0, shared = 0;
    IDXGIDevice* dxgi = nullptr;
    IDXGIAdapter* adapter = nullptr;
    if (SUCCEEDED(g_dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter))) {
      DXGI_ADAPTER_DESC d = {};
      if (SUCCEEDED(adapter->GetDesc(&d))) {
        dedicated = d.DedicatedVideoMemory;
        shared = d.SharedSystemMemory;
      }
    }
    Release(adapter);
    Release(dxgi);
    const bool integrated = dedicated < hw::kGiB;
    const int scale = std::max(1, g_wanted);
    const u64 resolved = hw::ResolveHdBudget(setting, dedicated, shared, integrated, scale);
    u64 ramSetting = GetPrivateProfileIntW(L"memory", L"ram_cache_mb", 0, ui::IniPath().c_str());
    if (const char* e = std::getenv("HP2_RAM_CACHE_MB")) ramSetting = static_cast<u64>(std::max(0, std::atoi(e)));
    const hw::CacheBudgets caches = std::getenv("HP2_FIXED_CACHES") ? hw::RamCacheBudgets(0) : hw::ResolveRamCaches(ramSetting, hw::InstalledRam());
    AddScaleNote("memory: HD budget " + std::to_string(resolved >> 20) + " MB (setting " + std::to_string(setting) + ", max " +
                 std::to_string(hw::HdVramMax(dedicated, shared, integrated, scale) >> 20) + "), RAM caches " + std::to_string(caches.texCache >> 20) + "/" +
                 std::to_string(caches.content >> 20) + " MB (setting " + std::to_string(ramSetting) + ")");
    return resolved;
  }();
  return budget;
}
u64 g_hdEvicted = 0, g_hdEvictedBytes = 0, g_hdEvictAt = 0;
std::atomic<u64> g_hdEvictedPublic{0};
// Between frames (after Flush: nothing queued refers to the views): when the replacements take more than the budget, the least
// recently drawn ones are released, and the textures that used them ask for them again if they are drawn once more (the pack
// loads them from the disk again). Replacements drawn in the last few frames are never dropped.
void EvictHd() {
  const u64 budget = HdBudget();
  if (!budget || g_hdBytes <= budget || g_clock < g_hdEvictAt) return;
  g_hdEvictAt = g_clock + 10;  // (when everything is in use nothing goes: do not look every frame)
  std::unordered_map<u64, u64> last;  // hash -> the latest frame any texture drew its replacement
  for (const auto& kv : g_textures)
    if (kv.second.hdSrv) {
      u64& l = last[kv.second.hash];
      l = std::max(l, kv.second.used);
    }
  std::vector<hw::HdItem> items;
  items.reserve(g_hdTextures.size());
  for (const auto& kv : g_hdTextures) {
    const auto it = last.find(kv.first);
    items.push_back({kv.first, kv.second.bytes, it == last.end() ? 0 : it->second});
  }
  const std::vector<u64> drop = hw::PlanEviction(std::move(items), g_hdBytes, budget, g_clock, 3);
  if (drop.empty()) return;
  std::unordered_set<ID3D11ShaderResourceView*> gone;
  for (const u64 hash : drop) {
    const auto it = g_hdTextures.find(hash);
    if (it == g_hdTextures.end()) continue;
    gone.insert(it->second.srv);
    g_hdBytes -= std::min(g_hdBytes, it->second.bytes);
    g_hdEvictedBytes += it->second.bytes;
    ++g_hdEvicted;
    g_hdEvictedPublic = g_hdEvicted;
    Release(it->second.srv);
    Release(it->second.tex);
    g_hdTextures.erase(it);
  }
  for (auto& kv : g_textures)
    if (kv.second.hdSrv && gone.count(kv.second.hdSrv)) {
      kv.second.hdSrv = nullptr;
      std::memset(kv.second.hd, 0, sizeof kv.second.hd);
      kv.second.pending = true;  // (asked for again at its next use)
    }
  ++g_texturesEpoch;
}

// The F1 menu changed HD Textures (texpack::SetHd): every replacement is released and every texture asks again at its next use
// (the pack finds none for Original 1x / Off, or loads them again from disk). Between frames, like EvictHd.
std::atomic<bool> g_hdReloadAsked{false};
void ApplyHdReload() {
  if (!g_hdReloadAsked.exchange(false)) return;
  for (auto& kv : g_hdTextures) {
    Release(kv.second.srv);
    Release(kv.second.tex);
  }
  g_hdTextures.clear();
  g_hdFailed.clear();
  g_hdBytes = 0;
  for (auto& kv : g_textures) {
    GpuTexture& e = kv.second;
    e.hdSrv = nullptr;
    std::memset(e.hd, 0, sizeof e.hd);
    if (!e.hash) continue;  // (made while the pack was inactive: nothing to ask for)
    e.pending = true;
    e.autoWait = texpack::AutoWanted();
  }
  ++g_texturesEpoch;
}

// HP2_TEX_TRACE: the slot's previous texels had a replacement and these have none, or the other way round. Counted (and
// the first few noted) when at least half of the texels are the same: the game drew nearly the same image, but one look
// is HD and the other is not (a palette or unused rows that differ; the hash covers every texel of the declared size).
void TraceSlot(const Texture& t, const GpuTexture& e) {
  SlotTrace& s = g_slotTrace[t.slot];
  const bool hd = texpack::Has(e.hash);
  if (s.pix && s.hd != hd && s.w == t.w && s.h == t.h && s.hash != e.hash) {
    const std::size_t n = static_cast<std::size_t>(t.w) * t.h;
    std::size_t same = 0;
    for (std::size_t i = 0; i < n; ++i) same += s.pix[i] == t.pix[i] ? 1 : 0;
    if (same * 2 >= n) {
      ++g_nearFlips;
      if (g_nearFlips <= 12) {
        char line[160];
        std::snprintf(line, sizeof line, "; near copies %016llX (%s) / %016llX (%s) %ux%u, %.0f%% texels equal", static_cast<unsigned long long>(s.hash),
                      s.hd ? "HD" : "original", static_cast<unsigned long long>(e.hash), hd ? "HD" : "original", t.w, t.h,
                      100.0 * static_cast<double>(same) / static_cast<double>(n));
        g_traceNotes += line;
      }
    }
  }
  s = {e.hash, hd, t.pix, t.w, t.h};
}

// The texture's GPU copy (or its texture pack replacement, with `hd` set for the shader).
ID3D11ShaderResourceView* GetTexture(const Texture& t, float hd[4]) {
  auto& e = g_textures[t.pix.get()];
  e.used = g_clock;
  if (e.srv) {
    if (e.pending) Replace(e);
    if (e.dumpWait) e.dumpWait = !texpack::Dump(e.fullHash, e.keep, e.fullW, e.fullH, g_clock);
    if (e.autoWait) {  // real-time method: started once the texture has been in use for a while; its image arrives as a pending load
      e.autoWait = !texpack::AutoRequest(e.hash, e.w, e.h, e.keep, g_clock);
      if (!e.autoWait) e.pending = true;
    }
    std::memcpy(hd, e.hd, sizeof e.hd);
    return e.hdSrv ? e.hdSrv : e.srv;
  }
  ++g_texturesEpoch;
  e.keep = t.pix;
  // Crop key first (ADR 0026): a GS texture of a crop shape holds whatever VRAM had around its picture, so a replacement for its
  // full hash (a Collect-era pack's) carries that leftover too, upscaled, and bilinear filtering at the picture's top edge wraps
  // into it - the colour specks over the title's grey rule (3361A69E988F55C9-512x184 in its 512x256, owner's 2026-11-30 shot).
  // The picture's own replacement is the stable one; the full hash stays the fallback.
  const bool pack = !t.noPack && texpack::Active();
  texpack::CropKey crop;
  const bool cropped = pack && texpack::FindCropKey(t.pix.get(), t.w, t.h, crop);
  std::vector<std::uint32_t> padded;  // (the 1x copy drawn until the HD one arrives: rows/columns past the picture repeat its edge)
  if (cropped && (crop.w < t.w || crop.h < t.h)) {
    padded.resize(static_cast<std::size_t>(t.w) * t.h);
    for (u32 y = 0; y < t.h; ++y)
      for (u32 x = 0; x < t.w; ++x)
        padded[static_cast<std::size_t>(y) * t.w + x] = t.pix[static_cast<std::size_t>(std::min(y, crop.h - 1)) * t.w + std::min(x, crop.w - 1)];
  }
  D3D11_TEXTURE2D_DESC d = {};
  d.Width = t.w;
  d.Height = t.h;
  d.MipLevels = d.ArraySize = 1;
  d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  d.SampleDesc.Count = 1;
  d.Usage = D3D11_USAGE_IMMUTABLE;
  d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  D3D11_SUBRESOURCE_DATA data = {padded.empty() ? t.pix.get() : padded.data(), t.w * 4, 0};
  stall::Scope createHold(stall::Site::GsTextureCreate);
  g_dev->CreateTexture2D(&d, &data, &e.tex);
  if (e.tex) g_dev->CreateShaderResourceView(e.tex, nullptr, &e.srv);
  createHold.Stop();
  ++g_count.textureUploads;
  perf::Add(perf::g.gpuUploads, 1);
  // texture pack (ADR 0018): every texture the game uploaded (not those drawn by the GPU), outside movies. The decision
  // is the hash's alone - a texture with a replacement is drawn with it at every upload (races upload the same textures
  // again every frame), from the moment it is loaded until the end of the run.
  if (pack) {  // (movies only stop dumping: a replacement never switches off)
    e.hash = e.fullHash = texpack::HashCounted(t.pix.get(), t.w, t.h);
    e.w = e.fullW = t.w;
    e.h = e.fullH = t.h;
    e.dumpWait = !texpack::Dump(e.hash, t.pix, t.w, t.h, g_clock);
    e.glyph = texpack::IsGlyphHash(e.fullHash);
    static const bool trace = std::getenv("HP2_TEX_TRACE") != nullptr;
    if (cropped) {  // a texture smaller than its GS texture: the hash of its picture (ADR 0026)
      if (trace && texpack::Has(e.fullHash) && g_traceNotes.size() < 2000) {
        char line[96];
        std::snprintf(line, sizeof line, "; crop key %016llX over full-hash replacement %016llX", static_cast<unsigned long long>(crop.hash),
                      static_cast<unsigned long long>(e.fullHash));
        g_traceNotes += line;
      }
      e.hash = crop.hash;
      e.glyph = e.glyph || texpack::IsGlyphHash(crop.hash);
      e.w = crop.w;
      e.h = crop.h;
      e.padW = t.w;
      e.padH = t.h;
      e.cropKeep = std::move(crop.texels);
    }
    Replace(e);
    e.autoWait = texpack::AutoWanted() && !e.hdSrv && !e.pending && !texpack::Has(e.hash);  // (nothing found: the upscaler may make one)
    perf::Add(perf::g.packUploads, 1);
    ++(e.hdSrv ? g_pack.hd : e.pending ? g_pack.loading : g_pack.none);
    if (trace) TraceSlot(t, e);
  }
  if (g_textures.size() > textrim::kLimit) g_trim.Fill(g_textures, IdleTexture);  // (TrimTextures forgets them, a slice per refresh)
  std::memcpy(hd, e.hd, sizeof e.hd);
  return e.hdSrv ? e.hdSrv : e.srv;
}

// The HD anisotropic taps: capped by the internal scale (G1; HP2_ANISO_FULL=1 = the setting as it is). The shader's taps, or the
// GPU sampler's MaxAnisotropy with the hardware filter (L10); 3D meshes have their own (gpuscale::HdTapsForDraw).
int HdTaps() {
  static const bool anisoFull = std::getenv("HP2_ANISO_FULL") != nullptr;
  return anisoFull ? g_aniso.load() : std::max(1, g_aniso.load() / std::max(1, g_scale));
}
void BindHdSamplers(int aniso) {
  const int a = std::clamp(aniso, 1, 16);
  HdSamplerSet& set = g_hdSamplers[a];
  if (!set.s[0]) {
    for (int i = 0; i < 4; ++i) {
      D3D11_SAMPLER_DESC d = {};
      d.Filter = a > 1 ? D3D11_FILTER_ANISOTROPIC : D3D11_FILTER_MIN_MAG_MIP_LINEAR;
      d.AddressU = (i & 2) ? D3D11_TEXTURE_ADDRESS_CLAMP : D3D11_TEXTURE_ADDRESS_WRAP;
      d.AddressV = (i & 1) ? D3D11_TEXTURE_ADDRESS_CLAMP : D3D11_TEXTURE_ADDRESS_WRAP;
      d.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
      d.MaxAnisotropy = static_cast<UINT>(a);
      d.ComparisonFunc = D3D11_COMPARISON_NEVER;
      d.MaxLOD = D3D11_FLOAT32_MAX;
      g_dev->CreateSamplerState(&d, &set.s[i]);
      perf::Add(perf::g.stateCreates, 1);
    }
  }
  g_ctx->PSSetSamplers(0, 4, set.s);
}

// Development (HP2_CTX_CHECK=1): just before each batch's Draw, the pixel shader, texture and render target bound on the shared
// immediate context are compared with what this batch bound; a difference means another user of the context (a Present hook such
// as an overlay, run while the presenter did not hold the graphics lock) changed it in between. Counted in the perf gpu line.
bool CtxCheckOn() {
  static const bool on = std::getenv("HP2_CTX_CHECK") != nullptr;
  return on;
}
std::uint64_t g_ctxChecks = 0, g_ctxForeign = 0;
void CheckCtx(ID3D11ShaderResourceView* srv, ID3D11RenderTargetView* rtv) {
  ++g_ctxChecks;
  ID3D11PixelShader* ps = nullptr;
  ID3D11ShaderResourceView* t0 = nullptr;
  ID3D11RenderTargetView* rt = nullptr;
  g_ctx->PSGetShader(&ps, nullptr, nullptr);
  g_ctx->PSGetShaderResources(0, 1, &t0);
  g_ctx->OMGetRenderTargets(1, &rt, nullptr);
  if (ps != g_ps || (srv && t0 != srv) || rt != rtv) ++g_ctxForeign;
  Release(ps);
  Release(t0);
  Release(rt);
}

ID3D11ShaderResourceView* CopyForSampling(const Target* t) {  // a copy of the target's picture, to read while it is drawn
  const stall::StepGuard step(stall::Site::GsCopySample);
  if (!g_copyTex || g_copyW != t->w || g_copyH != t->rows) {  // (the copy matches the texture: CopyResource)
    Release(g_copySrv);
    Release(g_copyTex);
    D3D11_TEXTURE2D_DESC d = {};
    t->tex->GetDesc(&d);
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    g_dev->CreateTexture2D(&d, nullptr, &g_copyTex);
    if (g_copyTex) g_dev->CreateShaderResourceView(g_copyTex, nullptr, &g_copySrv);
    g_copyW = t->w;
    g_copyH = t->rows;
  }
  if (g_copyTex) g_ctx->CopyResource(g_copyTex, t->tex);
  return g_copySrv;
}

// ---- heavy dust at half internal resolution (ADR 0046) ------------------------------------------------------------------------
// The batch is drawn into an image at half the internal resolution per side, over a shrunk copy of the background, with its own
// alpha collecting the share of the background still visible (T); the result is laid back over the full picture:
// out = low + T * (full background - low background). Where nothing was drawn T is 1 and low equals its background, so the
// pixel is unchanged. The target's alpha is not written by such a batch.
const char kLowResHlsl[] = R"(
Texture2D<float> Depth : register(t0);
Texture2D<float4> Full : register(t1);
Texture2D<float4> Low : register(t2);
Texture2D<float4> LowBg : register(t3);
SamplerState Linear : register(s0);
float4 VS(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0, 1); }
float PSDepth(float4 pos : SV_Position) : SV_Depth {  // the sample nearest the camera (GS: a larger z is nearer)
  int2 p = int2(pos.xy) * 2;
  return max(max(Depth.Load(int3(p, 0)), Depth.Load(int3(p + int2(1, 0), 0))), max(Depth.Load(int3(p + int2(0, 1), 0)), Depth.Load(int3(p + int2(1, 1), 0))));
}
float4 PSBackground(float4 pos : SV_Position) : SV_Target {
  int2 p = int2(pos.xy) * 2;
  float3 c = Full.Load(int3(p, 0)).rgb + Full.Load(int3(p + int2(1, 0), 0)).rgb + Full.Load(int3(p + int2(0, 1), 0)).rgb + Full.Load(int3(p + int2(1, 1), 0)).rgb;
  return float4(c * 0.25, 1);
}
float4 PSComposite(float4 pos : SV_Position) : SV_Target {
  float2 size;
  Low.GetDimensions(size.x, size.y);
  float2 uv = pos.xy * 0.5 / size;
  float4 low = Low.SampleLevel(Linear, uv, 0);
  return float4(low.rgb + low.a * (Full.Load(int3(pos.xy, 0)).rgb - LowBg.SampleLevel(Linear, uv, 0).rgb), 1);
}
)";
struct LowImage {
  ID3D11Texture2D* tex = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
};
struct LowRes {
  bool tried = false, ok = false;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader *psDepth = nullptr, *psBg = nullptr, *psComposite = nullptr;
  ID3D11BlendState* blend = nullptr;
  ID3D11SamplerState* linear = nullptr;
  int w = 0, h = 0;  // the low images' size; `full` is twice that
  LowImage colour, bg, full;
  ID3D11Texture2D* depth = nullptr;
  ID3D11DepthStencilView* dsv = nullptr;
} g_low;
std::atomic<bool> g_lowResDust{false};  // SetLowResDust
constexpr u32 kRgbMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;

void ReleaseLowImage(LowImage& i) {
  Release(i.srv);
  Release(i.rtv);
  Release(i.tex);
}
void ReleaseLowRes() {  // the images (DropAll); shaders and states stay
  ReleaseLowImage(g_low.colour);
  ReleaseLowImage(g_low.bg);
  ReleaseLowImage(g_low.full);
  Release(g_low.dsv);
  Release(g_low.depth);
  g_low.w = g_low.h = 0;
}
bool MakeLowImage(LowImage& i, int w, int h) {
  D3D11_TEXTURE2D_DESC d = {};
  d.Width = static_cast<UINT>(w);
  d.Height = static_cast<UINT>(h);
  d.MipLevels = d.ArraySize = 1;
  d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  d.SampleDesc.Count = 1;
  d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  return SUCCEEDED(g_dev->CreateTexture2D(&d, nullptr, &i.tex)) && SUCCEEDED(g_dev->CreateRenderTargetView(i.tex, nullptr, &i.rtv)) &&
         SUCCEEDED(g_dev->CreateShaderResourceView(i.tex, nullptr, &i.srv));
}
// Shaders and states once, images at least w x h (low pixels). False: the batch is drawn the usual way.
bool PrepareLowRes(int w, int h) {
  if (!g_low.tried) {
    g_low.tried = true;
    ID3DBlob* err = nullptr;
    const auto blob = [&](const char* entry, const char* model) {
      ID3DBlob* out = nullptr;
      if (FAILED(shadercache::Compile(kLowResHlsl, sizeof kLowResHlsl - 1, "gs_lowres", entry, model, D3DCOMPILE_OPTIMIZATION_LEVEL3, &out, &err))) Release(out);
      Release(err);
      return out;
    };
    if (ID3DBlob* b = blob("VS", "vs_5_0")) {
      g_dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_low.vs);
      Release(b);
    }
    const auto pixel = [&](const char* entry, ID3D11PixelShader** ps) {
      if (ID3DBlob* b = blob(entry, "ps_5_0")) {
        g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, ps);
        Release(b);
      }
    };
    pixel("PSDepth", &g_low.psDepth);
    pixel("PSBackground", &g_low.psBg);
    pixel("PSComposite", &g_low.psComposite);
    D3D11_BLEND_DESC bd = {};
    D3D11_RENDER_TARGET_BLEND_DESC& rt = bd.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = D3D11_BLEND_ONE;
    rt.DestBlend = D3D11_BLEND_INV_SRC1_ALPHA;
    rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
    rt.DestBlendAlpha = D3D11_BLEND_INV_SRC1_ALPHA;  // alpha collects T
    rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    g_dev->CreateBlendState(&bd, &g_low.blend);
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    g_dev->CreateSamplerState(&sd, &g_low.linear);
    g_low.ok = g_low.vs && g_low.psDepth && g_low.psBg && g_low.psComposite && g_low.blend && g_low.linear;
    if (!g_low.ok) DiagNote("low-resolution dust: off for this session (shader or state creation failed)");
  }
  if (!g_low.ok) return false;
  if (w <= g_low.w && h <= g_low.h) return true;
  w = std::max(w, g_low.w);
  h = std::max(h, g_low.h);
  ReleaseLowRes();
  D3D11_TEXTURE2D_DESC d = {};
  d.Width = static_cast<UINT>(w);
  d.Height = static_cast<UINT>(h);
  d.MipLevels = d.ArraySize = 1;
  d.Format = DXGI_FORMAT_D32_FLOAT;
  d.SampleDesc.Count = 1;
  d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
  if (!MakeLowImage(g_low.colour, w, h) || !MakeLowImage(g_low.bg, w, h) || !MakeLowImage(g_low.full, w * 2, h * 2) ||
      FAILED(g_dev->CreateTexture2D(&d, nullptr, &g_low.depth)) || FAILED(g_dev->CreateDepthStencilView(g_low.depth, nullptr, &g_low.dsv))) {
    ReleaseLowRes();
    g_low.ok = false;  // (out of memory: not tried again)
    DiagNote("low-resolution dust: off for this session (%dx%d images not created)", w, h);
    return false;
  }
  g_low.w = w;
  g_low.h = h;
  return true;
}
// Whether the pending batch is heavy dust that may go to half resolution; `box` receives the pixels it covers.
bool LowResCandidate(const Key& k, lowres::Rect& box) {
  static const double minLayers = [] { const char* e = std::getenv("HP2_LOWRES_DUST_LAYERS"); return e ? std::atof(e) : lowres::kMinLayers; }();
  constexpr u32 kRgb = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
  if (!g_lowResDust || g_scale < lowres::kMinScale || (g_scale & 1) || k.rt->is16 || k.srvIsRt || k.fromTarget || k.depthWrite ||
      (k.writeMask & kRgb) != kRgb)
    return false;
  // (Cs - Cd) * As + Cd only: T is then the product of (1 - As)
  if (k.c.blend[0] != 1 || k.c.blend[1] != 1 || k.c.blend[3] != 0 || k.srcBlend != D3D11_BLEND_ONE || k.destBlend != D3D11_BLEND_INV_SRC1_ALPHA ||
      k.op != D3D11_BLEND_OP_ADD || k.c.misc[0] != 0 || (k.depthFunc && (!k.ds || !k.ds->srv)))
    return false;
  const float s = static_cast<float>(g_scale);
  const lowres::Rect clip = {static_cast<int>(k.scissor.left), static_cast<int>(k.scissor.top), std::min(static_cast<int>(k.scissor.right), k.rt->w * g_scale),
                             std::min(static_cast<int>(k.scissor.bottom), k.rt->rows * g_scale)};
  struct P { float x, y; };
  const lowres::Cover cover = lowres::Measure(g_verts.size(), clip, [&](std::size_t i) { return P{g_verts[i].x * s, g_verts[i].y * s}; });
  if (cover.layers <= minLayers) return false;
  if (k.failPass) {  // (a second pass for failing pixels is not reproduced)
    Note("low-resolution dust: a heavy batch with AFAIL stays at full resolution");
    return false;
  }
  box = cover.box;
  return !box.Empty();
}
// Counts later readers of the alpha a low-resolution batch did not write (same refresh).
void AlphaReadLater(const Key& k) {
  if (!k.rt || k.rt->lowresClock != g_clock + 1) return;
  const auto ad = [](u32 f) { return f == D3D11_BLEND_DEST_ALPHA || f == D3D11_BLEND_INV_DEST_ALPHA; };
  if (ad(k.srcBlend) || ad(k.destBlend)) ++g_count.lowresAlphaBlend;
  if (k.fromTarget && k.srv == k.rt->srv) ++g_count.lowresAlphaSampled;
}

void Flush() {
  if (!g_text.letters.empty()) SettleText();
  if (g_verts.empty()) return;
  const std::uint64_t lockT0 = __rdtsc();
  std::uint64_t lockT1 = 0;
  const GsLockGuard lock(lockT0, lockT1);
  perf::Add(perf::g.lockWait, lockT1 - lockT0);
  // (per batch only this one timed scope: inside it the step mark says where the thread is, without a clock read)
  const stall::Scope batchHold(stall::Site::GsBatch, stall::At{lockT1});
  if (g_gpuTimerWantOpen) {
    stall::Step(stall::Site::GsTimer);
    GpuTimerOpen();
  }
  const Key& k = g_key;
  ++g_count.batches;
  ID3D11ShaderResourceView* srv = k.srv;
  if (k.srvIsRt && k.rt) {  // the target samples itself: draw from a copy
    srv = CopyForSampling(k.rt);
    ++g_count.feedbackCopies;
    g_count.feedbackPixels += static_cast<u64>(k.rt->w) * static_cast<u64>(k.rt->rows);
  }
  D3D11_MAPPED_SUBRESOURCE m = {};
  // (decided before the vertices are uploaded: the low-resolution pass leaves out the triangles nobody can see; the rectangle and
  // the layer count come from the whole batch)
  lowres::Rect box;
  stall::Step(stall::Site::GsLowRes);
  const bool low = LowResCandidate(k, box) && PrepareLowRes((k.rt->w * g_scale + 1) / 2, (k.rt->rows * g_scale + 1) / 2);
  static const bool skipInvisible = [] { const char* e = std::getenv("HP2_LOWRES_DUST_SKIP"); return !e || std::atoi(e) != 0; }();  // (=0: A/B)
  if (low && skipInvisible && lowres::AlphaFollowsVertex(k.c.texi[0] != 0, k.c.texi[2], k.c.texi[3])) {
    const std::size_t whole = g_verts.size();
    g_verts.resize(lowres::DropInvisible(g_verts.data(), whole));
    g_count.lowresTriangles += whole / 3;
    g_count.lowresSkipped += (whole - g_verts.size()) / 3;
  }
  const std::size_t nVerts = g_verts.size();
  const std::size_t vbCapacity = g_ringVb ? kVbRingVertices : kMaxVertices;
  std::size_t vbStart = 0;
  D3D11_MAP vbMap = D3D11_MAP_WRITE_DISCARD;
  if (g_ringVb) {
    if (g_vbPos + nVerts > vbCapacity) g_vbPos = 0;
    else if (g_vbPos != 0) vbMap = D3D11_MAP_WRITE_NO_OVERWRITE;
    vbStart = g_vbPos;
  }
  stall::Step(stall::Site::GsMapVertices);
  if (FAILED(g_ctx->Map(g_vb, 0, vbMap, 0, &m))) {
    g_verts.clear();
    return;
  }
  stall::Step(stall::Site::GsCopy);
  std::memcpy(static_cast<GpuVertex*>(m.pData) + vbStart, g_verts.data(), nVerts * sizeof(GpuVertex));
  stall::Step(stall::Site::GsUnmap);
  g_ctx->Unmap(g_vb, 0);
  stall::Step(stall::Site::GsState);
  if (g_ringVb) g_vbPos += nVerts;
  ID3D11ShaderResourceView* none = nullptr;
  g_ctx->PSSetShaderResources(0, 1, &none);  // (a target is unbound as texture before being bound for drawing)
  g_ctx->OMSetRenderTargets(1, &k.rt->rtv, k.ds ? k.ds->dsv : nullptr);
  D3D11_VIEWPORT vp = {0, 0, static_cast<float>(k.rt->w * g_scale), static_cast<float>(k.rt->h * g_scale), 0, 1};
  g_ctx->RSSetViewports(1, &vp);
  g_ctx->RSSetScissorRects(1, &k.scissor);
  g_ctx->RSSetState(g_raster);
  const UINT stride = sizeof(GpuVertex), offset = 0;
  g_ctx->IASetVertexBuffers(0, 1, &g_vb, &stride, &offset);
  g_ctx->IASetInputLayout(g_layout);
  g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  g_ctx->VSSetShader(g_vs, nullptr, 0);
  g_ctx->PSSetShader(g_ps, nullptr, 0);
  const bool cbRing = g_cbRing && g_ctx1;
  UINT boundSlot = ~0u;  // slot of g_cbRing bound now (always bound anew at the start of a Flush: the presenter binds b0 too)
  if (!cbRing) {
    g_ctx->VSSetConstantBuffers(0, 1, &g_cb);
    g_ctx->PSSetConstantBuffers(0, 1, &g_cb);
  }
  if (srv) g_ctx->PSSetShaderResources(0, 1, &srv);
  if (k.palette) g_ctx->PSSetShaderResources(1, 1, &g_palSrv);
  if (k.font) {
    g_ctx->PSSetShaderResources(2, 1, &g_fontSrv[k.font - 1]);
    if (k.font <= texup::kSharpFontCount && k.c.fontc[3] != 0) g_ctx->PSSetShaderResources(3, 1, &g_even[k.font - 1].srv);
  }
  if (k.c.hd[2] < 0) BindHdSamplers(static_cast<int>(-k.c.hd[2]));  // (bound at every such batch: the presenter binds its own samplers on this context)
  auto draw = [&](const Consts& c, ID3D11BlendState* bs, ID3D11DepthStencilState* dss) {
    if (cbRing) {
      UINT slot;
      if (g_cbHaveLast && g_cbSlot > 0 && std::memcmp(&g_cbLast, &c, sizeof c) == 0) {
        slot = g_cbSlot - 1;  // the same constants as the last write: reuse that slot
      } else {
        D3D11_MAP cmap = D3D11_MAP_WRITE_NO_OVERWRITE;
        if (g_cbSlot >= kCbSlots) {
          g_cbSlot = 0;
          cmap = D3D11_MAP_WRITE_DISCARD;
        } else if (g_cbSlot == 0) {
          cmap = D3D11_MAP_WRITE_DISCARD;
        }
        D3D11_MAPPED_SUBRESOURCE cm = {};
        stall::Step(stall::Site::GsMapConstants);
        if (SUCCEEDED(g_ctx->Map(g_cbRing, 0, cmap, 0, &cm))) {
          stall::Step(stall::Site::GsCopy);
          std::memcpy(static_cast<char*>(cm.pData) + static_cast<std::size_t>(g_cbSlot) * kCbSlotBytes, &c, sizeof c);
          stall::Step(stall::Site::GsUnmap);
          g_ctx->Unmap(g_cbRing, 0);
          g_cbLast = c;
          g_cbHaveLast = true;
          slot = g_cbSlot++;
        } else {
          slot = g_cbSlot > 0 ? g_cbSlot - 1 : 0;
        }
      }
      stall::Step(stall::Site::GsState);
      if (slot != boundSlot) {
        const UINT first = slot * (kCbSlotBytes / 16), num = kCbSlotBytes / 16;
        g_ctx1->VSSetConstantBuffers1(0, 1, &g_cbRing, &first, &num);
        g_ctx1->PSSetConstantBuffers1(0, 1, &g_cbRing, &first, &num);
        boundSlot = slot;
      }
    } else {
      D3D11_MAPPED_SUBRESOURCE cm = {};
      stall::Step(stall::Site::GsMapConstants);
      if (SUCCEEDED(g_ctx->Map(g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &cm))) {
        stall::Step(stall::Site::GsCopy);
        std::memcpy(cm.pData, &c, sizeof c);
        stall::Step(stall::Site::GsUnmap);
        g_ctx->Unmap(g_cb, 0);
      }
      stall::Step(stall::Site::GsState);
    }
    g_ctx->OMSetBlendState(bs, nullptr, 0xFFFFFFFF);
    g_ctx->OMSetDepthStencilState(dss, 0);
    if (CtxCheckOn()) CheckCtx(srv, k.rt->rtv);
    stall::Step(stall::Site::GsDraw);
    g_ctx->Draw(static_cast<UINT>(nVerts), static_cast<UINT>(vbStart));
    stall::Step(stall::Site::GsState);
  };
  const bool blendOn = k.c.blend[0] != 0;
  Consts c = k.c;
  if (k.failPass) c.atest[3] = 1;  // first the passing pixels, as configured
  if (!low) {
    AlphaReadLater(k);
    NotePso(k.srcBlend, k.destBlend, k.op, k.writeMask, blendOn, k.depthFunc, k.depthWrite);
    draw(c, BlendState(k.srcBlend, k.destBlend, k.op, k.writeMask, blendOn), DepthState(k.depthFunc, k.depthWrite));
  } else {
    // the low rectangle, one pixel wider than the composite reads (bilinear)
    const D3D11_RECT half = {std::max(0L, static_cast<LONG>(box.left / 2 - 1)), std::max(0L, static_cast<LONG>(box.top / 2 - 1)),
                             std::min<LONG>(g_low.w, box.right / 2 + 1), std::min<LONG>(g_low.h, box.bottom / 2 + 1)};
    const D3D11_BOX fullBox = {static_cast<UINT>(half.left * 2), static_cast<UINT>(half.top * 2), 0,
                               static_cast<UINT>(std::min<LONG>(half.right * 2, k.rt->w * g_scale)),
                               static_cast<UINT>(std::min<LONG>(half.bottom * 2, k.rt->rows * g_scale)), 1};
    stall::Step(stall::Site::GsLowRes);
    g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
    g_ctx->CopySubresourceRegion(g_low.full.tex, 0, fullBox.left, fullBox.top, 0, k.rt->tex, 0, &fullBox);
    const D3D11_VIEWPORT lowVp = {0, 0, static_cast<float>(g_low.w), static_cast<float>(g_low.h), 0, 1};
    ID3D11ShaderResourceView* nones[4] = {};
    g_ctx->IASetInputLayout(nullptr);
    g_ctx->VSSetShader(g_low.vs, nullptr, 0);
    g_ctx->RSSetViewports(1, &lowVp);
    g_ctx->RSSetScissorRects(1, &half);
    g_ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    if (k.depthFunc) {
      g_ctx->OMSetRenderTargets(0, nullptr, g_low.dsv);
      g_ctx->OMSetDepthStencilState(DepthState(D3D11_COMPARISON_ALWAYS, true), 0);
      g_ctx->PSSetShader(g_low.psDepth, nullptr, 0);
      g_ctx->PSSetShaderResources(0, 1, &k.ds->srv);
      g_ctx->Draw(3, 0);
      g_ctx->PSSetShaderResources(0, 4, nones);
    }
    g_ctx->OMSetRenderTargets(1, &g_low.bg.rtv, nullptr);
    g_ctx->OMSetDepthStencilState(DepthState(0, false), 0);
    g_ctx->PSSetShader(g_low.psBg, nullptr, 0);
    g_ctx->PSSetShaderResources(1, 1, &g_low.full.srv);
    g_ctx->Draw(3, 0);
    g_ctx->PSSetShaderResources(0, 4, nones);
    g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
    const D3D11_BOX lowBox = {static_cast<UINT>(half.left), static_cast<UINT>(half.top), 0, static_cast<UINT>(half.right), static_cast<UINT>(half.bottom), 1};
    g_ctx->CopySubresourceRegion(g_low.colour.tex, 0, lowBox.left, lowBox.top, 0, g_low.bg.tex, 0, &lowBox);
    // the batch itself, same shader and constants, on the half grid: low pixel i stands for full pixels 2i, 2i + 1
    g_ctx->OMSetRenderTargets(1, &g_low.colour.rtv, k.depthFunc ? g_low.dsv : nullptr);
    const D3D11_VIEWPORT drawVp = {-0.25f, -0.25f, static_cast<float>(g_low.w), static_cast<float>(g_low.h), 0, 1};
    const D3D11_RECT drawScissor = {static_cast<LONG>(box.left / 2), static_cast<LONG>(box.top / 2), static_cast<LONG>(box.right / 2), static_cast<LONG>(box.bottom / 2)};
    g_ctx->RSSetViewports(1, &drawVp);
    g_ctx->RSSetScissorRects(1, &drawScissor);
    g_ctx->IASetInputLayout(g_layout);
    g_ctx->VSSetShader(g_vs, nullptr, 0);
    g_ctx->PSSetShader(g_ps, nullptr, 0);
    if (srv) g_ctx->PSSetShaderResources(0, 1, &srv);
    Consts lc = c;
    lc.target[0] = static_cast<float>(g_low.w);
    lc.target[1] = static_cast<float>(g_low.h);
    lc.target[2] = static_cast<float>(g_scale / 2);
    draw(lc, g_low.blend, DepthState(k.depthFunc, false));
    stall::Step(stall::Site::GsLowRes);
    g_ctx->PSSetShaderResources(0, 4, nones);
    // laid back over the full picture; its alpha stays
    g_ctx->OMSetRenderTargets(1, &k.rt->rtv, nullptr);
    g_ctx->RSSetViewports(1, &vp);
    const D3D11_RECT over = {box.left, box.top, box.right, box.bottom};
    g_ctx->RSSetScissorRects(1, &over);
    g_ctx->IASetInputLayout(nullptr);
    g_ctx->VSSetShader(g_low.vs, nullptr, 0);
    g_ctx->PSSetShader(g_low.psComposite, nullptr, 0);
    ID3D11ShaderResourceView* in[3] = {g_low.full.srv, g_low.colour.srv, g_low.bg.srv};
    g_ctx->PSSetShaderResources(1, 3, in);
    g_ctx->PSSetSamplers(0, 1, &g_low.linear);
    g_ctx->OMSetBlendState(BlendState(D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, kRgbMask, false), nullptr, 0xFFFFFFFF);
    g_ctx->OMSetDepthStencilState(DepthState(0, false), 0);
    g_ctx->Draw(3, 0);
    g_ctx->PSSetShaderResources(0, 4, nones);
    k.rt->lowresClock = g_clock + 1;
    ++g_count.lowresBatches;
  }
  if (k.failPass) {  // then the failing ones, with what AFAIL still lets them update
    c.atest[3] = 2;
    u32 mask = k.writeMask;
    bool zwrite = false;
    if (k.failPass == 2) { mask = 0; zwrite = k.depthWrite; }
    else if (k.failPass == 3) mask &= D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    NotePso(k.srcBlend, k.destBlend, k.op, mask, blendOn, k.depthFunc, zwrite);
    draw(c, BlendState(k.srcBlend, k.destBlend, k.op, mask, blendOn), DepthState(k.depthFunc, zwrite));
  }
  if (prof::Enabled()) {
    prof::Info pi;
    double area = 0;
    for (std::size_t i = 0; i + 2 < nVerts; i += 3) {
      const GpuVertex &a = g_verts[i], &b = g_verts[i + 1], &d = g_verts[i + 2];
      area += std::fabs(static_cast<double>(b.x - a.x) * (d.y - a.y) - static_cast<double>(d.x - a.x) * (b.y - a.y)) * 0.5;
    }
    const double scaled = area * static_cast<double>(g_scale) * static_cast<double>(g_scale);
    pi.pixels = static_cast<u64>(scaled);
    pi.prims = static_cast<u32>(nVerts / 3);
    pi.fbp = k.rt->page * 32;
    pi.fbw = k.rt->fbw;
    pi.fpsm = k.fpsm;
    pi.tme = k.tme;
    pi.tbp = static_cast<u32>(k.tex0 & 0x3FFF);
    pi.tbw = static_cast<u32>((k.tex0 >> 14) & 63);
    pi.tpsm = static_cast<u32>((k.tex0 >> 20) & 0x3F);
    pi.zte = ((k.test >> 16) & 1) != 0;
    pi.ate = (k.test & 1) != 0;
    pi.abe = blendOn;
    pi.sampledTarget = k.fromTarget;
    const double full = static_cast<double>(k.rt->w) * static_cast<double>(k.rt->h);
    pi.cat = k.fromTarget ? prof::kTexTarget : (k.primType == 6 && area >= 0.7 * full) ? prof::kFullSprite : blendOn ? prof::kAlpha : prof::kOpaque;
    prof::Mark(pi);
  }
  g_verts.clear();
}

// ADR 0043: switches a target between the two alpha encodings, converting the pixels it holds (the pending batch is drawn
// first, in the old encoding). Flush binds all the state it needs itself, so nothing has to be restored here.
void SetAlphaRange(Target* t, bool wide) {
  if (t->wideAlpha == wide || t->is16 || !t->tex) return;
  const stall::StepGuard step(stall::Site::GsAlphaRange);
  Flush();
  const GsLockGuard lock;
  ID3D11PixelShader* ps = wide ? g_alphaWidePs : g_alphaNarrowPs;
  ID3D11ShaderResourceView* copy = g_alphaVs && ps ? CopyForSampling(t) : nullptr;
  if (copy) {  // (without it only the encoding changes)
    D3D11_TEXTURE2D_DESC d = {};
    t->tex->GetDesc(&d);
    const D3D11_VIEWPORT vp = {0, 0, static_cast<float>(d.Width), static_cast<float>(d.Height), 0, 1};
    const D3D11_RECT all = {0, 0, static_cast<LONG>(d.Width), static_cast<LONG>(d.Height)};
    ID3D11ShaderResourceView* none = nullptr;
    g_ctx->PSSetShaderResources(0, 1, &none);
    g_ctx->OMSetRenderTargets(1, &t->rtv, nullptr);
    g_ctx->RSSetViewports(1, &vp);
    g_ctx->RSSetScissorRects(1, &all);
    g_ctx->RSSetState(g_raster);
    g_ctx->IASetInputLayout(nullptr);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(g_alphaVs, nullptr, 0);
    g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &copy);
    g_ctx->OMSetBlendState(BlendState(D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALPHA, false), nullptr, 0xFFFFFFFF);
    g_ctx->OMSetDepthStencilState(DepthState(0, false), 0);
    g_ctx->Draw(3, 0);
    g_ctx->PSSetShaderResources(0, 1, &none);
  }
  t->wideAlpha = wide;
  t->alphaCopied = false;
  t->lastPx.reset();  // (a cached read-back holds the old encoding; GS memory that is current already stays as it is)
  t->readClock = ~0ull;
  t->streak = 0;
  ++g_targetEpoch;  // (the key and texture memos hold the old encoding)
  ++g_count.alphaConversions;
}

// Makes `pal` (256 colours) the palette the shader reads (the pending batch, which may use the one before, is drawn first).
bool UsePalette(const std::shared_ptr<const u32[]>& pal) {
  if (g_palTex && (pal == g_palNow || (g_palNow && std::memcmp(pal.get(), g_palNow.get(), 256 * 4) == 0))) return true;
  Flush();
  const GsLockGuard lock;
  if (!g_palTex) {
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = 256;
    d.Height = d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &g_palTex)) || FAILED(g_dev->CreateShaderResourceView(g_palTex, nullptr, &g_palSrv))) {
      Release(g_palTex);
      return false;
    }
  }
  const stall::Scope paletteHold(stall::Site::GsPalette);
  g_ctx->UpdateSubresource(g_palTex, 0, nullptr, pal.get(), 256 * 4, 0);
  g_palNow = pal;
  return true;
}

// The state of a primitive as a batch key (false: nothing to draw).
bool MakeKey(const State& st, const Texture& tex, Key& k) {
  const u64 frame = st.frame, test = st.test, tex0 = st.tex0;
  const u32 fbw = static_cast<u32>((frame >> 16) & 63), fpsm = static_cast<u32>((frame >> 24) & 0x3F);
  if (fbw == 0) return false;
  const bool is16 = fpsm == 0x02 || fpsm == 0x0A;
  k.rt = GetTarget(static_cast<u32>(frame & 0x1FF), fbw, is16);
  if (!k.rt || !k.rt->rtv) return false;
  if (BustedOn() && g_bustedTargetDump.exchange(false)) {
    std::string live;
    char one[96];
    for (const Target* t : g_targets) {
      std::snprintf(one, sizeof one, " {page=%u fbw=%u rows=%d usedRows=%d scale=%d}", t->page, t->fbw, t->rows, t->usedRows, g_scale);
      live += one;
    }
    BustedLine(0, "busted-phase: live targets (%zu):%s", g_targets.size(), live.c_str());
  }
  if (k.rt->page == 352 && BustedOn()) {
    // into352: draws into page 352 (change-driven: the same tuple only counts, printed when it changes or every second)
    static std::string lastTuple;
    static unsigned long long count = 0, lastMs = 0;
    const bool tmeOn = ((st.prim >> 4) & 1) != 0;
    const bool noColor = (frame >> 32) == 0xFFFFFFFFull;
    char tup[400];
    std::snprintf(tup, sizeof tup, "fbp=%u fbw=%u psm=%02X prim=%llX tex0(tbp,tbw,psm,cbp)=(%u,%u,%02X,%u) tme=%d src_is_target=%d fbmask=%08X %s ztest=%d scissor=%llX",
                  static_cast<unsigned>(frame & 0x1FF), fbw, fpsm, static_cast<unsigned long long>(st.prim & 7), tmeOn ? static_cast<unsigned>(tex0 & 0x3FFF) : 0u,
                  tmeOn ? static_cast<unsigned>((tex0 >> 14) & 63) : 0u, tmeOn ? static_cast<unsigned>((tex0 >> 20) & 0x3F) : 0u, tmeOn ? static_cast<unsigned>((tex0 >> 37) & 0x3FFF) : 0u,
                  tmeOn ? 1 : 0, tex.target ? 1 : 0, static_cast<unsigned>(frame >> 32),
                  noColor ? "Z-only" : (!tmeOn ? "flat(clear?)" : "textured"), static_cast<int>((test >> 16) & 1), static_cast<unsigned long long>(st.scissor));
    const std::uint64_t ms = BustedMs();
    const bool changed = lastTuple != tup;
    count = changed ? 1 : count + 1;
    if (changed || ms - lastMs >= 1000) {
      BustedLine(1, "into352: tick=%llu %s count=%llu", static_cast<unsigned long long>(g_clock), tup, count);
      lastTuple = tup;
      lastMs = ms;
      if (!changed) count = 0;
    }
  }
  const bool zte = ((test >> 16) & 1) != 0;
  const u32 ztst = static_cast<u32>((test >> 17) & 3);
  const bool zmsk = ((st.zbuf >> 32) & 1) != 0;
  k.depthFunc = 0;
  k.depthWrite = false;
  k.ds = nullptr;
  if (zte && !(ztst == 1 && zmsk)) {
    k.ds = GetDepth(static_cast<u32>(st.zbuf & 0x1FF), k.rt->w, k.rt->h, k.rt->rows);
    static const u32 kFunc[4] = {D3D11_COMPARISON_NEVER, D3D11_COMPARISON_ALWAYS, D3D11_COMPARISON_GREATER_EQUAL, D3D11_COMPARISON_GREATER};
    k.depthFunc = kFunc[ztst];
    k.depthWrite = !zmsk;
  }
  Consts& c = k.c;
  c = {};
  c.target[0] = static_cast<float>(k.rt->w * g_scale);
  c.target[1] = static_cast<float>(k.rt->h * g_scale);
  c.target[2] = static_cast<float>(g_scale);
  // blending rounds down like the GS (PS's blend.x): HP2_BLEND_FLOOR=0 rounds to nearest (the old way), 2 only the right half
  static const float floorMode = [] { const char* e = std::getenv("HP2_BLEND_FLOOR"); return e ? static_cast<float>(std::atoi(e)) : 1.0f; }();
  c.target[3] = floorMode;
  // final alpha <= 3/128 counts as transparent when blending (ADR 0023); development: default/1 = off (exact GS blend),
  // 2 = cut on the right half only (to compare), 3 = cut everywhere
  static const float hazeMode = [] {
    const char* e = std::getenv("HP2_SMOKE_HAZE");
    const int v = e ? std::atoi(e) : 0;
    return v == 2 ? 2.0f : v == 3 ? 1.0f : 0.0f;
  }();
  c.texs[3] = hazeMode;
  // ADR 0043: a blend with Ad needs the normal encoding (DEST_ALPHA reads alpha / 128), unless an indexed read is in use
  // (before the sampled target's encoding is read below: it may be this one)
  if (k.rt->wideAlpha && ((st.prim >> 6) & 1) != 0 && g_clock - k.rt->indexedClock > kIndexedHold &&
      gsblend::UsesDestAlpha(gsblend::MapAlpha(true, st.alpha)))
    SetAlphaRange(k.rt, false);
  c.wide[0] = k.rt->wideAlpha ? 1 : 0;
  const bool tme = ((st.prim >> 4) & 1) != 0;
  k.srv = nullptr;
  k.srvIsRt = false;
  k.palette = false;
  k.font = 0;
  k.tme = tme;
  k.tex0 = tex0;
  k.test = test;
  k.fpsm = fpsm;
  k.primType = static_cast<u32>(st.prim & 7);
  k.fromTarget = false;
  if (tme) {
    c.texi[0] = 1;
    c.texi[1] = (st.prim >> 8) & 1;
    c.texi[2] = static_cast<u32>((tex0 >> 35) & 3);
    c.texi[3] = static_cast<u32>((tex0 >> 34) & 1);
    c.wrap[0] = static_cast<u32>(st.clamp & 3);
    c.wrap[1] = static_cast<u32>((st.clamp >> 2) & 3);
    c.wrap[2] = static_cast<u32>((st.tex1 >> 5) & 1);
    c.region[0] = static_cast<u32>((st.clamp >> 4) & 0x3FF);
    c.region[1] = static_cast<u32>((st.clamp >> 14) & 0x3FF);
    c.region[2] = static_cast<u32>((st.clamp >> 24) & 0x3FF);
    c.region[3] = static_cast<u32>((st.clamp >> 34) & 0x3FF);
    c.texs[0] = static_cast<float>(1u << ((tex0 >> 26) & 15));
    c.texs[1] = static_cast<float>(1u << ((tex0 >> 30) & 15));
    c.texs[2] = 1;
    c.blendf[1] = static_cast<float>(st.texa & 255);
    c.blendf[2] = static_cast<float>((st.texa >> 32) & 255);
    c.blendf[3] = static_cast<float>((st.texa >> 15) & 1);
    if (static const bool bustedLog = std::getenv("HP2_BUSTED_LOG") != nullptr && std::atoi(std::getenv("HP2_BUSTED_LOG")) != 0; bustedLog) {
      // HP2_BUSTED_LOG=1: the draws that sample a frame buffer / GPU-drawn memory or a screen-sized texture (what a freeze-frame
      // background like BUSTED's uses), one line per distinct (TEX0, frame, scissor, screen), 150 lines at most
      const u32 tbp = static_cast<u32>(tex0 & 0x3FFF), tbw = static_cast<u32>((tex0 >> 14) & 63), tpsm = static_cast<u32>((tex0 >> 20) & 0x3F);
      const bool screenSized = tex.w >= 256 && tex.h >= 224;
      if (tex.target || tex.noPack || screenSized) {
        static std::set<std::array<std::uint64_t, 4>> seen;
        static int lines = 0;
        if (lines < 150 && seen.insert({tex0 & ~(0x7ull << 61), st.frame, st.scissor, g_screenHash.load()}).second) {
          ++lines;
          const bool t16 = tpsm == 0x02 || tpsm == 0x0A;
          const Target* src = tbp % 32 == 0 ? FindTarget(tbp / 32, tbw, t16) : nullptr;
          const auto pe = !tex.target && tex.pix ? g_textures.find(tex.pix.get()) : g_textures.end();
          DiagNote("busted: clock %llu screen %08x tex0 tbp %u tbw %u psm %02X %ux%u tw %u th %u | draw %s target %d noPack %d tbp%%32 %u match %d (is16 %d) | fb %u/%u psm %02X scissor %llX | hd %d pending %d prim %llX tme-fst %d dthe %d",
                   static_cast<unsigned long long>(g_clock), static_cast<unsigned>(g_screenHash.load()), tbp, tbw, tpsm, tex.w, tex.h, 1u << ((tex0 >> 26) & 15), 1u << ((tex0 >> 30) & 15),
                   tex.target ? "reads-target" : "reads-memory", tex.target ? 1 : 0, tex.noPack ? 1 : 0, tbp % 32, src ? 1 : 0, src && src->is16 ? 1 : 0,
                   static_cast<unsigned>(st.frame & 0x1FF), static_cast<unsigned>((st.frame >> 16) & 63), static_cast<unsigned>((st.frame >> 24) & 0x3F),
                   static_cast<unsigned long long>(st.scissor & 0xFFFFFFFFFFFFull), c.hd[0] > 0 ? 1 : 0, pe != g_textures.end() && pe->second.pending ? 1 : 0,
                   static_cast<unsigned long long>(st.prim), static_cast<int>((st.prim >> 8) & 1), static_cast<int>(st.dthe & 1));
        }
      }
    }
    if (tex.target) {
      const u32 tbw = static_cast<u32>((tex0 >> 14) & 63), tpsm = static_cast<u32>((tex0 >> 20) & 0x3F);
      const bool t16 = tpsm == 0x02 || tpsm == 0x0A;
      Target* src = FindTarget(static_cast<u32>((tex0 & 0x3FFF) / 32), tbw, t16);
      if (!src) return false;
      k.srv = src->srv;
      k.srvIsRt = src == k.rt;
      k.fromTarget = true;
      c.wide[1] = src->wideAlpha ? 1 : 0;
      c.texs[2] = static_cast<float>(g_scale);
      c.wrap[3] = t16 ? 1 : (tpsm == 0x01 ? 2 : 0);
      if (tpsm == 0x1B) {
        if (!tex.palette || !UsePalette(tex.palette)) return false;
        k.palette = true;
        c.wrap[3] = 3;
      }
      if (test & kChannelCopy) c.wrap[3] = 4 | ((test & kChannelFromHigh) ? 1 : 0) | ((test & kChannelToHigh) ? 2 : 0);
      c.misc[3] = 1;
    } else {
      if (!tex.pix) return false;
      k.srv = GetTexture(tex, c.hd);
      if (c.hd[0] > 0 && (st.prim & 7) >= 3 && (st.prim & 7) <= 5) {  // 3D draws: TEX1.K (signed 1.7.4, bits 32..43) as mip LOD bias so roads keep their grain
        const float kb = static_cast<float>(static_cast<std::int16_t>(static_cast<std::uint16_t>(((st.tex1 >> 32) & 0xFFF) << 4)) >> 4) / 16.0f;
        // hd.x stays the integer scale (the shader's texel index k = int(hd.x) >> level); the bias travels in ink0.x (free on the HD path, glyph
        // inks are written only when hd.x == 0) and HdSample scales its footprint by 2^ink0.x (HP2 sends K >= 0: a plain clamp(k,-3,0) kept the smooth mips)
        c.ink0[0] = gpuscale::AsphaltLodBias(kb);
      }
      {  // Select Car: a car's textures arrive from the pack a few presents after the game uploads them; until then the 1x original
         // (stretched, its bands and steps visible) flashed on screen. A pending replacement holds the draw back for a bounded time.
        static const std::uint32_t kSelectCar = screenstate::Hash("Select Car");
        static const std::uint64_t maxHold = [] { const char* e = std::getenv("HP2_SELECTCAR_HOLD"); return e ? static_cast<std::uint64_t>(std::max(0, std::atoi(e))) : 40ull; }();
        const auto pt = g_textures.find(tex.pix.get());
        if (maxHold != 0 && pt != g_textures.end() && g_screenHash.load() == kSelectCar) {
          GpuTexture& pe = pt->second;
          if (pe.pending && pe.pendingSince == 0) pe.pendingSince = g_clock + 1;
          if (!pe.pending) pe.pendingSince = 0;
          // (the 3D car - triangles - is never hidden for long: an empty podium during a car change is worse than one 1x frame, so its
          // pending hold is capped and the young-original guess hold does not apply to it; 2D quads keep both)
          const unsigned primType = static_cast<unsigned>(st.prim & 7);
          const bool car3d = primType >= 3 && primType <= 5;
          if (gpuscale::HoldPendingHd(true, pe.pending, pe.hdSrv != nullptr, g_clock + 1, pe.pendingSince, car3d ? std::min<std::uint64_t>(maxHold, 6) : maxHold)) return false;
          // (the pack's request may not have been made yet: nothing pending, nothing on the GPU - the 1x original would flash)
          static const std::uint64_t youngWindow = [] { const char* e = std::getenv("HP2_SELECTCAR_YOUNG"); return e ? static_cast<std::uint64_t>(std::max(0, std::atoi(e))) : 8ull; }();
          if (youngWindow != 0 && !car3d && texpack::Active()) {
            if (pe.youngSince == 0) pe.youngSince = g_clock + 1;
            if (gpuscale::HoldYoungOriginal(true, pe.pending, pe.hdSrv != nullptr, pe.fullW ? pe.fullW : pe.w, pe.fullH ? pe.fullH : pe.h, g_clock + 1, pe.youngSince, youngWindow)) return false;
          }
        }
      }
      // The internal scale already averages scale x scale sub-pixels per output pixel along both axes, so the HD taps shrink with it
      // (8x: 2 taps, 4x: 4, 1x: 16); HP2_ANISO_FULL=1 keeps the setting as it is.
      c.hd[2] = static_cast<float>(HdTaps());
      if (c.hd[0] > 0)
        c.hd[2] = gpuscale::HdTapsForDraw(g_hdFilter, g_scale, HdTaps(), static_cast<unsigned>(st.prim & 7), c.hd[1] > 0, c.wrap[0] > 1 || c.wrap[1] > 1);
      k.frontEnd = gpuscale::AsksForQ(g_hdFilter, c.hd[2], st.zbuf);
      static const float soft = [] { const char* e = std::getenv("HP2_HUD_SOFT"); return e ? std::max(1.0f, static_cast<float>(std::atof(e))) : 3.0f; }();
      // (soft is tuned at 4x: the same share of a texel at every internal scale - a fixed 3 internal pixels left 37 % of a
      // texel blended at 8x and 19 % at 16x, the HUD's letters turning blockier the higher the quality)
      c.hd[3] = (st.scissor & kHudSharpBit) ? std::max(1.0f, soft * static_cast<float>(g_scale) / 4.0f) : 0.0f;
      if (static const bool glyphShader = std::getenv("HP2_GLYPH_SHADER") != nullptr && std::atoi(std::getenv("HP2_GLYPH_SHADER")) != 0; glyphShader && c.hd[0] > 0) {
        // opt-in A/B: a glyph with a replacement is drawn from its 1x texture through the glyph shader (hd.x = 0)
        const auto gt = g_textures.find(tex.pix.get());
        if (gt != g_textures.end() && gt->second.srv && gpuscale::UseGlyphShaderPath(gt->second.glyph && gt->second.ink[7] > 0, c.hd[3] != 0, true)) {
          k.srv = gt->second.srv;
          c.hd[0] = c.hd[1] = c.hd[2] = 0.f;
        }
      }
      if (static const bool uiTextLog = std::getenv("HP2_UI_TEXT_LOG") != nullptr; uiTextLog && FeActive()) {
        // HP2_UI_TEXT_LOG=1: one entry per unique (screen, texture hash) pair, 256 lines at most
        static int logged = 0;
        static std::set<std::pair<std::uint32_t, std::uint64_t>> seen;
        const auto gt = g_textures.find(tex.pix.get());
        static std::map<std::uint32_t, int> perScreen;
        const auto scrKey = static_cast<std::uint32_t>(g_screenHash.load());
        if (logged < 1024 && gt != g_textures.end() && perScreen[scrKey] < 64 && seen.insert({scrKey, static_cast<std::uint64_t>(gt->second.fullHash)}).second) {
          ++logged;
          ++perScreen[scrKey];
          DiagNote("ui-text: screen %08x hash %016llX %ux%u glyph %d ink %d hd %d sharp %d", static_cast<unsigned>(g_screenHash.load()), static_cast<unsigned long long>(gt->second.fullHash), tex.w, tex.h, gt->second.glyph ? 1 : 0,
                   static_cast<int>(gt->second.ink[7]), c.hd[0] > 0 ? 1 : 0, c.hd[3] != 0 ? 1 : 0);
        }
      }
      if (static const bool promptLog = std::getenv("HP2_PROMPT_LOG") != nullptr; promptLog && FeActive() && tex.w <= 64 && tex.h <= 64) {
        // HP2_PROMPT_LOG=1 (to the HP2_HUD_LOG file): discovery of the baked button prompts (Cross / Circle / L1 ...): the first draw of each
        // small front-end texture with the screen's name hash (screenstate::Hash of the "screen:" names of HP2_SCREEN_LOG), 256 lines at most
        static int logged = 0;
        static std::set<std::pair<std::uint32_t, std::uint64_t>> seen;  // per (screen, texture hash)
        const auto gt = g_textures.find(tex.pix.get());
        if (logged < 200 && gt != g_textures.end() && seen.insert({static_cast<std::uint32_t>(g_screenHash.load()), static_cast<std::uint64_t>(gt->second.fullHash)}).second) {
          ++logged;
          DiagNote("prompt-cand: hash %016llX %ux%u screen %08x glyph %d", static_cast<unsigned long long>(gt->second.fullHash), tex.w, tex.h,
                   static_cast<unsigned>(g_screenHash.load()), gt->second.glyph ? 1 : 0);
        }
      }
      if (static const int wrapLog = [] { const char* e = std::getenv("HP2_UI_WRAP_LOG"); return e ? std::max(0, std::atoi(e) == 1 ? 12 : std::atoi(e)) : 0; }(); wrapLog > 0) {
        // HP2_UI_WRAP_LOG=1 (or =N lines): per distinct texture hash, the first draw's TEX0/CLAMP, the crop and the HD image it got
        static int logged = 0;
        static std::set<std::pair<std::uint64_t, bool>> seen;  // (a hash is logged again once its replacement is on the GPU)
        const auto gt = g_textures.find(tex.pix.get());
        if (logged < wrapLog && gt != g_textures.end() && gt->second.fullHash != 0 && seen.insert({gt->second.fullHash, gt->second.hdSrv != nullptr}).second) {
          ++logged;
          const GpuTexture& ge = gt->second;
          UINT iw = 0, ih = 0, il = 0;
          int fmt = 0;
          if (ge.hdSrv) {
            ID3D11Resource* res = nullptr;
            ge.hdSrv->GetResource(&res);
            ID3D11Texture2D* t2 = nullptr;
            if (res && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t2)))) {
              D3D11_TEXTURE2D_DESC hdDesc = {};
              t2->GetDesc(&hdDesc);
              iw = hdDesc.Width;
              ih = hdDesc.Height;
              il = hdDesc.MipLevels;
              fmt = hdDesc.Format == DXGI_FORMAT_BC7_UNORM ? 1 : 0;
            }
            Release(t2);
            Release(res);
          }
          DiagNote("wrap: %llX %llX tbp %u tbw %u psm %02X tw %ux%u clamp %u%u %u-%u %u-%u 1x %ux%u crop %ux%u pad %ux%u cp %d hd %ux%u s%.0f l%u f%d p%d prim %llX",
                   static_cast<unsigned long long>(ge.fullHash), static_cast<unsigned long long>(ge.hash), static_cast<unsigned>(tex0 & 0x3FFF), static_cast<unsigned>((tex0 >> 14) & 63),
                   static_cast<unsigned>((tex0 >> 20) & 0x3F), 1u << ((tex0 >> 26) & 15), 1u << ((tex0 >> 30) & 15), static_cast<unsigned>(st.clamp & 3), static_cast<unsigned>((st.clamp >> 2) & 3),
                   static_cast<unsigned>((st.clamp >> 4) & 0x3FF), static_cast<unsigned>((st.clamp >> 14) & 0x3FF), static_cast<unsigned>((st.clamp >> 24) & 0x3FF),
                   static_cast<unsigned>((st.clamp >> 34) & 0x3FF), tex.w, tex.h, ge.w, ge.h, ge.padW, ge.padH, ge.cropKeep ? 1 : 0, iw, ih, static_cast<double>(ge.hd[0]), il, fmt,
                   ge.pending ? 1 : 0, static_cast<unsigned long long>(st.prim));
        }
      }
      {  // sharp font (reports 93, 100: these atlases only, on the text path) and sharp HUD art (107: wherever its content is drawn)
        const auto ft = g_textures.find(tex.pix.get());
        if (ft != g_textures.end() && ft->second.sharpFont != 0) {
          const int i = ft->second.sharpFont - 1;
          const int art = i - texup::kSharpFontCount;
          if (art >= 0 && !HelperReady(i)) {  // (still being built: drawn as before)
          } else if (art >= 0) {
            const ArtConsts& ac = g_artConsts[art];
            k.font = ft->second.sharpFont;
            c.fontc[0] = ac.mode;
            c.fontc[1] = ac.opaque;
            c.fontc[2] = ac.dark;
            c.fontc[3] = ac.light;
          } else if (c.hd[3] != 0) {
            const texup::SharpFont& f = texup::kSharpFonts[i];
            const int mode = (f.cellExact && FontCellOn() ? 1 : 0) | (FontCutOn() ? (f.smooth ? 6 : 2) : 0);
            if (mode != 0 && !(f.keepMenus && (st.scissor & kFontMenuBit)) && HelperReady(i)) {
              k.font = ft->second.sharpFont;
              c.fontc[0] = static_cast<float>(mode);
              c.fontc[1] = g_fontOpaque[i];
              c.fontc[2] = f.maxQuad;
              if (FontCutOn() && EvenReady(i)) c.fontc[3] = static_cast<float>(glyphs::kFontSpecs[i].samples + glyphs::kFontSpecs[i].outline / 16);
            }
          }
        }
      }
      if (c.hd[3] != 0 && c.hd[0] == 0) {  // glyph inks (text sharpness v3): the entry's classification, found by TextSharp
        const auto gt = g_textures.find(tex.pix.get());
        if (gt != g_textures.end() && gt->second.glyph && gt->second.ink[7] > 0) {
          for (int q = 0; q < 4; ++q) {
            c.ink0[q] = gt->second.ink[q];
            c.ink1[q] = gt->second.ink[4 + q];
          }
        }
      }
    }
  }
  // alpha test and what failing pixels still update (AFAIL)
  const bool ate = (test & 1) != 0;
  const u32 atst = static_cast<u32>((test >> 1) & 7), afail = static_cast<u32>((test >> 12) & 3);
  k.failPass = 0;
  if (ate && atst != 1) {
    c.atest[0] = 1;
    c.atest[1] = atst;
    c.atest[2] = static_cast<u32>((test >> 4) & 255);
    if (afail == 0) c.atest[3] = 1;                              // KEEP: failing pixels are dropped
    else if (afail == 1 && !k.depthWrite) c.atest[3] = 0;          // FB_ONLY without depth writes: every pixel writes colour
    else k.failPass = afail;                                       // a second pass for the failing pixels
  }
  // blending: ((A - B) * C >> 7) + D, A/B/D 0 Cs, 1 Cd, 2 zero; C 0 As, 1 Ad, 2 FIX
  const bool abe = ((st.prim >> 6) & 1) != 0;
  {
    const gsblend::BlendKey bk = gsblend::MapAlpha(abe, st.alpha);
    k.srcBlend = bk.srcBlend;
    k.destBlend = bk.destBlend;
    k.op = bk.op;
    if (abe && k.rt->wideAlpha) {
      // ADR 0043: DEST_ALPHA factors assume alpha / 128; a wide target stores a / 255, so while the indexed read is in use
      // (kIndexedHold) Ad is approximated as 1 (0x80 = opaque)
      const auto noAd = [](u32 f) { return f == D3D11_BLEND_DEST_ALPHA ? static_cast<u32>(D3D11_BLEND_ONE) : f == D3D11_BLEND_INV_DEST_ALPHA ? static_cast<u32>(D3D11_BLEND_ZERO) : f; };
      if (noAd(k.srcBlend) != k.srcBlend || noAd(k.destBlend) != k.destBlend) Note("wide-alpha target: Ad blend approximated as 1");
      k.srcBlend = noAd(k.srcBlend);
      k.destBlend = noAd(k.destBlend);
    }
    if (abe) {
      for (int i = 0; i < 4; ++i) c.blend[i] = bk.blend[i];
      c.blendf[0] = bk.fix;
      if (bk.misc2 >= 0) c.misc[2] = static_cast<u32>(bk.misc2);
      for (int i = 0; i < bk.approximations; ++i) { ++g_count.approximations; ++g_approxAlpha[st.alpha]; }
    }
  }
  if ((test >> 14) & 1) Note("DATE");
  if (abe && (st.pabe & 1)) Note("PABE");
  c.misc[0] = static_cast<u32>(st.fba & 1);
  c.misc[1] = is16 ? 1 : 0;
  if ((test >> 62) & 1) c.dither[3] = 1;  // SoftHalo marker (see SoftHalo)
  if (is16 && (st.dthe & 1)) {  // ordered dither (DIMX), applied by the shader on unblended 16-bit writes
    c.dither[0] = static_cast<u32>(st.dimx);
    c.dither[1] = static_cast<u32>(st.dimx >> 32);
    c.dither[2] = 1;
  }
  // frame buffer mask: whole channels only
  const u32 fbmsk = colorpack::FrameMask(fpsm, static_cast<u32>(frame >> 32));
  u32 mask = 0;
  if (is16) {
    if ((fbmsk & 0x001F) != 0x001F) mask |= D3D11_COLOR_WRITE_ENABLE_RED;
    if ((fbmsk & 0x03E0) != 0x03E0) mask |= D3D11_COLOR_WRITE_ENABLE_GREEN;
    if ((fbmsk & 0x7C00) != 0x7C00) mask |= D3D11_COLOR_WRITE_ENABLE_BLUE;
    if ((fbmsk & 0x8000) == 0) mask |= D3D11_COLOR_WRITE_ENABLE_ALPHA;
  } else {
    for (int ch = 0; ch < 4; ++ch) {
      const u32 m = (fbmsk >> (ch * 8)) & 0xFF;
      if (m != 0xFF) mask |= 1u << ch;
      if (m != 0xFF && m != 0) Note("partial FBMSK");
    }
    if (fpsm == 0x01) mask &= ~static_cast<u32>(D3D11_COLOR_WRITE_ENABLE_ALPHA);  // CT24: no alpha
  }
  k.writeMask = mask;
  const int sx0 = static_cast<int>(st.scissor & 0x7FF), sx1 = static_cast<int>((st.scissor >> 16) & 0x7FF);
  const int sy0 = static_cast<int>((st.scissor >> 32) & 0x7FF), sy1 = static_cast<int>((st.scissor >> 48) & 0x7FF);
  k.scissor = {sx0 * g_scale, sy0 * g_scale, (sx1 + 1) * g_scale, (sy1 + 1) * g_scale};
  return true;
}

GpuVertex Gv(const Vertex& v) {
  return {v.x, v.y, static_cast<float>(static_cast<double>(v.z) / 4294967296.0), v.r, v.g, v.b, v.a, v.s, v.t, v.q, v.u, v.v,
          {gpuscale::kNoLimits[0], gpuscale::kNoLimits[1], gpuscale::kNoLimits[2], gpuscale::kNoLimits[3]}};
}

// The automatic HD filter's second look at a front-end menu draw: the shader keeps it when it has no perspective (q = 1 on every
// vertex). Not inlined: Add runs for every primitive of a race, which never comes here.
__declspec(noinline) float FrontEndTaps(float taps, const GpuVertex* v, int n) {
  return gpuscale::HdTapsForFrontEnd(taps, std::all_of(v, v + n, [](const GpuVertex& p) { return p.q == 1.f; }));
}

// Bilinear sampling of a flat 2D quad (HUD letters, a mirror's render target blitted to the screen) at N x the resolution:
// the GS's edge pixels (one pixel across at 1x) sample half a pixel inside the quad's texel range, so only the texels
// around its edge enter their blend. At N x the edge pixels reach the range's very end and blend in (or, past a texture's
// last texel, repeat) the neighbouring glyph's or the buffer border's texels: a sliver. The samples stay inside the range
// shrunk by half a 1x pixel (texel units; no change at 1x; a whole pixel for render targets). `t` is one axis-aligned right triangle of the quad (a sprite's
// corners, or half of a quad drawn as two triangles); the result goes to all the `n` vertices.
void Limits(const State& st, const Texture& tex, GpuVertex* g, int n, const GpuVertex t[3]) {
  if (!((st.prim >> 4) & 1)) return;
  const bool fst = ((st.prim >> 8) & 1) != 0;
  const float tw = static_cast<float>(1u << ((st.tex0 >> 26) & 15)), th = static_cast<float>(1u << ((st.tex0 >> 30) & 15));
  float U[3], V[3];
  for (int i = 0; i < 3; ++i) {
    if (fst) {
      U[i] = t[i].u;
      V[i] = t[i].v;
    } else {
      if (t[i].q == 0 || std::fabs(t[i].q - t[0].q) > 1e-5f * std::fabs(t[0].q)) return;  // (perspective: a 3D surface)
      U[i] = t[i].s / t[i].q * tw;
      V[i] = t[i].t / t[i].q * th;
    }
  }
  int sameX = 0, sameY = 0;
  for (int i = 0; i < 3; ++i)
    for (int j = i + 1; j < 3; ++j) {
      if (std::fabs(t[i].x - t[j].x) < 1e-3f) {
        ++sameX;
        if (std::fabs(U[i] - U[j]) > 1e-3f) return;  // (u must follow x alone, v y alone)
      }
      if (std::fabs(t[i].y - t[j].y) < 1e-3f) {
        ++sameY;
        if (std::fabs(V[i] - V[j]) > 1e-3f) return;
      }
    }
  if (sameX != 1 || sameY != 1) return;  // not the right-angled half of an axis-aligned rectangle
  float x0 = std::min({t[0].x, t[1].x, t[2].x}), x1 = std::max({t[0].x, t[1].x, t[2].x});
  float y0 = std::min({t[0].y, t[1].y, t[2].y}), y1 = std::max({t[0].y, t[1].y, t[2].y});
  // The texture coordinate at the quad's low edge and its slope per pixel (signed: a mirrored quad runs backwards).
  int ix0 = 0, ix1 = 0, iy0 = 0, iy1 = 0;
  for (int i = 1; i < 3; ++i) {
    if (t[i].x < t[ix0].x) ix0 = i;
    if (t[i].x > t[ix1].x) ix1 = i;
    if (t[i].y < t[iy0].y) iy0 = i;
    if (t[i].y > t[iy1].y) iy1 = i;
  }
  // Soft outlines cut by the texture rectangle (HUD glyphs): the rectangle grows into fully transparent texels beyond its edge
  // (XY by the same amount at the quad's own scale), at every internal resolution. Alpha-blended textures only, never a render
  // target (a mirror's picture) and never into a visible texel.
  static const bool noGlyphGrow = std::getenv("HP2_NO_GLYPH_GROW") != nullptr;  // (a getenv per textured primitive cost ~2 % of the GS thread)
  if (!tex.target && tex.pix && tex.w > 0 && tex.h > 0 && ((st.prim >> 6) & 1) && !noGlyphGrow) {
    const int iw = static_cast<int>(tex.w), ih = static_cast<int>(tex.h);
    const float ua0 = U[ix0], ub0 = U[ix1], va0 = V[iy0], vb0 = V[iy1];
    const float umin = std::min(ua0, ub0), umax = std::max(ua0, ub0), vmin = std::min(va0, vb0), vmax = std::max(va0, vb0);
    const int fu = gpuscale::FirstTexel(umin), lu = gpuscale::LastTexel(umax), fv = gpuscale::FirstTexel(vmin), lv = gpuscale::LastTexel(vmax);
    if (fu >= 0 && fv >= 0 && lu < iw && lv < ih && lu >= fu && lv >= fv && (lu - fu) < 1024 && (lv - fv) < 1024) {
      auto col = [&](int x) {  // some alpha in the texel column x (rows fv..lv)? -1: outside the texture
        if (x < 0 || x >= iw) return -1;
        for (int y = fv; y <= lv; ++y)
          if (tex.pix[static_cast<std::size_t>(y) * tex.w + x] >> 24) return 1;
        return 0;
      };
      auto row = [&](int y) {
        if (y < 0 || y >= ih) return -1;
        for (int x = fu; x <= lu; ++x)
          if (tex.pix[static_cast<std::size_t>(y) * tex.w + x] >> 24) return 1;
        return 0;
      };
      // First drop slivers of a neighbouring glyph (an edge column/row with alpha, cut off from the body by an empty one), then
      // grow into empty texels beyond what is left.
      const bool wideU = lu - fu >= 3, wideV = lv - fv >= 3;
      const int sU0 = gpuscale::StrayTexels(col(fu) == 1, col(fu + 1) == 0, wideU), sU1 = gpuscale::StrayTexels(col(lu) == 1, col(lu - 1) == 0, wideU);
      const int sV0 = gpuscale::StrayTexels(row(fv) == 1, row(fv + 1) == 0, wideV), sV1 = gpuscale::StrayTexels(row(lv) == 1, row(lv - 1) == 0, wideV);
      const int gu = fu + sU0, hu = lu - sU1, gv = fv + sV0, hv = lv - sV1;
      const int eU0 = sU0 ? -sU0 : gpuscale::ExtraTexels(col(gu) == 1, col(gu - 1) == 0, col(gu - 2) == 0);
      const int eU1 = sU1 ? -sU1 : gpuscale::ExtraTexels(col(hu) == 1, col(hu + 1) == 0, col(hu + 2) == 0);
      const int eV0 = sV0 ? -sV0 : gpuscale::ExtraTexels(row(gv) == 1, row(gv - 1) == 0, row(gv - 2) == 0);
      const int eV1 = sV1 ? -sV1 : gpuscale::ExtraTexels(row(hv) == 1, row(hv + 1) == 0, row(hv + 2) == 0);
      if (eU0 || eU1 || eV0 || eV1) {
        float nx0 = x0, nx1 = x1, nua = ua0, nub = ub0, ny0 = y0, ny1 = y1, nva = va0, nvb = vb0;
        gpuscale::ExtendAxis(nx0, nx1, nua, nub, eU0, eU1);
        gpuscale::ExtendAxis(ny0, ny1, nva, nvb, eV0, eV1);
        const float ox0 = x0, ox1 = x1, oy0 = y0, oy1 = y1;
        for (int i = 0; i < n; ++i) {
          GpuVertex& v = g[i];
          float dU = 0, dV = 0;
          if (std::fabs(v.x - ox0) < 1e-3f) { v.x = nx0; dU = nua - ua0; } else if (std::fabs(v.x - ox1) < 1e-3f) { v.x = nx1; dU = nub - ub0; }
          if (std::fabs(v.y - oy0) < 1e-3f) { v.y = ny0; dV = nva - va0; } else if (std::fabs(v.y - oy1) < 1e-3f) { v.y = ny1; dV = nvb - vb0; }
          if (fst) { v.u += dU; v.v += dV; } else { v.s += dU / tw * v.q; v.t += dV / th * v.q; }
        }
        x0 = nx0; x1 = nx1; y0 = ny0; y1 = ny1;
        U[ix0] = nua; U[ix1] = nub; V[iy0] = nva; V[iy1] = nvb;
      }
    }
  }
  if (static const int uvLog = [] { const char* e = std::getenv("HP2_UI_UV_LOG"); return e ? std::atoi(e) : 0; }(); uvLog > 0 && !tex.target && tex.pix) {
    // HP2_UI_UV_LOG=N: the first N axis-aligned textured quads whose texture has a replacement: screen box (GS px), uv range (texels), sampling branch
    static int logged = 0;
    const auto gt = g_textures.find(tex.pix.get());
    if (logged < uvLog && gt != g_textures.end() && gt->second.hdSrv) {
      ++logged;
      const GpuTexture& ge = gt->second;
      const unsigned wx = static_cast<unsigned>(st.clamp & 3), wy = static_cast<unsigned>((st.clamp >> 2) & 3);
      const bool sharp = (st.scissor & kHudSharpBit) != 0;
      bool gpuSampler = gpuscale::HdTapsForDraw(g_hdFilter, g_scale, 1, static_cast<unsigned>(st.prim & 7), ge.hd[1] > 0, wx > 1 || wy > 1) < 0 &&
                        (g_hdFilter != gpuscale::kHdFilterAuto || !gpuscale::IsHudFarZ(g[0].z));
      if (gpuSampler && gpuscale::AsksForQ(g_hdFilter, -1.f, st.zbuf)) gpuSampler = FrontEndTaps(-1.f, g, n) < 0;
      const char* branch = (gpuSampler && wx <= 1 && wy <= 1) ? "HdHardware" : "HdSample";
      DiagNote("uvdraw: %llX x %.1f-%.1f y %.1f-%.1f u %.2f-%.2f v %.2f-%.2f tw %.0f th %.0f 1x %ux%u wrap %u%u glyph %d ink %d sharpbit %d branch %s fst %d scale %d",
               static_cast<unsigned long long>(ge.fullHash), static_cast<double>(x0), static_cast<double>(x1), static_cast<double>(y0), static_cast<double>(y1), static_cast<double>(std::min(U[ix0], U[ix1])),
               static_cast<double>(std::max(U[ix0], U[ix1])), static_cast<double>(std::min(V[iy0], V[iy1])), static_cast<double>(std::max(V[iy0], V[iy1])), static_cast<double>(tw), static_cast<double>(th), tex.w, tex.h,
               wx, wy, ge.glyph ? 1 : 0, static_cast<int>(ge.ink[7]), sharp ? 1 : 0, branch, fst ? 1 : 0, g_scale);
    }
  }
  if (g_scale <= 1 || !((st.tex1 >> 5) & 1)) return;
  const float su = (U[ix1] - U[ix0]) / (x1 - x0), sv = (V[iy1] - V[iy0]) / (y1 - y0);
  // Samples stay between the 1x GS's first and last edge-pixel centres (not always half a pixel inside: a fractional edge
  // puts the last centre closer to it; a fixed half pixel cut the outline of the HUD's position glyphs). A render target's
  // own border texels hold leftovers of the edge coverage of the passes that drew it (at N x a dark line along the rear-view
  // mirror's edge): one more half pixel in.
  const float inset = tex.target ? 0.5f : 0.0f;
  float lim[4];
  gpuscale::AxisLimit(x0, x1, U[ix0], su, inset, lim[0], lim[2]);
  gpuscale::AxisLimit(y0, y1, V[iy0], sv, inset, lim[1], lim[3]);
  for (int i = 0; i < n; ++i)
    for (int k = 0; k < 4; ++k) g[i].lim[k] = lim[k];
}

// The last primitive's key, for a primitive with the same state (the game draws ~30 primitives per state): MakeKey is a pure function
// of the State, the texture, the scale and anisotropy, and the targets and texture entries the epochs stand for. Not kept while the
// texture's entry still waits for its replacement (pending) or its dump (its srv can change at the next call). HP2_NO_DRAW_MEMO=1
// off; HP2_VERIFY_CACHES=1 also builds the key afresh at every hit and compares.
struct KeyMemo {
  bool valid = false;
  State st = {};
  const u32* pix = nullptr;
  std::shared_ptr<const u32[]> palette;
  u32 w = 0, h = 0;
  bool target = false;
  int scale = 0, aniso = 0;
  u64 targetEpoch = 0, texturesEpoch = 0, clock = 0;
  Key key;
  u64 serial = 0;  // names the content of `key`: counted up at each store
};
KeyMemo g_keyMemo;
primfast::BatchSerial g_batchSerial;  // what g_key is proven equal to (prim_fast.h)
primfast::Check g_keyCheck;  // HP2_PRIM_CHECK
u64 g_keyTriangles = 0;       // ... triangles among what it compared

// HP2_PRIM_CHECK: after a primitive whose key is memoised went into the batch, the batch's key against one made from scratch
// (MakeKey past the memo, the taps from these vertices). Kept or not, stored or not: the primitive is drawn with g_key.
__declspec(noinline) void CheckKey(const State& st, const Texture& tex, const GpuVertex* v, int n, float maxZ) {
  Key full;
  bool same = MakeKey(st, tex, full);
  if (same) {
    full.c.hd[2] = gpuscale::HdTapsForDepth(g_hdFilter, full.c.hd[2], maxZ);
    if (full.frontEnd) full.c.hd[2] = FrontEndTaps(full.c.hd[2], v, n);
    same = SameKey(full, g_key);
  }
  g_keyTriangles += static_cast<u64>(n / 3);
  if (g_keyCheck.Count(same))
    NoteForLog("prim-check: batch key " + std::to_string(g_keyCheck.checked) + " primitives compared (" + std::to_string(g_keyTriangles) +
               " triangles), " + std::to_string(g_keyCheck.mismatches) + " mismatches");
}

void Add(const State& st, const Texture& tex, const GpuVertex* v, int n) {
  static const bool noMemo = std::getenv("HP2_NO_DRAW_MEMO") != nullptr;
  static const bool verify = std::getenv("HP2_VERIFY_CACHES") != nullptr;
  std::optional<Key> own;  // this primitive's key, made only when the batch's key cannot be kept (a Key is ~300 bytes to set up)
  KeyMemo& m = g_keyMemo;
  const bool hit = !noMemo && m.valid && std::memcmp(&m.st, &st, sizeof st) == 0 && m.pix == tex.pix.get() && m.palette == tex.palette && m.w == tex.w && m.h == tex.h &&
                   m.target == tex.target && m.scale == g_scale && m.aniso == g_aniso.load() && m.targetEpoch == g_targetEpoch &&
                   m.texturesEpoch == g_texturesEpoch && m.clock == g_clock;
  bool memoHolds = hit;  // the memo's key is this primitive's (the taps apart)
  if (hit) {
    if (!primfast::g_on) own.emplace(m.key);  // (fast: copied below, and only when the batch's key is not it already)
    if (verify) {
      Key fresh;
      perf::Add(perf::g.verifyChecks, 1);
      if (!MakeKey(st, tex, fresh) || !SameKey(fresh, m.key)) perf::Add(perf::g.verifyMismatches, 1);
    }
  } else {
    m.valid = false;
    Key& k = own.emplace();
    if (!MakeKey(st, tex, k)) return;
    if (!noMemo) {
      bool settled = true;
      if (((st.prim >> 4) & 1) && !tex.target) {
        const auto it = g_textures.find(tex.pix.get());
        settled = it != g_textures.end() && !it->second.pending && !it->second.dumpWait;
      }
      if (settled) {
        m.valid = true;
        m.st = st;
        m.pix = tex.pix.get();
        m.palette = tex.palette;
        m.w = tex.w;
        m.h = tex.h;
        m.target = tex.target;
        m.scale = g_scale;
        m.aniso = g_aniso.load();
        m.targetEpoch = g_targetEpoch;
        m.texturesEpoch = g_texturesEpoch;
        m.clock = g_clock;
        m.key = k;
        ++m.serial;
        memoHolds = true;
      }
    }
  }
  float maxY = 0;  // rows the primitive reaches (inside the scissor): the GS memory the target now stands for
  float maxZ = 0;
  for (int i = 0; i < n; ++i) maxY = std::max(maxY, v[i].y), maxZ = std::max(maxZ, v[i].z);
  const Key& base = hit ? m.key : *own;  // (the taps are by the vertices, so not part of the memoised key)
  float taps = gpuscale::HdTapsForDepth(g_hdFilter, base.c.hd[2], maxZ);
  if (base.frontEnd) [[unlikely]] taps = FrontEndTaps(taps, v, n);
  // Kept: the open batch's key is this primitive's already (prim_fast.h), so it is neither copied nor compared.
  const bool kept = primfast::g_on && g_batchSerial.Keeps(hit, !g_verts.empty(), m.serial, taps, g_key.c.hd[2]);
  if (!kept) {
    if (hit && primfast::g_on) own.emplace(m.key);
    own->c.hd[2] = taps;
  }
  const Key& use = kept ? g_key : *own;  // (equal in every field read below)
  const int rows = std::min(static_cast<int>(maxY) + 1, static_cast<int>(use.scissor.bottom / g_scale));
  // (rows below the texture: a taller one first; GrowTarget / GrowDepth draw the pending batch before they swap textures)
  Target* const rt = use.rt;
  Depth* const ds = use.ds;
  if (rows > rt->rows) GrowTarget(rt, rows);
  if (ds && ds->rows < std::min(rt->rows, ds->h)) GrowDepth(ds, rt->rows);
  g_batchSerial.Join(
      g_key, own, kept, memoHolds, m.serial, [] { return !g_verts.empty(); }, [](const Key& a) { return !SameKey(a, g_key); },
      [n] { return g_verts.size() + static_cast<std::size_t>(n) > kMaxVertices; },
      [](const Key&) { Flush(); },  // (the argument: the primitive's key, for a Flush that takes the next one; never &*own, empty while kept)
      [&] {  // (drawn just above: stored again, as the full way does)
        own.emplace(m.key);
        own->c.hd[2] = taps;
      });
  if (const int used = std::min(rows, rt->h); used > rt->usedRows) {  // (CoversPages answers change with it)
    rt->usedRows = used;
    ++g_targetEpoch;
  }
  ++rt->drawSerial;
  rt->lastDraw = g_drawSerial + 1;
  rt->lastUsed = g_clock;  // (a memoised key skips FindTarget, but only within the refresh that looked it up)
  ++g_drawSerial;
  if (g_maskOn) {  // HUD and text boxes where they are drawn, inside the primitive's scissor (the minimap clips huge geometry)
    g_masks.Drawn(use.rt);
    if (st.scissor & hudmask::kBit) {
      float x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
      for (int i = 1; i < n; ++i) x0 = std::min(x0, v[i].x), x1 = std::max(x1, v[i].x), y0 = std::min(y0, v[i].y), y1 = std::max(y1, v[i].y);
      const float s = static_cast<float>(g_scale);
      hudmask::Mark(g_masks.For(use.rt), std::max(x0, static_cast<float>(use.scissor.left) / s), std::max(y0, static_cast<float>(use.scissor.top) / s),
                    std::min(x1, static_cast<float>(use.scissor.right) / s), std::min(y1, static_cast<float>(use.scissor.bottom) / s));
    }
  }
  g_verts.insert(g_verts.end(), v, v + n);
  ++g_count.prims;
  if (primfast::Checking() && memoHolds) CheckKey(st, tex, v, n, maxZ);
}

}  // namespace

void Note(const char* what) { ++g_notes[what]; }

std::uint64_t TargetEpoch() { return g_targetEpoch; }

void DropAll() {  // every target and depth buffer (a new internal resolution, or the software GS takes over)
  std::lock_guard<std::recursive_mutex> lock(gfx::Lock());
  ++g_targetEpoch;
  for (Target* t : g_targets) {
    if (t->page == 352 || t->page == 0) BustedLine(1, "target-life: drop page=%u fbw=%u reason=DropAll (scale change / software GS)", t->page, t->fbw);
    Release(t->srv);
    Release(t->rtv);
    Release(t->tex);
    delete t;
  }
  g_targets.clear();
  for (Depth* z : g_depthBuffers) {
    Release(z->dsv);
    Release(z->tex);
    Release(z->srv);
    delete z;
  }
  g_depthBuffers.clear();
  Release(g_copySrv);
  Release(g_copyTex);
  g_copyW = g_copyH = 0;
  ReleaseLowRes();
}

u32 PageCount(const Target* t) {  // GS pages it stands for, from t->page on
  const int pageRows = t->is16 ? 64 : 32;  // (CT32 pages are 64x32 pixels, CT16 64x64)
  return t->fbw * static_cast<u32>((t->usedRows + pageRows - 1) / pageRows);
}
bool Overlap(const Target* t, u32 page, u32 count) { return page < t->page + PageCount(t) && t->page < page + count; }
bool CoversPage(const Target* t, u32 page) { return Overlap(t, page, 1); }
bool Covers(const Target* t, const std::vector<std::uint16_t>& pages) {
  const u32 count = PageCount(t);
  for (std::uint16_t p : pages)
    if (p >= t->page && p < t->page + count) return true;
  return false;
}
std::string CoversDesc(std::uint16_t page) {  // log only: "page/fbw ..." of every target Covers() accepts for this page
  std::string s;
  const std::vector<std::uint16_t> one{page};
  for (const Target* t : g_targets)
    if (Covers(t, one)) s += (s.empty() ? "" : " ") + std::to_string(t->page) + "/" + std::to_string(t->fbw);
  return s;
}
bool CoversPages(const std::vector<std::uint16_t>& pages) {
  for (const Target* t : g_targets)
    if (Covers(t, pages)) return true;
  return false;
}
unsigned MemoryWritten(const std::vector<std::uint16_t>& pages) {
  bool flushed = false;
  unsigned dropped = 0;
  for (auto it = g_targets.begin(); it != g_targets.end();) {
    Target* t = *it;
    if (!Covers(t, pages)) {
      ++it;
      continue;
    }
    if (!flushed) {  // (a pending batch may draw into it)
      Flush();
      flushed = true;
    }
    const GsLockGuard lock;
    if (t->page == 352 || t->page == 0) {
      unsigned lo = 0xFFFFu, hi = 0, hit = 0;
      for (std::uint16_t p : pages) {
        lo = std::min<unsigned>(lo, p);
        hi = std::max<unsigned>(hi, p);
        hit += (p >= t->page && p < t->page + t->fbw * static_cast<u32>((t->usedRows + (t->is16 ? 63 : 31)) / (t->is16 ? 64 : 32)));
      }
      BustedLine(1, "target-life: drop page=%u fbw=%u reason=targets dropped by uploads (upload pages %u..%u, %zu pages, %u inside target)", t->page, t->fbw, lo, hi,
                 pages.size(), hit);
    }
    Release(t->srv);
    Release(t->rtv);
    Release(t->tex);
    delete t;
    it = g_targets.erase(it);
    ++g_targetEpoch;
    ++g_count.targetsDropped;
    ++dropped;
  }
  return dropped;
}

bool Enabled() {
  if (!g_active) return false;
  if (!g_tried) g_ok = Init();
  return g_ok;
}

void SetActive(bool on) {
  if (on == g_active) return;
  if (!on) {  // back to the software GS: its own memory is the truth again (targets are redrawn when the GPU comes back)
    Flush();
    DropAll();
    g_hold.Cancel();  // (the software GS shows its own picture)
    g_pictureShown = false;
  }
  g_active = on;
}

void SetScale(int n) {
  n = std::clamp(n, 1, gpuscale::kScales[gpuscale::kScaleCount - 1]);
  if (n != g_wanted) {  // a new choice: tried in full again
    g_wanted = n;
    g_cap = 1 << 20;
  }
  n = std::min(n, g_cap);
  if (n == g_scale) return;
  Flush();
  DropForScale();  // (targets are recreated at the new size; the game redraws them in the next frames)
  g_scale = n;
}

void StepDown(const char* why) {
  if (g_scale <= 1) return;
  LowerScale(gpuscale::Lower(g_scale), why);
}
// One level up after an auto-resolution step down: the next scale of kScales, never above the one the user asked for.
void StepUp(const char* why) {
  if (g_scale >= g_wanted) return;
  int up = g_wanted;
  for (int s : gpuscale::kScales)
    if (s > g_scale) {
      up = std::min(s, g_wanted);
      break;
    }
  char line[200];
  std::snprintf(line, sizeof line, "gpu: %dx %s, back up to %dx", g_scale, why, up);
  AddScaleNote(line);
  Flush();
  DropForScale();
  g_scale = up;
  g_cap = up >= g_wanted ? 1 << 20 : up;
}
int Scale() { return g_scale; }

void SetHudEdges(bool on) { g_hudEdges = on; }
void SetSharpenMask(bool on) {
  if (on == g_maskOn) return;
  g_maskOn = on;
  g_masks.Reset();
  g_maskFrames = 0;
}
void SetLowResDust(bool on) { g_lowResDust = on; }
void SetAnisotropy(int taps) { g_aniso = std::clamp(taps, 1, 16); }
void SetHdFilter(int filter) {
  if (filter == g_hdFilter) return;
  Flush();
  g_hdFilter = filter;
  ++g_texturesEpoch;  // (the batch-key memo knows the hd sign through this epoch)
}
void SetLetterboxWide(bool on) { g_letterboxWide = on; }
void SetGuestRam(const std::uint8_t* ram, std::size_t bytes) {
  g_guestRamBytes.store(bytes);
  g_guestRam.store(ram);
}

void SetScreenName(const char* name) {
  g_screenPause = screenstate::IsPause(name);
  g_screenAfterRace = screenstate::IsAfterRace(name);
  const std::uint32_t before = g_screenHash.load();
  g_screenHash = screenstate::Hash(name);
  if (BustedOn() && g_screenHash.load() != before) {
    BustedLine(0, "busted-phase: screenHash %08x -> %08x name '%s'", static_cast<unsigned>(before), static_cast<unsigned>(g_screenHash.load()), name ? name : "");
    g_bustedVerboseUntil = g_clock + 600;  // verbose (dedupe only) for the next 600 ticks
    g_bustedTargetDump = true;             // the GS thread logs the live targets at its next draw
    g_bustedPpmForce = 3;                  // and dumps page 0 and 352 once
  }
}
std::uint32_t ScreenHash() { return g_screenHash.load(); }

namespace {
// The race HUD at the screen's edges (ADR 0021): the flat, depth-mask quads of the squeezed HUD band (the HUD does not write
// depth, the 3D world does) move out by gpuscale::HudEdgeShift, only in a race. A race is told by the 3D world: depth-writing
// primitives of the 512-column frame that reach beyond the squeezed band (the front end is squeezed into it) in the last
// half second.
bool RaceFrame(const State& st, const Texture& tex, float xa, float xb) {
  using Clock = std::chrono::steady_clock;
  static Clock::time_point start = Clock::now();
  static int cur = 0, prev = 0, mirror = 0, prevMirror = 0, dim = 0, prevDim = 0;
  const auto now = Clock::now();
  if (now - start > std::chrono::milliseconds(250)) {
    prev = cur;
    prevMirror = mirror;
    prevDim = dim;
    cur = mirror = dim = 0;
    start = now;
  }
  // The pause menu dims the band with a quad over all of it (no race HUD element is that wide) and keeps the 3D picture.
  if (((st.zbuf >> 32) & 1) && !tex.target && xa <= 70.f && xb >= 442.f) ++dim;
  // The rear-view mirror (a render target blitted in the middle of the squeezed band) is only on screen with the race HUD:
  // the pause menu, which keeps the 3D picture, hides it.
  if (tex.target && ((st.zbuf >> 32) & 1) && xa > 150.f && xb < 360.f) ++mirror;
  // (the front end's 3D backdrop is clipped to the squeezed band: its scissor starts at column 64, a race's at 0)
  if (!((st.zbuf >> 32) & 1) && ((st.test >> 16) & 1) && ((st.test >> 17) & 3) == 2 && ((st.prim >> 4) & 1) && (st.scissor & 0x7FF) < 8 &&
      (xa < 62.f || xb > 450.f))
    ++cur;
  // (a race frame without the 3D signal for a moment, e.g. the sun filling the view, keeps the HUD where it is for 0.6 s:
  // the HUD never jumps back to the squeezed band and out again)
  static Clock::time_point lastRace = start - std::chrono::hours(1);
  if ((cur >= 20 || prev >= 20) && (mirror > 0 || prevMirror > 0)) lastRace = now;
  return now - lastRace < std::chrono::milliseconds(600) && dim == 0 && prevDim == 0;
}

// The game's own letterbox (pre-race camera, countdown): black 64x64-texture quads over the top 84 and bottom 84 rows of the
// squeezed 4:3 band (x 64..467) plus an 8-row edge strip at each, all at the far end of the depth range with the depth mask on.
// In a 16:9 picture they are drawn out to both screen edges (full-width cinematic bars; ADR 0021 addendum): the quad's
// squeezed-band edges move to the frame's, and its scissor with them.
bool Letterbox(const State& st, const Texture& tex, const GpuVertex* g, int n) {
  if (!g_letterboxWide || tex.target || !((st.zbuf >> 32) & 1) || ((st.frame >> 16) & 63) != 8) return false;
  float xa = g[0].x, xb = xa, ya = g[0].y, yb = ya;
  for (int i = 0; i < n; ++i) {
    if (g[i].z < 0.99f) return false;
    xa = std::min(xa, g[i].x);
    xb = std::max(xb, g[i].x);
    ya = std::min(ya, g[i].y);
    yb = std::max(yb, g[i].y);
  }
  if (xa > 66.f || xb < 440.f || xb > 470.f) return false;  // (the squeezed band's width)
  const bool top = ya <= 1.f && yb >= 76.f && yb <= 90.f;
  const bool bottom = ya >= 358.f && ya <= 372.f && yb >= 440.f && yb <= 449.f;
  const bool strip = yb - ya <= 9.f && ((ya >= 74.f && yb <= 90.f) || (ya >= 358.f && yb <= 372.f));
  return top || bottom || strip;
}

void ExtendToEdges(State& st, GpuVertex* g, int n, bool tileU = false) {  // (the scissor x range becomes the whole 512-column frame)
  if (tileU && ((st.prim >> 4) & 1) && n > 0) {
    // the quad takes more of its texture (repeat) instead of stretching it: the texels keep their width (Select Car's grid bar)
    const bool fst = ((st.prim >> 8) & 1) != 0;
    int lo = 0, hi = 0;
    for (int i = 1; i < n; ++i) { if (g[i].x < g[lo].x) lo = i; if (g[i].x > g[hi].x) hi = i; }
    const float x0 = g[lo].x, x1 = g[hi].x;
    const float nx0 = gpuscale::ExtendLeft(x0, 512.f), nx1 = gpuscale::ExtendRight(x1, 512.f);
    if (x1 - x0 > 0.01f && (nx0 != x0 || nx1 != x1)) {
      const float ratio = (nx1 - nx0) / (x1 - x0);
      const int a = (nx0 != x0 && nx1 == x1) ? hi : lo;  // (the edge that stays put holds its texture coordinate)
      const float anchor = fst ? g[a].u : g[a].s;
      for (int i = 0; i < n; ++i) {
        if (fst) g[i].u = gpuscale::ScaleU(g[i].u, anchor, ratio);
        else g[i].s = gpuscale::ScaleU(g[i].s, anchor, ratio);
      }
      st.clamp &= ~3ull;  // (WMS = REPEAT)
    }
  }
  for (int i = 0; i < n; ++i) g[i].x =g[i].x <= 70.f ? gpuscale::ExtendLeft(g[i].x, 512.f) : gpuscale::ExtendRight(g[i].x, 512.f);
  st.scissor = (st.scissor & ~0x07FF07FFull) | (511ull << 16);
}

// Menu screens (pause, Starting Grid, ...) draw a full-height panel over the squeezed band; the race HUD never does. While one
// was drawn in the last few presents, nothing is moved to the edges: the menus' text sits in the band, as the game laid it out.
// Strings of centred text in a race (HudRuns*) are told from the previous frame's primitives.
std::uint64_t g_menuPanelClock = 0;  // (in drawn frames: g_frames)
std::uint64_t g_frames = 0;       // presents that followed some drawing
int g_primsNow = 0;               // primitives since the last present
std::vector<gpuscale::HudBox> g_hudBoxes;
gpuscale::RadarSpan g_radarCur[16], g_radarPrev[16];  // own-scissor element spans (the radar's pieces move as one group)
int g_radarCurN = 0, g_radarPrevN = 0;
gpuscale::KeptRunSet g_keptRuns;  // (remembered 30 frames: a string whose width changes keeps its decision)
gpuscale::StringPieces g_stringBoxes;  // glyph-like textured HUD pieces of this frame, before any shift
gpuscale::StringRunSet g_strings;  // the race HUD's strings: one shift each, kept while the string grows
gpuscale::KeptRunSet g_movedRuns[2];  // runs whose box moves: [0] left (-64), [1] right (+64); remembered 30 frames
std::vector<gpuscale::HudBox> g_uiBoxes, g_uiGroupBoxes;  // menu elements of this frame; the corner groups found in the last one
std::vector<std::uint8_t> g_uiUnplaced;  // one per g_uiBoxes: a depth-masked 2D piece no rule has moved (gpuscale::UiGroupShowsUnplaced)
std::uint32_t g_uiPage = 0;              // the frame page those pieces were drawn to
gpuscale::UiHold g_uiHold;               // a frame with a corner piece at its 4:3 place is not shown; HP2_UI_NOHOLD=1 turns it off
std::vector<int> g_uiGroupDir;
std::vector<std::uint64_t> g_uiGroupSeen;  // the drawn frame each corner group was last found in (kept 8 frames: the game draws some elements every other frame)
// A corner panel lifted clear of the elements it covers (gpuscale::UiPanelLift: the main menu's now-playing banner over the Help
// prompt): its box (band coordinates), the lift in rows, the drawn frame it was last found in, and the frame it is active in
// (everything drawn inside its box after it, in that frame, is lifted with it). HP2_UI_NOLIFT=1 turns it off.
gpuscale::HudBox g_uiLiftBox = {0.f, 0.f, 0.f, 0.f};
float g_uiLiftDy = 0.f;
std::uint64_t g_uiLiftSeen = 0, g_uiLiftFrame = ~0ull;
std::FILE* HudLogFile();
int g_feCur = 0, g_fePrev = 0;  // front-end quads (scissor from the band, not at the far end of depth) of this / the last frame
std::uint64_t g_feSeen = 0;      // the drawn frame that last had 10 or more
bool FeActive();
std::atomic<bool> g_feShown{false};
bool g_feBgPhase = true;  // no other primitive was drawn before this frame's background layers: later full-height layers are not mirrored
std::uint64_t g_gridSeen = 0; // the drawn frame the front end's blueprint grid was last drawn out to the frame's edges
std::atomic<bool> g_gridShown{false};
// The arrest camera (ADR 0047): the frame's picture is a target's alpha drawn through a palette. It has text and a scan line layer over
// the band, but it is neither the race HUD nor a menu: the layer fills the frame, the text keeps the game's places (placed glyph by
// glyph, "S" went to the left edge, away from "eptember").
u64 g_recodedClock = 0;  // g_clock + 1 of the last such picture
bool RecodedFrame() { return g_recodedClock != 0 && g_clock + 1 - g_recodedClock <= 1; }  // (one refresh may start between the picture and its text)
bool UiFrameNow() {  // a menu screen: a band panel was drawn in the last presents (pause, its pages, Starting Grid), or a front-end screen is up
  return g_screenPause || g_screenAfterRace || (!RecodedFrame() && ((g_menuPanelClock != 0 && g_frames <= g_menuPanelClock + 3) || FeActive()));  // (the game's own pause screen is authoritative)
}
bool FeActive() { return g_feCur >= 10 || (g_feSeen != 0 && g_frames <= g_feSeen + 3); }
// Mouse control of the game's menus (mouse_nav.h): the text glyphs of a menu frame (small textured sprites in the front end's
// band), with the positions they are drawn at and their vertex colours, handed to mousenav at the end of the frame.
std::vector<mousenav::Glyph> g_navGlyphs;
int g_navFeCur = 0;              // front-end quads of this frame (as g_feCur, but counted whatever the picture's shape)
std::uint64_t g_navFeSeen = 0;   // the drawn frame that last had 10 or more

// (`st` is the primitive's own state, `g` its vertices where they are drawn: after the 16:9 placement)
void NavCapture(const State& st, const Texture& tex, const GpuVertex* g, int n) {
  if (!mousenav::CaptureWanted()) return;
  if (mousenav::LogDetail() && g_frames % 90 == 0) {  // development: every primitive in a band of the picture, why it is (not) taken
    static int shown = 0;
    float ya = g[0].y, yb = ya, xa = g[0].x, xb = xa;
    for (int i = 1; i < n; ++i) { ya = std::min(ya, g[i].y); yb = std::max(yb, g[i].y); xa = std::min(xa, g[i].x); xb = std::max(xb, g[i].x); }
    if (ya >= 160.f && yb <= 215.f && xa < 330.f && shown++ < 120)
      mousenav::Logf("prim: frame %llu n %d tme %d target %d fbw %d sx0 %d box %.0f..%.0f %.0f..%.0f z %.3f rgb %.0f,%.0f,%.0f", static_cast<unsigned long long>(g_frames), n,
                     static_cast<int>((st.prim >> 4) & 1), tex.target ? 1 : 0, static_cast<int>((st.frame >> 16) & 63), static_cast<int>(st.scissor & 0x7FF), xa, xb, ya, yb,
                     g[0].z, g[0].r, g[0].g, g[0].b);
  }
  if (tex.target || !((st.prim >> 4) & 1) || ((st.frame >> 16) & 63) != 8) return;
  float xa = g[0].x, xb = g[0].x, ya = g[0].y, yb = g[0].y, zlo = g[0].z, r = 0.f, gr = 0.f, b = 0.f;
  for (int i = 0; i < n; ++i) {
    xa = std::min(xa, g[i].x); xb = std::max(xb, g[i].x);
    ya = std::min(ya, g[i].y); yb = std::max(yb, g[i].y);
    zlo = std::min(zlo, g[i].z);
    r += g[i].r; gr += g[i].g; b += g[i].b;
  }
  const std::uint64_t sx0 = st.scissor & 0x7FF;
  if (zlo < 0.99f && sx0 >= 62 && sx0 <= 66 && xb - xa >= 8.f) ++g_navFeCur;
  const float w = xb - xa, h = yb - ya, k = 1.f / static_cast<float>(n);
  if (sx0 > 66 || w < 2.f || h < 6.f || w > mousenav::kMaxGlyph || h > mousenav::kMaxGlyph || g_navGlyphs.size() >= static_cast<std::size_t>(mousenav::kMaxGlyphs)) return;
  g_navGlyphs.push_back({xa, xb, ya, yb, r * k, gr * k, b * k});
}

#ifdef HP2_AUTOPILOT
int g_selcarMoved = 0;  // primitives SelectCarWide placed since the last drawn frame
// HP2_SCREEN_FRAMES=1: the 2D quads of this frame and of the last one, by their place as the game drew them and their texture:
// how many of a frame's quads the frame before also had tells an old screen drawn once more from a new screen's first frame
std::set<std::uint64_t> g_shapesNow, g_shapesLast;
int g_shapes = 0, g_shapesAgain = 0;
void NoteShape(const Texture& tex, const GpuVertex* g, int n) {
  static const bool on = std::getenv("HP2_SCREEN_FRAMES") != nullptr;
  if (!on) return;
  float xa = g[0].x, xb = xa, ya = g[0].y, yb = ya;
  for (int i = 1; i < n; ++i) {
    xa = std::min(xa, g[i].x); xb = std::max(xb, g[i].x);
    ya = std::min(ya, g[i].y); yb = std::max(yb, g[i].y);
  }
  std::uint64_t key = 14695981039346656037ull;
  for (const std::uint64_t part : {static_cast<std::uint64_t>(static_cast<std::int64_t>(xa)), static_cast<std::uint64_t>(static_cast<std::int64_t>(xb)),
                                   static_cast<std::uint64_t>(static_cast<std::int64_t>(ya)), static_cast<std::uint64_t>(static_cast<std::int64_t>(yb)),
                                   static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(tex.pix.get()))})
    key = (key ^ part) * 1099511628211ull;
  ++g_shapes;
  g_shapesAgain += static_cast<int>(g_shapesLast.count(key));
  g_shapesNow.insert(key);
}
// (autotest builds: the two drawn frames before a screen change, the first one of the new screen and the two after it: a frame
// laid out under another screen's name shows in its counts - report 101)
void NoteScreenPresent(bool changed, int boxes) {
  struct Frame { std::uint64_t frame; std::uint32_t screen; int changed, boxes, selcar, shapes, again; };
  static Frame before[2] = {};
  static int after = 0, noted = 0;
  const Frame now = {g_frames, g_screenHash.load(), changed ? 1 : 0, boxes, g_selcarMoved, g_shapes, g_shapesAgain};
  g_selcarMoved = g_shapes = g_shapesAgain = 0;
  g_shapesLast.swap(g_shapesNow);
  g_shapesNow.clear();
  const auto note = [](const Frame& f) {
    if (noted >= 300) return;
    ++noted;
    DiagNote("screen-present: frame %llu screen %08x changed %d boxes %d selcar %d shapes %d again %d", static_cast<unsigned long long>(f.frame), static_cast<unsigned>(f.screen), f.changed, f.boxes, f.selcar, f.shapes, f.again);
  };
  if (changed) {
    note(before[0]);
    note(before[1]);
    after = 3;
  }
  if (after > 0) {
    --after;
    note(now);
  }
  before[0] = before[1];
  before[1] = now;
}
#endif

void NavFrameEnd() {
  if (!mousenav::CaptureWanted()) {
    g_navGlyphs.clear();
    g_navFeCur = 0;
    return;
  }
  if (g_navFeCur >= 10) g_navFeSeen = g_frames;
  const bool menu = g_screenHash != 0 && (g_screenPause || g_navFeCur >= 10 || (g_navFeSeen != 0 && g_frames <= g_navFeSeen + 3));
  mousenav::Layout layout;
  // (the game draws some frames without any text, e.g. every other one at 30 fps: those leave the last layout standing; it goes
  // stale by itself when the frames stop having text)
  if (menu && !g_navGlyphs.empty()) {
    mousenav::BuildLayout(g_navGlyphs.data(), static_cast<int>(g_navGlyphs.size()), layout);
    mousenav::Publish(layout, g_frames, true);
  } else if (!menu) {
    mousenav::Publish(layout, g_frames, false);
  }
  g_navGlyphs.clear();
  g_navFeCur = 0;
}

void HudFrameEnd() {
  if (g_primsNow == 0) return;  // a present without drawing (the display refreshed): nothing of the screen changes
  g_primsNow = 0;
  ++g_frames;
  g_helperOn.FrameEnd();
  g_evenOn.FrameEnd();
  NavFrameEnd();
  g_feBgPhase = true;
  [[maybe_unused]] bool screenChanged = false;  // (first seen by this present)
  {  // the game changed screen: nothing of the old one (corner groups, menu clocks, front-end memory) may place the new one's elements
    static std::uint32_t lastScreen = 0;
    static bool lastPause = false;
    const std::uint32_t now = g_screenHash;
    if (now != lastScreen) {
      screenChanged = true;
      lastScreen = now;
      const bool pause = g_screenPause;
      if (!(pause && lastPause)) {  // (the pause menu's pages share its logo and prompts: their groups carry over)
        g_uiGroupBoxes.clear();
        g_uiGroupDir.clear();
        g_uiGroupSeen.clear();
      }
      lastPause = pause;
      g_menuPanelClock = 0;
      g_feSeen = 0;
      // (g_gridSeen stays: the grid the front end drew out to its edges keeps covering them through a page change, ADR 0019)
    }
  }
  {
    gpuscale::HudBox gb[24];
    int gd[24];
    const int k = gpuscale::UiCornerGroups(g_uiBoxes.data(), static_cast<int>(g_uiBoxes.size()), gb, gd, 24, 512.f, gpuscale::kFrameH);
    for (int i = 0; i < k; ++i) {
      bool merged = false;
      for (std::size_t j = 0; j < g_uiGroupBoxes.size() && !merged; ++j)
        if (g_uiGroupDir[j] == gd[i] && gpuscale::RunsJoin(g_uiGroupBoxes[j], gb[i])) {
          g_uiGroupBoxes[j] = gpuscale::RunUnion(g_uiGroupBoxes[j], gb[i]);  // (a frame with half the pieces must not shrink it)
          g_uiGroupSeen[j] = g_frames;
          merged = true;
        }
      if (!merged) {
        g_uiGroupBoxes.push_back(gb[i]);
        g_uiGroupDir.push_back(gd[i]);
        g_uiGroupSeen.push_back(g_frames);
#ifdef HP2_AUTOPILOT
        // (autotest builds: which corner group appears, on which screen, from how many pieces; not through HP2_HUD_LOG, whose cost
        // moves the frame boundaries it is meant to show - report 87)
        if (static int noted = 0; noted < 200) {
          ++noted;
          DiagNote("uigroup-new: frame %llu screen %08x changed %d x %.1f..%.1f rows %.1f..%.1f dir %d boxes %d", static_cast<unsigned long long>(g_frames), static_cast<unsigned>(g_screenHash.load()),
                   screenChanged ? 1 : 0, gb[i].x0, gb[i].x1, gb[i].y0, gb[i].y1, gd[i], static_cast<int>(g_uiBoxes.size()));
        }
#endif
      }
    }
    for (std::size_t j = g_uiGroupBoxes.size(); j-- > 0;)
      if (g_uiGroupSeen[j] + 30 < g_frames) {
        g_uiGroupBoxes.erase(g_uiGroupBoxes.begin() + static_cast<std::ptrdiff_t>(j));
        g_uiGroupDir.erase(g_uiGroupDir.begin() + static_cast<std::ptrdiff_t>(j));
        g_uiGroupSeen.erase(g_uiGroupSeen.begin() + static_cast<std::ptrdiff_t>(j));
      }
    if (std::FILE* lf = HudLogFile(); lf && std::getenv("HP2_HUD_LOG_ALL")) {
      std::fprintf(lf, "groups: clock %llu boxes %d groups %d\n", static_cast<unsigned long long>(g_clock), static_cast<int>(g_uiBoxes.size()), k);
      for (int i = 0; i < k; ++i) std::fprintf(lf, "group: x %.1f..%.1f y %.1f..%.1f dir %d\n", gb[i].x0, gb[i].x1, gb[i].y0, gb[i].y1, gd[i]);
      std::fflush(lf);
    }
#ifdef HP2_AUTOPILOT
    NoteScreenPresent(screenChanged, static_cast<int>(g_uiBoxes.size()));
#endif
    {
      static const bool noHold = std::getenv("HP2_UI_NOHOLD") != nullptr;
      bool unplaced = false;
      for (int i = 0; i < k && !unplaced; ++i) unplaced = gpuscale::UiGroupShowsUnplaced(gb[i], g_uiBoxes.data(), g_uiUnplaced.data(), static_cast<int>(g_uiBoxes.size()));
      g_uiHold.Frame(screenChanged, unplaced && !noHold, g_uiPage);
#ifdef HP2_AUTOPILOT
      if (static int noted = 0; unplaced && g_uiHold.since < gpuscale::UiHold::kFrames && noted < 100) {
        ++noted;
        DiagNote("ui-hold: frame %llu screen %08x since %d held %d page %u", static_cast<unsigned long long>(g_frames), static_cast<unsigned>(g_screenHash.load()), g_uiHold.since, g_uiHold.held, g_uiPage);
      }
#endif
    }
    g_uiBoxes.clear();
    g_uiUnplaced.clear();
  }
  g_fePrev = g_feCur;
  if (g_feCur >= 10) g_feSeen = g_frames;
  g_feShown = FeActive();
  g_gridShown = (g_gridSeen != 0 && g_frames <= g_gridSeen + 30) || screenstate::KeepsGamePlaces(g_screenHash);  // (a long window: the side bars do not toggle with a page change)
  g_feCur = 0;
  gpuscale::HudBox runs[16];
  const int k = gpuscale::KeepRuns(g_hudBoxes.data(), static_cast<int>(g_hudBoxes.size()), runs, 16, 512.f);
  gpuscale::KeptRunsUpdate(g_keptRuns, runs, k, g_frames);
  static const bool noMoveRuns = std::getenv("HP2_HUD_NOMOVERUNS") != nullptr;  // (a side string's glyphs placed one by one, as before)
  if (!noMoveRuns)
    for (int side = 0; side < 2; ++side) {
      const float want = side == 0 ? -64.f : 64.f;
      const int km = gpuscale::MoveRuns(g_hudBoxes.data(), static_cast<int>(g_hudBoxes.size()), runs, 16, 512.f, want);
      gpuscale::KeptRunsUpdate(g_movedRuns[side], runs, km, g_frames);
    }
  g_hudBoxes.clear();
  if (g_screenPause) gpuscale::StringRunsHold(g_strings, g_frames);
  else gpuscale::StringRunsUpdate(g_strings, g_stringBoxes.box, g_stringBoxes.n, g_frames, 512.f);
  g_stringBoxes.n = 0;
  if (std::FILE* lf = HudLogFile(); lf && std::getenv("HP2_HUD_LOG_ALL")) {
    for (int i = 0; i < g_strings.n; ++i) {
      const gpuscale::StringRun& r = g_strings.run[i];
      if (r.seen == g_frames) std::fprintf(lf, "string: frame %llu x %.1f..%.1f y %.1f..%.1f h0 %.1f shift %.0f\n", static_cast<unsigned long long>(g_frames), r.box.x0, r.box.x1, r.box.y0, r.box.y1, r.h0, r.shift);
    }
    std::fflush(lf);
  }
  std::copy(g_radarCur, g_radarCur + g_radarCurN, g_radarPrev);
  g_radarPrevN = g_radarCurN;
  g_radarCurN = 0;
}

// One of the two triangles of an axis-aligned rectangle (two distinct x and two distinct y values: the 2D UI's quads drawn as
// triangles; a 3D triangle practically never is).
bool HalfOfAxisQuad(const GpuVertex* g) {
  const auto distinct = [](float a, float b, float c) {
    int k = 1;
    if (std::fabs(b - a) > 0.01f) ++k;
    if (std::fabs(c - a) > 0.01f && std::fabs(c - b) > 0.01f) ++k;
    return k;
  };
  return distinct(g[0].x, g[1].x, g[2].x) == 2 && distinct(g[0].y, g[1].y, g[2].y) == 2;
}

std::FILE* HudLogFile() {  // HP2_HUD_LOG=<file>: diagnostics of the HUD / menu placement
  static std::FILE* const f = std::getenv("HP2_HUD_LOG") ? std::fopen(std::getenv("HP2_HUD_LOG"), "w") : nullptr;
  return f;
}

// A flat quad that touches the band's edge gets a strip beside it, out to the frame's edge (queued; drawn after the quad):
// the quad's own geometry mapped onto [xb, 512] (or [0, xa]) with the texture coordinate held on the edge column, so the edge
// colour repeats (a texture's neighbours in its atlas never show).
struct Strip {
  State st;
  GpuVertex v[6];
  int n;
};
std::vector<Strip> g_strips;
void QueueStrip(const State& st, const GpuVertex* g, int n, float xa, float xb, bool right, float uHold) {
  // (primitives of more than 6 vertices are not extended - none of the front end's flat quads is one - and the queue is flushed by
  // FlushStrips right after the primitive that queued it is Added: Limits there uses that primitive's own texture)
  if (n > 6 || xb - xa < 0.01f) return;
  Strip s;
  s.st = st;
  s.n = n;
  const float tw = static_cast<float>(1u << ((st.tex0 >> 26) & 15));
  const bool fst = ((st.prim >> 8) & 1) != 0;
  // (the strip starts at the band's edge 448 at most: the base quad is clipped there by FrontEndClip, no gap 448..xb)
  // (and the left one ends at 64 at least: UiAnchor clips the base quad to the band, so the two never overlap - a
  // translucent row bar drawn twice over 448..455 was a light stripe beside the band - and never leave a gap)
  const float xr = gpuscale::StripSeamX(xa, xb, true), xl = gpuscale::StripSeamX(xa, xb, false);
  // (the strip is flat across x: every vertex takes the colour and alpha the quad has where they meet on that vertex's row - a
  // quad with a left-to-right ramp, the pause menu's rules and rows, does not start its ramp over beside the band)
  const float ex = right ? xr : xl;
  for (int i = 0; i < n; ++i) {
    s.v[i] = g[i];
    const GpuVertex* tri = g + (i / 3) * 3;
    const float tx[3] = {tri[0].x, tri[1].x, tri[2].x}, ty[3] = {tri[0].y, tri[1].y, tri[2].y};
    float GpuVertex::* const ch[4] = {&GpuVertex::r, &GpuVertex::g, &GpuVertex::b, &GpuVertex::a};
    for (float GpuVertex::* c : ch) {
      const float tc[3] = {tri[0].*c, tri[1].*c, tri[2].*c};
      s.v[i].*c = gpuscale::PlaneAt(tx, ty, tc, ex, g[i].y);
    }
    const float t = (g[i].x - xa) / (xb - xa);
    s.v[i].x = right ? xr + t * (512.f - xr) : t * xl;
    if (uHold >= 0.f) {
      if (fst) s.v[i].u = uHold;
      else s.v[i].s = uHold / tw * s.v[i].q;
    }
  }
  s.st.scissor = (s.st.scissor & ~0x07FF07FFull) | (511ull << 16);
  g_strips.push_back(s);
}

// The band [x0, x1] beside a quad (or a triangle) that ends on column `edge`: one quad from the vertices on that edge, so its colours
// are the edge's, top to bottom, flat across; `at(vertex, x)` sets what changes with x. A triangle with one vertex there adds none
// (the other half of its quad does).
template <class At>
void QueueSide(const State& st, const GpuVertex* g, int n, float edge, float x0, float x1, At&& at) {
  for (int t = 0; t + 2 < n; t += 3) {
    const GpuVertex* e[3];
    int k = 0;
    for (int i = 0; i < 3; ++i)
      if (std::fabs(g[t + i].x - edge) <= 0.5f) e[k++] = &g[t + i];
    if (k != 2) continue;
    const auto corner = [&](const GpuVertex* from, float x) {
      GpuVertex v = *from;
      v.x = x;
      at(v, x);
      return v;
    };
    Strip s;
    s.st = st;
    s.st.scissor = (s.st.scissor & ~0x07FF07FFull) | (511ull << 16);
    s.n = 6;
    s.v[0] = corner(e[0], x0); s.v[1] = corner(e[0], x1); s.v[2] = corner(e[1], x0);
    s.v[3] = s.v[1]; s.v[4] = corner(e[1], x1); s.v[5] = s.v[2];
    g_strips.push_back(s);
  }
}

// Whether the edge a quad is extended from is flat across x: the texture column at that edge (over the rows the quad shows) is one
// colour, so repeating it looks like more of the same (panels, rules, header bars); a picture's edge would smear. An untextured
// quad, or one whose texture coordinate does not change along x, is always flat.
bool EdgeUniform(const State& st, const Texture& tex, const GpuVertex* g, int n, bool right, float* uOut) {
  if (uOut) *uOut = -1.f;
  if (!((st.prim >> 4) & 1) || !tex.pix || tex.w == 0 || tex.h == 0) return true;
  if (tex.w < 8) return false;  // (too narrow to compare an edge column with one inside it)
  const bool fst = ((st.prim >> 8) & 1) != 0;
  const float tw = static_cast<float>(1u << ((st.tex0 >> 26) & 15)), th = static_cast<float>(1u << ((st.tex0 >> 30) & 15));
  float U[6], V[6], xmin = g[0].x, xmax = g[0].x;
  if (n > 6) return false;
  for (int i = 0; i < n; ++i) {
    if (fst) { U[i] = g[i].u; V[i] = g[i].v; }
    else {
      if (g[i].q == 0) return false;
      U[i] = g[i].s / g[i].q * tw;
      V[i] = g[i].t / g[i].q * th;
    }
    xmin = std::min(xmin, g[i].x);
    xmax = std::max(xmax, g[i].x);
  }
  int lo = 0, hi = 0;
  for (int i = 1; i < n; ++i) { if (g[i].x < g[lo].x) lo = i; if (g[i].x > g[hi].x) hi = i; }
  if (xmax - xmin < 0.01f) return false;
  const float du = (U[hi] - U[lo]) / (xmax - xmin);
  if (std::fabs(du) < 1e-6f) return true;
  const float seam = gpuscale::StripSeamX(xmin, xmax, right);  // (where the strip meets the quad: the quad is clipped there)
  const float uEdge = right ? U[hi] - du * (xmax - seam) : U[lo] + du * (seam - xmin);
  const bool upward = right == (du > 0.f);  // the edge's texel column is the one below uEdge
  int col = upward ? static_cast<int>(std::ceil(uEdge)) - 1 : static_cast<int>(std::floor(uEdge));
  col = std::clamp(col, 0, std::min(static_cast<int>(tex.w), static_cast<int>(tw)) - 1);  // (the same width basis as QueueStrip's tw)
  // the strip holds the texture coordinate the band's outermost pixel samples (half a pixel in, at the internal resolution): with
  // the bilinear filter that is the very colour beside the seam, also where the edge texel differs from its neighbour (a bevel)
  if (uOut) {
    const float wmax = static_cast<float>(std::min(static_cast<int>(tex.w), static_cast<int>(tw)));
    *uOut = std::clamp(uEdge + (right ? -du : du) * 0.5f / static_cast<float>(std::max(1, g_scale)), 0.5f, wmax - 0.5f);
  }
  float vmin = V[0], vmax = V[0];
  for (int i = 1; i < n; ++i) { vmin = std::min(vmin, V[i]); vmax = std::max(vmax, V[i]); }
  const int r0 = std::clamp(static_cast<int>(std::floor(vmin)), 0, static_cast<int>(tex.h) - 1);
  const int r1 = std::clamp(static_cast<int>(std::ceil(vmax)) - 1, r0, static_cast<int>(tex.h) - 1);
  // the edge column equals the one a few texels inside it, row by row: the texture is flat across x here (a vertical gradient,
  // a fill), so repeating the column continues it; a picture or a logo's outline does not pass
  const int inner = std::clamp(upward ? col - 6 : col + 6, 0, static_cast<int>(tex.w) - 1);
  for (int y = r0; y <= r1; ++y) {
    const std::uint32_t p = tex.pix[static_cast<std::size_t>(y) * tex.w + col], q = tex.pix[static_cast<std::size_t>(y) * tex.w + inner];
    for (int sh = 0; sh < 32; sh += 8)
      if (std::abs(static_cast<int>((p >> sh) & 255) - static_cast<int>((q >> sh) & 255)) > (tex.w <= 128 ? 64 : 40)) {
        if (std::FILE* lf = HudLogFile()) { std::fprintf(lf, "edge: not flat tex %ux%u col %d inner %d row %d ch %d %02x vs %02x\n", tex.w, tex.h, col, inner, y, sh, (p >> sh) & 255, (q >> sh) & 255); std::fflush(lf); }
        return false;
      }
  }
  return true;
}

// How a mirrored-candidate layer continues on one side (gpuscale::FeLayerExtend): its texture sampled at the 64 GS columns in from
// that edge (texel nearest each column's centre, averaged over the rows the layer shows), colour (luma) and alpha separately.
gpuscale::FeExtend LayerExtend(const State& st, const Texture& tex, const GpuVertex* g, int n, bool right, float* axisX) {
  if (axisX) *axisX = -1.f;
  if (!tex.pix || tex.w == 0 || tex.h == 0 || n > 6) return gpuscale::FeExtend::Mirror;
  const bool fst = ((st.prim >> 8) & 1) != 0;
  const float tw = static_cast<float>(1u << ((st.tex0 >> 26) & 15)), th = static_cast<float>(1u << ((st.tex0 >> 30) & 15));
  float U[6], V[6];
  int lo = 0, hi = 0;
  for (int i = 0; i < n; ++i) {
    if (fst) { U[i] = g[i].u; V[i] = g[i].v; }
    else {
      if (g[i].q == 0) return gpuscale::FeExtend::Mirror;
      U[i] = g[i].s / g[i].q * tw;
      V[i] = g[i].t / g[i].q * th;
    }
    if (g[i].x < g[lo].x) lo = i;
    if (g[i].x > g[hi].x) hi = i;
  }
  const float dx = g[hi].x - g[lo].x;
  if (dx < 64.f) return gpuscale::FeExtend::Mirror;
  const float du = (U[hi] - U[lo]) / dx, uEdge = right ? U[hi] : U[lo], step = right ? -du : du;
  float vmin = V[0], vmax = V[0];
  for (int i = 1; i < n; ++i) { vmin = std::min(vmin, V[i]); vmax = std::max(vmax, V[i]); }
  const int r0 = std::clamp(static_cast<int>(std::floor(vmin)), 0, static_cast<int>(tex.h) - 1);
  const int r1 = std::clamp(static_cast<int>(std::ceil(vmax)) - 1, r0, static_cast<int>(tex.h) - 1);
  const int rs = std::max(1, (r1 - r0 + 1) / 64);
  float luma[64], alpha[64];
  for (int k = 0; k < 64; ++k) {
    const int c = std::clamp(static_cast<int>(std::floor(uEdge + step * (static_cast<float>(k) + 0.5f))), 0, static_cast<int>(tex.w) - 1);
    float l = 0, a = 0;
    int m = 0;
    for (int y = r0; y <= r1; y += rs, ++m) {
      const std::uint32_t p = tex.pix[static_cast<std::size_t>(y) * tex.w + static_cast<std::size_t>(c)];
      l += 0.299f * static_cast<float>(p & 255) + 0.587f * static_cast<float>((p >> 8) & 255) + 0.114f * static_cast<float>((p >> 16) & 255);
      a += static_cast<float>(p >> 24);
    }
    luma[k] = l / static_cast<float>(m);
    alpha[k] = a / static_cast<float>(m);
  }
  const gpuscale::FeExtend e = gpuscale::FeLayerExtend(luma, 64) == gpuscale::FeExtend::Hold && gpuscale::FeLayerExtend(alpha, 64) == gpuscale::FeExtend::Hold
                                   ? gpuscale::FeExtend::Hold : gpuscale::FeExtend::Mirror;
  // A mirrored layer of evenly spaced lines is mirrored about its line nearest the edge (gpuscale::FePeriodicAxis), at texel
  // resolution: the alpha of each texel column in from the edge, over the same rows.
  if (axisX) *axisX = right ? g[hi].x : g[lo].x;
  if (e == gpuscale::FeExtend::Mirror && axisX && std::fabs(du) > 0.01f) {
    const float xe = right ? g[hi].x - 0.01f : g[lo].x + 0.01f;
    const int c0 = static_cast<int>(std::floor(U[lo] + du * (xe - g[lo].x)));
    const int sc = (right ? -du : du) > 0 ? 1 : -1;
    const int nt = std::min(128, static_cast<int>(std::ceil(64.f * std::fabs(du))));
    float prof[128];
    for (int i = 0; i < nt; ++i) {
      const int c = std::clamp(c0 + i * sc, 0, static_cast<int>(tex.w) - 1);
      float a = 0;
      int m = 0;
      for (int y = r0; y <= r1; y += rs, ++m) a += static_cast<float>(tex.pix[static_cast<std::size_t>(y) * tex.w + static_cast<std::size_t>(c)] >> 24);
      prof[i] = a / static_cast<float>(m);
    }
    const float k = gpuscale::FePeriodicAxis(prof, nt);
    if (k >= 0.f) *axisX = g[lo].x + (static_cast<float>(c0) + 0.5f + static_cast<float>(sc) * k - U[lo]) / du;
  }
  if (std::FILE* f = HudLogFile()) {
    static std::vector<std::uint64_t> logged;  // (each layer's profile once)
    const std::uint64_t key = (st.tex0 & 0x3FFFFFFFFull) * 2 + (right ? 1 : 0);
    if (std::find(logged.begin(), logged.end(), key) == logged.end() && logged.size() < 64) {
      logged.push_back(key);
      std::fprintf(f, "layer: tex0 %llx %ux%u side %d du %.3f uEdge %.1f v %.0f..%.0f %s axis %.2f\n  luma", static_cast<unsigned long long>(st.tex0), tex.w, tex.h, right ? 1 : 0, du, uEdge, vmin,
                   vmax, e == gpuscale::FeExtend::Hold ? "hold" : "mirror", axisX ? *axisX : -1.f);
      for (int k = 0; k < 64; ++k) std::fprintf(f, " %.0f", luma[k]);
      std::fprintf(f, "\n  alpha");
      for (int k = 0; k < 64; ++k) std::fprintf(f, " %.0f", alpha[k]);
      std::fprintf(f, "\n");
      std::fflush(f);
    }
  }
  return e;
}

// The front end's blueprint grid (main menu, options, ...): full-height layers of 512x512 clamped pictures (a background, the
// grid's lines, a vignette darkening the left side) over the squeezed band x64..448, at the far end of the depth range with the
// depth write masked. The 64 columns each side of the band continue each layer (LayerExtend): a smooth one (the vignette) holds
// its edge column out to the frame's edge (a QueueStrip), a detailed one is mirrored - the grid's lines about their line nearest
// the edge, so the spacing holds across the seam, anything else about the band's edge (copies clipped to the side). A flat tint
// widens to the whole frame. Returns true when the primitive was changed here and is complete (the tint); the layers are drawn as
// they are, copies queued. HP2_UI_NOGRID=1 turns it off (the side bars cover the sides, as before); HP2_UI_GRID_MIRROR=1 mirrors
// every layer about the band's edge (v0.4.0).
bool FeGrid(State& st, const Texture& tex, GpuVertex* g, int n) {
  static const bool off = std::getenv("HP2_UI_NOGRID") != nullptr;
  if (off || !g_hudEdges || tex.target || !tex.pix || !((st.prim >> 4) & 1) || ((st.frame >> 16) & 63) != 8 || !((st.zbuf >> 32) & 1) || n > 6) {
    g_feBgPhase = false;
    return false;
  }
  float xa = g[0].x, xb = g[0].x, ya = g[0].y, yb = g[0].y, zlo = g[0].z;
  for (int i = 1; i < n; ++i) {
    xa = std::min(xa, g[i].x); xb = std::max(xb, g[i].x);
    ya = std::min(ya, g[i].y); yb = std::max(yb, g[i].y);
    zlo = std::min(zlo, g[i].z);
  }
  if (xa < 62.f || xa > 66.f || xb < 440.f || xb > 456.f || ya > 2.f || yb < 446.f || zlo > 0.05f || (st.scissor & 0x7FF) > 66) {
    g_feBgPhase = false;
    return false;
  }
  if (tex.w <= 32 && tex.h <= 32) {  // the flat tint: one colour, so it simply runs to both edges
    g_gridSeen = g_frames + 1;
    ExtendToEdges(st, g, n);
    return true;
  }
  // The grid pictures are 512x512 and clamped; the other front-end screens (loading, Memory Card, submenus) draw their full-height
  // band layers with other sizes and wrapping: any picture of 64x64 or more is mirrored the same way, but only on a screen already
  // known to be a front-end one (FeActive: its anchored elements were seen), never to a stray full-height quad.
  const bool grid = tex.w >= 256 && tex.h >= 256 && (st.clamp & 0xF) == 5;
  if (!gpuscale::FeMirrorLayer(grid, FeActive(), g_feBgPhase, tex.w, tex.h)) {
    g_feBgPhase = false;
    return false;
  }
  g_gridSeen = g_frames + 1;  // (set only when the sides are really covered: the side bars stay otherwise)
  static const bool mirrorAll = std::getenv("HP2_UI_GRID_MIRROR") != nullptr;  // (the old way: every layer mirrored)
  for (int side = 0; side < 2; ++side) {
    float axis = -1.f;
    if (!mirrorAll && LayerExtend(st, tex, g, n, side == 1, &axis) == gpuscale::FeExtend::Hold) {  // a smooth layer: its edge column held
      float col = -1.f;
      EdgeUniform(st, tex, g, n, side == 1, &col);
      QueueStrip(st, g, n, xa, xb, side == 1, col);
      continue;
    }
    Strip c;
    c.st = st;
    c.n = n;
    const float edge = side == 0 ? xa : xb;
    // (about the band's edge, or - a layer of evenly spaced lines - about its line nearest the edge, so the spacing holds across)
    const float m = axis >= 0.f && std::fabs(axis - edge) < 32.f ? axis : edge;
    for (int i = 0; i < n; ++i) {
      c.v[i] = g[i];
      c.v[i].x = 2.f * m - g[i].x;  // the picture mirrored (the texture coordinates stay)
    }
    const std::uint64_t cut = static_cast<std::uint64_t>(std::max(0.f, std::floor(edge + 0.5f)));
    c.st.scissor = (c.st.scissor & ~0x07FF07FFull) | (side == 0 ? (cut ? cut - 1 : 0) << 16 : (cut | (511ull << 16)));
    g_strips.push_back(c);
  }
  if (std::FILE* f = HudLogFile()) { std::fprintf(f, "grid: clock %llu tex %ux%u x %.1f..%.1f y %.1f..%.1f mirrored\n", static_cast<unsigned long long>(g_clock), tex.w, tex.h, xa, xb, ya, yb); std::fflush(f); }
  return false;
}

// Menu screens in a 16:9 picture: per flat element, anchored to the frame's edges or corners (gpuscale::UiAnchorMode).
// Sprites only (flat 2D); the decision comes from the element's own box, so every frame gives the same answer.
bool UiAnchor(State& st, const Texture& tex, GpuVertex* g, int n) {
  if (!g_hudEdges || ((st.frame >> 16) & 63) != 8) return false;
  float xa = g[0].x, xb = g[0].x, ya = g[0].y, yb = g[0].y, zlo = g[0].z;
  for (int i = 1; i < n; ++i) {
    xa = std::min(xa, g[i].x); xb = std::max(xb, g[i].x);
    ya = std::min(ya, g[i].y); yb = std::max(yb, g[i].y);
    zlo = std::min(zlo, g[i].z);
  }
  if (static const bool all = std::getenv("HP2_HUD_LOG_ALL") != nullptr; all && HudLogFile()) {
    float umin = g[0].u, umax = g[0].u, vmin = g[0].v, vmax = g[0].v;
    for (int i = 1; i < n; ++i) { umin = std::min(umin, g[i].u); umax = std::max(umax, g[i].u); vmin = std::min(vmin, g[i].v); vmax = std::max(vmax, g[i].v); }
    std::fprintf(HudLogFile(), "fe: clock %llu x %.1f..%.1f y %.1f..%.1f z %.4f zmsk %d tex %ux%u tgt %d u %.1f..%.1f v %.1f..%.1f clamp %llx scis %llu..%llu n %d\n",
                 static_cast<unsigned long long>(g_clock), xa, xb, ya, yb, zlo, static_cast<int>((st.zbuf >> 32) & 1), tex.w, tex.h, tex.target ? 1 : 0, umin, umax, vmin,
                 vmax, static_cast<unsigned long long>(st.clamp & 0xF), static_cast<unsigned long long>(st.scissor & 0x7FF), static_cast<unsigned long long>((st.scissor >> 16) & 0x7FF), n);
    std::fflush(HudLogFile());
  }
  if (zlo >= 0.99f && ((st.zbuf >> 32) & 1) && gpuscale::IsBandPanel(xa, xb, ya, yb, 512.f) && !RecodedFrame()) g_menuPanelClock = g_frames + 1;
  if (!tex.target && zlo < 0.99f && (st.scissor & 0x7FF) >= 62 && (st.scissor & 0x7FF) <= 66 && xb - xa >= 8.f) ++g_feCur;  // a front-end screen
  if (tex.target || !UiFrameNow() || (st.scissor & 0x7FF) > 66) return false;
  using gpuscale::UiMode;
  // HP2_UI_NOSHIFT=1: no +-64 column shift of anything on the title screen (A/B for the top-right "Press Start" artifact).
  static const bool noShiftEnv = std::getenv("HP2_UI_NOSHIFT") != nullptr;
  static const std::uint32_t kTitleShift = screenstate::Hash("Title Screen");
  const bool holdShift = (noShiftEnv && g_screenHash == kTitleShift) || screenstate::KeepsGamePlaces(g_screenHash);
  if (static const bool logoLog = [] { const char* e = std::getenv("HP2_TITLE_LOG"); return e && std::atoi(e) != 0; }(); logoLog && g_screenHash == kTitleShift && xb - xa >= 256.f && yb - ya >= 64.f) {
    // HP2_TITLE_LOG=1: once per unique hash, every large quad (>= 256 x 64) on the title screen, to name the logo
    static std::set<std::uint64_t> seenLogo;
    const auto gt = g_textures.find(tex.pix.get());
    const std::uint64_t h = gt != g_textures.end() ? gt->second.fullHash : 0;
    if (seenLogo.insert(h).second) DiagNote("title-logo: hash %llx %dx%d", static_cast<unsigned long long>(h), static_cast<int>(xb - xa), static_cast<int>(yb - ya));
  }
  if (static const bool titleLog = std::getenv("HP2_TITLE_LOG") != nullptr; titleLog && g_screenHash == kTitleShift && xb > 440.f && ya < 140.f) {
    // HP2_TITLE_LOG=1 (lines go to the HP2_HUD_LOG file, 128 at most): every top-right draw on the title screen
    static int logged = 0;
    if (logged < 128) {
      ++logged;
      const auto gt = g_textures.find(tex.pix.get());
      DiagNote("title-tr: clock %llu x %.1f..%.1f y %.1f..%.1f tex %ux%u hash %016llX scis %llu..%llu clamp %llx feSlide %d", static_cast<unsigned long long>(g_clock), xa, xb, ya, yb, tex.w, tex.h,
               static_cast<unsigned long long>(gt != g_textures.end() ? gt->second.fullHash : 0), static_cast<unsigned long long>(st.scissor & 0x7FF), static_cast<unsigned long long>((st.scissor >> 16) & 0x7FF),
               static_cast<unsigned long long>(st.clamp & 0xF), gpuscale::IsRightSlideIn(xa, xb, ya, yb) ? 1 : 0);
    }
  }
  bool listed = false;  // this primitive is the last of g_uiBoxes: a rule below that moves it says so (placed)
  const auto placed = [&] { if (listed) g_uiUnplaced.back() = 0; };
  {  // corner groups (logo, credits, prompts): found from the last frame's elements, so every piece of one moves
    const gpuscale::HudBox box = {xa, xb, ya, yb};
    // (not the scene behind the pause; and nothing of the autosave dialog, which has no corner pieces: its title's first word
    // took over the shift of the logo still drawn while the screen came in)
    static const std::uint32_t kAutosave = screenstate::Hash("Autosave");
    const bool piece = g_screenHash != kAutosave && gpuscale::UiGroupPiece(g_screenPause, zlo, ((st.zbuf >> 32) & 1) != 0);
    listed = piece && g_uiBoxes.size() < 768 && xb <= 456.f && xb - xa <= 150.f && yb - ya <= 100.f;
    if (listed) {
      g_uiBoxes.push_back(box);
      g_uiUnplaced.push_back(((st.zbuf >> 32) & 1) != 0 && zlo >= 0.003f ? 1 : 0);
      g_uiPage = static_cast<std::uint32_t>(st.frame & 0x1FF);
    }
    static const bool noGroups = std::getenv("HP2_UI_NOGROUPS") != nullptr;
    for (std::size_t k = 0; k < g_uiGroupBoxes.size() && piece && !noGroups && !holdShift; ++k) {
      const gpuscale::HudBox& gb = g_uiGroupBoxes[k];
      if ((g_uiGroupDir[k] < 0 || xb <= 456.f) && xa >= gb.x0 - 32.f && xb <= gb.x1 + 32.f && ya >= gb.y0 - 2.f && yb <= gb.y1 + 2.f && xb - xa <= 150.f && yb - ya <= 100.f) {  // (dilated: a slide-in moves between frames)
        static const bool noLift = std::getenv("HP2_UI_NOLIFT") != nullptr;
        float dy = 0.f;
        const auto inLift = [&] { return xa >= g_uiLiftBox.x0 - 2.f && xb <= g_uiLiftBox.x1 + 2.f && ya >= g_uiLiftBox.y0 - 2.f && yb <= g_uiLiftBox.y1 + 2.f; };
        if (!noLift && g_uiLiftFrame == g_frames && inLift()) {
          dy = g_uiLiftDy;  // (drawn inside the lifted panel after it: its rows and text)
        } else if (!noLift && (!((st.prim >> 4) & 1) || (tex.w <= 32 && tex.h <= 32))) {  // a flat panel: covers earlier elements?
          float lift = gpuscale::UiPanelLift(box, g_uiBoxes.data(), static_cast<int>(g_uiBoxes.size()), gpuscale::kFrameH);
          const bool same = std::fabs(xa - g_uiLiftBox.x0) < 2.f && std::fabs(xb - g_uiLiftBox.x1) < 2.f && std::fabs(ya - g_uiLiftBox.y0) < 2.f && std::fabs(yb - g_uiLiftBox.y1) < 2.f;
          if (lift <= 0.f && same && g_uiLiftSeen != 0 && g_frames <= g_uiLiftSeen + 30) lift = g_uiLiftDy;  // (a frame without the prompt keeps the place)
          if (lift > 0.f) {
            if (std::FILE* lf = HudLogFile(); lf && !same) { std::fprintf(lf, "lift: panel x %.1f..%.1f y %.1f..%.1f up %.1f\n", xa, xb, ya, yb, lift); std::fflush(lf); }
            g_uiLiftBox = box;
            g_uiLiftDy = lift;
            g_uiLiftSeen = g_frames;
            g_uiLiftFrame = g_frames;
            dy = lift;
          }
        }
        for (int i = 0; i < n; ++i) { g[i].x += 64.f * static_cast<float>(g_uiGroupDir[k]); g[i].y -= dy; }
        placed();
        st.scissor = (st.scissor & ~0x07FF07FFull) | (511ull << 16);
        return true;
      }
    }
  }
  {  // Band-panel screens (pause and its pages, Starting Grid): the logo and prompts of a corner whose group the memory above does not
     // hold (a screen change cleared it, an element missing for 30 presents, the first frames over a new track) are placed by this
     // stateless rule - the same answer as the group's (out by the margin), so the header never falls back to the 4:3 band for a
     // frame and jumps. HP2_PAUSE_ANCHOR=0 turns it off.
    static const bool noPauseAnchor = [] { const char* e = std::getenv("HP2_PAUSE_ANCHOR"); return e && std::atoi(e) == 0; }();
    const bool panelScreen = g_screenPause || (g_menuPanelClock != 0 && g_frames <= g_menuPanelClock + 3);
    if (!holdShift && !noPauseAnchor && panelScreen && !(zlo >= 0.99f && ((st.zbuf >> 32) & 1))) {
      if (const int dir = gpuscale::PanelScreenCornerShift(xa, xb, ya, yb, 512.f, gpuscale::kFrameH); dir != 0) {
        for (int i = 0; i < n; ++i) g[i].x += 64.f * static_cast<float>(dir);
        placed();
        st.scissor = (st.scissor & ~0x07FF07FFull) | (511ull << 16);
        return true;
      }
    }
  }
  if (!holdShift && ((st.prim >> 4) & 1) && tex.pix && tex.w >= 256) {  // a corner picture too wide for the groups (main menu NFS logo)
    const UiMode pm = gpuscale::UiCornerPicture(xa, xb, ya, yb, 512.f, gpuscale::kFrameH);
    if (pm == UiMode::ShiftLeft || pm == UiMode::ShiftRight) {
      if (std::FILE* lf = HudLogFile()) { std::fprintf(lf, "picture: clock %llu x %.1f..%.1f y %.1f..%.1f tex %ux%u dir %d\n", static_cast<unsigned long long>(g_clock), xa, xb, ya, yb, tex.w, tex.h, pm == UiMode::ShiftLeft ? -1 : 1); std::fflush(lf); }
      for (int i = 0; i < n; ++i) g[i].x += pm == UiMode::ShiftLeft ? -64.f : 64.f;
      placed();
      st.scissor = (st.scissor & ~0x07FF07FFull) | (511ull << 16);
      return true;
    }
  }
  const bool panel = zlo >= 0.99f && ((st.zbuf >> 32) & 1) && gpuscale::IsBandPanel(xa, xb, ya, yb, 512.f);
  static const bool noExtend = std::getenv("HP2_UI_NOEXTEND") != nullptr;
  const UiMode m = panel ? UiMode::None /* (HudEdges widens a band panel itself: one path only, no double draw) */ : noExtend ? UiMode::None : gpuscale::UiAnchorMode(xa, xb, ya, yb, 512.f, gpuscale::kFrameH);
  if (std::FILE* f = HudLogFile()) {
    std::fprintf(f, "ui: clock %llu mode %d x %.1f..%.1f y %.1f..%.1f z %.4f tex %d\n", static_cast<unsigned long long>(g_clock), static_cast<int>(m), xa, xb, ya, yb, zlo, tex.pix ? 1 : 0);
    std::fflush(f);
  }
  if (m == UiMode::None) return false;
  if (m == UiMode::ShiftLeft || m == UiMode::ShiftRight) {
    if (holdShift) return false;
    for (int i = 0; i < n; ++i) g[i].x += m == UiMode::ShiftLeft ? -64.f : 64.f;
    st.scissor = (st.scissor & ~0x07FF07FFull) | (511ull << 16);
    return true;
  }
  float col = -1.f;
  static const std::uint32_t kTitle = screenstate::Hash("Title Screen");
  static const bool noTitle = std::getenv("HP2_UI_NOTITLE") != nullptr;  // (the title picture as before: side bars beside it)
  static const std::uint32_t kNoScreen = screenstate::Hash("");  // the race loading screen: no front-end screen is current
  static const bool noLoading = std::getenv("HP2_UI_NOLOADING") != nullptr;  // (loading screen only, as before)
  const bool bandScreen = g_screenHash == kTitle || (!noLoading && g_screenHash == kNoScreen);
  const bool title = !noTitle && m == UiMode::Stretch && tex.pix && bandScreen && gpuscale::TitleBandPicture(xa, xb, ya, yb, tex.w, tex.h);
  if (title) {  // both edges flat: continued, and the frame's black sides shown instead of the side bars
    float cl = -1.f, cr = -1.f;
    if (!EdgeUniform(st, tex, g, n, false, &cl) || !EdgeUniform(st, tex, g, n, true, &cr)) return false;
    if (std::FILE* f = HudLogFile()) {
      std::fprintf(f, "title-band: screen %08x tex %ux%u cl %.1f cr %.1f\n", static_cast<unsigned>(g_screenHash), static_cast<unsigned>(tex.w), static_cast<unsigned>(tex.h), cl, cr);
      std::fflush(f);
    }
    const State base = st;
    QueueStrip(base, g, n, xa, xb, false, cl);
    QueueStrip(base, g, n, xa, xb, true, cr);
    st.scissor = (st.scissor & ~0x07FF07FFull) | std::max<std::uint64_t>(st.scissor & 0x7FF, 64) | (std::min<std::uint64_t>((st.scissor >> 16) & 0x7FF, 447) << 16);
    g_gridSeen = g_frames + 1;
    return false;
  }
  if (tex.pix && !gpuscale::EdgeStripAllowed(tex.w, tex.h)) return false;  // (a big picture: no strip, whatever its edge looks like)
  const State base = st;  // (the strips keep the quad's own state; the quad is clipped to the band on an extended side)
  if (m == UiMode::Stretch || m == UiMode::ExtendLeft)
    if (EdgeUniform(base, tex, g, n, false, &col)) {
      QueueStrip(base, g, n, xa, xb, false, col);
      st.scissor = (st.scissor & ~0x7FFull) | std::max<std::uint64_t>(st.scissor & 0x7FF, 64);
    }
  if (m == UiMode::Stretch || m == UiMode::ExtendRight)
    if (EdgeUniform(base, tex, g, n, true, &col)) {
      QueueStrip(base, g, n, xa, xb, true, col);
      st.scissor = (st.scissor & ~0x07FF0000ull) | (std::min<std::uint64_t>((st.scissor >> 16) & 0x7FF, 447) << 16);
    }
  return false;  // (the quad itself is drawn as it is, up to the band's edge)
}

// On a front-end screen what the game draws past the band (loading leftovers, glow copies of the selected line, slide-ins) was
// always hidden by the side bars; with the bars no longer covering the picture there, everything that is not an anchored
// element is clipped to the band instead.
void FrontEndClip(State& st, const Texture& tex, float xa, float xb, float ya, float yb) {
  static const bool noClip = std::getenv("HP2_UI_NOCLIP") != nullptr;
  if (noClip || !g_hudEdges || !FeActive() || tex.target || ((st.frame >> 16) & 63) != 8) return;
  const std::uint64_t sx0 = st.scissor & 0x7FF, sx1 = (st.scissor >> 16) & 0x7FF;
  if (sx0 < 62 || sx0 > 66 || sx1 < 448) return;
  // A right slide-in (a panel/row bar 300 columns wide, 60 high at most, coming from the right and resting at 447) enters from the
  // frame's real right edge: not clipped at 447 while it is still past it. Glow copies and leftovers keep the clip.
  static const bool noSlide = std::getenv("HP2_UI_NOSLIDE") != nullptr;
  if (!noSlide && g_strips.empty() && gpuscale::IsRightSlideIn(xa, xb, ya, yb)) {  // (one with an edge strip stays clipped: the strip continues it)
    st.scissor = (st.scissor & ~0x07FF0000ull) | (511ull << 16);
    return;
  }
  st.scissor = (st.scissor & ~0x07FF0000ull) | (447ull << 16);
}

// The box of a primitive as it came in (report 97): Triangle and Sprite work it out once and hand it to HudEdges as well, unless a
// rule has moved the vertices since. g_handOver.moved: set where a rule writes them and can still leave the primitive to the rules
// after it (SelectCarWide growing the podium); every other rule that writes them answers true, and HudEdges is not reached.
struct Box {
  float x0, x1, y0, y1;
};
primfast::HandOver g_handOver;

void Bounds(const GpuVertex* g, int n, float& x0, float& x1, float& y0, float& y1) {  // (before anything moves it)
  x0 = x1 = g[0].x;
  y0 = y1 = g[0].y;
  for (int i = 1; i < n; ++i) { x0 = std::min(x0, g[i].x); x1 = std::max(x1, g[i].x); y0 = std::min(y0, g[i].y); y1 = std::max(y1, g[i].y); }
}

// HP2_PRIM_CHECK: the box handed over is, bit for bit, the box of the vertices as they are now.
__declspec(noinline) void CheckBox(const GpuVertex* g, int n, const Box& box) {
  static primfast::Check check;
  Box now;
  Bounds(g, n, now.x0, now.x1, now.y0, now.y1);
  if (check.Count(std::memcmp(&now, &box, sizeof box) == 0))
    NoteForLog("prim-check: box " + std::to_string(check.checked) + " checked, " + std::to_string(check.mismatches) + " mismatches");
}

// The strips queued for the primitive just added (drawn with `drawn`, its final state): filtered like it.
void FlushStrips(const Texture& tex, const State& drawn) {
  for (Strip& s : g_strips) {
    s.st.scissor = gpuscale::StripScissor(s.st.scissor, drawn.scissor);
    Limits(s.st, tex, s.v, s.n, s.v);
    Add(s.st, tex, s.v, s.n);
  }
  g_strips.clear();
}

// The texels are hashed once per upload: the answer stays in the texture's entry (made by the first draw).
bool IsWrongWaySign(const Texture& tex) {
  const auto it = g_textures.find(tex.pix.get());
  if (it != g_textures.end() && it->second.sign != 0) return it->second.sign == 1;
  const bool sign = texpack::Hash(tex.pix.get(), tex.w, tex.h) == gpuscale::kSignHash;
  if (it != g_textures.end()) it->second.sign = sign ? 1 : 2;
  return sign;
}

void HudEdges(State& st, const Texture& tex, GpuVertex* g, int n, const Box* known) {  // (a moved quad also widens the scissor: the game's clips the squeezed band)
  static const bool sharp = [] { const char* e = std::getenv("HP2_HUD_SHARP"); return !e || std::atoi(e) != 0; }();
  if (!g_hudEdges && !sharp && !g_maskOn) return;
  if (known && primfast::Checking()) CheckBox(g, n, *known);
  float xa = known ? known->x0 : g[0].x, xb = known ? known->x1 : g[0].x;
  for (int i = 1; !known && i < n; ++i) {
    xa = std::min(xa, g[i].x);
    xb = std::max(xb, g[i].x);
  }
  std::FILE* const hudLog = HudLogFile();
  if (hudLog && std::getenv("HP2_HUD_LOG_ALL") && xa >= 400.f && xb >= 449.f && xb - xa < 250.f) {
    std::fprintf(hudLog, "off: clock %llu x %.1f..%.1f scis %llu..%llu tgt %d fbw %d\n", static_cast<unsigned long long>(g_clock), xa, xb, static_cast<unsigned long long>(st.scissor & 0x7FF), static_cast<unsigned long long>((st.scissor >> 16) & 0x7FF), tex.target ? 1 : 0, static_cast<int>((st.frame >> 16) & 63));
    std::fflush(hudLog);
  }
  if (static const bool logAll = std::getenv("HP2_HUD_LOG_ALL") != nullptr; hudLog && logAll && xa < 200.f) {  // the top-left corner (position indicator)
    float ya = g[0].y, yb = g[0].y, zlo = g[0].z;
    for (int i = 1; i < n; ++i) { ya = std::min(ya, g[i].y); yb = std::max(yb, g[i].y); zlo = std::min(zlo, g[i].z); }
    if (ya < 90.f && zlo >= 0.003f)  // (the 3D world's prims are at the near end of depth: millions of lines otherwise)
      std::fprintf(hudLog, "tl: clock %llu x %.1f..%.1f y %.1f..%.1f z %.4f zmsk %d tex %ux%u tgt %d scis %llu..%llu alpha %llx n %d\n", static_cast<unsigned long long>(g_clock), xa, xb, ya, yb, zlo,
                   static_cast<int>((st.zbuf >> 32) & 1), tex.w, tex.h, tex.target ? 1 : 0, static_cast<unsigned long long>(st.scissor & 0x7FF), static_cast<unsigned long long>((st.scissor >> 16) & 0x7FF),
                   static_cast<unsigned long long>(st.alpha), n);
  }
  if (hudLog && xb - xa >= 250.f) {
    float ya = g[0].y, yb = g[0].y, zlo = g[0].z;
    for (int i = 1; i < n; ++i) { ya = std::min(ya, g[i].y); yb = std::max(yb, g[i].y); zlo = std::min(zlo, g[i].z); }
    std::fprintf(hudLog, "hud: clock %llu wide fbw %d x %.1f..%.1f y %.1f..%.1f z %.4f zmsk %d target %d scissor %llu..%llu\n", static_cast<unsigned long long>(g_clock),
                 static_cast<int>((st.frame >> 16) & 63), xa, xb, ya, yb, zlo, static_cast<int>((st.zbuf >> 32) & 1), tex.target ? 1 : 0, static_cast<unsigned long long>(st.scissor & 0x7FF),
                 static_cast<unsigned long long>((st.scissor >> 16) & 0x7FF));
    std::fflush(hudLog);
  }
  if (((st.frame >> 16) & 63) != 8) return;
  // (no race signal: the discriminator below - depth mask, a 512-column frame, not a render target, every vertex at the far end
  // of the depth range - is strong enough alone; the front end's elements are outside the squeezed band or do not match it.
  // HP2_HUD_SIGNAL=1 brings the old, 3D-world race signal back, for comparison.)
  static const bool useSignal = std::getenv("HP2_HUD_SIGNAL") != nullptr;
  // (the minimap's marker bar is the one HUD piece that writes depth: ZMSK 0, but a small piece at exactly the far end)
  bool farBit = false;
  if (!((st.zbuf >> 32) & 1)) {
    float ya = g[0].y, yb = g[0].y, zlo = g[0].z;
    for (int i = 1; i < n; ++i) { ya = std::min(ya, g[i].y); yb = std::max(yb, g[i].y); zlo = std::min(zlo, g[i].z); }
    farBit = zlo >= 0.9999f && xb - xa <= 40.f && yb - ya <= 40.f;
  }
  if ((!((st.zbuf >> 32) & 1) && !farBit) || tex.target || (useSignal && !RaceFrame(st, tex, xa, xb))) return;
  // The HUD is drawn at the far end of the depth range (Z = 0xFFFFFFFF-ish, GEQUAL: in front of everything), whatever its
  // shape (rectangles, the minimap's rotated track and markers, the tachometer's needle); the 3D world that does not write depth
  // either (smoke, skid marks, glass) has the depth of its place in the scene (measured: <= 0.004 of the range).
  for (int i = 0; i < n; ++i)
    if (g[i].z < 0.99f) return;
  // (menu screens - pause and its pages, Starting Grid, Help - get the sharp filter with the text edge reconstruction too, like the
  // race HUD; HP2_MENU_SHARP=0 gives them the game's plain bilinear back (the title's PRESS START look); HP2_HUD_SHARP=0 turns the
  // sharp filter off everywhere. The only place this variable is read.)
  static const bool menuSharp = [] { const char* e = std::getenv("HP2_MENU_SHARP"); return !e || std::atoi(e) != 0; }();
  if (sharp && (menuSharp || !UiFrameNow())) st.scissor |= kHudSharpBit;
  if (g_maskOn) st.scissor |= hudmask::kBit;
  if (!g_hudEdges) return;
  float ya2 = known ? known->y0 : g[0].y, yb2 = known ? known->y1 : g[0].y;
  for (int i = 1; !known && i < n; ++i) { ya2 = std::min(ya2, g[i].y); yb2 = std::max(yb2, g[i].y); }
  if (gpuscale::IsBandPanel(xa, xb, ya2, yb2, 512.f)) {
    if (!RecodedFrame()) g_menuPanelClock = g_frames + 1;  // (a menu screen: until a few presents after the last panel)
    ExtendToEdges(st, g, n);         // and the panel fills the wider frame (Starting Grid, pause: no 4:3 stripe)
    return;
  }
  // The arrest camera (known by its picture, a target shown through a palette): its date, time and "REC" go to the 16:9 corners.
  if (g_hudEdges && RecodedFrame() && !g_screenPause && !g_screenAfterRace) {  // (not over Results and its tables)
    if (const float d = gpuscale::ArrestTextShift({xa, xb, ya2, yb2}, tex.pix ? tex.w : 0, tex.pix ? tex.h : 0); d != 0.f) {
      for (int i = 0; i < n; ++i) g[i].x += d;
      const std::uint64_t x0 = st.scissor & 0x7FF, x1 = (st.scissor >> 16) & 0x7FF;
      st.scissor = (st.scissor & ~0x07FF07FFull) | (x0 > 64 ? x0 - 64 : 0) | (std::min<std::uint64_t>(x1 + 64, 2047) << 16);
    }
    return;
  }
  if (RecodedFrame() || UiFrameNow()) return;  // (a menu screen: UiAnchor places its elements, the race HUD rule does not apply)
  // The wrong-way sign (128 x 128, known by its texels) flies from the middle to its place left of the mirror: its shift comes from
  // where it is on that path, and no string or kept run decides for it (report 108). 16:9 only (g_hudEdges).
  if (g_hudEdges && tex.pix && tex.w == 128 && tex.h == 128 && (st.scissor & 0x7FF) <= 64 && ((st.scissor >> 16) & 0x7FF) >= 447 &&
      IsWrongWaySign(tex)) {
    const float d = gpuscale::FlyInShift(0.5f * (xa + xb), gpuscale::kSignStartCol, gpuscale::kSignEdgeCol, -64.f);
    for (int i = 0; i < n; ++i) g[i].x += d;
    const std::uint64_t x0 = st.scissor & 0x7FF, x1 = (st.scissor >> 16) & 0x7FF;
    st.scissor = (st.scissor & ~0x07FF07FFull) | (x0 > 64 ? x0 - 64 : 0) | (std::min<std::uint64_t>(x1 + 64, 2047) << 16);
    return;
  }
  const gpuscale::HudBox box = {xa, xb, ya2, yb2};
  const bool award = tex.pix && gpuscale::AwardRowPiece(box, tex.w, tex.h);  // (stars panel: always to the right, report 108)
  if (!award && g_hudBoxes.size() < 512) g_hudBoxes.push_back(box);
  const std::uint64_t sx0 = st.scissor & 0x7FF, sx1 = (st.scissor >> 16) & 0x7FF;
  // The general HUD scissor (the squeezed band or wider) widens to the frame; an element's own (the minimap's box clips its
  // markers) moves with the element, so it clips the same pixels of it.
  const bool general = sx0 <= 64 && sx1 >= 447;
  if (tex.pix && gpuscale::CarMarkerPiece(box, tex.w, tex.h)) {  // (stays in the game's column; only the band's clip opens, report 113)
    if (general) st.scissor = (st.scissor & ~0x07FF07FFull) | (sx0 > 64 ? sx0 - 64 : 0) | (std::min<std::uint64_t>(sx1 + 64, 2047) << 16);
    return;
  }
  static const bool noStrings = std::getenv("HP2_HUD_NOSTRINGS") != nullptr;  // (glyphs placed as before the strings, for comparison)
  const gpuscale::StringRun* string = nullptr;
  if (general && tex.pix && gpuscale::GlyphAtlasSize(tex.w, tex.h) && !noStrings) {  // (glyphs only: icons never)
    g_stringBoxes.Add(box);
    string = gpuscale::FindString(box, g_strings);
  }
  if (tex.pix) {  // the radar row only: evenly spaced (report 109); it is otherwise drawn where the game puts it
    if (const float even = gpuscale::RadarCellEvenDx(box, tex.w, tex.h); even != 0.f) {
      for (int i = 0; i < n; ++i) g[i].x += even;
      return;
    }
  }
  // An element with its own scissor (the minimap draws huge geometry and lets its box clip it) is placed by the scissor
  // rect's centre, not by the primitive's bounding box (which spans the dead zone and would stay behind).
  // The proximity / radar light bar under the rear-view mirror (10 small rectangular cells, top centre): one transform for the whole strip
  // (LightStripMapX about the frame axis, k = 4/3 in 16:9, 1 in 4:3 = unchanged) so the gaps stay uniform. Y range: HP2_LIGHTSTRIP_Y="lo,hi".
  if (general && !tex.pix && xb - xa <= 44.f && yb2 - ya2 <= 32.f && 0.5f * (xa + xb) >= 150.f && 0.5f * (xa + xb) <= 362.f) {
    static const std::pair<float, float> ly = [] { float a = 60.f, b = 135.f; if (const char* e = std::getenv("HP2_LIGHTSTRIP_Y")) std::sscanf(e, "%f,%f", &a, &b); return std::make_pair(a, b); }();
    if (ya2 >= ly.first && yb2 <= ly.second) {
      const float k = gs::Widescreen() ? 1.3333f : 1.f;
      if (k != 1.f) for (int i = 0; i < n; ++i) g[i].x = gpuscale::LightStripMapX(g[i].x, 256.f, k, gpuscale::LightStripShift(150.f, 362.f, 512.f));
      return;
    }
  }
  // (after the light strip: a cell of it is never part of a centred string; a stars-panel piece belongs to its corner)
  if (!award && !string && gpuscale::InKeptRun(box, g_keptRuns.box, g_keptRuns.n)) return;  // (part of a centred string)
  float d;
  gpuscale::RadarSpan grp = {static_cast<int>(sx0), static_cast<int>(sx1)};  // (own-scissor pieces: left/right halves, sweep, icons = one widget)
  if (!general) {
    gpuscale::RadarSpanAdd(g_radarCur, g_radarCurN, 16, grp.x0, grp.x1);
    grp = gpuscale::RadarGroupSpan(g_radarPrev, g_radarPrevN, g_radarCur, g_radarCurN, grp.x0, grp.x1);
  }
  if (award && general) {
    // Strips are still; stars and X marks: full once in their slot, gliding with a star that flies in from the centre.
    d = tex.w >= 128 ? 64.f : gpuscale::FlyInShift(0.5f * (xa + xb), gpuscale::kStarsStartCol, gpuscale::kStarsEdgeCol, 64.f);
  } else if (string) {
    d = string->shift;  // (its string decides, at any size)
  } else if (general && gpuscale::InMovedRun(box, g_movedRuns[0].box, g_movedRuns[0].n)) {
    d = -64.f;  // (a side string reaching into the dead zone: its box decides for all its glyphs)
  } else if (general && gpuscale::InMovedRun(box, g_movedRuns[1].box, g_movedRuns[1].n)) {
    d = 64.f;
  } else if (!general) {
    d = gpuscale::HudEdgeShift(static_cast<float>(grp.x0), static_cast<float>(grp.x1 + 1), 512.f);
  } else {
    d = gpuscale::HudEdgeShift(xa, xb, 512.f);
  }
  // (HP2_RADAR_ASPECT overrides; without it the radar is corrected by 4/3 whenever the picture is 16:9, 1 in 4:3)
  static const float radarEnv = [] { const char* e = std::getenv("HP2_RADAR_ASPECT"); const float k = e ? static_cast<float>(std::atof(e)) : 0.f; return e && k >= 0.5f && k <= 2.f ? k : (e ? 1.f : 0.f); }();
  const float radarK = radarEnv != 0.f ? radarEnv : (gs::Widescreen() ? 1.3333f : 1.f);
  static const bool radarLog = [] { const char* e = std::getenv("HP2_RADAR_LOG"); return e && std::atoi(e) != 0; }();
  if (!general && radarK == 1.f && radarLog) {  // HP2_RADAR_LOG=1 also lists the quads when the 1:1 correction is off (k 1)
    static int logged1 = 0;
    if (logged1 < 200) {
      ++logged1;
      DiagNote("radar: k 1 d %.1f x %.1f..%.1f y %.1f..%.1f scis %llu..%llu n %d", d, xa, xb, ya2, yb2, static_cast<unsigned long long>(sx0), static_cast<unsigned long long>(sx1), n);
    }
  }
  if (d == 0.f && (general || radarK == 1.f)) return;
  // The radar / minimap (an element with its own scissor box): HP2_RADAR_ASPECT=k scales its geometry about the box's left edge so it
  // keeps its own 1:1 proportions (4/3 undoes a 3/4 squeeze of the game's 16:9 patch; default 1 = off, unverified in game), then the
  // side anchor shift d applies as for any HUD element.
  if (!general && radarK != 1.f) {
    if (radarLog) {  // HP2_RADAR_LOG=1: the quads the 1:1 correction touches (bbox before the move, scissor, a hash of the vertices), 200 lines at most
      static int logged = 0;
      if (logged < 200) {
        ++logged;
        std::uint32_t h = 2166136261u;
        for (int i = 0; i < n; ++i) { h = (h ^ static_cast<std::uint32_t>(g[i].x * 16.f)) * 16777619u; h = (h ^ static_cast<std::uint32_t>(g[i].y * 16.f)) * 16777619u; }
        DiagNote("radar: k %.4f d %.1f x %.1f..%.1f y %.1f..%.1f scis %llu..%llu n %d hash %08X", radarK, d, xa, xb, ya2, yb2, static_cast<unsigned long long>(sx0), static_cast<unsigned long long>(sx1), n, h);
      }
    }
    for (int i = 0; i < n; ++i) g[i].x = gpuscale::RadarKeepAspectX(g[i].x, static_cast<float>(grp.x0), radarK, d);
  } else {
    for (int i = 0; i < n; ++i) g[i].x += d;
  }
  const float ka = (!general && radarK != 1.f) ? radarK : 1.f;  // (the box follows the 1:1 correction about the group's left edge)
  const std::int64_t m0 = general ? (sx0 > 64 ? static_cast<std::int64_t>(sx0) - 64 : 0) : static_cast<std::int64_t>(std::floor(gpuscale::RadarKeepAspectX(static_cast<float>(sx0), static_cast<float>(grp.x0), ka, d)));
  const std::int64_t m1 = general ? static_cast<std::int64_t>(sx1) + 64 : static_cast<std::int64_t>(std::ceil(gpuscale::RadarKeepAspectX(static_cast<float>(sx1 + 1), static_cast<float>(grp.x0), ka, d))) - 1;
  const std::uint64_t nx0 = static_cast<std::uint64_t>(std::max<std::int64_t>(m0, 0));
  const std::uint64_t nx1 = static_cast<std::uint64_t>(std::clamp<std::int64_t>(m1, 0, 2047));
  st.scissor = (st.scissor & ~0x07FF07FFull) | nx0 | (nx1 << 16);
}

// (Select Car's 16:9 rules are on; HP2_SELECTCAR_WIDE=0 turns them off)
bool SelectCarWideOn() {
  static const bool on = [] { const char* e = std::getenv("HP2_SELECTCAR_WIDE"); return !e || std::atoi(e) != 0; }();
  return on;
}
float SelectCarCentre() {
  static const float dx = [] { const char* e = std::getenv("HP2_SELECTCAR_CENTER"); return e ? std::clamp(static_cast<float>(std::atof(e)), -64.f, 64.f) : gpuscale::kSelectCarCentre; }();
  return dx;
}
// Select Car's 3D scene, its flat pieces (smoke, podium): the whole frame's scissor, linear filter, and no cut at the frame's side edges.
void SelectCarPodium(State& st, const Texture& tex, GpuVertex* g, int n, float xa, float xb, float ya, float yb) {
  if (g[0].z < 0.001f) st.scissor = gpuscale::SelectCarSmokeScissor(st.scissor, g[0].z, static_cast<unsigned>(((st.frame >> 16) & 63) * 64));  // (smoke / background: full width, fades at both edges)
  if (((st.prim >> 4) & 1) && tex.pix && gpuscale::SelectCarPodiumPrim(g[0].z, static_cast<unsigned>(st.scissor & 0x7FF), static_cast<unsigned>((st.scissor >> 16) & 0x7FF)))
  {
    st.tex1 = gpuscale::ForceLinearTex1(st.tex1);  // podium: linear min / mag (no stair-stepped edges while the car changes)
    // the smoke / podium pieces that touch the frame's side edges grow outward (U runs on, clamped to the edge texel): no rectangular cut
    if (const int edge = gpuscale::SelectCarPodiumEdge(xa, xb, 512.f); edge != 0 && xb - xa > 0.01f && !gpuscale::SelectCarPodiumKeep(xa, xb, ya, yb, tex.w, tex.h, 512.f, gpuscale::kFrameH)) {
      const bool fst = ((st.prim >> 8) & 1) != 0;
      int lo = 0, hi = 0;
      for (int i = 1; i < n; ++i) { if (g[i].x < g[lo].x) lo = i; if (g[i].x > g[hi].x) hi = i; }
      const float dudx = (fst ? g[hi].u - g[lo].u : g[hi].s - g[lo].s) / (xb - xa);
      const float tdx = edge < 0 ? -gpuscale::kSelectCarPodiumExtend : gpuscale::kSelectCarPodiumExtend;
      for (int i = 0; i < n; ++i) {
        if (std::fabs(g[i].x - (edge < 0 ? xa : xb)) > 0.5f) continue;
        g[i].x += tdx;
        g[i].a = 0.f;  // (outer vertices fade to A = 0: no vertical cut against the black margins; no clamp, which smeared a dark edge texel)
        if (fst) g[i].u = gpuscale::TileU(g[i].u, tdx, dudx);
        else g[i].s = gpuscale::TileU(g[i].s, tdx, dudx);
        g_handOver.moved = true;
      }
      st.scissor = (st.scissor & ~0x07FF07FFull) | (511ull << 16);
    }
  }
}

// Select Car's 3D scene (car, turntable, smoke) in a 16:9 picture: moved right so that the car stands in the middle. What the game
// clipped at the frame's left edge gets that edge held over the columns this leaves. True: a piece of the scene, complete.
// HP2_SELECTCAR_CENTER=<columns> (18.5; 0: where the game draws it).
bool SelectCarScene(State& st, const Texture& tex, GpuVertex* g) {
  static const std::uint32_t kSelectCar = screenstate::Hash("Select Car");
  if (g_screenHash.load() != kSelectCar || !g_hudEdges || ((st.frame >> 16) & 63) != 8 || tex.target || !SelectCarWideOn()) return false;
  const float dx = SelectCarCentre();
  if (dx == 0.f) return false;
  float xa, xb, ya, yb;
  Bounds(g, 3, xa, xb, ya, yb);
  const bool half = HalfOfAxisQuad(g);
  if (!gpuscale::SelectCarScene(std::min({g[0].z, g[1].z, g[2].z}), std::max({g[0].z, g[1].z, g[2].z}), ((st.prim >> 4) & 1) != 0, half, xa, xb)) return false;
  if (half) SelectCarPodium(st, tex, g, 3, xa, xb, ya, yb);
  for (int i = 0; i < 3; ++i) g[i].x += dx;
  if (dx > 0.f && (st.scissor & 0x7FF) == 0) QueueSide(st, g, 3, dx, 0.f, dx, [](GpuVertex&, float) {});
  return true;
}

// The empty turntable's picture (its 448 rows; the texture may have 64 empty ones below), hashed once per upload.
bool IsSelectCarTable(const Texture& tex) {
  if (!tex.pix || tex.w != 512 || tex.h < 448) return false;
  const auto it = g_textures.find(tex.pix.get());
  if (it != g_textures.end() && it->second.table != 0) return it->second.table == 1;
  const bool table = texpack::Hash(tex.pix.get(), 512, 448) == gpuscale::kSelectCarTableHash;
  if (it != g_textures.end()) it->second.table = table ? 1 : 2;
  return table;
}
void SelectCarTable(State& st, GpuVertex* g, int n, float xa, float xb) {
  const float dx = SelectCarCentre();
  for (int i = 0; i < n; ++i) g[i].x += dx;
  xa += dx;
  xb += dx;
  st.scissor = (st.scissor & ~0x07FF07FFull) | (511ull << 16);
  st.clamp = (st.clamp & ~3ull) | 1ull;  // (WMS = CLAMP: the fill runs a little past the picture's right end)
  const bool fst = ((st.prim >> 8) & 1) != 0;
  const float tw = static_cast<float>(1u << ((st.tex0 >> 26) & 15)), perColumn = 512.f / (xb - xa);
  const auto setU = [&](GpuVertex& v, float u) { if (fst) v.u = u; else v.s = u / tw * v.q; };
  const float end = std::max(0.f, gpuscale::SelectCarTableEnd(xa, perColumn));
  QueueSide(st, g, n, xa, end, xa, [&](GpuVertex& v, float x) { setU(v, gpuscale::SelectCarTableU((x - xa) * perColumn)); });
  if (end > 0.f) QueueSide(st, g, n, xa, 0.f, end, [&](GpuVertex& v, float x) {
    setU(v, gpuscale::kSelectCarTableLast);
    if (x < end) v.r = v.g = v.b = 0.f;
  });
  QueueSide(st, g, n, xb, xb, 512.f, [&](GpuVertex& v, float x) {
    setU(v, gpuscale::kSelectCarTableLast);
    if (x > xb) v.r = v.g = v.b = 0.f;
  });
  g_gridSeen = g_frames + 1;  // (both sides are covered: no side bars, ADR 0019)
}

// Select Car in a 16:9 picture: HP2_SELECTCAR_WIDE=1 (off by default: the draw selectors come from one 2026-12-02 shot, gpuscale::SelectCar*).
// (a) the grid strip over the band's top is mirrored out to both frame edges (the FeGrid way); (c) the colour selector on the right moves
// to keep its distance from the picture's right edge. (b) the brand emblem on the frame's axis has no selector yet: the log below lists
// the screen-space candidates (rect, texture hash, size; 150 lines at most, "selcar:" in <exe>.log) so the next run can name it.
// Returns true when the primitive was moved here and is complete; the strips are queued copies (the quad itself is drawn as it is).
bool SelectCarWide(State& st, const Texture& tex, GpuVertex* g, int n) {
  static const std::uint32_t kSelectCar = screenstate::Hash("Select Car");
  if (!SelectCarWideOn() || !g_hudEdges || g_screenHash.load() != kSelectCar || ((st.frame >> 16) & 63) != 8 || n > 6) return false;
  float xa = g[0].x, xb = g[0].x, ya = g[0].y, yb = g[0].y;
  for (int i = 1; i < n; ++i) {
    xa = std::min(xa, g[i].x); xb = std::max(xb, g[i].x);
    ya = std::min(ya, g[i].y); yb = std::max(yb, g[i].y);
  }
  if (((st.prim >> 4) & 1) && !tex.target && gpuscale::SelectCarTableQuad(xa, xb, ya, yb) && IsSelectCarTable(tex)) {
    SelectCarTable(st, g, n, xa, xb);
    return true;
  }
  if (((st.prim >> 4) & 1) && (tex.target || tex.pix) && g[0].z <= 0.01f && gpuscale::SelectCarTransitionQuad(xa, xb, ya, yb, 512.f, gpuscale::kFrameH)) {  // (z > 0.01: the 3D car is never a transition quad)
    // the car change's transition (a frame-buffer copy, TEX0 = FBP, or a texture with hash 0): the whole 16:9 picture, linear filter
    // (MMAG / MMIN), no alpha test, so no hard edge or pixelated sweep
    const auto gt = !tex.target && tex.pix ? g_textures.find(tex.pix.get()) : g_textures.end();
    if (tex.target || (gt != g_textures.end() && gt->second.fullHash == 0)) {
      ExtendToEdges(st, g, n);
      if (ya <= 2.f && yb >= 446.f) g_gridSeen = g_frames + 1;  // (a full-height layer out to both edges, the blueprint grid among them: no side bars, ADR 0019)
      st.tex1 = (st.tex1 & ~0x1E0ull) | (1ull << 5) | (1ull << 6);
      st.test &= ~1ull;
      return true;
    }
  }
  if (tex.target) return false;
  const bool tme = ((st.prim >> 4) & 1) != 0;
  const unsigned texW = tme && tex.pix ? tex.w : 0u, texH = tme && tex.pix ? tex.h : 0u;  // (untextured: the bound texture does not count)
  SelectCarPodium(st, tex, g, n, xa, xb, ya, yb);
  {
    static int logged = 0;
    static std::set<std::array<int, 5>> seen;
    const auto gt = tex.pix ? g_textures.find(tex.pix.get()) : g_textures.end();
    const std::uint64_t hash = gt != g_textures.end() ? gt->second.fullHash : 0;
    if (logged < 150 && xb - xa <= 300.f && seen.insert({static_cast<int>(xa), static_cast<int>(xb), static_cast<int>(ya), static_cast<int>(yb), static_cast<int>(hash & 0x7FFFFFFF)}).second) {
      ++logged;
      DiagNote("selcar: x %.1f..%.1f y %.1f..%.1f tex %ux%u hash %016llX z %.4f scis %llu..%llu n %d", xa, xb, ya, yb, tex.w, tex.h, static_cast<unsigned long long>(hash), g[0].z,
               static_cast<unsigned long long>(st.scissor & 0x7FF), static_cast<unsigned long long>((st.scissor >> 16) & 0x7FF), n);
    }
  }
  {  // HP2_SELECTCAR_LOG=1: every top-left quad (x0 < 260, y1 < 110), own 100-line budget, to find the brand / name header
    static const bool tlLog = [] { const char* e = std::getenv("HP2_SELECTCAR_LOG"); return e && std::atoi(e) != 0; }();
    static int tlLogged = 0;
    if (tlLog && tlLogged < 100 && xa < 260.f && yb < 110.f) {
      ++tlLogged;
      const auto gt = tex.pix ? g_textures.find(tex.pix.get()) : g_textures.end();
      DiagNote("selcar-tl: x %.1f..%.1f y %.1f..%.1f tex %ux%u hash %016llX tme %d n %d", xa, xb, ya, yb, tex.w, tex.h,
               static_cast<unsigned long long>(gt != g_textures.end() ? gt->second.fullHash : 0), static_cast<int>((st.prim >> 4) & 1), n);
    }
  }
  if (gpuscale::SelectCarColourSelector(xa, xb, ya, yb, ((st.prim >> 4) & 1) != 0, tex.w, tex.h, 512.f, gpuscale::kFrameH)) {
    const float dx = gpuscale::ShiftRightKeepMargin(448.f, 512.f);
    for (int i = 0; i < n; ++i) g[i].x += dx;
    st.scissor = (st.scissor & ~0x07FF07FFull) | (511ull << 16);
    return true;
  }
  // (a1) bottom left: Help and the now-playing box over it (the box covers Help, as in the original: no lift)
  if (gpuscale::SelectCarUiLayer(g[0].z, static_cast<unsigned>(st.scissor & 0x7FF))) {
    static std::uint64_t songFrame = ~0ull;  // the drawn frame the now-playing panel was last drawn in, and its right edge
    static float songX1 = 0.f;
    if (gpuscale::SelectCarSongPanel(xa, xb, ya, yb, texW, texH, 512.f, gpuscale::kFrameH)) { songFrame = g_frames; songX1 = xb; }
    if (const float dl = gpuscale::SelectCarLeftCornerShift(xa, xb, ya, yb, texW, texH, songFrame == g_frames ? songX1 : 0.f, 512.f, gpuscale::kFrameH); dl != 0.f) {
      for (int i = 0; i < n; ++i) g[i].x += dl;
      st.scissor = (st.scissor & ~0x07FF07FFull) | (511ull << 16);
      return true;
    }
  }
  if (gpuscale::SelectCarInfoPanel(xa, xb, ya, yb, texW, texH, 512.f, gpuscale::kFrameH)) return true;  // (centred: stays where it is)
  // (a2) the brand strip and the line under it: rigid, at their 4:3 distance from the right edge
  if (const float dt = gpuscale::SelectCarCountersShift(xa, xb, ya, yb, texW, texH, 512.f, gpuscale::kFrameH); dt != 0.f) {
    for (int i = 0; i < n; ++i) g[i].x += dt;  // ("Cars Unlocked / NFS Points", letter by letter)
    st.scissor = (st.scissor & ~0x07FF07FFull) | (511ull << 16);
    return true;
  }
  if (const float dx = gpuscale::SelectCarBottomBarShift(xa, xb, ya, yb, texW, texH, 512.f, gpuscale::kFrameH); dx != 0.f) {
    if (gpuscale::SelectCarBottomSegment(xa, xb, ya, yb, tex.w, tex.h, 512.f, gpuscale::kFrameH)) {
      st.scissor = (st.scissor & ~0x07FF07FFull) | (511ull << 16);
      Strip fill;
      fill.st = st;
      fill.n = n;
      int left = 0;
      for (int i = 1; i < n; ++i) if (g[i].x < g[left].x) left = i;
      for (int i = 0; i < n; ++i) {
        fill.v[i] = g[i];
        fill.v[i].x = gpuscale::SelectCarSegmentFillX(g[i].x, xa, dx);
        fill.v[i].r = g[left].r; fill.v[i].g = g[left].g; fill.v[i].b = g[left].b; fill.v[i].a = g[left].a;
        g[i].x += dx;
      }
      g_strips.push_back(fill);
      return true;
    }
    const bool logo = ((st.prim >> 4) & 1) && gpuscale::SelectCarBottomLogo(ya, yb, tex.w, tex.h, gpuscale::kFrameH);
    {  // HP2_SELECTCAR_LOG=1: what the bar group does with each piece (pre-shift box, dx, kept / collapsed)
      static const bool barLog = [] { const char* e = std::getenv("HP2_SELECTCAR_LOG"); return e && std::atoi(e) != 0; }();
      static std::set<std::array<int, 5>> barSeen;  // (each piece once, 400 lines at most)
      if (barLog && barSeen.size() < 400 && barSeen.insert({static_cast<int>(xa), static_cast<int>(xb), static_cast<int>(ya), static_cast<int>(yb), static_cast<int>(tex.w)}).second) {
        DiagNote("selcar-bar: x %.1f..%.1f y %.1f..%.1f tex %ux%u dx %.1f logo %d inside %d n %d", xa, xb, ya, yb, tex.w, tex.h, dx, logo ? 1 : 0, (!logo || gpuscale::CarouselLogoInside(xa, xb, 512.f)) ? 1 : 0, n);
      }
    }
    const bool inside = !logo || gpuscale::CarouselLogoInside(xa, xb, 512.f);  // (pre-shift test: logos outside the carousel's span collapse)
    for (int i = 0; i < n; ++i) g[i].x += dx;  // (logos, both arrows, dividers, highlight: same shift)
    if (!inside) for (int i = 0; i < n; ++i) { g[i].x = g[0].x; g[i].y = g[0].y; }  // (zero width AND height: no sliver beside '<' or the white box)
    st.scissor = (st.scissor & ~0x07FF07FFull) | (static_cast<std::uint64_t>(gpuscale::SelectCarShiftedScissorX1(511u, 512.f)) << 16);  // ('>' and the bar draw whole: >= 564)
    if (logo && inside) {  // logos stay clipped to the shifted span
      const std::uint64_t wl = static_cast<std::uint64_t>(gpuscale::kCarouselLeft + dx), wr = static_cast<std::uint64_t>(std::min(511.f, gpuscale::kCarouselRight + dx));
      st.scissor = (st.scissor & ~0x07FF07FFull) | wl | (wr << 16);
    }
    return true;
  }
  // (b) the top / bottom letterbox bars: one continuous bar from column 0 to the frame's full width
  const bool flat = !((st.prim >> 4) & 1) || (tex.w <= 64 && tex.h <= 64);
  if (gpuscale::SelectCarLetterbox(xa, xb, ya, yb, flat, 512.f, gpuscale::kFrameH)) {
    ExtendToEdges(st, g, n, true);  // (a textured bar - the blue grid - keeps its square width: U scales with x, repeat)
    return true;
  }
  // (c) the make / model name (top left): the 4:3 distance to the left edge, same size
  if (const float dx = gpuscale::SelectCarNameShift(xa, xb, ya, yb, 512.f, gpuscale::kFrameH); dx != 0.f && tex.pix && ((st.prim >> 4) & 1)) {
    for (int i = 0; i < n; ++i) g[i].x += dx;
    st.scissor = (st.scissor & ~0x07FF07FFull) | (511ull << 16);
    return true;
  }
  // (c2) the make / model header over the whole 349-column quad (selcar-tl 81..430 -> 17..366): same translation, aligned with Help
  if (const float dx = gpuscale::SelectCarHeaderShift(xa, xb, ya, yb, 512.f, gpuscale::kFrameH); dx != 0.f && tex.pix && ((st.prim >> 4) & 1) && tex.w > 64) {
    for (int i = 0; i < n; ++i) g[i].x += dx;
    st.scissor = (st.scissor & ~0x07FF07FFull) | (511ull << 16);
    return true;
  }
  if (tex.pix && ((st.prim >> 4) & 1) && gpuscale::SelectCarTopStrip(xa, xb, ya, yb, 512.f, gpuscale::kFrameH)) {
    // the sides: the grid's lines run on at their own spacing, in the brightness the strip has at that edge (gpuscale::SelectCarGridU)
    const bool fst = ((st.prim >> 8) & 1) != 0;
    int lo = 0, hi = 0;
    for (int i = 1; i < n; ++i) { if (g[i].x < g[lo].x) lo = i; if (g[i].x > g[hi].x) hi = i; }
    const float dudx = (fst ? g[hi].u - g[lo].u : g[hi].s - g[lo].s) / (xb - xa);
    const float texel = fst ? 1.f : g[lo].q / static_cast<float>(1u << ((st.tex0 >> 26) & 15));
    const bool lines = gpuscale::SelectCarGridPicture(tex.w, tex.h);  // (another picture: it only repeats)
    State side = st;
    if (!lines) side.clamp &= ~3ull;  // (WMS = REPEAT)
    float from = 64.f, to = 448.f;  // the columns the strip itself keeps
    for (const bool left : {true, false}) {
      const float edge = left ? xa : xb, seam = lines ? gpuscale::SelectCarGridSeam(gpuscale::StripSeamX(xa, xb, !left), dudx, left) : gpuscale::StripSeamX(xa, xb, !left);
      if (lines) (left ? from : to) = seam;
      QueueSide(side, g, n, edge, left ? 0.f : seam, left ? seam : 512.f, [&](GpuVertex& v, float x) {
        float& u = fst ? v.u : v.s;
        u = lines ? gpuscale::SelectCarGridU(u, edge, x, dudx, texel, left) : gpuscale::TileU(u, x - edge, dudx);
      });
    }
    st.scissor = (st.scissor & ~0x07FF07FFull) | std::max<std::uint64_t>(st.scissor & 0x7FF, static_cast<std::uint64_t>(from)) |
                 (std::min<std::uint64_t>((st.scissor >> 16) & 0x7FF, static_cast<std::uint64_t>(to) - 1) << 16);
  }
  return false;
}
}  // namespace

// Sharp font: asks for the cells texture of atlas `font` (index into texup::kSharpFonts), once. HelperReady says when it is there;
// until then, and when it cannot be made, the text stays as before.
bool MakeFontCells(const Texture& tex, int font) {
  if (g_fontSrv[font]) return true;
  Helpers().Request(font, [pix = tex.pix, w = tex.w, h = tex.h, font](texup::Helper& out) {
    std::uint32_t opaque = 0;
    const std::size_t n = static_cast<std::size_t>(w) * h;
    std::vector<std::uint32_t> cells = texup::BuildFontCells(std::vector<std::uint32_t>(pix.get(), pix.get() + n), w, h, texup::kSharpFonts[font].row, opaque);
    if (cells.empty()) return false;
    texup::MarkPlainCells(cells, texup::kSharpFonts[font].plain);
    if (texup::kSharpFonts[font].trim) texup::TrimFontSpecks(cells, w, h);
    out.w = w;
    out.h = h;
    out.opaque = static_cast<float>(opaque);
    out.bytes.resize(n * 4);
    std::memcpy(out.bytes.data(), cells.data(), n * 4);
    return true;
  });
  return true;
}

// Sharp HUD art (report 107): 0 when `tex` is none of texup::kSharpArt, else 1 + its index at t2 (after the fonts'). The picture is the
// top left w x h of the GS texture; its hash is taken once per size that fits (`fullHash`: the texture pack's hash of the whole
// texture, 0 when it has none - not hashed twice), and its helper texture is asked for once (HelperReady).
int FindArt(const Texture& tex, std::uint64_t fullHash) {
  std::uint32_t lastW = 0, lastH = 0;
  std::uint64_t hash = 0;
  std::vector<std::uint32_t> crop;
  for (int i = 0; i < texup::kSharpArtCount; ++i) {
    const texup::SharpArt& a = texup::kSharpArt[i];
    if (tex.w != texup::ArtPow2(a.w) || tex.h != texup::ArtPow2(a.h)) continue;
    if (a.w != lastW || a.h != lastH) {
      lastW = a.w;
      lastH = a.h;
      const bool whole = static_cast<std::uint32_t>(a.w) == tex.w && static_cast<std::uint32_t>(a.h) == tex.h && fullHash != 0;
      if (!whole) {
        crop.resize(static_cast<std::size_t>(a.w) * a.h);
        for (std::uint32_t y = 0; y < a.h; ++y) std::memcpy(&crop[static_cast<std::size_t>(y) * a.w], tex.pix.get() + static_cast<std::size_t>(y) * tex.w, a.w * std::size_t{4});
      } else {
        crop.clear();
      }
      hash = whole ? fullHash : texpack::Hash(crop.data(), a.w, a.h);
    }
    if (a.hash != hash) continue;
    const int slot = texup::kSharpFontCount + i;
    if (!g_fontSrv[slot] && Helpers().Get(slot) == texup::HelperBuilder::State::None) {
      if (crop.empty()) crop.assign(tex.pix.get(), tex.pix.get() + static_cast<std::size_t>(a.w) * a.h);
      Helpers().Request(slot, [i, texels = std::move(crop)](texup::Helper& out) { return texup::MakeArtHelper(i, texels, out); });
    }
    return slot + 1;
  }
  return 0;
}

// ADR 0027: a glyph texture (the pack's glyphs.txt: anti-aliased fonts and UI text), with or without its replacement, is drawn through the
// sharp text path wherever it is on a screen: a menu / front-end frame or the far end of the depth range (the race HUD), whatever the
// primitive's geometry (HudEdges only knows the race HUD's rules, and the front end's elements never reach it). The 3D world keeps its
// filter (foliage that looks like a glyph to the classifier stays soft). HP2_TEXT_SHARP=0 turns this off.
void TextSharp(State& st, const Texture& tex, const GpuVertex* g, int n) {
  g_textFont = 0;
  // Not the pause (its menu and its pages, "Pause...": the owner asked for those letters sharp too); every other menu keeps them as before.
  if (UiFrameNow() && !g_screenPause) st.scissor |= kFontMenuBit;  // (part of the state: the key memo and the batches see the difference)
  // [graphics] text_sharp in hp2native.ini (the launcher's PlayStation 2 Native Edition profile writes 0); HP2_TEXT_SHARP wins
  static const bool on = [] {
    if (const char* e = std::getenv("HP2_TEXT_SHARP")) return std::atoi(e) != 0;
    return GetPrivateProfileIntW(L"graphics", L"text_sharp", 1, ui::IniPath().c_str()) != 0;
  }();
  // Text sharpness v3: a glyph is also recognised by its content (HP2_GLYPH_AUTO=0: only the pack's list), so no pack is needed.
  static const bool autoGlyph = [] { const char* e = std::getenv("HP2_GLYPH_AUTO"); return !e || std::atoi(e) != 0; }();
  if (!on || !texpack::HdOn() || tex.target || !tex.pix) return;  // (1x / Original: the game's own texture, no glyph shader)
  // Sharp HUD art (report 107) is known by its exact content alone: found before the depth, shape and pack rules below, which are
  // for glyphs (the game draws some of this art where those rules do not look).
  static const bool artSharp = [] { const char* v = std::getenv("HP2_ART_SHARP"); return !v || std::atoi(v) != 0; }();
  // 3D textures have these sizes too, and most of a race's triangles repeat the last one's texture: the answer is on its entry, so the
  // entry is looked up once per texture change (one lookup per triangle was 1.5 ms of a race's refresh, report 125). An entry keeps
  // its texels allocated, so within one epoch the address names the same texture.
  static const u32* artSeen = nullptr;
  static u64 artSeenEpoch = 0;
  if (artSharp && !(tex.pix.get() == artSeen && g_texturesEpoch == artSeenEpoch) && texup::IsSharpArtSize(tex.w, tex.h)) {
    auto at = g_textures.find(tex.pix.get());
    if (at == g_textures.end() || !at->second.artChecked) {
      float artHd[4];
      GetTexture(tex, artHd);  // (the entry Add would make a moment later)
      at = g_textures.find(tex.pix.get());
    }
    if (at != g_textures.end() && !at->second.artChecked) {
      at->second.artChecked = true;
      if (at->second.sharpFont == 0) at->second.sharpFont = static_cast<std::uint8_t>(FindArt(tex, at->second.fullHash));
    }
    if (at != g_textures.end()) artSeen = tex.pix.get(), artSeenEpoch = g_texturesEpoch;
  }
  float zlo = g[0].z;
  for (int i = 1; i < n; ++i) zlo = std::min(zlo, g[i].z);
  if (!UiFrameNow() && zlo < 0.99f) return;
  {  // the primitive itself must be screen-space 2D (flat depth in the UI bands, no perspective): the frozen world under a menu is not
    float zs[6], qs[6];
    for (int i = 0; i < n && i < 6; ++i) zs[i] = g[i].z, qs[i] = g[i].q;
    if (!texup::IsScreenSpaceUi(zs, qs, n, n == 3 && !((st.prim >> 8) & 1))) return;
  }
  float hd[4];
  GetTexture(tex, hd);  // (the entry Add would make a moment later: the flag is known from the texture's first primitive)
  const auto it = g_textures.find(tex.pix.get());
  if (it == g_textures.end()) return;
  GpuTexture& e = it->second;
  if (!e.glyphChecked) {  // first look: the inks (glyph art: 8-bit alpha = GS alpha * 2, the classifier's units)
    e.glyphChecked = true;
    const bool listed = e.glyph;
    const bool cropped = e.cropKeep && e.w != 0 && e.h != 0;
    const u32 w = cropped ? e.w : tex.w, h = cropped ? e.h : tex.h;
    const u32* src = cropped ? e.cropKeep.get() : tex.pix.get();
    bool fontSize = false;  // (only a texture of an atlas's size is hashed)
    for (const texup::SharpFont& f : texup::kSharpFonts) fontSize = fontSize || (tex.w == f.w && tex.h == f.h);
    if ((FontCutOn() || FontCellOn()) && !cropped && !tex.noPack && fontSize) {
      const u64 hash = texpack::Active() && e.fullHash ? e.fullHash : texpack::Hash(tex.pix.get(), tex.w, tex.h);
      const int font = texup::SharpFontIndex(hash, tex.w, tex.h);
      if (font >= 0 && MakeFontCells(tex, font)) {
        e.sharpFont = static_cast<std::uint8_t>(font + 1);
        if (FontCutOn()) RequestEvenLetters(tex, font);
      }
    }
    if ((listed || autoGlyph) && !tex.noPack && w != 0 && h != 0 && src) {
      const u64 key = texpack::Active() && e.fullHash ? e.fullHash : texpack::Hash(tex.pix.get(), tex.w, tex.h);
      const auto known = g_glyphInks.find(key);
      std::array<float, 8> ink = {};
      if (known != g_glyphInks.end()) {
        ink = known->second;
      } else {
        const std::size_t count = static_cast<std::size_t>(w) * h;
        std::vector<std::uint32_t> px(count);
        u32 maxA = 0;
        for (std::size_t i = 0; i < count; ++i) {
          const u32 a = src[i] >> 24;
          maxA = std::max(maxA, a);
          px[i] = (src[i] & 0x00FFFFFFu) | (std::min<u32>(255, a * 2) << 24);
        }
        texup::GlyphInks gi;
        static const bool uiArt = [] {
          if (const char* e = std::getenv("HP2_UIART")) return std::atoi(e) != 0;
          return GetPrivateProfileIntW(L"graphics", L"text_sharp", 1, ui::IniPath().c_str()) != 0;  // (the same switch: the UI art is part of the text path)
        }();
        if (texup::ClassifyGlyph(px, w, h, gi, uiArt)) {
          for (int q = 0; q < 3; ++q) {
            ink[static_cast<std::size_t>(q)] = static_cast<float>(gi.lo[q]);
            ink[static_cast<std::size_t>(4 + q)] = static_cast<float>(gi.hi[q]);
          }
          ink[3] = static_cast<float>(std::min<u32>(128, std::max<u32>(maxA, 1)));
          ink[7] = static_cast<float>(gi.mode);
        }
        if (g_glyphInks.size() < 4096) g_glyphInks[key] = ink;
      }
      std::copy(ink.begin(), ink.end(), e.ink);
      e.glyph = listed || e.ink[7] > 0;
      static const char* logPath = std::getenv("HP2_GLYPH_LOG");  // diagnostics: each texture's first look and its classification
      if (logPath && w <= 512 && h <= 512) {
        if (std::FILE* f = std::fopen(logPath, "a")) {
          std::fprintf(f, "glyph %016llX %ux%u mode %d listed %d zlo %.4f ui %d\n", static_cast<unsigned long long>(key), w, h, static_cast<int>(e.ink[7]), listed ? 1 : 0, zlo, UiFrameNow() ? 1 : 0);
          std::fclose(f);
        }
      }
    }
  }
  if (e.glyph || (e.sharpFont > texup::kSharpFontCount && HelperReady(e.sharpFont - 1))) st.scissor |= kHudSharpBit | (g_maskOn ? hudmask::kBit : 0ull);
  if (e.sharpFont != 0 && e.sharpFont <= texup::kSharpFontCount && g_evenOn.On(e.sharpFont - 1)) g_textFont = e.sharpFont;
}

namespace {
// Even letters: what a primitive of a font atlas shows (into g_letter). g: before Limits; gx0..gy1: its box before anything moved it.
// False: no whole letter of the font (then it is drawn as before). Only called while g_textFont is set: other primitives pay one
// comparison.
bool ReadLetter(const State& st, const GpuVertex* g, int n, float gx0, float gx1, float gy0, float gy1) {
  if (n == 3 && !HalfOfAxisQuad(g)) return false;
  TextLetter& out = g_letter.letter;
  const bool fst = ((st.prim >> 8) & 1) != 0;
  const float tw = static_cast<float>(1u << ((st.tex0 >> 26) & 15)), th = static_cast<float>(1u << ((st.tex0 >> 30) & 15));
  g_letter.fst = fst;
  g_letter.tw = tw;
  g_letter.th = th;
  g_letter.gy0 = gy0;
  g_letter.gy1 = gy1;
  Bounds(g, n, out.x0, out.x1, out.y0, out.y1);
  if (!(out.x1 > out.x0 && out.y1 > out.y0 && gx1 > gx0)) return false;
  float u0 = 0, u1 = 0, v0 = 0, v1 = 0;
  const float mx = (out.x0 + out.x1) * .5f, my = (out.y0 + out.y1) * .5f;
  for (int i = 0; i < n; ++i) {
    if (!fst && g[i].q == 0) return false;
    const float u = fst ? g[i].u : g[i].s / g[i].q * tw, v = fst ? g[i].v : g[i].t / g[i].q * th;
    const bool right = g[i].x > mx, bottom = g[i].y > my;
    (right ? u1 : u0) = u;
    (bottom ? v1 : v0) = v;
    out.corner[i] = static_cast<std::uint8_t>((right ? 1 : 0) | (bottom ? 2 : 0));
  }
  const glyphs::FontData& f = *g_even[g_textFont - 1].data;
  out.shape = glyphs::FindShape(f, u0, v0, u1);
  out.cut0 = -1e9f;
  out.cut1 = 1e9f;
  if (out.shape < 0 || std::fabs(v1 - v0 - f.shapes[static_cast<std::size_t>(out.shape)].t.h) > 1.01f) {
    const glyphs::CutLetter cut = glyphs::FindCutShape(f, u0, v0, u1, v1);
    if (cut.shape < 0) return false;
    const float rows = (out.y1 - out.y0) / (v1 - v0);  // (a texel)
    out.shape = cut.shape;
    out.cut0 = out.y0;
    out.cut1 = out.y1;
    out.y0 -= (v0 - cut.top) * rows;
    out.y1 += (cut.bottom - v1) * rows;
  }
  out.gx0 = gx0;
  out.gx1 = gx1;
  return true;
}
// Notes the letter whose `n` vertices Add has just put at the end of g_verts.
void NoteLetter(int n) {
  const TextLetter& letter = g_letter.letter;
  const float gy0 = g_letter.gy0, gy1 = g_letter.gy1, tw = g_letter.tw, th = g_letter.th;
  const bool fst = g_letter.fst;
  const std::size_t first = g_verts.size() - static_cast<std::size_t>(n);
  const auto put = [&](TextLetter& to) {
    for (int i = 0; i < n; ++i) {
      to.vert[to.n] = static_cast<u32>(first + static_cast<std::size_t>(i));
      to.corner[to.n++] = letter.corner[i];
    }
  };
  const bool sameRow = !g_text.letters.empty() && g_text.font == g_textFont - 1 && g_text.gy0 == gy0 && g_text.gy1 == gy1 && g_text.fst == fst && g_text.tw == tw && g_text.th == th;
  if (sameRow) {
    TextLetter& last = g_text.letters.back();
    if (last.shape == letter.shape && last.gx0 == letter.gx0 && last.gx1 == letter.gx1 && last.n + n <= 6) {  // (the quad's other triangle)
      put(last);
      return;
    }
    if (letter.gx0 <= last.gx0 || letter.gx0 - last.gx1 > 48.f) SettleText();  // another string
  } else if (!g_text.letters.empty()) {
    SettleText();
  }
  if (g_text.letters.empty()) {
    g_text.font = g_textFont - 1;
    g_text.gy0 = gy0;
    g_text.gy1 = gy1;
    g_text.fst = fst;
    g_text.tw = tw;
    g_text.th = th;
  }
  TextLetter& to = g_text.letters.emplace_back(letter);
  to.n = 0;
  put(to);
}
// Puts the noted letters in their places and points them at the distance texture.
void SettleText() {
  static glyphs::Placer* placer = new glyphs::Placer;  // (kept: a line is worked out once and then looked up)
  static std::vector<glyphs::Quad> quads;
  const glyphs::FontData& f = *g_even[g_text.font].data;
  quads.clear();
  for (const TextLetter& l : g_text.letters) quads.push_back({l.shape, l.gx0, l.gx1});
  const std::vector<glyphs::Placed>* at = EvenSpacingOn() ? &placer->Place(f, quads, g_text.gy0) : nullptr;
  const float S = static_cast<float>(glyphs::kFontSpecs[g_text.font].samples);
  // Too few pixels a texel for the shapes to show: the whole line stays as it was.
  double wide = 0, texels = 0;
  for (const TextLetter& l : g_text.letters) {
    wide += static_cast<double>(l.x1) - l.x0;
    texels += f.shapes[static_cast<std::size_t>(l.shape)].t.w;
  }
  const TextLetter* const front = g_text.letters.empty() ? nullptr : &g_text.letters.front();
  if (!front || !glyphs::LineShows(glyphs::kFontSpecs[g_text.font], wide, texels, (static_cast<double>(front->y1) - front->y0) / f.shapes[static_cast<std::size_t>(front->shape)].t.h, g_scale)) {
    g_text.letters.clear();
    return;
  }
  for (std::size_t i = 0; i < g_text.letters.size(); ++i) {
    const TextLetter& l = g_text.letters[i];
    const glyphs::Shape& s = f.shapes[static_cast<std::size_t>(l.shape)];
    const float kx = (l.x1 - l.x0) / (l.gx1 - l.gx0);  // the 16:9 placement moves, and may scale, the whole string
    const float left = at ? l.x0 + (static_cast<float>((*at)[i].x) - l.gx0) * kx : l.x0;
    const float sx = at ? static_cast<float>((*at)[i].scale) * kx : (l.x1 - l.x0) / s.t.w, sy = (l.y1 - l.y0) / s.t.h;
    if (!s.drawn) {  // (the TM sign: as it was, on the pen of its string)
      for (int k = 0; k < l.n; ++k) g_verts[l.vert[k]].x += left - l.x0;
      continue;
    }
    const float X0 = left + s.ox * sx, X1 = X0 + s.tw / S * sx, top = l.y0 + s.oy * sy;
    const glyphs::TileRows rows = glyphs::CutRows({top, top + s.th / S * sy, s.ty, s.ty + s.th}, l.cut0, l.cut1);
    for (int k = 0; k < l.n; ++k) {
      GpuVertex& v = g_verts[l.vert[k]];
      const bool right = (l.corner[k] & 1) != 0, bottom = (l.corner[k] & 2) != 0;
      v.x = right ? X1 : X0;
      v.y = bottom ? rows.y1 : rows.y0;
      const float u = s.tx + (right ? s.tw : 0.0f), w = bottom ? rows.t1 : rows.t0;
      if (g_text.fst) {
        v.u = u;
        v.v = w;
      } else {
        v.s = u / g_text.tw * v.q;
        v.t = w / g_text.th * v.q;
      }
      v.lim[0] = v.lim[1] = v.lim[2] = v.lim[3] = kEvenLetter;
    }
  }
  g_text.letters.clear();
}
// A menu quad of a font atlas that is drawn with the old letters although the even ones are ready: why, once a row (12 lines at most).
void NoteOldLetter(const State& st, const Texture& tex, const GpuVertex* g, int n) {
  static std::set<std::pair<int, int>> seen;
  if (seen.size() >= 12 || !(st.scissor & kHudSharpBit) || !tex.pix || tex.w < 128 || tex.h < 256 || !UiFrameNow()) return;
  const auto it = g_textures.find(tex.pix.get());
  if (it == g_textures.end() || it->second.sharpFont == 0 || it->second.sharpFont > texup::kSharpFontCount || !g_evenOn.On(it->second.sharpFont - 1)) return;
  float x0, x1, y0, y1;
  Bounds(g, n, x0, x1, y0, y1);
  if (!seen.insert({it->second.sharpFont, static_cast<int>(y0)}).second) return;
  const bool fst = ((st.prim >> 8) & 1) != 0;
  std::string at;
  for (int i = 0; i < n && i < 3; ++i) {
    char line[128];
    const float q = g[i].q != 0 ? g[i].q : 1.0f;
    std::snprintf(line, sizeof line, " (%.3f %.3f z %.6f q %.6f u %.4f v %.4f)", g[i].x, g[i].y, g[i].z, g[i].q, fst ? g[i].u : g[i].s / q * tex.w, fst ? g[i].v : g[i].t / q * tex.h);
    at += line;
  }
  DiagNote("old letters: atlas %016llX n %d fst %d text path %d scale %d%s", static_cast<unsigned long long>(texup::kSharpFonts[it->second.sharpFont - 1].hash), n, fst ? 1 : 0, g_textFont, g_scale, at.c_str());
}
// Add, for a primitive that may be a letter.
void AddText(const State& s2, const Texture& tex, const GpuVertex* g, int n) {
  const u64 before = g_drawSerial;
  Add(s2, tex, g, n);
  if (g_drawSerial != before && g_key.font == g_textFont && g_key.c.fontc[3] != 0) NoteLetter(n);
}
}  // namespace

// HP2_HALO_LOG=1: textured additive-blend prims (ABE, A = Cs, B = 0, D = Cd) beyond z 0.01, one line per texture hash + size
// ("halo:" in <exe>.log, 100 lines at most), so a brake-light halo can be traced to its texture. Diagnostics only.
void HaloLog(const State& st, const Texture& tex, const GpuVertex* g) {
  static const bool on = [] { const char* e = std::getenv("HP2_HALO_LOG"); return e && std::atoi(e) != 0; }();
  if (!on || !tex.pix || !((st.prim >> 6) & 1)) return;
  const std::uint64_t ab = st.alpha & 0xFF;
  if (ab != (0ull | (2ull << 2) | (1ull << 6)) || g[0].z <= 0.01f) return;  // (z <= 0.01: the Title Screen's 256x128 z 0.0039 planes are not halos)
  static int logged = 0;
  static std::set<std::uint64_t> seen;
  const auto gt = g_textures.find(tex.pix.get());
  const std::uint64_t hash = gt != g_textures.end() ? gt->second.fullHash : 0;
  if (logged < 100 && seen.insert(hash ^ (static_cast<std::uint64_t>(tex.w) << 48) ^ (static_cast<std::uint64_t>(tex.h) << 56)).second) {
    ++logged;
    DiagNote("halo: tex %ux%u hash %016llX z %.4f x %.1f y %.1f", tex.w, tex.h, static_cast<unsigned long long>(hash), g[0].z, g[0].x, g[0].y);
  }
}

// Small additive 3D sprites (brake-light halos: ABE, Cs * As + Cd, farther than z 0.01, up to 128 x 128): the game's alpha test would cut
// their soft falloff at a hard edge, so the test is dropped and the blend keeps the whole gradient.
void SoftHalo(State& st, const Texture& tex, const GpuVertex* g) {
  if (!tex.pix || !((st.prim >> 4) & 1) || !((st.prim >> 6) & 1) || (st.test & 1) == 0) return;
  // (Cs * As + Cd, or the variants of the white reverse lights: Cs * FIX + Cd, (Cs - Cd) * As + Cd - A = Cs, D = Cd, B = 0 / Cd, C = As / FIX)
  const std::uint64_t a = st.alpha & 0xFF, ea = a & 3, eb = (a >> 2) & 3, ec = (a >> 4) & 3, ed = (a >> 6) & 3;
  if (ea != 0 || ed != 1 || (eb != 2 && eb != 1) || (ec != 0 && ec != 2) || g[0].z <= 0.01f || tex.w > 128 || tex.h > 128) return;
  if (gpuscale::IsHudFarZ(g[0].z)) return;  // the race HUD (tachometer face, countdown 3-2-1) is additive art, not a halo: the radial falloff made it dark
  {  // the radar's 10-cell light bar (z > 0.01 too) stays rectangular
    float x0 = g[0].x, x1 = x0, y0 = g[0].y, y1 = y0;
    for (int i = 1; i < 3; ++i) { x0 = std::min(x0, g[i].x); x1 = std::max(x1, g[i].x); y0 = std::min(y0, g[i].y); y1 = std::max(y1, g[i].y); }
    const float cx = 0.5f * (x0 + x1);
    if (x1 - x0 <= 44.f && y1 - y0 <= 32.f && cx >= 150.f && cx <= 362.f && y0 >= 60.f && y1 <= 135.f) return;
  }
  st.test &= ~1ull;
  st.test |= 1ull << 62;  // marker (unused TEST bit): the shader applies the radial falloff (dither.w)
}

bool FrontEndGridFull() { return g_gridShown.load() && g_hudEdges.load(); }
bool FrontEndAnchored() { return g_feShown.load() && g_hudEdges.load(); }

// HP2_SELECTCAR_LOG=1: every Select Car primitive that touches the carousel (rows 365..405, columns 230..480 before the move), traced
// through the whole draw: pre / final x range, the branch it took, frame (FBP / FBW), scissor, texture, tme, n. 200 distinct lines.
void SelectCarTrace(const char* path, const State& st, const Texture& tex, float px0, float px1, float py0, float py1, const GpuVertex* g, int n) {
  static const bool on = [] { const char* e = std::getenv("HP2_SELECTCAR_LOG"); return e && std::atoi(e) != 0; }();
  static const std::uint32_t kSelectCar = screenstate::Hash("Select Car");
  if (!on || g_screenHash.load() != kSelectCar || py1 < 365.f || py0 > 405.f || px1 < 230.f || px0 > 480.f) return;
  static int logged = 0;
  static std::set<std::array<int, 6>> seen;
  float fx0 = g[0].x, fx1 = g[0].x;
  for (int i = 1; i < n; ++i) { fx0 = std::min(fx0, g[i].x); fx1 = std::max(fx1, g[i].x); }
  if (logged >= 200 || !seen.insert({static_cast<int>(px0), static_cast<int>(px1), static_cast<int>(py0), static_cast<int>(fx0), static_cast<int>(tex.w), static_cast<int>(st.frame & 0x1FF)}).second) return;
  ++logged;
  DiagNote("selcar-trace: %s pre x %.1f..%.1f y %.1f..%.1f -> x %.1f..%.1f | fbp %llu fbw %llu scis %llu..%llu tex %ux%u target %d tme %d n %d z %.4f",
           path, px0, px1, py0, py1, fx0, fx1, static_cast<unsigned long long>(st.frame & 0x1FF), static_cast<unsigned long long>((st.frame >> 16) & 63),
           static_cast<unsigned long long>(st.scissor & 0x7FF), static_cast<unsigned long long>((st.scissor >> 16) & 0x7FF), tex.w, tex.h, tex.target ? 1 : 0,
           static_cast<int>((st.prim >> 4) & 1), n, g[0].z);
}

void Triangle(const State& st, const Texture& tex, const Vertex v[3]) {
  ++g_primsNow;
  GpuVertex g[3] = {Gv(v[0]), Gv(v[1]), Gv(v[2])};
  State s2 = st;
  float gx0, gx1, gy0, gy1;
  Bounds(g, 3, gx0, gx1, gy0, gy1);
  const Box box = {gx0, gx1, gy0, gy1};
  g_handOver.moved = false;
  const char* path = "hud";
#ifdef HP2_AUTOPILOT
  if (HalfOfAxisQuad(g)) NoteShape(tex, g, 3);
#endif
  if (SelectCarScene(s2, tex, g)) { path = "scene"; }
  else if (Letterbox(st, tex, g, 3)) { ExtendToEdges(s2, g, 3); path = "letterbox"; }
  else if (HalfOfAxisQuad(g) && SelectCarWide(s2, tex, g, 3)) { path = "selcar";
#ifdef HP2_AUTOPILOT
    ++g_selcarMoved;
#endif
  } else if (FeGrid(s2, tex, g, 3)) { path = "fegrid";
  } else if (HalfOfAxisQuad(g) && UiAnchor(s2, tex, g, 3)) { path = "uianchor";
  } else {
    HudEdges(s2, tex, g, 3, g_handOver.Known(primfast::g_on, box));
    FrontEndClip(s2, tex, gx0, gx1, gy0, gy1);
  }
  if (HalfOfAxisQuad(g)) NavCapture(st, tex, g, 3);
  TextSharp(s2, tex, g, 3);
  HaloLog(st, tex, g);
  SoftHalo(s2, tex, g);
  const bool text = g_textFont != 0 && ReadLetter(s2, g, 3, gx0, gx1, gy0, gy1);
  if (!text) NoteOldLetter(s2, tex, g, 3);
  Limits(s2, tex, g, 3, g);
  SelectCarTrace(path, s2, tex, gx0, gx1, gy0, gy1, g, 3);
  if (text) AddText(s2, tex, g, 3);
  else Add(s2, tex, g, 3);
  FlushStrips(tex, s2);
}

void Sprite(const State& st, const Texture& tex, const Vertex& a, const Vertex& b) {
  // two triangles; colour and depth of the second vertex, texture coordinates from both corners
  GpuVertex p = Gv(b), q = Gv(a);
  q.z = p.z;
  q.r = p.r; q.g = p.g; q.b = p.b; q.a = p.a;
  GpuVertex c1 = q, c2 = q;  // (b.x, a.y) and (a.x, b.y)
  c1.x = p.x; c1.s = p.s; c1.u = p.u;
  c2.y = p.y; c2.t = p.t; c2.v = p.v;
  c1.q = c2.q = q.q;  // (STQ sprites: Q is the same at the corners in practice)
  ++g_primsNow;
  GpuVertex g[6] = {q, c1, c2, c1, p, c2};
  State s2 = st;
  float gx0, gx1, gy0, gy1;
  Bounds(g, 6, gx0, gx1, gy0, gy1);
  const Box box = {gx0, gx1, gy0, gy1};
  g_handOver.moved = false;
  if (tex.palette && gx1 - gx0 >= 512.f) g_recodedClock = g_clock + 1;
  const char* path = "hud";
#ifdef HP2_AUTOPILOT
  NoteShape(tex, g, 6);
#endif
  if (Letterbox(st, tex, g, 6)) { ExtendToEdges(s2, g, 6); path = "letterbox"; }
  else if (SelectCarWide(s2, tex, g, 6)) { path = "selcar";
#ifdef HP2_AUTOPILOT
    ++g_selcarMoved;
#endif
  } else if (FeGrid(s2, tex, g, 6)) { path = "fegrid";
  } else if (UiAnchor(s2, tex, g, 6)) { path = "uianchor";
  } else {
    HudEdges(s2, tex, g, 6, g_handOver.Known(primfast::g_on, box));
    FrontEndClip(s2, tex, gx0, gx1, gy0, gy1);
  }
  NavCapture(st, tex, g, 6);
  TextSharp(s2, tex, g, 6);
  HaloLog(st, tex, g);
  SoftHalo(s2, tex, g);
  const bool text = g_textFont != 0 && ReadLetter(s2, g, 6, gx0, gx1, gy0, gy1);
  if (!text) NoteOldLetter(s2, tex, g, 6);
  Limits(s2, tex, g, 6, g);
  SelectCarTrace(path, s2, tex, gx0, gx1, gy0, gy1, g, 6);
  if (text) AddText(s2, tex, g, 6);
  else Add(s2, tex, g, 6);
  FlushStrips(tex, s2);
}

bool IsTarget(std::uint64_t tex0) {
  const u32 tbp = static_cast<u32>(tex0 & 0x3FFF), tbw = static_cast<u32>((tex0 >> 14) & 63), psm = static_cast<u32>((tex0 >> 20) & 0x3F);
  if (tbp % 32) return false;
  if (psm == 0x00 || psm == 0x01) return FindTarget(tbp / 32, tbw, false) != nullptr;
  if (psm == 0x02 || psm == 0x0A) return FindTarget(tbp / 32, tbw, true) != nullptr;
  return false;
}

bool HoldsBuffer(std::uint32_t bp, std::uint32_t bw) {
  if (bp % 32) return false;
  return FindTarget(bp / 32, bw, false) != nullptr;
}

void Uploaded(std::uint32_t bp, std::uint32_t bw, int x, int y, int w, int h, const std::vector<std::uint32_t>& rgba) {
  Target* t = FindTarget(bp / 32, bw, false);
  if (!t || w <= 0 || h <= 0) return;
  const int stride = w;  // (rgba rows: the upload's width)
  w = std::min(w, t->w - x);
  h = std::min(h, t->h - y);
  if (w <= 0 || h <= 0) return;
  Flush();
  if (y + h > t->rows && !GrowTarget(t, y + h)) h = t->rows - y;  // (a failed growth: the rows the texture has)
  if (h <= 0) return;
  // each pixel N x N at internal resolution N, in bands of source rows (at 16x a whole upload would be hundreds of MB)
  const int n = g_scale;
  const int band = std::max(1, (64 << 20) / (4 * w * n * n));  // source rows per band: about 64 MB scaled
  std::vector<u32> scaled(static_cast<std::size_t>(w) * n * std::min(h, band) * n);
  const GsLockGuard lock;
  for (int y0 = 0; y0 < h; y0 += band) {
    const int rows = std::min(band, h - y0);
    for (int sy = 0; sy < rows; ++sy) {
      u32* first = scaled.data() + static_cast<std::size_t>(sy) * n * w * n;  // one scaled row, copied n - 1 times
      const u32* src = rgba.data() + static_cast<std::size_t>(y0 + sy) * stride;
      for (int xx = 0; xx < w * n; ++xx) first[xx] = src[xx / n];
      for (int r = 1; r < n; ++r) std::memcpy(first + static_cast<std::size_t>(r) * w * n, first, static_cast<std::size_t>(w) * n * 4);
    }
    const D3D11_BOX box = {static_cast<UINT>(x * n), static_cast<UINT>((y + y0) * n), 0, static_cast<UINT>((x + w) * n), static_cast<UINT>((y + y0 + rows) * n), 1};
    g_ctx->UpdateSubresource(t->tex, 0, &box, scaled.data(), static_cast<UINT>(w * n * 4), 0);
  }
  if (const int used = std::min(y + h, t->h); used > t->usedRows) {
    t->usedRows = used;
    ++g_targetEpoch;
  }
  ++t->drawSerial;
  t->lastDraw = ++g_drawSerial;
  ++g_count.uploads;
}

namespace {
// The target that holds GS page `page`: of those covering it, the one drawn last (nullptr: none, GS memory does).
Target* Newest(u32 page) {
  Target* best = nullptr;
  for (Target* t : g_targets)
    if (t->tex && CoversPage(t, page) && (!best || t->lastDraw > best->lastDraw)) best = t;
  return best;
}
// The 32-bit target that holds the page. A page in the row just below a target that nothing on the GPU holds comes from GS memory:
// the target takes that row over (a game copies whole buffers, down to rows it never drew into).
Target* HoldPage(u32 page, ReadMemory read) {
  if (Target* t = Newest(page)) return t->is16 ? nullptr : t;
  for (Target* t : g_targets) {
    const u32 row = static_cast<u32>((t->usedRows + 31) / 32);
    if (!t->tex || t->is16 || row == 0 || page < t->page + row * t->fbw || page >= t->page + (row + 1) * t->fbw || static_cast<int>(row) * 32 >= t->h) continue;
    const u32 first = t->page + row * t->fbw;
    bool taken = first + t->fbw > 512;
    for (u32 p = first; p < first + t->fbw && !taken; ++p) taken = Newest(p) != nullptr;
    for (const Depth* z : g_depthBuffers) taken = taken || (z->tex && first + t->fbw > z->page && first < z->page + static_cast<u32>(z->w / 64 * ((z->rows + 31) / 32)));
    if (taken) continue;
    std::vector<u32> px;
    read(t->page * 32, t->fbw, static_cast<int>(row) * 32, 32, px);
    if (!t->wideAlpha)  // (Uploaded stores the bytes as they are)
      for (u32& v : px) v = (v & 0xFFFFFF) | static_cast<u32>(colorpack::AlphaStored(v >> 24, false) * 255.0f + 0.5f) << 24;
    Uploaded(t->page * 32, t->fbw, 0, static_cast<int>(row) * 32, t->w, 32, px);
    Target* now = Newest(page);
    return now && !now->is16 ? now : nullptr;
  }
  return nullptr;
}
}  // namespace

bool CopyChannel(const State& st, const Vertex& a, const Vertex& b, ReadMemory read) {
  const auto byte = [](float v) { return static_cast<u32>(v) & 0xFF; };
  channelcopy::Strip c;
  if (!channelcopy::Parse({st.prim, st.frame, st.zbuf, st.test, st.tex0, st.tex1, st.clamp, st.scissor, st.texa, st.fba, st.dthe}, {a.x, a.y, a.u, a.v},
                          {b.x, b.y, b.u, b.v}, byte(b.r) | (byte(b.g) << 8) | (byte(b.b) << 16) | (byte(b.a) << 24), c))
    return false;
  Target* src = HoldPage(c.srcPage, read);
  Target* dst = src ? HoldPage(c.dstPage, read) : nullptr;
  if (!dst || !dst->rtv) return false;
  const bool alpha = c.dstHigh && c.writeSecond;
  if (alpha && WideAlphaEnabled()) SetAlphaRange(dst, true);  // (any byte may arrive, not just 0..0x80)
  State s = {};
  s.prim = 6 | 0x10 | 0x100;
  const u32 lo = c.writeFirst ? 0 : 0xFF, hi = c.writeSecond ? 0 : 0xFF;
  const u32 mask = c.dstHigh ? 0xFFFFu | (lo << 16) | (hi << 24) : 0xFFFF0000u | lo | (hi << 8);
  s.frame = dst->page | (static_cast<u64>(dst->fbw) << 16) | (static_cast<u64>(mask) << 32);
  s.zbuf = 1ull << 32;
  s.test = kChannelCopy | (c.srcHigh ? kChannelFromHigh : 0) | (c.dstHigh ? kChannelToHigh : 0);
  s.tex0 = static_cast<u64>(src->page) * 32 | (static_cast<u64>(src->fbw) << 14) | (10ull << 26) | (10ull << 30) | (1ull << 34) | (1ull << 35);
  s.scissor = (0x7FFull << 16) | (static_cast<u64>((dst->usedRows + 31) / 32 * 32 - 1) << 48);  // (Add counts rows from it: none beyond the page)
  Texture tex;
  tex.target = true;
  const auto corner = [](const Target* t, u32 page, int column, float& x, float& y) {
    x = static_cast<float>((page - t->page) % t->fbw * 64);
    y = static_cast<float>((page - t->page) / t->fbw * 32 + static_cast<u32>(channelcopy::RowOf(column)));
  };
  float x = 0, y = 0, u = 0, v = 0;
  corner(dst, c.dstPage, c.dstColumn, x, y);
  corner(src, c.srcPage, c.srcColumn, u, v);
  const auto vertex = [&](float dx, float dy) {  // (u = x + 0.5: an exact copy at any internal resolution)
    return Gv({x + dx, y + dy, 0, 128, 128, 128, 128, 0, 0, 1, u + dx + 0.5f, v + dy + 0.5f});
  };
  const GpuVertex g[6] = {vertex(0, 0), vertex(64, 0), vertex(0, 8), vertex(64, 0), vertex(64, 8), vertex(0, 8)};
  Add(s, tex, g, 6);
  if (alpha) dst->alphaCopied = true;
  src->lastUsed = g_clock;
  ++g_count.channelCopies;
  return true;
}

bool IsIndexedTarget(std::uint64_t tex0) {
  const u32 tbp = static_cast<u32>(tex0 & 0x3FFF), tbw = static_cast<u32>((tex0 >> 14) & 63), th = 1u << ((tex0 >> 30) & 15);
  if (((tex0 >> 20) & 0x3F) != 0x1B || tbp % 32 || !WideAlphaEnabled()) return false;
  Target* t = FindTarget(tbp / 32, tbw, false);
  if (!t || !t->tex || t->usedRows < static_cast<int>(th)) return false;
  for (const Target* o : g_targets)  // (a newer picture over a part of it: the read-back sorts that out)
    if (o != t && o->lastDraw > t->lastDraw && Overlap(o, t->page, t->fbw * ((th + 31) / 32))) return false;
  if (!t->alphaCopied) t->indexedClock = g_clock;  // (drawn alpha: kept whole from now on, as MarkWideAlpha does)
  SetAlphaRange(t, true);
  return true;
}

// GPU time per frame (development, stutter.log): a disjoint + two timestamp queries around the work between two presents, read
// back a few frames later without waiting (DO_NOT_WAIT); frames whose result is not ready by then are not counted.
struct GpuTimer {
  ID3D11Query *disjoint = nullptr, *begin = nullptr, *end = nullptr;
  bool open = false, closed = false;
};
GpuTimer g_gpuTimers[4];
int g_gpuTimerCur = 0;
bool g_gpuTimerWantOpen = false;  // set by Present: the next Flush opens the interval (so it starts with the frame's first work, not at
                                  // the previous frame's end: HP2_GPU_TIMER_OLD=1 keeps that older behaviour)
bool GpuTimerCreate() {
  if (!g_dev || !g_ctx) return false;
  if (!g_gpuTimers[0].disjoint) {
    D3D11_QUERY_DESC qd = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    D3D11_QUERY_DESC ts = {D3D11_QUERY_TIMESTAMP, 0};
    for (GpuTimer& t : g_gpuTimers) {
      g_dev->CreateQuery(&qd, &t.disjoint);
      g_dev->CreateQuery(&ts, &t.begin);
      g_dev->CreateQuery(&ts, &t.end);
      if (!t.disjoint || !t.begin || !t.end) return false;
    }
  }
  return true;
}
void GpuTimerOpen() {  // (gfx lock held)
  g_gpuTimerWantOpen = false;
  prof::Open();
  if (!GpuTimerCreate()) return;
  GpuTimer& cur = g_gpuTimers[g_gpuTimerCur];
  if (cur.closed || cur.open) return;  // (a slot still waiting for its result is skipped: the ring is full)
  g_ctx->Begin(cur.disjoint);
  g_ctx->End(cur.begin);
  cur.open = true;
}
void GpuTimerFrameEnd() {
  prof::Close();
  if (!GpuTimerCreate()) return;
  static const bool oldTimer = std::getenv("HP2_GPU_TIMER_OLD") != nullptr;
  GpuTimer& cur = g_gpuTimers[g_gpuTimerCur];
  if (cur.open) {  // close this frame's interval
    g_ctx->End(cur.end);
    g_ctx->End(cur.disjoint);
    cur.open = false;
    cur.closed = true;
  }
  g_gpuTimerCur = (g_gpuTimerCur + 1) % 4;
  if (oldTimer) {
    GpuTimer& next = g_gpuTimers[g_gpuTimerCur];
    if (!next.closed) {
      g_ctx->Begin(next.disjoint);
      g_ctx->End(next.begin);
      next.open = true;
    }
  } else {
    g_gpuTimerWantOpen = true;
  }
  for (GpuTimer& t : g_gpuTimers) {  // results of closed intervals that are ready
    if (!t.closed) continue;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj = {};
    if (g_ctx->GetData(t.disjoint, &dj, sizeof dj, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
    UINT64 a = 0, b = 0;
    if (g_ctx->GetData(t.begin, &a, sizeof a, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
        g_ctx->GetData(t.end, &b, sizeof b, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
      continue;
    t.closed = false;
    if (!dj.Disjoint && dj.Frequency && b >= a) {
      perf::Add(perf::g.gpuMicros, static_cast<std::uint64_t>(static_cast<double>(b - a) * 1.0e6 / static_cast<double>(dj.Frequency)));
      perf::Add(perf::g.gpuFrames, 1);
    }
  }
}

// Video memory (stutter.log, once per second): the adapter's local memory in use and the budget the OS gives the process
// (IDXGIAdapter3::QueryVideoMemoryInfo; usage above budget = the driver pages resources), and what the renderer's textures
// take. Measured on the GS thread every 30 presents, read by the stutter recorder.
std::atomic<u64> g_vramUsage{0}, g_vramBudget{0}, g_vramTargets{0}, g_vramDepth{0}, g_vramPictures{0}, g_vramPack{0};
std::atomic<u64> g_vramCounts{0};  // targets | depth buffers << 16 | highest used rows << 32
std::atomic<u64> g_vramGrowths{0};  // target growths | depth regrowths << 32
void NoteVideoMemory() {
  const stall::Scope hold(stall::Site::GsVideoMemory);  // (the file of the pipeline states seen is written here too)
  PsoSeenFlush();
  static unsigned calls = 0;
  if (calls++ % 30) return;
  static IDXGIAdapter3* adapter = [] {
    IDXGIAdapter3* a3 = nullptr;
    IDXGIDevice* dxgi = nullptr;
    IDXGIAdapter* a = nullptr;
    if (SUCCEEDED(g_dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&a)))
      a->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&a3));
    Release(a);
    Release(dxgi);
    return a3;
  }();
  DXGI_QUERY_VIDEO_MEMORY_INFO info = {};
  if (adapter && SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
    g_vramUsage = info.CurrentUsage;
    g_vramBudget = info.Budget;
  }
  const u64 s = static_cast<u64>(g_scale);
  u64 tb = 0, db = 0, pb = 0;
  int used = 0;
  for (const Target* t : g_targets) {
    if (t->tex) tb += static_cast<u64>(t->w) * s * static_cast<u64>(t->rows) * s * 4;
    used = std::max(used, t->usedRows);
  }
  for (const Depth* z : g_depthBuffers)
    if (z->tex) db += static_cast<u64>(z->w) * s * static_cast<u64>(z->rows) * s * 4;
  for (const Picture& p : g_pictures)
    if (p.tex) pb += static_cast<u64>(p.w) * static_cast<u64>(p.h) * 4;
  if (g_copyTex) tb += static_cast<u64>(g_copyW) * s * static_cast<u64>(g_copyH) * s * 4;
  g_vramTargets = tb;
  g_vramDepth = db;
  g_vramPictures = pb;
  g_vramPack = g_hdBytes;
  g_vramCounts = static_cast<u64>(g_targets.size() & 0xFFFF) | static_cast<u64>(g_depthBuffers.size() & 0xFFFF) << 16 | static_cast<u64>(used) << 32;
  g_vramGrowths = (g_targetGrowths & 0xFFFFFFFFu) | g_depthGrowths << 32;
}
std::string VideoMemoryText() {
  if (!g_vramBudget && !g_vramTargets) return std::string();
  const u64 c = g_vramCounts, g = g_vramGrowths;
  char text[300];
  std::snprintf(text, sizeof text,
                "video memory %llu of %llu MB budget; targets %llu MB (%llu, rows used up to %llu), depth %llu MB (%llu), pictures %llu MB, "
                "pack %llu MB; %llu target growths, %llu depth regrown",
                static_cast<unsigned long long>(g_vramUsage >> 20), static_cast<unsigned long long>(g_vramBudget >> 20),
                static_cast<unsigned long long>(g_vramTargets >> 20), static_cast<unsigned long long>(c & 0xFFFF),
                static_cast<unsigned long long>(c >> 32), static_cast<unsigned long long>(g_vramDepth >> 20),
                static_cast<unsigned long long>((c >> 16) & 0xFFFF), static_cast<unsigned long long>(g_vramPictures >> 20),
                static_cast<unsigned long long>(g_vramPack >> 20), static_cast<unsigned long long>(g & 0xFFFFFFFFu),
                static_cast<unsigned long long>(g >> 32));
  return text;
}

bool Present(std::uint64_t dispfb, int x, int y, int w, int h, bool* fresh) {
  *fresh = true;
  const u32 page = static_cast<u32>(dispfb & 0x1FF), fbw = static_cast<u32>((dispfb >> 9) & 63), psm = static_cast<u32>((dispfb >> 15) & 31);
  Target* t = FindTarget(page, fbw, psm == 0x02 || psm == 0x0A);
  const bool hold = g_hold.Keep(dispfb, t != nullptr);
  if (!hold && (!t || w <= 0 || h <= 0)) {
    g_pictureShown = false;
    return false;
  }
  const stall::StepGuard step(stall::Site::GsPicture);
  Flush();
  ++g_clock;
  HudFrameEnd();
  ++g_count.presents;
  texpack::FrameEnd();
  ApplyHdReload();
  EvictHd();
  TrimTextures();
  static const bool everyRefresh = std::getenv("HP2_PRESENT_REPEAT") != nullptr;
  static repeat::Shown last;  // (g_newest holds its copy)
  const GsLockGuard lock;
  static const bool gpuTime = std::getenv("HP2_NO_GPU_TIMER") == nullptr;
  const auto unchanged = [&] {  // the picture in g_newest stays
    NoteVideoMemory();
    stall::Step(stall::Site::GsTimer);
    if (gpuTime) GpuTimerFrameEnd();
    *fresh = false;
    return true;
  };
  if (hold) return unchanged();  // (the picture from before the change of scale; there may be no target yet)
  if (g_newest >= 0 && g_uiHold.Skip(page, t->drawSerial)) return unchanged();  // (a corner piece still at its 4:3 place: report 108)
  const repeat::Shown now{t, t->drawSerial, g_targetEpoch, dispfb, x, y, w, h, g_scale};
  if (!everyRefresh && now == last && g_newest >= 0) return unchanged();
  Picture& p = g_pictures[g_next];
  if (!p.tex || p.w != w * g_scale || p.h != h * g_scale) {
    std::lock_guard<std::mutex> pl(g_pictureMutex);
    Release(p.srv);
    Release(p.tex);
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = static_cast<UINT>(w * g_scale);
    d.Height = static_cast<UINT>(h * g_scale);
    d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    g_dev->CreateTexture2D(&d, nullptr, &p.tex);
    if (p.tex) g_dev->CreateShaderResourceView(p.tex, nullptr, &p.srv);
    p.w = w * g_scale;
    p.h = h * g_scale;
  }
  if (!p.tex) {
    g_pictureShown = false;
    return false;
  }
  const D3D11_BOX box = {static_cast<UINT>(x * g_scale), static_cast<UINT>(y * g_scale), 0, static_cast<UINT>(std::min(x + w, t->w) * g_scale),
                         static_cast<UINT>(std::min(std::min(y + h, t->h), t->rows) * g_scale), 1};  // (rows past the texture: never drawn)
  {
    const stall::Scope copyHold(stall::Site::GsPresentCopy);
    g_ctx->CopySubresourceRegion(p.tex, 0, 0, 0, 0, t->tex, 0, &box);
  }
  last = now;
  NoteVideoMemory();
  stall::Step(stall::Site::GsTimer);
  if (gpuTime) GpuTimerFrameEnd();
  // Menu screens are not sharpened: the game names every one of them (none in a race), UiFrameNow covers the panels.
  g_maskFrames = g_maskOn && g_screenHash.load() == 0 && !UiFrameNow() ? std::min(g_maskFrames + 1, 2) : 0;
  const hudmask::Grid* const mask = g_maskOn ? g_masks.Show(t) : nullptr;
  std::lock_guard<std::mutex> pl(g_pictureMutex);
  p.shot.sharpen = g_maskFrames >= 2;
  if (p.shot.sharpen) {
    p.shot.x = static_cast<float>(x);
    p.shot.y = static_cast<float>(y);
    p.shot.w = static_cast<float>(w);
    p.shot.h = static_cast<float>(h);
    if (mask) p.shot.grid = *mask;
    else hudmask::Clear(p.shot.grid);
  }
  g_newest = g_next;
  g_next = (g_next + 1) % 3;
  g_pictureShown = true;
  return true;
}

void* AcquireFrame(int* w, int* h, hudmask::Shot* shot) {
  std::lock_guard<std::mutex> pl(g_pictureMutex);
  if (shot) shot->sharpen = false;
  if (g_newest < 0 || !g_pictures[g_newest].srv) return nullptr;
  Picture& p = g_pictures[g_newest];
  if (shot && p.shot.sharpen) *shot = p.shot;
  p.srv->AddRef();
  *w = p.w;
  *h = p.h;
  return p.srv;
}
void ReleaseFrame(void* srv) {
  if (srv) static_cast<ID3D11ShaderResourceView*>(srv)->Release();
}

bool ReadFrame(std::vector<std::uint32_t>& bgra, int* w, int* h) {
  std::lock_guard<std::recursive_mutex> lock(gfx::Lock());
  Picture* p = nullptr;
  {
    std::lock_guard<std::mutex> pl(g_pictureMutex);
    if (g_newest < 0) return false;
    p = &g_pictures[g_newest];
  }
  D3D11_TEXTURE2D_DESC d = {};
  p->tex->GetDesc(&d);
  d.Usage = D3D11_USAGE_STAGING;
  d.BindFlags = 0;
  d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ID3D11Texture2D* staging = nullptr;
  if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &staging))) return false;
  g_ctx->CopyResource(staging, p->tex);
  D3D11_MAPPED_SUBRESOURCE m = {};
  bool ok = SUCCEEDED(g_ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m));
  if (ok) {
    bgra.resize(static_cast<std::size_t>(d.Width) * d.Height);
    for (UINT yy = 0; yy < d.Height; ++yy) {
      const u32* row = reinterpret_cast<const u32*>(static_cast<const std::uint8_t*>(m.pData) + static_cast<std::size_t>(yy) * m.RowPitch);
      for (UINT xx = 0; xx < d.Width; ++xx) {
        const u32 v = row[xx];  // RGBA bytes -> BGRA
        bgra[static_cast<std::size_t>(yy) * d.Width + xx] = (v & 0x0000FF00u) | ((v & 0xFFu) << 16) | ((v >> 16) & 0xFFu);
      }
    }
    *w = static_cast<int>(d.Width);
    *h = static_cast<int>(d.Height);
    g_ctx->Unmap(staging, 0);
  }
  staging->Release();
  return ok;
}

bool ReadDepth(std::uint32_t bp, int x, int y, int w, int h, std::vector<std::uint32_t>& z) {
  if (bp % 32 || w <= 0 || h <= 0 || !g_readCs || !g_readCb) return false;
  Depth* src = nullptr;
  for (Depth* d : g_depthBuffers)
    if (d->page == bp / 32 && d->srv && x + w <= d->w && y + h <= d->h) src = d;
  if (!src) return false;
  const stall::StepGuard step(stall::Site::GsReadDepth);
  Flush();  // (a pending batch may draw into it)
  const GsLockGuard lock;
  const UINT count = static_cast<UINT>(w * h);
  if (count > g_readSize) {  // buffers for the largest rectangle so far
    Release(g_readUav);
    Release(g_readBuf);
    for (ReadSlot& s : g_readSlots) {
      Release(s.staging);
      s.queued = false;
    }
    g_readSize = 0;
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = count * 4;
    bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    if (FAILED(g_dev->CreateBuffer(&bd, nullptr, &g_readBuf))) return false;
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = DXGI_FORMAT_R32_UINT;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = count;
    if (FAILED(g_dev->CreateUnorderedAccessView(g_readBuf, &ud, &g_readUav))) return false;
    bd.BindFlags = 0;
    bd.Usage = D3D11_USAGE_STAGING;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    for (ReadSlot& s : g_readSlots)
      if (FAILED(g_dev->CreateBuffer(&bd, nullptr, &s.staging))) return false;
    g_readSize = count;
  }
  D3D11_MAPPED_SUBRESOURCE m = {};
  if (FAILED(g_ctx->Map(g_readCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
  const u32 p[8] = {static_cast<u32>(x), static_cast<u32>(y), static_cast<u32>(w), static_cast<u32>(h), static_cast<u32>(g_scale), 0, 0, 0};
  std::memcpy(m.pData, p, sizeof p);
  g_ctx->Unmap(g_readCb, 0);
  g_ctx->OMSetRenderTargets(0, nullptr, nullptr);  // (the depth buffer is read, not bound for drawing; each batch binds again)
  g_ctx->CSSetShader(g_readCs, nullptr, 0);
  g_ctx->CSSetConstantBuffers(0, 1, &g_readCb);
  g_ctx->CSSetShaderResources(0, 1, &src->srv);
  g_ctx->CSSetUnorderedAccessViews(0, 1, &g_readUav, nullptr);
  g_ctx->Dispatch(static_cast<UINT>((w + 7) / 8), static_cast<UINT>((h + 7) / 8), 1);
  ID3D11ShaderResourceView* noSrv = nullptr;
  ID3D11UnorderedAccessView* noUav = nullptr;
  g_ctx->CSSetShaderResources(0, 1, &noSrv);
  g_ctx->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
  D3D11_BOX box = {0, 0, 0, count * 4, 1, 1};
  // (the rectangle follows the sun across the screen: an earlier answer of the same buffer and size is the one to give)
  const std::uint64_t key = (static_cast<std::uint64_t>(bp) << 32) | (static_cast<std::uint64_t>(w) << 16) | static_cast<std::uint64_t>(h);
  ReadSlot* oldest = &g_readSlots[0];
  for (ReadSlot& s : g_readSlots)
    if (!s.queued || (oldest->queued && s.serial < oldest->serial)) oldest = &s;
  ReadSlot& slot = *oldest;  // (a free slot, or the oldest copy nobody took)
  g_ctx->CopySubresourceRegion(slot.staging, 0, 0, 0, 0, g_readBuf, 0, &box);
  if (prof::Enabled()) {
    prof::Info pi;
    pi.cat = prof::kReadback;
    prof::Mark(pi);
  }
  slot.queued = true;
  slot.serial = ++g_readSerial;
  slot.key = key;
  static const bool wait = std::getenv("HP2_DEPTH_READ_WAIT") != nullptr;  // development: this frame's depth (stalls)
  ReadSlot* order[4] = {};  // queued copies of this rectangle, newest first
  int n = 0;
  for (ReadSlot& s : g_readSlots)
    if (s.queued && s.key == key) order[n++] = &s;
  std::sort(order, order + n, [](const ReadSlot* a, const ReadSlot* b) { return a->serial > b->serial; });
  ReadSlot* done = nullptr;  // the newest copy the GPU has finished (DO_NOT_WAIT fails for the others)
  for (int i = 0; i < n && !done && !wait; ++i)
    if (g_ctx->Map(order[i]->staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m) == S_OK) done = order[i];
  if (!done && (wait || g_lastKey != key)) {
    const std::uint64_t blockT0 = __rdtsc();
    const stall::Scope depthHold(stall::Site::GsDepthMap);
    if (stall::g_on) perf::Add(perf::g.depthBlocks, 1);
    if (g_ctx->Map(slot.staging, 0, D3D11_MAP_READ, 0, &m) == S_OK) done = &slot;  // nothing earlier to answer with: this copy, waited for
    perf::Add(perf::g.depthBlock, __rdtsc() - blockT0);
  }
  if (done) {
    stall::Step(stall::Site::GsReadCopy);
    g_lastDepth.assign(static_cast<const std::uint32_t*>(m.pData), static_cast<const std::uint32_t*>(m.pData) + count);
    g_ctx->Unmap(done->staging, 0);
    g_lastKey = key;
    for (ReadSlot& s : g_readSlots)  // it and older copies of the rectangle are spent
      if (s.queued && s.key == key && s.serial <= done->serial) s.queued = false;
  }
  if (g_lastKey != key || g_lastDepth.size() != count) return false;
  z = g_lastDepth;
  ++g_count.readbacks;
  return true;
}

std::uint64_t DrawSerial() { return g_drawSerial; }

// HP2_BUSTED_LOG=1: per colour read-back stats into the game log and PPM pictures in <data>\busted (a rolling set of 40)
void BustedLogRead(const ColorRead& r, int usedRows, u64 drawSerial) {
  if (!BustedOn()) return;
  const std::vector<std::uint32_t>& px = *r.px;
  const std::uint64_t hash = BustedHash(px.data(), px.size());
  const std::uint64_t ms = BustedMs();
  static int files = 0;
  static std::map<std::uint32_t, std::pair<std::uint64_t, std::uint64_t>> ppm;  // page -> (hash, ms) of its last PPM
  if (BustedGate(0xC0100000ull | r.page, hash)) {
    unsigned mn[4] = {255, 255, 255, 255}, mx[4] = {0, 0, 0, 0};
    unsigned long long sum[4] = {0, 0, 0, 0};
    for (std::uint32_t v : px)
      for (int c = 0; c < 4; ++c) {
        const unsigned b = (v >> (8 * c)) & 255;
        mn[c] = std::min(mn[c], b);
        mx[c] = std::max(mx[c], b);
        sum[c] += b;
      }
    const unsigned long long n = std::max<std::size_t>(px.size(), 1);
    char hex[8 * 9 + 1] = {};
    for (std::size_t i = 0; i < 8 && i < px.size(); ++i) std::snprintf(hex + i * 9, 10, "%08X ", static_cast<unsigned>(px[i]));
    BustedLine(0, "colorread: target page=%u fbw=%u is16=%d w=%d rows=%d usedRows=%d drawSerial=%llu hash=%016llX R[%u,%u,%llu] G[%u,%u,%llu] B[%u,%u,%llu] A[%u,%u,%llu] first8=%s",
             r.page, r.fbw, r.is16 ? 1 : 0, r.w, r.h, usedRows, static_cast<unsigned long long>(drawSerial), static_cast<unsigned long long>(hash),
             mn[0], mx[0], sum[0] / n, mn[1], mx[1], sum[1] / n, mn[2], mx[2], sum[2] / n, mn[3], mx[3], sum[3] / n, hex);
  }
  const unsigned forceBit = r.page == 0 ? 1u : r.page == 352 ? 2u : 0u;
  const bool forced = forceBit != 0 && (g_bustedPpmForce.load() & forceBit) != 0;  // a busted-phase change: dump once per page
  auto pit = ppm.find(r.page);
  if (!forced && pit != ppm.end() && (pit->second.first == hash || ms - pit->second.second < 2000)) return;
  if (r.w <= 0 || r.h <= 0) return;
  if (forced) g_bustedPpmForce &= ~forceBit;
  ppm[r.page] = {hash, ms};
  const int slot = files % 40;  // rolling set: the 41st file replaces the oldest of this run
  BustedLine(0, "ppm: colorread_%02d.ppm = page %u clk %llu", slot, r.page, static_cast<unsigned long long>(g_clock));
  const int step = std::max(1, (r.w + 639) / 640);
  const int ow = r.w / step, oh = r.h / step;
  std::error_code ec;
  const std::filesystem::path dir = userdata::Root() / L"busted";  // beside the game log, not a fixed folder of one PC
  std::filesystem::create_directories(dir, ec);
  wchar_t name[32];
  std::swprintf(name, 32, L"colorread_%02d.ppm", slot);
  if (FILE* f = _wfopen((dir / name).c_str(), L"wb")) {
    ++files;
    std::fprintf(f, "P6\n%d %d\n255\n", ow, oh);
    std::vector<unsigned char> row(static_cast<std::size_t>(ow) * 3);
    for (int y = 0; y < oh; ++y) {
      for (int x = 0; x < ow; ++x) {
        const std::uint32_t v = px[static_cast<std::size_t>(y * step) * r.w + x * step];
        row[x * 3] = v & 255;
        row[x * 3 + 1] = (v >> 8) & 255;
        row[x * 3 + 2] = (v >> 16) & 255;
      }
      std::fwrite(row.data(), 1, row.size(), f);
    }
    std::fclose(f);
  }
}

void MarkWideAlpha(const std::vector<std::uint16_t>& pages) {
  if (!WideAlphaEnabled()) return;
  for (Target* t : g_targets) {
    if (!t->tex || t->is16 || !Covers(t, pages)) continue;
    // The main scene target (page 352) is dropped by uploads and recreated nearly every refresh (1019 drops / 398 creations in the
    // 2026-12-17 log), so a mark on it never persists: it was re-set each frame (483 marks), flipping blends/alpha scale on the road,
    // the cars and the menu. Only the BUSTED camera pages (0 / 128, long-lived) are marked.
    if (t->page == 352) continue;
    t->indexedClock = g_clock;
    if (t->wideAlpha) continue;
    SetAlphaRange(t, true);
    if (BustedOn()) BustedLine(0, "target-wide-alpha: page=%u fbw=%u", t->page, t->fbw);
  }
}

// What a read of a target that GS memory does not hold yet does in this refresh.
enum class ReadWay { kRead, kCached, kNothing };
ReadWay HowToRead(const Target* t) {
  const bool cached = t->lastPx && !t->lastPx->empty();
  // already read once this refresh and drawn into since: not again (the earlier picture stays)
  if (t->readClock == g_clock) return cached ? ReadWay::kCached : ReadWay::kNothing;
  // A picture drawn anew every refresh and sampled every refresh (not a frozen one): after 30 in a row, read every 4th refresh only,
  // the draws in between decode the last read picture (a stall each frame would cost more than a slightly old picture; stale GS memory
  // instead flickered black and white)
  if (t->streak >= 30 && (g_clock & 3) != 0 && g_clock - t->readClock <= 4) return cached ? ReadWay::kCached : ReadWay::kNothing;
  return ReadWay::kRead;
}
bool CachedReadGen(const std::vector<std::uint16_t>& pages, std::uint64_t& gen) {  // (true: ReadColor would give one picture, a cached one)
  if (!g_readColorCs || !g_readCb) return false;
  int cached = 0;
  for (Target* t : g_targets) {
    if (!t->tex || !Covers(t, pages)) continue;
    t->lastUsed = g_clock;
    if (t->readSerial == t->drawSerial) continue;
    if (HowToRead(t) != ReadWay::kCached) return false;
    gen = t->lastGen;
    ++cached;
  }
  return cached == 1;
}

// The rows of a target that stand for GS memory: whole pages of those drawn or uploaded.
int ReadRows(const Target* t) {
  const int pageRows = t->is16 ? 64 : 32;
  return std::min((t->usedRows + pageRows - 1) / pageRows * pageRows, t->rows);
}
// Gathers `rows` of a target, one sample per GS pixel, into a new staging buffer (nullptr: failed). The caller maps and releases it.
ID3D11Buffer* DispatchColorRead(Target* t, int rows) {  // (gfx lock held)
  const UINT count = static_cast<UINT>(t->w * rows);
  ID3D11Buffer *buf = nullptr, *staging = nullptr;
  ID3D11UnorderedAccessView* uav = nullptr;
  D3D11_BUFFER_DESC bd = {};
  bd.ByteWidth = count * 4;
  bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
  bool ok = SUCCEEDED(g_dev->CreateBuffer(&bd, nullptr, &buf));
  if (ok) {
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.Format = DXGI_FORMAT_R32_UINT;
    ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    ud.Buffer.NumElements = count;
    ok = SUCCEEDED(g_dev->CreateUnorderedAccessView(buf, &ud, &uav));
  }
  if (ok) {
    bd.BindFlags = 0;
    bd.Usage = D3D11_USAGE_STAGING;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ok = SUCCEEDED(g_dev->CreateBuffer(&bd, nullptr, &staging));
  }
  D3D11_MAPPED_SUBRESOURCE m = {};
  ok = ok && SUCCEEDED(g_ctx->Map(g_readCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
  if (ok) {
    const u32 p[8] = {0, 0, static_cast<u32>(t->w), static_cast<u32>(rows), static_cast<u32>(g_scale), t->wideAlpha ? 1u : 0u, 0, 0};
    std::memcpy(m.pData, p, sizeof p);
    g_ctx->Unmap(g_readCb, 0);
    g_ctx->OMSetRenderTargets(0, nullptr, nullptr);  // (each batch binds its targets again)
    g_ctx->CSSetShader(g_readColorCs, nullptr, 0);
    g_ctx->CSSetConstantBuffers(0, 1, &g_readCb);
    g_ctx->CSSetShaderResources(0, 1, &t->srv);
    g_ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    g_ctx->Dispatch(static_cast<UINT>((t->w + 7) / 8), static_cast<UINT>((rows + 7) / 8), 1);
    ID3D11ShaderResourceView* noSrv = nullptr;
    ID3D11UnorderedAccessView* noUav = nullptr;
    g_ctx->CSSetShaderResources(0, 1, &noSrv);
    g_ctx->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
    g_ctx->CopyResource(staging, buf);
    if (prof::Enabled()) {
      prof::Info pi;
      pi.cat = prof::kReadback;
      prof::Mark(pi);
    }
  }
  Release(uav);
  Release(buf);
  if (!ok) Release(staging);
  return staging;
}
ColorRead TakeColorRead(Target* t, int rows, const D3D11_MAPPED_SUBRESOURCE& m) {
  ColorRead r;
  r.page = t->page;
  r.fbw = t->fbw;
  r.is16 = t->is16;
  r.wide = t->wideAlpha;
  r.w = t->w;
  r.h = rows;
  r.px = std::make_shared<const std::vector<std::uint32_t>>(static_cast<const std::uint32_t*>(m.pData),
                                                            static_cast<const std::uint32_t*>(m.pData) + static_cast<std::size_t>(t->w) * rows);
  static u64 s_readGen = 0;
  r.gen = t->lastGen = ++s_readGen;
  t->lastPx = r.px;
  t->lastRows = rows;
  BustedLogRead(r, t->usedRows, t->drawSerial);
  return r;
}
void EraseTarget(std::size_t i) {  // (gfx lock held)
  Target* t = g_targets[i];
  Release(t->srv);
  Release(t->rtv);
  Release(t->tex);
  delete t;
  g_targets.erase(g_targets.begin() + static_cast<std::ptrdiff_t>(i));
  ++g_targetEpoch;
  ++g_count.targetsDropped;
}

// The page rows of small target `t` (one page wide: bit k = its page k) that a target drawn later stands for as well: GS memory must get
// that one's pixels, not t's.
u64 SupersededRows(const Target* t) {
  u64 rows = 0;
  for (u32 k = 0; k < std::min(PageCount(t), 64u); ++k)
    for (const Target* o : g_targets)
      if (o != t && o->tex && o->lastDraw > t->lastDraw && CoversPage(o, t->page + k)) rows |= 1ull << k;
  return rows;
}
// An older target over the same pages that GS memory does not hold yet: once `t` is gone, a read of those pages would store its picture
// over t's newer one.
bool OlderUnreadBelow(const Target* t) {
  for (const Target* o : g_targets)
    if (o != t && o->tex && o->lastDraw < t->lastDraw && o->readSerial != o->drawSerial && Overlap(o, t->page, PageCount(t))) return true;
  return false;
}

// Small targets nobody has used for a while (gpuscale::IdleSmallTarget). One that GS memory does not hold yet is read back first,
// without waiting: the read is issued in one refresh and collected, when the GPU is done, in a later one; only then is it freed.
void FreeIdleTargets(std::vector<ColorRead>& out) {
  out.clear();
  if (!g_readColorCs || !g_readCb) return;
  struct Pending {
    Target* t;
    u64 serial, used;
    int rows;
    ID3D11Buffer* staging;
  };
  static std::vector<Pending> pending;
  constexpr std::size_t kInFlight = 4;
  if (g_targets.empty() && pending.empty()) return;
  const stall::StepGuard step(stall::Site::GsIdleTargets);
  const GsLockGuard lock;
  for (std::size_t i = 0; i < pending.size();) {
    Pending p = pending[i];
    D3D11_MAPPED_SUBRESOURCE m = {};
    const HRESULT hr = g_ctx->Map(p.staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
      ++i;
      continue;
    }
    const auto it = std::find(g_targets.begin(), g_targets.end(), p.t);  // (it may be gone, its address taken by a new one)
    const bool same = it != g_targets.end() && p.t->idleRead && p.t->drawSerial == p.serial && p.t->lastUsed == p.used;
    if (SUCCEEDED(hr)) {
      if (same) {
        out.push_back(TakeColorRead(p.t, p.rows, m));
        out.back().skipRows = SupersededRows(p.t);  // (as it is now: another target may have been drawn since the read was issued)
        EraseTarget(static_cast<std::size_t>(it - g_targets.begin()));
      }
      g_ctx->Unmap(p.staging, 0);
    }
    if (!same && it != g_targets.end()) p.t->idleRead = false;
    Release(p.staging);
    pending.erase(pending.begin() + static_cast<std::ptrdiff_t>(i));
  }
  for (std::size_t i = 0; i < g_targets.size() && pending.size() < kInFlight;) {
    Target* t = g_targets[i];
    if (t->idleRead || !gpuscale::IdleSmallTarget(t->fbw, g_clock, t->lastUsed)) {
      ++i;
      continue;
    }
    if (OlderUnreadBelow(t)) {
      t->lastUsed = g_clock;  // (kept, and asked again later)
      ++i;
      continue;
    }
    const int rows = ReadRows(t);
    const u32 pages = PageCount(t);
    const u64 all = pages >= 64 ? ~0ull : (1ull << pages) - 1;
    if (t->readSerial == t->drawSerial || rows <= 0 || SupersededRows(t) == all) {  // GS memory holds its picture already, or needs none of it
      EraseTarget(i);
      continue;
    }
    if (ID3D11Buffer* staging = DispatchColorRead(t, rows)) {
      t->idleRead = true;
      pending.push_back({t, t->drawSerial, t->lastUsed, rows, staging});
    } else {
      t->lastUsed = g_clock;  // (tried again later)
    }
    ++i;
  }
}

int ReadColor(const std::vector<std::uint16_t>& pages, std::vector<ColorRead>& out) {
  out.clear();
  if (!g_readColorCs || !g_readCb) return -1;
  std::vector<Target*> need, all;  // (all: those whose pictures `out` gets)
  bool stale = false;
  for (Target* t : g_targets) {
    if (!t->tex || !Covers(t, pages)) continue;
    t->lastUsed = g_clock;
    if (t->lowresClock == g_clock + 1) ++g_count.lowresAlphaRead;
    if (t->readSerial == t->drawSerial) continue;  // GS memory already holds its current picture
    switch (HowToRead(t)) {
      case ReadWay::kRead: need.push_back(t); all.push_back(t); break;
      case ReadWay::kCached: all.push_back(t); break;
      case ReadWay::kNothing: stale = stale || !t->readSerial; break;
    }
  }
  if (all.empty()) return stale ? -1 : 0;
  // The older picture first: the caller stores them in this order, and where two targets stand for the same memory the newer one counts.
  std::sort(all.begin(), all.end(), [](const Target* a, const Target* b) { return a->lastDraw < b->lastDraw; });
  const auto cachedRead = [](const Target* t) {
    ColorRead r;
    r.page = t->page;
    r.fbw = t->fbw;
    r.is16 = t->is16;
    r.wide = t->wideAlpha;
    r.w = t->w;
    r.h = t->lastRows;
    r.px = t->lastPx;
    r.gen = t->lastGen;
    return r;
  };
  if (need.empty()) {
    for (const Target* t : all) out.push_back(cachedRead(t));
    return 1;
  }
  const stall::StepGuard step(stall::Site::GsReadColor);
  Flush();  // (a pending batch may draw into them)
  const GsLockGuard lock;
  const auto t0 = std::chrono::steady_clock::now();
  for (Target* t : all) {
    if (std::find(need.begin(), need.end(), t) == need.end()) {
      out.push_back(cachedRead(t));
      continue;
    }
    const int rows = ReadRows(t);
    if (rows <= 0) continue;
    stall::Step(stall::Site::GsReadColor);
    ID3D11Buffer* staging = DispatchColorRead(t, rows);
    D3D11_MAPPED_SUBRESOURCE m = {};
    stall::Scope colorHold(stall::Site::GsColorMap);
    const std::uint64_t mapT0 = stall::g_on ? __rdtsc() : 0;
    const bool ok = staging && SUCCEEDED(g_ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m));  // (waits for the GPU: once per picture, not per frame)
    if (stall::g_on) perf::NoteColorMap(__rdtsc() - mapT0);
    colorHold.Stop();
    if (ok) {
      stall::Step(stall::Site::GsReadCopy);
      out.push_back(TakeColorRead(t, rows, m));
      g_ctx->Unmap(staging, 0);
    }
    Release(staging);
    if (!ok) {
      out.clear();
      return -1;
    }
  }
  for (Target* t : need) {  // (all of them read: now they count as current)
    t->streak = t->readSerial && g_clock - t->readClock <= 4 ? std::min(t->streak + 1, 1000u) : 0;
    t->readSerial = t->drawSerial;
    t->readClock = g_clock;
  }
  if (BustedOn() && out.size() > 1) {
    static std::uint64_t multiMs = 0;
    static int multiN = 0;
    const std::uint64_t ms = BustedMs();
    if (multiN < 40 || ms - multiMs >= 1000) {
      ++multiN;
      multiMs = ms;
      std::string d;
      for (const ColorRead& r : out) d += (d.empty() ? "" : " ") + std::to_string(r.page) + "/" + std::to_string(r.fbw) + "/" + std::to_string(r.is16 ? 1 : 0);
      BustedLine(5, "readcolor: multi n=%zu [%s]", out.size(), d.c_str());
    }
  }
  perf::Add(perf::g.colorReadbacks, need.size());
  perf::Add(perf::g.colorReadNs,
            static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count()));
  return out.empty() ? -1 : 1;
}

void NoteForLog(const std::string& text) { AddScaleNote(text); }

bool BustedOn() {
  static const bool on = [] { const char* e = std::getenv("HP2_BUSTED_LOG"); return e && e[0] == '1'; }();
  return on;
}
std::uint64_t BustedMs() {
  static const auto t0 = std::chrono::steady_clock::now();
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
}
void BustedLine(int cls, const char* fmt, ...) {
  if (!BustedOn()) return;
  (void)cls;
  char text[900];
  const std::uint64_t ms = BustedMs();
  const int n = std::snprintf(text, sizeof text, "[ms=%llu clk=%llu] ", static_cast<unsigned long long>(ms), static_cast<unsigned long long>(g_clock));
  va_list args;
  va_start(args, fmt);
  std::vsnprintf(text + n, sizeof text - static_cast<std::size_t>(n), fmt, args);
  va_end(args);
  // Kinds: 0 colorread, 1 colortex, 2 into352 (throttled 1/s, per-kind cap 2000), 3 target-life, 4 busted-phase, 5 other (always logged)
  const char* body = text + n;
  static const char* const kPrefix[] = {"colorread:", "colortex:", "into352:", "target-life:", "busted-phase:"};
  int kind = 5;
  for (int i = 0; i < 5; ++i)
    if (std::strncmp(body, kPrefix[i], std::strlen(kPrefix[i])) == 0) kind = i;
  const bool verbose = g_clock < g_bustedVerboseUntil.load();
  // page 352 content / tuple changes are never throttled (the callers log them only when the hash / tuple changed)
  const bool force = kind >= 2 || verbose || std::strstr(body, "page=352") || std::strstr(body, "used_targets=[352") || std::strstr(body, ",352,");
  static std::uint64_t lastMs[3] = {};
  static int total = 0, perKind[6] = {};
  static bool exitHooked = false;
  std::string flush;
  {
    std::lock_guard<std::mutex> lk(g_bustedMutex);
    if (!exitHooked) {
      exitHooked = true;
      std::atexit([] {  // the ring (latest lines after a cap) goes straight to the game log: the notes are drained by the main loop, which is gone by then
        std::lock_guard<std::mutex> lk2(g_bustedMutex);
        if (g_bustedRing.empty()) return;
        if (FILE* f = _wfopen(GameLogPath().c_str(), L"ab")) {
          for (const std::string& s : g_bustedRing) std::fprintf(f, "gpu: ring-exit: %s\n", s.c_str());
          std::fclose(f);
        }
      });
    }
    if (kind < 3 && !force && lastMs[kind] != 0 && ms - lastMs[kind] < 1000) return;
    if (kind < 3) lastMs[kind] = ms ? ms : 1;
    if (kind == 4) {  // a phase change: the latest context so far goes out first
      for (const std::string& s : g_bustedRing) flush += s + "; ";
      g_bustedRing.clear();
    }
    if (total >= 8000 || perKind[kind] >= 2000) {
      g_bustedRing.push_back(text);
      if (g_bustedRing.size() > 200) g_bustedRing.pop_front();
      if (kind != 4) return;  // (a phase line itself is still written below)
    } else {
      ++total;
      ++perKind[kind];
    }
  }
  if (!flush.empty()) AddScaleNote("ring-flush: " + flush);
  AddScaleNote(text);
}
bool BustedGate(std::uint64_t key, std::uint64_t hash) {
  static std::mutex m;
  static std::map<std::uint64_t, std::pair<std::uint64_t, std::uint64_t>> last;  // key -> (hash, ms of the last true)
  const std::uint64_t now = BustedMs();
  std::lock_guard<std::mutex> lk(m);
  auto it = last.find(key);
  if (it != last.end() && it->second.first == hash && now - it->second.second < 1000) return false;
  last[key] = {hash, now};
  return true;
}
std::uint64_t BustedHash(const std::uint32_t* p, std::size_t n) {
  std::uint64_t h = 1469598103934665603ull;
  for (std::size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
  return h;
}
std::uint64_t HdEvicted() { return g_hdEvictedPublic; }
void ReloadHd() { g_hdReloadAsked = true; }

std::string TakeScaleNotes() {
  std::string out;
  std::lock_guard<std::mutex> lk(g_scaleNotesMutex);
  out.swap(g_scaleNotes);
  return out;
}

std::string StatsText() {
  if (g_tried && !g_ok) return "unavailable: " + g_error;
  if (!g_tried) return "not started (no primitive drawn yet)";
  const Counters& c = g_count;
  const Counters& r = g_reported;
  char line[320];
  std::snprintf(line, sizeof line,
                "%llu primitives in %llu batches, %llu game frames (ticks, not swap-chain presents: see 'swaps'); %llu texture uploads, %zu cached; %zu targets, %zu depth buffers; "
                "%llu self-sampling copies, %llu uploads into targets, %llu approximated blends, %llu targets dropped by uploads",
                static_cast<unsigned long long>(c.prims - r.prims), static_cast<unsigned long long>(c.batches - r.batches),
                static_cast<unsigned long long>(c.presents - r.presents), static_cast<unsigned long long>(c.textureUploads - r.textureUploads),
                g_textures.size(), g_targets.size(), g_depthBuffers.size(), static_cast<unsigned long long>(c.feedbackCopies - r.feedbackCopies),
                static_cast<unsigned long long>(c.uploads - r.uploads), static_cast<unsigned long long>(c.approximations - r.approximations),
                static_cast<unsigned long long>(c.targetsDropped - r.targetsDropped));
  const u64 readbacks = c.readbacks - r.readbacks;
  const u64 fbPixels = c.feedbackPixels - r.feedbackPixels;
  const u64 conversions = c.alphaConversions - r.alphaConversions;
  const u64 copies = c.channelCopies - r.channelCopies;
  g_reported = g_count;
  std::string out = line;
  out += "; " + std::to_string(readbacks) + " depth read-backs";
  out += "; self-sampling copies " + std::to_string(fbPixels / 1000000) + " MPix";
  out += "; " + std::to_string(conversions) + " alpha-range conversions";
  if (copies) out += "; " + std::to_string(copies) + " channel copies";
  if (c.lowresBatches)  // (heavy dust at half resolution; then what read the unwritten alpha in the same refresh, since start)
    out += "; low-resolution dust batches " + std::to_string(c.lowresBatches) + " (triangles " + std::to_string(c.lowresTriangles) + ", of them invisible and left out " + std::to_string(c.lowresSkipped) +
           "; alpha read after: blends " + std::to_string(c.lowresAlphaBlend) + ", sampled " +
           std::to_string(c.lowresAlphaSampled) + ", read-backs " + std::to_string(c.lowresAlphaRead) + ")";
  if (CtxCheckOn()) out += "; context check: " + std::to_string(g_ctxForeign) + " foreign of " + std::to_string(g_ctxChecks) +
                         (GetModuleHandleW(L"RTSSHooks64.dll") ? " (RTSS hooks loaded)" : "");
  out += "; scale " + std::to_string(g_scale) + "x; " + shadercache::Summary();
  if (!g_hdTextures.empty())  // texture pack replacements on the GPU (kept for the run, ADR 0018)
    out += "; " + std::to_string(g_hdTextures.size()) + " replacements (" + std::to_string(g_hdBytes >> 20) + " MB of " +
           (HdBudget() ? std::to_string(HdBudget() >> 20) + " MB budget" : std::string("no budget")) + ", " + std::to_string(g_hdEvicted) +
           " evicted, " + std::to_string(g_hdEvictedBytes >> 20) + " MB)";
  if (g_hdUploads) {
    char up[128];
    std::snprintf(up, sizeof up, "; HD uploads %llu (%.1f ms, at most %.2f ms)", static_cast<unsigned long long>(g_hdUploads),
                  static_cast<double>(g_hdUploadNs) / 1e6, static_cast<double>(g_hdUploadMaxNs) / 1e6);
    out += up;
    g_hdUploads = g_hdUploadNs = g_hdUploadMaxNs = 0;
  }
  if (g_pack.hd + g_pack.loading + g_pack.none > g_packReported.hd + g_packReported.loading + g_packReported.none) {
    out += "; pack uploads: " + std::to_string(g_pack.hd - g_packReported.hd) + " HD, " + std::to_string(g_pack.loading - g_packReported.loading) +
           " loading, " + std::to_string(g_pack.none - g_packReported.none) + " without";
    g_packReported = g_pack;
  }
  if (!g_slotTrace.empty()) {
    out += "; HP2_TEX_TRACE: " + std::to_string(g_nearFlips) + " near-copy switches" + g_traceNotes;
    g_traceNotes.clear();
  }
  if (!g_ringReported) {  // once, at the first report: which buffer path was chosen (HP2_GPU_RING=0 forces the old one)
    g_ringReported = true;
    out += std::string("; buffers: vertex ") + (g_ringVb ? "ring" : "per-batch discard") + ", constants " +
           (g_cbRing && g_ctx1 ? "ring (D3D11.1 offsetting)" : "per-draw discard");
  }
  out += "; targets:";  // page (width, bits, rows used)
  for (const Target* t : g_targets) {
    char one[64];
    std::snprintf(one, sizeof one, " %u(w%u,%s,%d)", t->page, t->fbw, t->is16 ? "16" : "32", t->usedRows);
    out += one;
  }
  for (const auto& [reg, n] : g_approxAlpha) {  // which blends were approximated
    char one[64];
    std::snprintf(one, sizeof one, "; ALPHA %llX x%llu", static_cast<unsigned long long>(reg), static_cast<unsigned long long>(n));
    out += one;
  }
  g_approxAlpha.clear();
  std::vector<std::pair<u64, std::string>> notes;  // the most frequent first (log lines are limited)
  for (const auto& [what, n] : g_notes) notes.emplace_back(n, what);
  std::sort(notes.rbegin(), notes.rend());
  for (std::size_t i = 0; i < notes.size() && i < 6; ++i) {
    char one[128];
    std::snprintf(one, sizeof one, "; not rendered: %s x%llu", notes[i].second.c_str(), static_cast<unsigned long long>(notes[i].first));
    out += one;
  }
  g_notes.clear();
  return out;
}

}  // namespace gpu
