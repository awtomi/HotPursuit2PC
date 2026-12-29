// The HUD / text mask of the sharpening pass (ADR 0053): where the race HUD and sharpened text were drawn, as a small grid
// over the GS frame that travels with the presented picture. Pure (no D3D), unit tested in tests/test_hud_mask.cpp.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace hudmask {

// State::scissor's unused bit 47 (bit 31 is gpuscale::kFontMenuBit): a HUD or text primitive the sharpening must leave alone. Not kHudSharpBit (bit 15), which
// HP2_HUD_SHARP=0 and HP2_MENU_SHARP=0 clear.
constexpr std::uint64_t kBit = 1ull << 47;
constexpr int kCell = 4;                       // GS pixels per cell, each way
constexpr int kW = 128, kH = 112;              // cells: a 512 x 448 frame
constexpr float kFrameW = kW * kCell, kFrameH = kH * kCell;

struct Grid {
  std::uint8_t cell[kH][kW];  // 0 free, 255 left alone
};
inline void Clear(Grid& g) { std::memset(g.cell, 0, sizeof g.cell); }

// Marks the box [x0, x1) x [y0, y1) (GS pixels of the frame buffer) with one cell of margin, so the mask sampled smoothly is
// still full everywhere inside the box. False: nothing marked (empty, outside the frame, or over a quarter of it: fades,
// dimming and letterbox bars are not HUD).
inline bool Mark(Grid& g, float x0, float y0, float x1, float y1) {
  x0 = std::max(x0, 0.0f);
  y0 = std::max(y0, 0.0f);
  x1 = std::min(x1, kFrameW);
  y1 = std::min(y1, kFrameH);
  if (!(x1 > x0 && y1 > y0)) return false;  // (also NaN)
  if ((x1 - x0) * (y1 - y0) > kFrameW * kFrameH * 0.25f) return false;
  const int cx0 = std::max(static_cast<int>(x0 / kCell) - 1, 0), cy0 = std::max(static_cast<int>(y0 / kCell) - 1, 0);
  const int cx1 = std::min(static_cast<int>(std::ceil(x1 / kCell)) + 1, kW), cy1 = std::min(static_cast<int>(std::ceil(y1 / kCell)) + 1, kH);
  for (int y = cy0; y < cy1; ++y) std::memset(&g.cell[y][cx0], 255, static_cast<std::size_t>(cx1 - cx0));
  return true;
}

// The mask of each frame buffer being drawn (GS thread). A buffer's boxes stay until the first draw into it after its picture
// was taken: that draw starts the buffer's next frame.
struct Collector {
  struct Slot {
    const void* key = nullptr;
    bool shown = false;
    Grid grid = {};
  };
  Slot slot[4];
  int next = 0;

  Slot* Find(const void* key) {
    for (Slot& s : slot)
      if (s.key == key) return &s;
    return nullptr;
  }
  void Drawn(const void* key) {  // any primitive drawn into `key`, before its own box
    if (Slot* s = Find(key); s && s->shown) {
      s->shown = false;
      hudmask::Clear(s->grid);
    }
  }
  Grid& For(const void* key) {  // where the boxes of `key` go
    if (Slot* s = Find(key)) return s->grid;
    Slot& s = slot[next];
    next = (next + 1) % 4;
    s.key = key;
    s.shown = false;
    hudmask::Clear(s.grid);
    return s.grid;
  }
  const Grid* Show(const void* key) {  // the picture of `key` is taken; nullptr: nothing was ever marked in it
    Slot* s = Find(key);
    if (!s) return nullptr;
    s->shown = true;
    return &s->grid;
  }
  void Reset() {
    for (Slot& s : slot) s.key = nullptr, s.shown = false;
    next = 0;
  }
};

// What goes to the window thread with a picture.
struct Shot {
  bool sharpen = false;  // false: a menu screen, or no mask was collected for this picture (the fields below are stale)
  float x = 0, y = 0, w = 0, h = 0;  // the picture's rectangle in the frame buffer (GS pixels)
  Grid grid = {};
};

// No sharpening while a film plays and for the kFilmHold presents after it: any film's last picture can still be up, fading
// out (the number is that of the side bars' longest movie tail, but this count does not depend on the bars). Call once per
// present; `left` is the caller's count. True: leave this picture unsharpened.
constexpr int kFilmHold = 120;
inline bool FilmHold(int& left, bool film) {
  if (film) {
    left = kFilmHold;
    return true;
  }
  if (left <= 0) return false;
  --left;
  return true;
}

// One channel of the sharpening filter: the CPU copy of PSSharpen (d3d11_present.cpp), for the unit test. c the pixel, n s w e
// its neighbours one window pixel away, all 0..1.
inline float SharpenValue(float c, float n, float s, float w, float e, float strength, float mask) {
  const float lo = std::min({c, n, s, w, e}), hi = std::max({c, n, s, w, e});
  const float k = strength * (1.0f - mask) * std::sqrt(std::clamp(std::min(lo, 1.0f - hi) / std::max(hi, 1.0f / 255.0f), 0.0f, 1.0f));
  return std::clamp((c - k * (n + s + w + e)) / (1.0f - 4.0f * k), 0.0f, 1.0f);
}

}  // namespace hudmask
