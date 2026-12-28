// The five NFS HP2 logos (EN and FR loading pages, title, EN and FR menu corner), for hp2-texup: the Real-ESRGAN photo model at 4x,
// then the small print the model breaks is drawn again (ADR 0026, "Logos"). Names, boxes and words only, never pictures.
// Images are BGRA, straight alpha, as texture_pack reads and writes them.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "sharp_art.h"  // art::Pt, art::Poly, art::SdPoly

namespace texup {

inline constexpr std::uint32_t kLogoScale = 4;          // always, whatever the pack's scale
inline constexpr const char* kLogoClass = "logo2";      // the quality record's class: any other one means the file is from before
inline constexpr const char* kLogoClassBefore = "logo1";  // small print redrawn, letters as the model left them (logo_geom.h not run)

struct LogoArt {
  const char* key;               // <hash>-<w>x<h>: the original's file name without ".png"
  int tmX0, tmY0, tmX1, tmY1;    // the "TM" in 4x pixels; all 0: none is redrawn
  bool copyright;                // the title's copyright line is redrawn too
};
inline constexpr LogoArt kLogoArt[] = {
    {"3361A69E988F55C9-512x184", 1577, 423, 1612, 442, false},  // loading page, English
    {"70EC7019CDD5018C-512x184", 1577, 423, 1612, 442, false},  // loading page, French
    {"9379EBEC8F4DC01A-512x448", 1585, 795, 1620, 814, true},   // title
    {"7BB821C724420A72-296x80", 0, 0, 0, 0, false},             // menu corner, English ("TM" unreadable in the original too)
    {"3BF7AAE9E9266E00-296x80", 0, 0, 0, 0, false},             // menu corner, French
};

inline const LogoArt* FindLogo(const std::string& key) {
  for (const LogoArt& l : kLogoArt)
    if (key == l.key) return &l;
  return nullptr;
}

namespace logo {

struct Image {
  std::vector<std::uint32_t>& px;
  int w, h;
  float opaque;  // the file alpha that means fully opaque (the original's largest)
};

// Source over destination; coverage 0..1.
inline void Blend(std::uint32_t& d, float r, float g, float b, float coverage, float opaque) {
  const float sa = std::clamp(coverage, 0.0f, 1.0f);
  if (sa <= 0.0f) return;
  const float da = std::min(1.0f, static_cast<float>(d >> 24) / opaque), keep = da * (1.0f - sa), oa = sa + keep;
  const auto mix = [&](float s, int shift) {
    return static_cast<std::uint32_t>(std::lrint(std::clamp((s * sa + static_cast<float>((d >> shift) & 0xFF) * keep) / oa, 0.0f, 255.0f)));
  };
  d = static_cast<std::uint32_t>(std::lrint(oa * opaque)) << 24 | mix(r, 16) << 16 | mix(g, 8) << 8 | mix(b, 0);
}

// The old "TM" out, clean letters in its place: same place, height and slant, in the old mark's own brightest tones.
inline void RedrawTm(Image& img, int x0, int y0, int x1, int y1) {
  constexpr int kRight = 36;    // width of the cleared span of a row
  constexpr float kLean = 0.45f;  // the cleared region leans with the mark, so the letter next to it is not sampled
  constexpr float kSlant = 0.36f;
  if (x0 < 8 || y0 < 8 || x1 + 16 >= img.w || y1 + 8 >= img.h) return;
  const std::vector<std::uint32_t> orig = img.px;
  const auto at = [&](int x, int y) { return static_cast<std::size_t>(y) * static_cast<std::size_t>(img.w) + static_cast<std::size_t>(x); };

  struct Tone { float r, g, b; };
  const auto tone = [&](int ya, int yb) {  // the average of the brightest 15 %
    std::vector<std::pair<int, std::uint32_t>> l;
    for (int y = ya; y < yb; ++y)
      for (int x = x0; x < x1; ++x) {
        const std::uint32_t c = orig[at(x, y)];
        l.emplace_back(static_cast<int>(((c >> 16) & 0xFF) + ((c >> 8) & 0xFF) + (c & 0xFF)), c);
      }
    std::stable_sort(l.begin(), l.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    const std::size_t n = std::max<std::size_t>(1, std::min(l.size(), static_cast<std::size_t>(std::lrint(static_cast<double>(l.size()) * 0.15))));
    Tone t{0, 0, 0};
    for (std::size_t i = 0; i < n && i < l.size(); ++i)
      t.r += static_cast<float>((l[i].second >> 16) & 0xFF), t.g += static_cast<float>((l[i].second >> 8) & 0xFF), t.b += static_cast<float>(l[i].second & 0xFF);
    t.r /= static_cast<float>(n), t.g /= static_cast<float>(n), t.b /= static_cast<float>(n);
    return t;
  };
  const Tone top = tone(y0, y0 + 9), bottom = tone(y0 + 9, y1);

  // each row runs from the stripe left of the mark to the stripe right of it (all four channels)
  for (int y = y0 - 2; y <= y1 + 2; ++y) {
    const int left = static_cast<int>(std::lrint(static_cast<float>(x0 - 2) + static_cast<float>(y1 - y) * kLean)), right = left + kRight;
    if (left < 0 || right >= img.w) continue;
    const std::uint32_t a = orig[at(left, y)], z = orig[at(right, y)];
    for (int x = left + 1; x < right; ++x) {
      const float t = static_cast<float>(x - left) / static_cast<float>(kRight);
      std::uint32_t v = 0;
      for (int shift = 0; shift < 32; shift += 8) {
        const float ca = static_cast<float>((a >> shift) & 0xFF), cz = static_cast<float>((z >> shift) & 0xFF);
        v |= static_cast<std::uint32_t>(std::lrint(ca + (cz - ca) * t)) << shift;
      }
      img.px[at(x, y)] = v;
    }
  }

  const float h = static_cast<float>(y1 - y0 - 1);
  const auto place = [&](std::initializer_list<art::Pt> uv, float du) {
    art::Poly p;
    for (const art::Pt q : uv)
      p.push_back({static_cast<float>(x0) + du + q.x + (h - q.y) * kSlant, static_cast<float>(y0) + 0.5f + q.y});
    return p;
  };
  const art::Poly t = place({{0, 0}, {12, 0}, {12, 3.3f}, {7.7f, 3.3f}, {7.7f, h}, {4.3f, h}, {4.3f, 3.3f}, {0, 3.3f}}, 0.0f);
  const art::Poly m = place({{0, 0}, {3.8f, 0}, {7.5f, 8}, {11.2f, 0}, {15, 0}, {15, h}, {11.9f, h}, {11.9f, 5.6f}, {8.8f, 12}, {6.2f, 12},
                             {3.1f, 5.6f}, {3.1f, h}, {0, h}},
                            13.8f);
  for (int y = std::max(0, y0 - 4); y < std::min(img.h, y1 + 5); ++y)
    for (int x = std::max(0, x0 - 4); x < std::min(img.w, x1 + 16); ++x) {
      const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
      const float d = std::max(art::SdPoly(t, px, py), art::SdPoly(m, px, py));  // inside positive
      std::uint32_t& out = img.px[at(x, y)];
      // two dark outlines (width, opacity), then the fill
      Blend(out, 52, 14, 10, std::clamp(4.6f * 0.5f - std::abs(d) + 0.5f, 0.0f, 1.0f) * (110.0f / 255.0f), img.opaque);
      Blend(out, 52, 14, 10, std::clamp(2.6f * 0.5f - std::abs(d) + 0.5f, 0.0f, 1.0f) * (235.0f / 255.0f), img.opaque);
      const float g = std::clamp((py - static_cast<float>(y0)) / static_cast<float>(y1 + 1 - y0), 0.0f, 1.0f);
      Blend(out, top.r + (bottom.r - top.r) * g, top.g + (bottom.g - top.g) * g, top.b + (bottom.b - top.b) * g, d + 0.5f, img.opaque);
    }
}

// The outline of a text in Arial (GDI), as closed contours at an em of 1000 units, y down.
inline bool TextOutline(const wchar_t* text, std::vector<art::Poly>& out) {
  out.clear();
  const HDC dc = CreateCompatibleDC(nullptr);
  if (!dc) return false;
  const HFONT font = CreateFontW(-1000, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Arial");
  bool ok = false;
  if (font) {
    const HGDIOBJ old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);  // (opaque would put the text's background box into the path)
    if (BeginPath(dc) && TextOutW(dc, 0, 0, text, lstrlenW(text)) && EndPath(dc) && FlattenPath(dc)) {
      const int n = GetPath(dc, nullptr, nullptr, 0);
      if (n > 0) {
        std::vector<POINT> pts(static_cast<std::size_t>(n));
        std::vector<BYTE> types(static_cast<std::size_t>(n));
        if (GetPath(dc, pts.data(), types.data(), n) == n) {
          for (std::size_t i = 0; i < pts.size(); ++i) {
            if ((types[i] & ~PT_CLOSEFIGURE) == PT_MOVETO || out.empty()) out.emplace_back();
            out.back().push_back({static_cast<float>(pts[i].x), static_cast<float>(pts[i].y)});
          }
          ok = true;
        }
      }
    }
    SelectObject(dc, old);
    DeleteObject(font);
  }
  DeleteDC(dc);
  return ok;
}

struct Bounds { float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f; };
inline Bounds BoundsOf(const std::vector<art::Poly>& c) {
  Bounds b;
  for (const art::Poly& p : c)
    for (const art::Pt q : p) b.x0 = std::min(b.x0, q.x), b.y0 = std::min(b.y0, q.y), b.x1 = std::max(b.x1, q.x), b.y1 = std::max(b.y1, q.y);
  return b;
}

// Anti-aliased fill of contours (nonzero winding) in one grey: 4 sample rows per pixel, exact coverage along a row.
inline void FillContours(Image& img, const std::vector<art::Poly>& contours, float grey) {
  const Bounds b = BoundsOf(contours);
  const int xa = std::max(0, static_cast<int>(std::floor(b.x0))), xb = std::min(img.w, static_cast<int>(std::ceil(b.x1)) + 1);
  const int ya = std::max(0, static_cast<int>(std::floor(b.y0))), yb = std::min(img.h, static_cast<int>(std::ceil(b.y1)) + 1);
  if (xa >= xb) return;
  std::vector<float> cover(static_cast<std::size_t>(xb - xa));
  std::vector<std::pair<float, int>> cross;
  for (int y = ya; y < yb; ++y) {
    std::fill(cover.begin(), cover.end(), 0.0f);
    for (int s = 0; s < 4; ++s) {
      const float sy = static_cast<float>(y) + (static_cast<float>(s) + 0.5f) / 4.0f;
      cross.clear();
      for (const art::Poly& p : contours)
        for (std::size_t k = 0, n = p.size(); k < n; ++k) {
          const art::Pt u = p[k], v = p[(k + 1) % n];
          if ((u.y <= sy) != (v.y <= sy)) cross.emplace_back(u.x + (sy - u.y) * (v.x - u.x) / (v.y - u.y), v.y > u.y ? 1 : -1);
        }
      std::sort(cross.begin(), cross.end());
      int winding = 0;
      for (std::size_t k = 0; k + 1 < cross.size(); ++k) {
        winding += cross[k].second;
        if (!winding) continue;
        const float l = std::max(cross[k].first, static_cast<float>(xa)), r = std::min(cross[k + 1].first, static_cast<float>(xb));
        for (int x = static_cast<int>(l); x < xb && static_cast<float>(x) < r; ++x)
          cover[static_cast<std::size_t>(x - xa)] += std::max(0.0f, std::min(r, static_cast<float>(x + 1)) - std::max(l, static_cast<float>(x))) / 4.0f;
      }
    }
    for (int x = xa; x < xb; ++x)
      Blend(img.px[static_cast<std::size_t>(y) * static_cast<std::size_t>(img.w) + static_cast<std::size_t>(x)], grey, grey, grey,
            cover[static_cast<std::size_t>(x - xa)], img.opaque);
  }
}

// Where the title's copyright line is in the original (1x): its two halves, their rows, the cap rows and the brightest grey.
struct TitleLine {
  int part[2][2] = {};  // columns [from, to)
  int y0 = 0, y1 = 0, cap0 = 0, cap1 = 0, brightest = 0;
};
inline bool FindTitleLine(const std::vector<std::uint32_t>& orig, int w, int h, TitleLine& out) {
  constexpr int kX0 = 100, kX1 = 420, kY0 = 256, kY1 = 290;
  if (w < kX1 || h < kY1 || orig.size() < static_cast<std::size_t>(w) * static_cast<std::size_t>(h)) return false;
  const auto red = [&](int x, int y) { return static_cast<int>((orig[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] >> 16) & 0xFF); };
  TitleLine t;
  std::vector<int> xs;
  t.y0 = kY1, t.y1 = -1;
  for (int x = kX0; x < kX1; ++x) {
    bool any = false;
    for (int y = kY0; y < kY1; ++y)
      if (red(x, y) > 70) any = true, t.y0 = std::min(t.y0, y), t.y1 = std::max(t.y1, y), t.brightest = std::max(t.brightest, red(x, y));
    if (any) xs.push_back(x);
  }
  if (xs.size() < 2) return false;
  std::size_t cut = 0;
  int gap = 0;
  for (std::size_t i = 1; i < xs.size(); ++i)
    if (xs[i] - xs[i - 1] > gap) gap = xs[i] - xs[i - 1], cut = i;
  t.part[0][0] = xs.front(), t.part[0][1] = xs[cut - 1] + 1;
  t.part[1][0] = xs[cut], t.part[1][1] = xs.back() + 1;
  t.cap0 = kY1, t.cap1 = -1;  // (from the first half: it has no descenders)
  for (int y = t.y0; y <= t.y1; ++y)
    for (int x = t.part[0][0]; x < t.part[0][1]; ++x)
      if (red(x, y) > 110) t.cap0 = std::min(t.cap0, y), t.cap1 = std::max(t.cap1, y);
  if (t.cap1 < t.cap0) return false;
  out = t;
  return true;
}

// The title's "(c) 2002 Electronic Arts Inc. All rights reserved." in Arial, fitted to the original. False (picture untouched):
// the line was not found or Arial gave no outline.
inline bool RedrawCopyright(Image& img, const std::vector<std::uint32_t>& orig, int ow, int oh) {
  TitleLine t;
  if (!FindTitleLine(orig, ow, oh, t)) return false;
  std::vector<art::Poly> cap, text[2];
  if (!TextOutline(L"I", cap) || !TextOutline(L"\x00A9 2002 Electronic Arts Inc.", text[0]) || !TextOutline(L"All rights reserved.", text[1])) return false;
  const Bounds cb = BoundsOf(cap);
  if (cb.y1 <= cb.y0) return false;
  constexpr int k = static_cast<int>(kLogoScale);
  for (int y = std::max(0, (t.y0 - 2) * k); y < std::min(img.h, (t.y1 + 3) * k); ++y)
    for (int x = std::max(0, (t.part[0][0] - 3) * k); x < std::min(img.w, (t.part[1][1] + 3) * k); ++x)
      img.px[static_cast<std::size_t>(y) * static_cast<std::size_t>(img.w) + static_cast<std::size_t>(x)] = static_cast<std::uint32_t>(std::lrint(img.opaque)) << 24;
  const float sy = static_cast<float>((t.cap1 - t.cap0 + 1) * k) / (cb.y1 - cb.y0);
  for (int i = 0; i < 2; ++i) {
    const Bounds pb = BoundsOf(text[i]);
    if (pb.x1 <= pb.x0) return false;
    const float sx = static_cast<float>((t.part[i][1] - t.part[i][0]) * k) / (pb.x1 - pb.x0);
    for (art::Poly& p : text[i])
      for (art::Pt& q : p) q = {static_cast<float>(t.part[i][0] * k) + (q.x - pb.x0) * sx, static_cast<float>(t.cap0 * k) + (q.y - cb.y0) * sy};
    FillContours(img, text[i], static_cast<float>(std::max(0, t.brightest - 25)));
  }
  return true;
}

}  // namespace logo

// `big`: the 4x result (w * 4 by h * 4) of the original `orig` (w x h): the logo's small print is drawn again in it.
inline void RepairLogo(const LogoArt& art_, std::vector<std::uint32_t>& big, const std::vector<std::uint32_t>& orig, std::uint32_t w, std::uint32_t h) {
  if (big.size() != static_cast<std::size_t>(w) * h * kLogoScale * kLogoScale) return;
  std::uint32_t opaque = 0;
  for (const std::uint32_t c : orig) opaque = std::max(opaque, c >> 24);
  logo::Image img{big, static_cast<int>(w * kLogoScale), static_cast<int>(h * kLogoScale), opaque ? static_cast<float>(opaque) : 255.0f};
  if (art_.tmX1 > art_.tmX0) logo::RedrawTm(img, art_.tmX0, art_.tmY0, art_.tmX1, art_.tmY1);
  if (art_.copyright) logo::RedrawCopyright(img, orig, static_cast<int>(w), static_cast<int>(h));
}

}  // namespace texup
