#include "theme.h"

#include <windows.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace ui {
namespace {

using hp2style::LookKind;

std::uint32_t Chan(std::uint32_t c, int shift) { return (c >> shift) & 0xFF; }
std::uint32_t Pack(std::uint32_t a, std::uint32_t r, std::uint32_t g, std::uint32_t b) { return (a << 24) | (r << 16) | (g << 8) | b; }

std::uint32_t Lighten(std::uint32_t c, float t) { return Mix(c, 0xFFFFFFFFu, t) | 0xFF000000u; }
std::uint32_t Darken(std::uint32_t c, float t) { return Mix(c, 0xFF000000u, t) | 0xFF000000u; }

// The button weights of a theme whose palette and look are filled in: the accent fills Primary, the row surface Secondary, the "bad" red
// outlines Danger.
void FillButtons(Theme& t, std::uint32_t danger, std::uint32_t primaryText) {
  const hp2style::Palette& p = t.pal;
  ButtonColors& b = t.btn;
  b.primaryFill = Mix(Mix(p.ink, p.orangeLo, 0.35f), p.orange, 0.55f) | 0xFF000000u;
  b.primaryEdge = p.orangeHi;
  b.primaryText = primaryText;
  b.secondaryFill = t.look.rowFill;
  b.secondaryEdge = (p.steelHi & 0x00FFFFFFu) | 0x96000000u;
  b.dangerEdge = danger | 0xFF000000u;
  b.dangerFill = Mix(p.ink, danger, 0.22f) | 0xFF000000u;
}

// Text on the Primary fill: the wanted colour when it reads (>= 4.5:1), else black or white, whichever reads better.
void FixPrimaryText(Theme& t) {
  ButtonColors& b = t.btn;
  if (Contrast(b.primaryText, b.primaryFill) >= kMinTextContrast) return;
  b.primaryText = Contrast(0xFFFFFFFFu, b.primaryFill) >= Contrast(0xFF000000u, b.primaryFill) ? 0xFFFFFFFFu : 0xFF000000u;
}

// F1: every text colour of the palette is nudged (as little as possible, toward white on dark surfaces, toward black on light ones) until it
// reaches 4.5:1 (WCAG AA) on every surface it can be drawn on (TextSurfaces). The selection colour `orange` is also a fill and a border:
// the adjusted value keeps its hue, and System UI keeps the exact accent in `red`. Call it last, once the surfaces and buttons are set.
void AdjustText(Theme& t) {
  hp2style::Palette& p = t.pal;
  std::vector<std::uint32_t> surfaces = TextSurfaces(t);
  surfaces.push_back(t.btn.dangerFill | 0xFF000000u);  // (the label of a Danger button)
  // (dark themes: the selection colour first moves toward its own bright variant, which keeps the amber / accent hue instead of greying it)
  if (t.dark) {
    const Gdiplus::ARGB base = p.orange | 0xFF000000u;
    for (int k = 1; k <= 10 && EnsureContrast(p.orange, surfaces, kMinTextContrast) != (p.orange | 0xFF000000u); ++k) p.orange = Mix(base, p.orangeHi, 0.1f * static_cast<float>(k));
  }
  for (Gdiplus::ARGB* c : {&p.text, &p.body, &p.value, &p.silver, &p.faint, &p.dim, &p.orange, &p.orangeHi, &p.ok, &p.bad})
    *c = EnsureContrast(*c, surfaces, kMinTextContrast);
  // (keep the hierarchy: dim stays visibly apart from faint, whichever way they were nudged)
  if (std::abs(Luminance(p.dim) - Luminance(p.faint)) < 0.03) p.dim = Mix(p.dim, p.text, 0.4f) | 0xFF000000u;
  p.toastText = EnsureContrast(p.toastText, {Flatten(p.toast, p.ink | 0xFF000000u)}, kMinTextContrast);
  FixPrimaryText(t);
}

Theme MakeGame() {
  Theme t;  // the defaults of Palette and Look are the own look of the game
  t.kind = ThemeKind::Game;
  t.key = L"game";
  t.name = L"Game UI Inspired";
  t.echo = true;
  t.dark = true;
  t.pal.flash = 0xAAFFD66E;  // (alpha: the strongest the press flash gets)
  // What Reduce animations and effects draws instead of the gradients: the average of each gradient over the backdrop, opaque.
  t.look.rowFill = 0xFF12151A;
  t.look.rowSel = 0xFF3E4146;
  t.look.cellFill = 0xFF181B1F;
  t.look.cellSel = 0xFF282B2F;
  t.look.panelFill = 0xFF181A1C;
  t.look.edge = 0xFF3C4044;
  t.look.strip = 0xFF2E3943;
  t.look.stripEdge = 0xC8000000;
  t.look.popup = 0xFF141A22;
  t.look.popupEdge = hp2style::col::steel;
  FillButtons(t, 0xFFD2452F, 0xFFFFFFFF);
  AdjustText(t);
  return t;
}

Theme MakeSimple() {
  Theme t = MakeGame();
  t.kind = ThemeKind::Simple;
  t.key = L"simple";
  t.name = L"Simple Game UI";
  t.look.kind = LookKind::Simple;
  t.look.flat = true;
  t.look.radius = 2;
  t.look.rowFill = 0xFF16202B;
  t.look.rowSel = 0xFF2A3B4D;
  t.look.cellFill = 0xFF141C26;
  t.look.cellSel = 0xFF22303F;
  t.look.panelFill = 0xFF0F1721;
  t.look.edge = 0xFF2F4358;
  t.look.strip = 0xFF2A3540;
  t.look.stripEdge = 0xFF000000;
  t.look.popup = 0xFF111A25;
  t.look.popupEdge = hp2style::col::steel;
  FillButtons(t, 0xFFD2452F, 0xFFFFFFFF);
  AdjustText(t);
  return t;
}

Theme MakeSystem(bool dark, std::uint32_t accent) {
  Theme t;
  t.kind = ThemeKind::System;
  t.key = L"system";
  t.name = L"System UI";
  t.echo = false;
  t.dark = dark;
  hp2style::Palette& p = t.pal;
  hp2style::Look& l = t.look;
  accent |= 0xFF000000u;
  p.orange = accent;
  p.orangeHi = Lighten(accent, 0.25f);
  p.orangeLo = Darken(accent, 0.25f);
  p.red = accent;
  l.kind = LookKind::System;
  l.flat = true;
  l.outline = false;
  l.radius = 6;
  l.textScale = 0.86f;
  if (dark) {
    p.ink = 0xFF202020;
    p.grid = p.gridHi = p.ink;
    p.steelHi = p.steel = p.steelLo = 0xFF2B2B2B;
    p.silver = 0xFFFFFFFF;
    p.silverLo = 0xFFC8C8C8;
    p.text = 0xFFF3F3F3;
    p.dim = 0xFFB4B4B4;
    p.faint = 0xFF8C8C8C;
    p.white = 0xFFFFFFFF;
    p.ok = 0xFF6CCB5F;
    p.bad = 0xFFFF99A4;
    p.value = 0xFFFFFFFF;
    p.body = 0xFFE4E4E4;
    p.wash = 0xAA202020;
    p.plate = 0xA0202020;
    p.shade = 0x00000000;
    p.titleBar = 0xF0282828;
    p.titleHover = 0x18FFFFFF;
    p.closeHover = 0xFFC42B1C;
    p.toast = 0xF02C2C2C;
    p.toastText = 0xFFFFFFFF;
    p.scrim = 0xA0000000;
    p.flash = 0x30FFFFFF;
    l.rowFill = 0x0DFFFFFF;
    l.rowSel = 0x24FFFFFF;
    l.cellFill = 0x0AFFFFFF;
    l.cellSel = 0x1CFFFFFF;
    l.panelFill = 0xB02B2B2B;
    l.edge = 0xFF383838;
    l.strip = 0xB02B2B2B;
    l.stripEdge = 0xFF383838;
    l.popup = 0xFF2C2C2C;
    l.popupEdge = 0xFF4A4A4A;
    l.tintA = Mix(0xFF202020, accent, 0.18f) | 0xFF000000u;
    l.tintB = 0xFF202020;
  } else {
    p.ink = 0xFFF3F3F3;
    p.grid = p.gridHi = p.ink;
    p.steelHi = p.steel = p.steelLo = 0xFFFBFBFB;
    p.silver = 0xFF1B1B1B;
    p.silverLo = 0xFF5C5C5C;
    p.text = 0xFF1B1B1B;
    p.dim = 0xFF5F5F5F;
    p.faint = 0xFF8A8A8A;
    p.white = 0xFF1B1B1B;
    p.ok = 0xFF0F7B0F;
    p.bad = 0xFFC42B1C;
    p.value = 0xFF000000;
    p.body = 0xFF2B2B2B;
    p.wash = 0xAAF3F3F3;
    p.plate = 0xA0F9F9F9;
    p.shade = 0x00000000;
    p.titleBar = 0xF0FBFBFB;
    p.titleHover = 0x14000000;
    p.closeHover = 0xFFC42B1C;
    p.toast = 0xF0FFFFFF;
    p.toastText = 0xFF1B1B1B;
    p.scrim = 0x66000000;
    p.flash = 0x30000000;
    l.rowFill = 0x99FFFFFF;
    l.rowSel = Mix(0xE0FFFFFF, accent, 0.14f);
    l.cellFill = 0x80FFFFFF;
    l.cellSel = Mix(0xD0FFFFFF, accent, 0.14f);
    l.panelFill = 0xB8FBFBFB;
    l.edge = 0xFFD9D9D9;
    l.strip = 0xB8FBFBFB;
    l.stripEdge = 0xFFD9D9D9;
    l.popup = 0xFFFFFFFF;
    l.popupEdge = 0xFFCFCFCF;
    l.tintA = Mix(0xFFF3F3F3, accent, 0.16f) | 0xFF000000u;
    l.tintB = 0xFFF3F3F3;
  }
  FillButtons(t, p.bad, 0xFFFFFFFF);
  if (!dark) t.btn.primaryFill = accent;  // (light surfaces: the plain accent, white lettering)
  AdjustText(t);
  return t;
}

}  // namespace

std::uint32_t Mix(std::uint32_t a, std::uint32_t b, float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  auto ch = [&](int shift) {
    const float v = static_cast<float>(Chan(a, shift)) * (1.0f - t) + static_cast<float>(Chan(b, shift)) * t;
    return static_cast<std::uint32_t>(std::clamp(v + 0.5f, 0.0f, 255.0f));
  };
  return Pack(Chan(a, 24), ch(16), ch(8), ch(0));
}

std::uint32_t Flatten(std::uint32_t c, std::uint32_t under) {
  const float a = static_cast<float>(Chan(c, 24)) / 255.0f;
  return Mix(under | 0xFF000000u, c | 0xFF000000u, a) | 0xFF000000u;
}

double Luminance(std::uint32_t c) {
  auto lin = [](std::uint32_t v) {
    const double s = static_cast<double>(v) / 255.0;
    return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * lin(Chan(c, 16)) + 0.7152 * lin(Chan(c, 8)) + 0.0722 * lin(Chan(c, 0));
}

double Contrast(std::uint32_t a, std::uint32_t b) {
  const double la = Luminance(a), lb = Luminance(b);
  return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

std::uint32_t EnsureContrast(std::uint32_t fg, const std::vector<std::uint32_t>& surfaces, double minRatio) {
  auto worst = [&](std::uint32_t c) {
    double w = 1000.0;
    for (std::uint32_t s : surfaces) w = std::min(w, Contrast(c, s));
    return w;
  };
  fg |= 0xFF000000u;
  if (surfaces.empty() || worst(fg) >= minRatio) return fg;
  double avg = 0.0;
  for (std::uint32_t s : surfaces) avg += Luminance(s);
  const std::uint32_t toward = avg / static_cast<double>(surfaces.size()) < 0.4 ? 0xFFFFFFFFu : 0xFF000000u;
  for (int i = 1; i <= 100; ++i) {  // 1 % steps toward white (dark surfaces) or black (light ones)
    const std::uint32_t c = Mix(fg, toward, static_cast<float>(i) / 100.0f) | 0xFF000000u;
    if (worst(c) >= minRatio) return c;
  }
  return toward;
}

std::vector<std::uint32_t> TextSurfaces(const Theme& t) {
  const hp2style::Palette& p = t.pal;
  const hp2style::Look& l = t.look;
  const std::uint32_t ink = p.ink | 0xFF000000u, panel = Flatten(l.panelFill, ink);
  return {ink,
          panel,
          Flatten(l.rowFill, panel),
          Flatten(l.rowSel, panel),
          Flatten(l.cellFill, panel),
          Flatten(l.cellSel, panel),
          l.popup | 0xFF000000u,
          Flatten(l.strip, ink),
          Flatten(p.titleBar, ink)};
}

Env ReadEnv() {
  Env e;
  DWORD v = 1, size = sizeof v;
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD,
                   nullptr, &v, &size) == ERROR_SUCCESS)
    e.systemLight = v != 0;
  DWORD color = 0;
  BOOL opaque = FALSE;
  if (SUCCEEDED(DwmGetColorizationColor(&color, &opaque))) e.accent = 0xFF000000u | (color & 0x00FFFFFFu);
  if (const wchar_t* env = _wgetenv(L"HP2_SYSTEM_LIGHT")) e.systemLight = _wtoi(env) != 0;  // tests and pictures
  return e;
}

const Theme& ThemeAt(ThemeKind kind) {
  static const Theme game = MakeGame(), simple = MakeSimple(), system = MakeSystem(true, 0xFF0078D4);
  switch (kind) {
    case ThemeKind::Simple: return simple;
    case ThemeKind::System: return system;
    default: return game;
  }
}

Theme MakePerformance(Theme t) {
  hp2style::Palette& p = t.pal;
  hp2style::Look& l = t.look;
  const std::uint32_t ink = p.ink;
  l.flat = true;
  l.performance = true;
  l.panelFill = Flatten(l.panelFill, ink);
  const std::uint32_t panel = l.panelFill;
  l.rowFill = Flatten(l.rowFill, panel);
  l.rowSel = Flatten(l.rowSel, panel);
  l.cellFill = Flatten(l.cellFill, panel);
  l.cellSel = Flatten(l.cellSel, panel);
  l.edge = Flatten(l.edge, panel);
  l.strip = Flatten(l.strip, ink);
  l.popup = Flatten(l.popup, ink);
  l.tintA = l.tintB = ink;
  p.titleBar = Flatten(p.titleBar, ink);
  p.toast = Flatten(p.toast, ink);
  p.wash = Flatten(p.wash, ink);
  p.plate = Flatten(p.plate, ink);
  p.shade = (p.shade >> 24) ? Flatten(p.shade, ink) : p.shade;
  p.hero = Flatten(p.hero, ink);
  p.boxA = Flatten(p.boxA, ink);
  p.boxB = Flatten(p.boxB, ink);
  t.btn.secondaryFill = Flatten(t.btn.secondaryFill, panel);
  t.btn.secondaryEdge = Flatten(t.btn.secondaryEdge, panel);
  t.btn.primaryFill = Flatten(t.btn.primaryFill, panel);
  t.btn.dangerFill = Flatten(t.btn.dangerFill, panel);
  t.echo = false;
  return t;
}

Theme Resolve(ThemeKind kind, SystemMode mode, const Env& env, bool performance) {
  Theme t = ThemeAt(kind);
  if (kind == ThemeKind::System) {
    const bool light = mode == SystemMode::Light || (mode == SystemMode::Auto && env.systemLight);
    t = MakeSystem(!light, env.accent);
  }
  return performance ? MakePerformance(t) : t;
}

void Apply(const Theme& t) {
  hp2style::pal = t.pal;
  hp2style::look = t.look;
}

const wchar_t* ThemeKey(ThemeKind kind) { return kind == ThemeKind::Simple ? L"simple" : kind == ThemeKind::System ? L"system" : L"game"; }
bool ParseTheme(const std::wstring& s, ThemeKind& out) {
  if (s == L"game") out = ThemeKind::Game;
  else if (s == L"simple") out = ThemeKind::Simple;
  else if (s == L"system") out = ThemeKind::System;
  else return false;
  return true;
}
const wchar_t* ModeKey(SystemMode m) { return m == SystemMode::Light ? L"light" : m == SystemMode::Dark ? L"dark" : L"auto"; }
bool ParseMode(const std::wstring& s, SystemMode& out) {
  if (s == L"auto") out = SystemMode::Auto;
  else if (s == L"light") out = SystemMode::Light;
  else if (s == L"dark") out = SystemMode::Dark;
  else return false;
  return true;
}

}  // namespace ui
