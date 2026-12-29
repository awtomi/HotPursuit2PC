// The port's own UI in Hot Pursuit 2's front-end style (ADR 0013, ADR 0016), shared by the launcher and the in-game
// settings menu. Taken from the game's menus by eye: a navy blueprint grid on near-black, brushed-steel strips (the
// title bar and the ticker), a heavy italic silver title with a black outline, a thin red rule under the title strip,
// menu rows on dark translucent bands with condensed bold outlined lettering, the selection in orange with an orange
// underline, small list cells (like the music list). Everything is drawn; no image or font of the game is used.
// GDI+ (a Windows component). Coordinates are whatever the caller's Graphics transform says. Every string drawn here
// goes through i18n::T (English in, the chosen language out; anything not in its table is drawn as it is).
#pragma once
#include <windows.h>

#include <objidl.h>

#include <algorithm>
#include <memory>
#include <string>

namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>

#include <vector>

#include "input_glyphs.h"
#include "label_fit.h"

namespace hp2style {

namespace col {
constexpr Gdiplus::ARGB ink = 0xFF05080B;      // background
constexpr Gdiplus::ARGB grid = 0xFF203D58;     // blueprint lines
constexpr Gdiplus::ARGB gridHi = 0xFF2C5476;   // every fourth line
constexpr Gdiplus::ARGB steelHi = 0xFF6A7884, steel = 0xFF46535F, steelLo = 0xFF131B23;
constexpr Gdiplus::ARGB silver = 0xFFD2D4D6, silverLo = 0xFF9EA2A6;
constexpr Gdiplus::ARGB text = 0xFFC9CBCD, dim = 0xFF8F959B, faint = 0xFF5D6670;
constexpr Gdiplus::ARGB orange = 0xFFE47C08, orangeHi = 0xFFFF9A2A, orangeLo = 0xFFB05A00;
constexpr Gdiplus::ARGB red = 0xFFB3141C, white = 0xFFD8D8D8;
constexpr Gdiplus::ARGB ok = 0xFF7BC86C, bad = 0xFFE0453A;
}  // namespace col

// The live palette: what the drawing functions and the launcher read. It starts as `col` (the game's own look); the launcher's themes
// (launcher/src/theme.cpp) rewrite it, the game never does. Beyond the `col` colours it holds the launcher's surfaces.
struct Palette {
  Gdiplus::ARGB ink = col::ink, grid = col::grid, gridHi = col::gridHi;
  Gdiplus::ARGB steelHi = col::steelHi, steel = col::steel, steelLo = col::steelLo;
  Gdiplus::ARGB silver = col::silver, silverLo = col::silverLo;
  Gdiplus::ARGB text = col::text, dim = col::dim, faint = col::faint;
  Gdiplus::ARGB orange = col::orange, orangeHi = col::orangeHi, orangeLo = col::orangeLo;  // the selection colour (the system accent in System UI)
  Gdiplus::ARGB red = col::red, white = col::white, ok = col::ok, bad = col::bad;
  Gdiplus::ARGB value = 0xFFEDEFF1;       // the brightest text: the value of an option row
  Gdiplus::ARGB body = 0xFFDADCDE;        // explanations
  Gdiplus::ARGB wash = 0x6E03060A;        // darkening over the slideshow
  Gdiplus::ARGB plate = 0x9604070B;       // a plate under the page over the slideshow
  Gdiplus::ARGB shade = 0x7804070B;       // under the help plate
  Gdiplus::ARGB hero = 0xE105080B;        // the hero picture's shade (alpha of the left edge; the right edge is 70)
  Gdiplus::ARGB titleBar = 0xE6030507;    // the window's own title bar
  Gdiplus::ARGB titleHover = 0x40FFFFFF;  // minimise hovered
  Gdiplus::ARGB closeHover = 0xFFB3141C;  // close hovered
  Gdiplus::ARGB toast = 0xEB1E1E1E;       // a message's plate
  Gdiplus::ARGB toastText = 0xFFC9CBCD;
  Gdiplus::ARGB scrim = 0xA0020407;       // dims the page behind a prompt
  Gdiplus::ARGB echo = 0xFFBE140F;        // the red copy behind a focused text
  Gdiplus::ARGB flash = 0xFFFFD66E;       // the press flash
  Gdiplus::ARGB boxA = 0xDE2E3E50, boxB = 0xDE1A222E;  // the guide's box (Game look)
};
inline Palette pal;  // (one per program)

// The shape language the drawing functions follow. Game is the game's own look (angled translucent panels, gradients: the default, and what
// the in-game menu always uses); Simple is flat with the same colours; System is a Windows 11 Fluent-like look. `flat` replaces gradients and
// translucency with the plain colours below (Simple, System, and Reduce animations and effects of the Game look).
enum class LookKind { Game, Simple, System };
struct Look {
  LookKind kind = LookKind::Game;
  bool flat = false;
  bool performance = false;  // no glow, no vignette, no shadow, no shine
  bool outline = true;       // outlined lettering
  float radius = 0;          // corner radius of rows, cells, panels
  float textScale = 1;       // System: Segoe UI is wider than the condensed face
  Gdiplus::ARGB rowFill = 0xB41E1E1E, rowSel = 0xC8505050, cellFill = 0xC8262626, cellSel = 0xDC464646;
  Gdiplus::ARGB panelFill = 0xA0222222, edge = 0x46C8C8C8, strip = col::steel, stripEdge = 0xC8000000;
  Gdiplus::ARGB popup = 0xFF161C24, popupEdge = col::steel;  // an open list
  Gdiplus::ARGB tintA = 0, tintB = 0;  // System: the Mica-like background gradient (corner -> corner)
};
inline Look look;
// The launcher's text rules (F1, set once at its start; the in-game menu leaves them off): body / row / help text in Segoe UI Variable
// (Segoe UI when the Variable face is missing) with Bahnschrift kept for titles, headers and the Play button (HeaderFamily), and no
// text below minTextSize (logical px at 100 %: the launcher scales its whole page with the DPI / Interface Scale).
inline bool launcherFonts = false;
inline float minTextSize = 0;

enum class Align { Left, Center, Right };

// Starts GDI+ once per process (both programs call it before drawing; safe to call again).
void Startup();

// Fonts, created on first use: title (heavy, drawn leaning), item (condensed bold), body (regular), small (regular).
Gdiplus::FontFamily* TitleFamily();
Gdiplus::FontFamily* ItemFamily();    // rows and buttons (launcherFonts: Segoe UI Variable)
Gdiplus::FontFamily* HeaderFamily();  // always the condensed Bahnschrift: titles, section headers, the Play button
Gdiplus::FontFamily* BodyFamily();
std::wstring FamilyNames();  // for diagnostics: the families that were found

// Near-black background with the blueprint grid (cell in caller units), lines aligned to `origin`.
void Grid(Gdiplus::Graphics& g, Gdiplus::RectF area, float cell, float alpha = 1.0f);
// Brushed-steel strip: light at the left, dark at the right, with a highlight on top.
void SteelStrip(Gdiplus::Graphics& g, Gdiplus::RectF r, float alpha = 1.0f);
// The page title: heavy italic silver letters with a black outline; `size` is the em height.
void Title(Gdiplus::Graphics& g, const std::wstring& s, float x, float baselineTop, float size);
// The rules under the title strip: a red line over the whole width, a thin white one from `whiteFrom`.
void Rules(Gdiplus::Graphics& g, float x0, float x1, float y, float whiteFrom);
// A dark translucent panel (the game's video/menu panel).
void Panel(Gdiplus::Graphics& g, Gdiplus::RectF r, float alpha = 1.0f);
// A menu row: dark band fading to the right; selected: a lighter band and an orange underline.
void Row(Gdiplus::Graphics& g, Gdiplus::RectF r, bool selected);
// A small list cell (the music list): dark gradient with a separator line.
void Cell(Gdiplus::Graphics& g, Gdiplus::RectF r, bool selected);

// Outlined lettering (the game's menu text): `family` at `size`, fill colour, black outline, optional lean.
void Outlined(Gdiplus::Graphics& g, const std::wstring& s, Gdiplus::RectF r, Gdiplus::FontFamily* family, int style, float size,
              Gdiplus::ARGB fill, Align a = Align::Left, float lean = 0.0f, float outline = -1.0f);
// Width of a string as Outlined would draw it (the look's face and text scale).
float OutlinedWidth(Gdiplus::Graphics& g, const std::wstring& s, Gdiplus::FontFamily* family, int style, float size);
// Menu item text (condensed bold, outlined): grey, or orange when selected.
void Item(Gdiplus::Graphics& g, const std::wstring& s, Gdiplus::RectF r, float size, bool selected, Align a = Align::Left);
// Plain text (no outline) for small print and paragraphs; `wrap` breaks lines inside r.
void Plain(Gdiplus::Graphics& g, const std::wstring& s, Gdiplus::RectF r, float size, Gdiplus::ARGB c, Align a = Align::Left,
           bool wrap = false, bool bold = false);
float PlainWidth(Gdiplus::Graphics& g, const std::wstring& s, float size, bool bold = false);
// Height the string needs when Plain wraps it (wrap = true) inside `width`: size the box with this, never with a line-count guess.
float PlainHeight(Gdiplus::Graphics& g, const std::wstring& s, float width, float size, bool bold = false);
// Width of an Item / outlined string (condensed bold, the look's text scale and the outline allowance), as Item would draw it.
float ItemWidth(Gdiplus::Graphics& g, const std::wstring& s, float size);
// Label fit (label_fit.h): the string in the current language, shrunk to >= 78 % of `size`, then ellipsized, to fit maxW. Draw `.text` at `.size`.
FitResult FitOutlined(Gdiplus::Graphics& g, const std::wstring& s, float maxW, float size);
FitResult FitPlain(Gdiplus::Graphics& g, const std::wstring& s, float maxW, float size, bool bold = false);
// Clip audit (tests only): while on, every Outlined / Plain / Fit* call that would cut its text (ellipsis, a nowrap string wider than
// its rectangle, wrapped text taller than it) appends "<text> [needs WxH in w x h]" to the list. Off by default (no measuring cost).
void ClipAuditEnable(bool on);
std::vector<std::wstring>& ClipAuditHits();
// A round button glyph (controller) or a key cap (keyboard) with its label inside.
void Glyph(Gdiplus::Graphics& g, Gdiplus::RectF r, const std::wstring& label, bool round, Gdiplus::ARGB ring);
// A control glyph (glyphs::Glyph), height h, left edge x, top y; returns its width. Everything is drawn from shapes: coloured
// circles for A/B/X/Y, rounded rectangles for the shoulders and triggers, a cross for the D-pad, small round Start/Back
// buttons, circles for the sticks and key caps with the key name. draw=false only measures.
float DrawGlyph(Gdiplus::Graphics& g, float x, float y, float h, const glyphs::Glyph& glyph, bool draw = true);
// A row of legend items "glyphs + text" starting at x; returns the width used. outlined: the steel strip's lettering.
struct LegendItem {
  std::vector<glyphs::Glyph> glyphs;
  std::wstring text;
};
float Legend(Gdiplus::Graphics& g, float x, float y, float h, const std::vector<LegendItem>& items, float textSize, bool outlined,
             bool draw = true);
// A tick or a cross in a small circle.
void Mark(Gdiplus::Graphics& g, float x, float y, float size, bool ok);
// A progress bar in the strip style.
void Progress(Gdiplus::Graphics& g, Gdiplus::RectF r, double fraction);
// A list that opens over the page (a dropdown): the look's panel with an edge, and a soft shadow where the look has one.
void Popup(Gdiplus::Graphics& g, Gdiplus::RectF r);
// A small triangle (a dropdown's arrow), pointing down or up, centred at (cx, cy).
void Arrow(Gdiplus::Graphics& g, float cx, float cy, float size, Gdiplus::ARGB c, bool up);
// A thin scroll bar for a list: the thumb's position and size from the first visible row, the visible rows and the row count.
void ScrollBar(Gdiplus::Graphics& g, Gdiplus::RectF track, int first, int visible, int count);
// The page's selection marker for a row or cell: the game's orange underline / left bar, or the System look's accent pill.
void Selection(Gdiplus::Graphics& g, Gdiplus::RectF r, bool underline);

}  // namespace hp2style
