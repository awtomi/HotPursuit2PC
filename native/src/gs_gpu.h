// GPU renderer of the GS command stream (ADR 0014): the primitives the software GS sets up, drawn with Direct3D 11 into
// render targets kept on the GPU per GS frame-buffer address. Opt-in with HP2_GPU=1 while it grows. Called from the GS thread
// only (presentation hand-over excepted); no D3D types leave gs_gpu.cpp.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "hud_mask.h"

namespace gpu {

// x, y: GS pixels with the drawing offset removed (sub-pixel precision kept); z: the 32-bit depth the GS compares
// (Z24 values << 8); colour 0..255; s, t, q as sent (STQ); u, v in texels (UV, already divided by 16).
struct Vertex {
  float x, y;
  std::uint32_t z;
  float r, g, b, a, s, t, q, u, v;
};
// The drawing registers of the primitive's context (raw values).
struct State {
  std::uint64_t prim, frame, zbuf, test, alpha, tex0, tex1, clamp, scissor, texa, fba, pabe, dimx, dthe;
};
// Where the texels come from: a decoded texture of the CPU cache (RGBA, w x h) or, `target`, the GPU target at TEX0's base.
struct Texture {
  std::shared_ptr<const std::uint32_t[]> pix;
  std::uint32_t w = 0, h = 0;
  bool target = false;
  std::shared_ptr<const std::uint32_t[]> palette;  // `target` read as PSMT8H (IsIndexedTarget): its 256 colours (RGBA)
  bool noPack = false;  // never dumped or replaced (ADR 0018): drawn by the GPU (stale in GS memory)
  std::uint64_t slot = 0;  // TEX0 (without CLD) and TEXA it was decoded for (texture pack diagnostics)
};

bool Enabled();  // active (SetActive) and a Direct3D 11 device
// Between frames (GS thread): draw on the GPU or not (Renderer setting, HP2_GPU), and the internal resolution (1..16x).
// Either change drops the GPU targets; the game redraws them in the next frames.
void SetActive(bool on);
void SetScale(int n);
// Dynamic resolution guard (perf round 3, L12; GS thread, between frames): the next lower scale from now on (until the
// Internal resolution setting changes), with `why` in the scale notes. Scale(): the scale drawn at.
void StepDown(const char* why);
void StepUp(const char* why);  // one level up, never above the requested scale
int Scale();
// HD texture filter (L10, ADR 0051): 0 the shader's own filter (ADR 0023: anisotropic taps, trilinear), 1 the
// GPU's sampler (mipmapped anisotropic filtering; REPEAT/CLAMP wraps only, others keep the shader's), -1 automatic.
void SetHdFilter(int filter);
// Heavy blended batches (full-screen dust) at half the internal resolution per side (ADR 0046; off by default).
void SetLowResDust(bool on);
// 16:9 race HUD at the screen's edges (gpuscale::HudEdgeShift); `on` only for a 16:9 picture with the setting on.
void SetHudEdges(bool on);
// 16:9 pictures: the game's own black letterbox bars (pre-race camera, countdown) are drawn out to both screen edges (ADR 0021).
void SetLetterboxWide(bool on);
// The game's current front-end/pause screen name from EE RAM ("" when none; main.cpp, once per refresh; any thread). The pause
// screen makes the renderer treat the picture as a menu; a change of screen clears the menu placement memory.
void SetScreenName(const char* name);
// The game's main memory, for the font tables that the even letters read (ADR 0054). Once, before the first frame; read by helper threads.
void SetGuestRam(const std::uint8_t* ram, std::size_t bytes);
std::uint32_t ScreenHash();  // hash of the current screen name (0: none known); diagnostics
void SetAnisotropy(int taps);  // 1 (off) .. 16: taps along the long axis of a pixel's footprint on texture-pack textures (ADR 0023)
// The last presented frame was a front-end menu screen whose elements are anchored to the 16:9 frame (the side bars then know
// their content is the 4:3 band and leave what is drawn outside it alone).
bool FrontEndAnchored();
// The front end's blueprint grid was drawn out to both edges of the 16:9 frame (the side bars have nothing to cover then).
bool FrontEndGridFull();
void DropAll();
void Triangle(const State& st, const Texture& tex, const Vertex v[3]);
void Sprite(const State& st, const Texture& tex, const Vertex& a, const Vertex& b);
// TEX0's texture is a GPU target (same base, width and a format the target holds): sample it instead of GS memory.
bool IsTarget(std::uint64_t tex0);
// TEX0 reads a GPU target's alpha as PSMT8H indices and the target can give them (ADR 0047): draw with `target` and the palette.
bool IsIndexedTarget(std::uint64_t tex0);
// A sprite that copies a channel between 32-bit buffers through 16-bit views of a page (channel_copy.h), done on the targets that
// hold them; false: not such a sprite, or no target holds the pages. `read` gives rows [y, y + h) of a CT32 buffer in GS memory
// (bw * 64 pixels each), for rows no target has drawn.
using ReadMemory = void (*)(std::uint32_t bp, std::uint32_t bw, int y, int h, std::vector<std::uint32_t>& rgba);
bool CopyChannel(const State& st, const Vertex& a, const Vertex& b, ReadMemory read);
// A host-to-local transfer wrote this rectangle (GS pixels) of a buffer: when a GPU target holds that buffer, its pixels
// (RGBA, w x h) go into the target.
bool HoldsBuffer(std::uint32_t bp, std::uint32_t bw);
void Uploaded(std::uint32_t bp, std::uint32_t bw, int x, int y, int w, int h, const std::vector<std::uint32_t>& rgba);
// The refresh's picture: copies the displayed rectangle of the target at DISPFB's base for the window thread. False: no
// GPU target there (the caller shows GS memory the software way). `fresh`: false when the picture is the last one again (nothing
// was copied; present_repeat.h; HP2_PRESENT_REPEAT=1 copies and reports every refresh).
bool Present(std::uint64_t dispfb, int x, int y, int w, int h, bool* fresh);
// The renderer's video memory, as measured at the latest presents (stutter.log, any thread; "" before the first measurement).
std::string VideoMemoryText();
// Sharpening is on (ADR 0053): collect the HUD / text mask that travels with each picture. Off: nothing is collected. GS thread.
void SetSharpenMask(bool on);
// Window thread: the last picture (ID3D11ShaderResourceView*, AddRef'd; release with ReleaseFrame) or nullptr. shot: that
// picture's mask, or sharpen = false when it must not be sharpened.
void* AcquireFrame(int* w, int* h, hudmask::Shot* shot = nullptr);
void ReleaseFrame(void* srv);
// A local-to-host transfer of a depth buffer the GPU holds (the game reads depth around the sun to hide its glare behind
// scenery): Z values (32-bit) of the GS-pixel rectangle, read from the GPU. False: no GPU depth buffer holds it.
bool ReadDepth(std::uint32_t bp, int x, int y, int w, int h, std::vector<std::uint32_t>& z);
// A draw samples GS memory that a GPU target stands for with a format the target cannot be sampled as (the indexed T8/T4 read of a
// frame buffer: the colour channels as palette indices). The target's picture, one pixel per GS pixel as r | g << 8 | b << 16 |
// a << 24 (alpha in GS units), in the GS pixels of its buffer.
struct ColorRead {
  std::uint32_t page = 0, fbw = 0;
  bool is16 = false;
  bool wide = false;  // ADR 0043: alpha in 0..255 (wide-alpha target), not GS units
  int w = 0, h = 0;
  std::shared_ptr<const std::vector<std::uint32_t>> px;  // shared with the target's cache (no 1 MB copy per served read)
  std::uint64_t gen = 0;  // generation of the picture: changes only with a real read-back
  std::uint64_t skipRows = 0;  // FreeIdleTargets: page rows (bit k: the k-th 32 or, 16-bit, 64 lines) that a newer target holds, not to be stored
};
// The same-refresh cache of the target ReadColor would serve first for `pages` would be served again: its generation in `gen`
// (false: a real read-back, a throttle without cache or nothing to read is due). Lets the caller memoise on the generation.
bool CachedReadGen(const std::vector<std::uint16_t>& pages, std::uint64_t& gen);
// Reads back every target covering `pages` whose picture GS memory does not hold yet (drawn into since the last read; waits for the
// GPU, so only on demand). 0: GS memory is current already; 1: `out` holds pictures to store into GS memory; -1: not possible (no
// shader, failed, or already read this refresh and drawn into since: the caller keeps the stale memory).
int ReadColor(const std::vector<std::uint16_t>& pages, std::vector<ColorRead>& out);
// Once per refresh, after Present: frees small targets long unused (at most a few per refresh, never waiting for the GPU). `out`
// holds the pictures of those just freed, to store into GS memory before anything else reads it.
void FreeIdleTargets(std::vector<ColorRead>& out);
// ADR 0043: a draw reads these GS pages as PSMT8H, whose index is the alpha byte of a GPU target. Targets covering them keep alpha
// as a / 255 (HP2_WIDE_ALPHA=0: never), their pixels converted, until a blend with Ad arrives some refreshes after the last such read.
void MarkWideAlpha(const std::vector<std::uint16_t>& pages);
// Counts every draw or upload into any target (GS thread): an answer that came from ReadColor holds only while it stays the same.
std::uint64_t DrawSerial();
// Development: the last picture on the CPU (BGRA), for test screenshots.
bool ReadFrame(std::vector<std::uint32_t>& bgra, int* w, int* h);
// A GS feature the GPU path does not render yet, counted (perf line) so the gaps that matter show up.
void Note(const char* what);
// Some GPU target covers one of these GS pages (its contents there are on the GPU, not in GS memory).
bool CoversPages(const std::vector<std::uint16_t>& pages);
std::string CoversDesc(std::uint16_t page);  // log only
// Changes whenever a target or depth buffer is created or dropped, or a target covers more rows: what CoversPages answers (and
// which target a draw uses) cannot change while this stays the same (GS thread).
std::uint64_t TargetEpoch();
// An upload rewrote these GS pages in GS memory: targets covering them stand for older contents and are dropped (GS memory
// is the truth there again).
unsigned MemoryWritten(const std::vector<std::uint16_t>& pages);  // returns the number of targets dropped
std::string TakeScaleNotes();  // scale fallback notes since the last call (cleared on read), for the game log
void ReloadHd();  // the HD Textures setting changed: release every replacement and ask again (applied by the GS thread between frames; any thread)
std::uint64_t HdEvicted();  // replacements dropped for the video memory budget so far (any thread)
void NoteForLog(const std::string& text);  // a line for the game log with the scale notes (any thread)
// HP2_BUSTED_LOG=1 diagnostics: lines prefixed [ms=<since start> clk=<GS clock>] into <exe>.log (colorread/colortex/into352 throttled to 1/s unless page 352 or a 600-tick verbose window after a screen change; 8000 lines, 2000 per kind, then a 200-line ring flushed on phase change and at exit).
bool BustedOn();
void BustedLine(int cls, const char* fmt, ...);
// True when `hash` differs from the last one answered true for `key`, or >= 1 s passed since then (change-driven dedupe).
bool BustedGate(std::uint64_t key, std::uint64_t hash);
std::uint64_t BustedHash(const std::uint32_t* p, std::size_t n);
std::uint64_t BustedMs();
std::string StatsText();  // draws, batches, targets, textures, unsupported cases since the last call

}  // namespace gpu
