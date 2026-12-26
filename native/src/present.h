// Direct3D 11 presenter of the native runtime (ADR 0013, stage 1). Owned by the window thread: the PS2 frame is uploaded as a
// texture, optionally anti-aliased (FXAA), and drawn with a post-processing shader (scaling filter, aspect,
// scanlines; sharpening is a second pass in window pixels, ADR 0053); the settings overlay is blended on top. No D3D types leave d3d11_present.cpp.
#pragma once
#include <cstdint>
#include <string>

#include "hud_mask.h"
#include "overlay.h"

struct HWND__;

namespace present {

bool Init(HWND__* window);  // false: D3D11 or the shader compiler is unavailable (the caller keeps GDI)
void Shutdown();
void Resize();              // after the window's client size changed
// Waits (at most `ms`) until the swap chain can take another picture, without holding the graphics lock: a Present made
// while the flip queue is full blocks, and the GS thread's renderer would wait for the lock all that time (P5). No effect
// without a waitable swap chain (HP2_NO_WAITABLE=1 or an old system).
void WaitForFrameSlot(unsigned ms);
// Refresh rate (Hz) of the monitor the window is on (EnumDisplaySettingsW, ENUM_CURRENT_SETTINGS); 0 when unknown. Any thread.
// Cached per monitor and re-read when the window moves to another monitor, the display mode changes (WM_DISPLAYCHANGE: the
// next call after the cache's 1 s expiry), or InvalidateRefreshHz() is called.
double RefreshHz();
void InvalidateRefreshHz();
// Diagnostic notes (a failed Present, a removed device) since the last call, cleared on read; main.cpp writes them to <exe>.log.
std::string TakeNotes();
void Note(const char* text);     // adds a note for the game log (any thread)
// Present interval used when V-Sync is on (1 = every refresh; 0 = the default, 1). 120 fps mode on a 120 Hz+ display uses
// pacing::SyncIntervalFor. Any thread.
void SetSyncInterval(int interval);
bool TearingSupported();         // the swap chain has ALLOW_TEARING
// With V-Sync on, present with Present(0, ALLOW_TEARING) (pacing::UseTearingPresent); ignored without tearing support. Any thread.
void SetTearingPresent(bool on);
// An overlay hook on Present was seen (present_hooks.h). Detected inside Draw; any thread.
bool PresentHookSeen();
bool DeviceLost();               // a Present reported device removed / reset
// frame: BGRA (alpha ignored), overlay: premultiplied BGRA of the client size (nullptr when hidden).
// Development: the next Draw also writes the back buffer (before it is presented) as a BMP file.
void RequestShot(const char* path);
// F12: the next Draw saves the window's picture as "Hot Pursuit 2 <date> <time>.png" in `folder` (created when missing).
void RequestScreenshot(const wchar_t* folder);
// Any thread: the rectangle the game's picture filled in the window at the last Draw (x, y, w, h in client pixels, side-bar shift
// included); false before the first picture. The mouse control of the game's menus maps the pointer through it.
bool PictureRect(float out[4]);
// A second overlay layer drawn above the picture (and under the F1 menu): the startup controls card (ADR 0037 C). `pixels` is a premultiplied
// BGRA image w x h at its real size (uploaded when `changed`, drawn 1:1 at x, y + offsetY: sharp at every resolution); opacity 0..1.
struct Layer {
  const std::uint32_t* pixels = nullptr;
  int w = 0, h = 0, x = 0, y = 0, offsetY = 0;
  float opacity = 1.0f;
  bool changed = false;
};
// gpuFrame (an ID3D11ShaderResourceView*, gpuW x gpuH): the GPU renderer's picture, shown instead of `frame` (ADR 0014).
void Draw(const std::uint32_t* frame, int frameW, int frameH, bool frameChanged, const std::uint32_t* overlay, int overlayW,
          int overlayH, bool overlayChanged, const ui::Settings& s, void* gpuFrame = nullptr, int gpuW = 0, int gpuH = 0,
          int movie = 0, std::uint32_t movieSector = 0, const Layer* card = nullptr,
          const hudmask::Shot* shot = nullptr);  // shot: gpuFrame's HUD / text mask; without it nothing is sharpened (ADR 0053). movie: the full-screen movie playing (a number per movie, 0 none); its picture's non-black
                           // part fills the window at its own shape (the black around it may fall outside)

}  // namespace present
