// Dev-only frame-rate / smoothness HUD (ADR 0042). Only built with HP2_DEV_HUD.
#ifdef HP2_DEV_HUD
#include "dev_hud.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

#include "hp2_style.h"
#include "smoothness.h"

namespace devhud {
namespace {

using namespace Gdiplus;
namespace st = hp2style;

constexpr float kW = 250, kH = 74, kPad = 10, kRow = 20;
constexpr ARGB kAmber = 0xFFFF8C1A;

smooth::Tracker g_tracker;

void PanelPath(GraphicsPath& p, float w, float h, float cut) {
  const PointF pts[] = {{cut, 0.5f}, {w - 0.5f, 0.5f}, {w - 0.5f, h - cut}, {w - cut, h - 0.5f}, {0.5f, h - 0.5f}, {0.5f, cut}};
  p.AddPolygon(pts, 6);
}

void Draw(Image& out, int w, int h, const std::wstring& l1, const std::wstring& l2, const std::wstring& l3, int score, wchar_t grade) {
  out.pixels.assign(static_cast<std::size_t>(w) * h, 0);
  Bitmap bmp(w, h, w * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(out.pixels.data()));
  Graphics g(&bmp);
  g.SetSmoothingMode(SmoothingModeAntiAlias);
  g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
  g.SetPixelOffsetMode(PixelOffsetModeHalf);
  g.ScaleTransform(static_cast<float>(w) / kW, static_cast<float>(h) / kH);
  GraphicsPath panel;
  PanelPath(panel, kW, kH, 12);
  LinearGradientBrush body(PointF(0, 0), PointF(0, kH), Color(0xD0, 0x0C, 0x12, 0x18), Color(0xD8, 0x04, 0x06, 0x09));
  g.FillPath(&body, &panel);
  Pen border(Color(0xA0, 0x6A, 0x78, 0x84), 1.0f);
  g.DrawPath(&border, &panel);
  SolidBrush amber{Color(kAmber)};
  g.FillRectangle(&amber, RectF(14, 0, 60, 2));
  const float textW = kW - 2 * kPad;
  st::Plain(g, l1, RectF(kPad, 4, textW, kRow), 14, st::col::silver, st::Align::Right, false, true);
  st::Plain(g, l2, RectF(kPad, 4 + kRow, textW, kRow), 12, st::col::text, st::Align::Right);
  const ARGB c = smooth::GradeColor(score);
  st::Plain(g, l3, RectF(kPad, 4 + 2 * kRow, textW - 30, kRow), 13, st::col::dim, st::Align::Right);
  st::Outlined(g, std::wstring(1, grade), RectF(kW - kPad - 28, 2 + 2 * kRow, 28, 28), st::ItemFamily(), FontStyleBold, 22, c, st::Align::Right, 0.0f);
}

}  // namespace

bool Enabled() {
  static const bool on = [] {
    for (char** e = _environ; e && *e; ++e) {
      const char* eq = std::strchr(*e + 1, '=');
      if (eq && smooth::IsDebugEnvName(std::string_view(*e, static_cast<std::size_t>(eq - *e)))) return true;
    }
    return false;
  }();
  return on;
}

void Sample(double nowS, bool tick, unsigned lost) { g_tracker.Push(nowS, tick, lost); }

bool Update(double nowS, double targetMs, int winW, int winH, Image& img) {
  static double lastEval = -1;
  static int lastW = 0, lastH = 0;
  static std::wstring lastText;
  if (winW < 64 || winH < 64) return false;
  const bool resized = winW != lastW || winH != lastH;
  if (!resized && lastEval >= 0 && nowS - lastEval < 0.5) return false;
  lastEval = nowS;
  const smooth::Stats s = g_tracker.Evaluate(nowS, targetMs);
  if (s.n < 2) return false;
  wchar_t a[64], b[96], c[48];
  std::swprintf(a, 64, L"%.0f fps (sim %.0f)", s.fps, s.simHz);
  std::swprintf(b, 96, L"avg %.1f / p99 %.1f / max %.1f ms", s.avgMs, s.p99Ms, s.maxMs);
  std::swprintf(c, 48, L"Smoothness %d", s.score);
  const std::wstring text = std::wstring(a) + b + c + static_cast<wchar_t>(s.grade) + std::to_wstring(static_cast<unsigned>(smooth::GradeColor(s.score)));
  if (!resized && text == lastText) return false;
  lastText = text;
  lastW = winW;
  lastH = winH;
  st::Startup();
  const float scale = std::clamp(static_cast<float>(winH) / 720.0f, 0.8f, 3.0f);
  img.w = static_cast<int>(kW * scale);
  img.h = static_cast<int>(kH * scale);
  const int margin = static_cast<int>(12 * scale);
  img.x = std::max(0, winW - img.w - margin);
  img.y = margin;
  Draw(img, img.w, img.h, a, b, c, s.score, static_cast<wchar_t>(s.grade));
  return true;
}

}  // namespace devhud
#endif
