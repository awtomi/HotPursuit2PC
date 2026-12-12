// The launcher's themes (ADR 0016 addendum, v0.5.0): one place for every colour and shape the launcher draws with.
//   Game UI Inspired  the default: Hot Pursuit 2's own front end (angled translucent panels, steel strips, the red echo).
//   Simple Game UI    the same colours and accents, flat and clean (no angled translucency).
//   System UI         a Windows 11 Fluent-like look: neutral surfaces, rounded corners, the system accent, light or dark.
// Reduce animations and effects turns any of them into plain opaque surfaces (no translucency, vignette, shadow or shine) and, in the launcher,
// stops every animation (echo, flash, slideshow, fades). A theme is data: Apply() writes it into hp2style::pal / hp2style::look,
// which the drawing functions (hp2_style.cpp) and the launcher read.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "hp2_style.h"

namespace ui {

enum class ThemeKind { Game = 0, Simple = 1, System = 2 };
enum class SystemMode { Auto = 0, Light = 1, Dark = 2 };
inline constexpr int kThemeCount = 3;
inline constexpr int kModeCount = 3;

// Colours of the three button weights (Primary: the one main action, Secondary: everything else, Danger: destructive). Opaque in Reduce animations and effects.
struct ButtonColors {
  std::uint32_t primaryFill = 0, primaryEdge = 0, primaryText = 0;
  std::uint32_t secondaryFill = 0, secondaryEdge = 0;
  std::uint32_t dangerFill = 0, dangerEdge = 0;
};

struct Theme {
  ThemeKind kind = ThemeKind::Game;
  const wchar_t* key = L"game";               // launcher.ini [launcher] theme=
  const wchar_t* name = L"Game UI Inspired";  // what Settings shows (English; translated by i18n)
  bool echo = true;                           // the red focus echo and the gold press flash (Reduce animations and effects turns them off in the launcher)
  bool dark = true;
  hp2style::Palette pal;
  hp2style::Look look;
  ButtonColors btn;
};

// What Windows says (read once, when the launcher starts).
struct Env {
  bool systemLight = false;           // HKCU\...\Themes\Personalize\AppsUseLightTheme
  std::uint32_t accent = 0xFF0078D4;  // DwmGetColorizationColor, else Windows 11's default blue
};
Env ReadEnv();

// WCAG 2.x relative luminance of an ARGB colour (alpha ignored) and the contrast ratio (1..21) of two opaque colours.
double Luminance(std::uint32_t argb);
double Contrast(std::uint32_t a, std::uint32_t b);
// `fg` nudged toward white (dark surfaces) or black (light ones), as little as possible, until it reaches `minRatio` against every surface.
std::uint32_t EnsureContrast(std::uint32_t fg, const std::vector<std::uint32_t>& surfaces, double minRatio);
// The opaque surfaces text is drawn on in `t` (page, panel, row, selected row, cell, list, strip, title bar), each flattened over what is under it.
std::vector<std::uint32_t> TextSurfaces(const Theme& t);
inline constexpr double kMinTextContrast = 4.5;  // WCAG AA for normal text (F1)

// The three instances (System UI as its dark variant with the default accent).
const Theme& ThemeAt(ThemeKind kind);
// The theme in force: the chosen kind, the system light/dark choice resolved (Auto: env.systemLight), the accent, Reduce animations and effects.
Theme Resolve(ThemeKind kind, SystemMode mode, const Env& env, bool performance);
// The same theme as plain opaque surfaces (what Resolve does for Reduce animations and effects).
Theme MakePerformance(Theme t);
// Writes the theme into hp2style::pal and hp2style::look.
void Apply(const Theme& t);

// c over an opaque colour, opaque result.
std::uint32_t Flatten(std::uint32_t c, std::uint32_t under);
std::uint32_t Mix(std::uint32_t a, std::uint32_t b, float t);  // t = 0: a, 1: b (alpha of a)

// launcher.ini names.
const wchar_t* ThemeKey(ThemeKind kind);
bool ParseTheme(const std::wstring& s, ThemeKind& out);
const wchar_t* ModeKey(SystemMode mode);
bool ParseMode(const std::wstring& s, SystemMode& out);

}  // namespace ui
