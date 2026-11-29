// Native settings overlay (ADR 0013). Drawn in Hot Pursuit 2's own front-end style (hp2_style, shared with the launcher):
// a blueprint-grid card with the steel title strip, the outlined italic title, the red and white rules, menu rows with
// the selection in orange and underlined, and a steel ticker with the keys.
#include "overlay.h"

#include "hp2_style.h"
#include "i18n.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <string>

namespace ui {
namespace {

std::atomic<bool> g_visible{false};
int g_selected = 0;
enum class Mode { List, ConfirmApply, ConfirmQuit };
Mode g_mode = Mode::List;
int g_choice = 0;                   // the selected button of a confirmation panel
bool g_fromGame = false;            // opened from the game's Options > Display entry
bool g_sync = true;                 // copy the current settings into g_pend at the next use
std::atomic<bool> g_quit{false};    // quit to Windows confirmed (TakeQuit)
std::atomic<bool> g_wideActive{false};  // the game runs with its widescreen patches (chosen at start)
std::atomic<int> g_legendOverride{-1};  // SetLegendDevice

using Item = SettingInfo;
const Item kItems[] = {
    {L"renderer", L"Renderer", &Settings::renderer, 2, {L"Software", L"GPU"}},
    {L"resolution", L"Internal resolution", &Settings::resolution, 7, {L"1x (native)", L"2x", L"3x", L"4x", L"6x", L"8x", L"16x"}},
    {L"framerate", L"Frame rate", &Settings::frameRate, 2, {L"30 (original)", L"60"}},
    {L"fullscreen", L"Display mode", &Settings::fullscreen, 2, {L"Window", L"Full screen"}},
    {L"vsync", L"V-Sync", &Settings::vsync, 2, {L"Off", L"On"}},
    {L"filter", L"Scaling filter", &Settings::filter, 3, {L"Sharp bilinear", L"Bilinear", L"Nearest"}},
    {L"aspect_ratio", L"Aspect ratio", &Settings::aspect, 4, {L"16:9", L"4:3", L"4:3 integer scale", L"Stretch"}},
    {L"side_bars", L"Side bars", &Settings::sideBars, 2, {L"Black", L"Matched edges"}},
    {L"hud_edges", L"HUD at screen edges", &Settings::hudEdges, 2, {L"Off", L"On"}},
    {L"letterbox_wide", L"Letterbox to screen edges (16:9)", &Settings::letterboxWide, 2, {L"Off", L"On"}},
    {L"sharpen", L"Sharpening", &Settings::sharpen, 4, {L"Off", L"Low", L"Medium", L"High"}},
    {L"scanlines", L"Scanlines", &Settings::scanlines, 3, {L"Off", L"Light", L"Strong"}},
    {L"antialiasing", L"Anti-aliasing", &Settings::antialias, 2, {L"Off", L"FXAA"}},
    {L"controller_layout", L"Controller layout", &Settings::padLayout, 3, {L"Classic (PS2)", L"Modern (triggers)", L"Custom"}},
    {L"language", L"Language", &Settings::language, 6, {L"English", L"Español", L"Português (Brasil)", L"Français", L"Deutsch", L"Italiano"}},
};
constexpr int kItemCount = static_cast<int>(sizeof kItems / sizeof kItems[0]);
// the rows: the settings, then Apply changes, Back, and (in a panel of its own) Quit to Windows
constexpr int kRowApply = kItemCount, kRowBack = kItemCount + 1, kRowQuit = kItemCount + 2, kRows = kItemCount + 3;
Settings g_pend;                    // the values shown; they reach the game only through Apply

std::wstring IniPath() {
  wchar_t path[MAX_PATH] = {};
  const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
  std::wstring p(path, n);
  const auto slash = p.find_last_of(L"\\/");
  return (slash == std::wstring::npos ? std::wstring() : p.substr(0, slash + 1)) + L"hp2native.ini";
}

const wchar_t* Key(int i) { return kItems[i].key; }

}  // namespace

int SettingCount() { return kItemCount; }
const SettingInfo& Setting(int i) { return kItems[i]; }

Settings Load() {
  Settings s;
  const std::wstring ini = IniPath();
  for (int i = 0; i < kItemCount; ++i) {
    const int v = static_cast<int>(GetPrivateProfileIntW(L"graphics", Key(i), s.*kItems[i].field, ini.c_str()));
    s.*kItems[i].field = std::clamp(v, 0, kItems[i].count - 1);
  }
  if (GetPrivateProfileIntW(L"graphics", L"language", -1, ini.c_str()) == static_cast<UINT>(-1)) s.language = i18n::Detect();
  i18n::Set(s.language);
  if (const char* e = std::getenv("HP2_ASPECT")) s.aspect = std::clamp(std::atoi(e), 0, 3);  // tests: without touching the file
  if (const char* e = std::getenv("HP2_FPS")) s.frameRate = std::atoi(e) >= 60 ? 1 : 0;
  if (const char* e = std::getenv("HP2_SIDEBARS")) s.sideBars = std::atoi(e) ? 1 : 0;
  if (const char* e = std::getenv("HP2_HUD_EDGES")) s.hudEdges = std::atoi(e) ? 1 : 0;
  if (const char* e = std::getenv("HP2_LETTERBOX_WIDE")) s.letterboxWide = std::atoi(e) ? 1 : 0;
  if (const char* e = std::getenv("HP2_AA")) s.antialias = std::clamp(std::atoi(e), 0, 2);  // 2: right half only
  if (const char* e = std::getenv("HP2_RES")) s.resolution = std::clamp(std::atoi(e), 0, 6);  // 0 1x ... 5 8x, 6 16x
  if (const char* e = std::getenv("HP2_VSYNC")) s.vsync = std::atoi(e) ? 1 : 0;
  return s;
}

void Save(const Settings& s) {
  i18n::Set(s.language);
  const std::wstring ini = IniPath();
  for (int i = 0; i < kItemCount; ++i)
    WritePrivateProfileStringW(L"graphics", Key(i), std::to_wstring(s.*kItems[i].field).c_str(), ini.c_str());
}

bool Visible() { return g_visible; }
void Toggle() {
  g_visible = !g_visible;
  g_mode = Mode::List;
  g_selected = 0;
  g_fromGame = false;
  g_sync = true;  // the pending values start equal to the current ones (Sync)
}
void SetOpenedFromGame(bool fromGame) { g_fromGame = fromGame; }

bool TakeQuit() { return g_quit.exchange(false); }
void SetWidescreenActive(bool wide) { g_wideActive = wide; }
void SetLegendDevice(int device) { g_legendOverride = device; }

namespace {
bool Differs(const Settings& a, const Settings& b, int i) { return a.*kItems[i].field != b.*kItems[i].field; }
bool AnyPending(const Settings& cur) {
  for (int i = 0; i < kItemCount; ++i)
    if (Differs(g_pend, cur, i)) return true;
  return false;
}
void Sync(const Settings& cur) {
  if (!g_sync) return;
  g_sync = false;
  g_pend = cur;
}
void Close() {
  g_visible = false;
  g_mode = Mode::List;
}
// "Back to game": asks first when changes are pending.
void RequestBack(const Settings& cur) {
  if (AnyPending(cur)) {
    g_mode = Mode::ConfirmApply;
    g_choice = 0;
  } else {
    Close();
  }
}
}  // namespace

bool Navigate(Input in, Settings& s) {
  if (!g_visible) return false;
  Sync(s);
  if (g_mode != Mode::List) {  // a confirmation panel: only Left/Right, Accept and Back count
    const int n = g_mode == Mode::ConfirmApply ? 3 : 2;
    if (in == Input::Left) g_choice = std::max(0, g_choice - 1);
    else if (in == Input::Right) g_choice = std::min(n - 1, g_choice + 1);
    else if (in == Input::Apply && g_mode == Mode::ConfirmApply) g_choice = 0, in = Input::Accept;
    if (in == Input::Back) {  // Cancel / Keep playing
      g_mode = Mode::List;
      return false;
    }
    if (in != Input::Accept) return false;
    if (g_mode == Mode::ConfirmQuit) {
      if (g_choice == 1) g_quit = true;
      g_mode = Mode::List;
      return false;
    }
    if (g_choice == 2) {  // Cancel
      g_mode = Mode::List;
      return false;
    }
    const bool apply = g_choice == 0 && AnyPending(s);
    if (apply) s = g_pend;
    Close();
    return apply;
  }
  if (in == Input::Apply || (in == Input::Accept && g_selected == kRowApply)) {
    if (!AnyPending(s)) return false;
    s = g_pend;
    return true;
  }
  if (in == Input::Back || (in == Input::Accept && g_selected == kRowBack)) {
    RequestBack(s);
    return false;
  }
  if (in == Input::Accept && g_selected == kRowQuit) {
    g_mode = Mode::ConfirmQuit;
    g_choice = 0;  // Keep playing
    return false;
  }
  if (in == Input::Up || in == Input::Down) {
    g_selected = (g_selected + (in == Input::Up ? kRows - 1 : 1)) % kRows;
    return false;
  }
  if (g_selected >= kItemCount) return false;  // the action rows take no Left/Right
  int& v = g_pend.*kItems[g_selected].field;
  const int n = kItems[g_selected].count;
  if (in == Input::Left) v = (v + n - 1) % n;
  else if (in == Input::Right || in == Input::Accept) v = (v + 1) % n;
  return false;
}

namespace {
// A confirmation panel in the front end's style: dark angled slab, accent bar, title, text and a row of buttons.
void Dialog(Gdiplus::Graphics& g, const wchar_t* title, const wchar_t* text, const wchar_t* const* choices, int count, int sel,
            Gdiplus::ARGB accent, int dangerChoice, float cx, float cy) {
  using namespace Gdiplus;
  namespace st = hp2style;
  const float w = 540, h = 200, x = cx - w / 2, y = cy - h / 2, cut = 16;
  const PointF pts[] = {{x + cut, y}, {x + w, y}, {x + w, y + h - cut}, {x + w - cut, y + h}, {x, y + h}, {x, y + cut}};
  GraphicsPath slab;
  slab.AddPolygon(pts, 6);
  LinearGradientBrush fill(PointF(x, y), PointF(x, y + h), Color(244, 40, 46, 52), Color(244, 14, 18, 22));
  g.FillPath(&fill, &slab);
  Pen edge(Color(0xC0, 0x8A, 0x96, 0xA2), 1.5f);
  g.DrawPath(&edge, &slab);
  SolidBrush bar{Color(accent)};
  g.FillRectangle(&bar, x + cut, y, w - cut, 5.0f);
  st::Outlined(g, title, RectF(x + 28, y + 16, w - 56, 36), st::ItemFamily(), FontStyleBold, 28, accent, st::Align::Left, 0.0f);
  st::Plain(g, text, RectF(x + 28, y + 60, w - 56, 56), 18, hp2style::col::text, st::Align::Left, true);
  const float gap = 12, bw = (w - 56 - gap * (count - 1)) / count, by = y + h - 56;
  for (int i = 0; i < count; ++i) {
    const RectF b(x + 28 + i * (bw + gap), by, bw, 36);
    const bool on = i == sel;
    st::Row(g, b, on);
    const ARGB c = on ? (i == dangerChoice ? 0xFFFF6A5A : hp2style::col::orange) : (i == dangerChoice ? hp2style::col::bad : hp2style::col::text);
    st::Outlined(g, choices[i], b, st::ItemFamily(), FontStyleBold, 21, c, st::Align::Center, 0.0f);
  }
}
}  // namespace

bool Render(const Settings& s, int width, int height, std::vector<std::uint32_t>& out) {
  if (!g_visible || width < 64 || height < 64) return false;
  Sync(s);
  using namespace Gdiplus;
  namespace st = hp2style;
  st::Startup();
  out.assign(static_cast<std::size_t>(width) * height, 0);
  {
    // premultiplied BGRA straight into `out`
    Bitmap bmp(width, height, width * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(out.data()));
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.Clear(Color(0x90, 0, 0, 0));  // the game picture, dimmed
    // a 1280x720 design space, centred and scaled to the window
    const float k = std::min(height / 720.0f, width / 1280.0f);
    g.TranslateTransform((width - 1280 * k) / 2, (height - 720 * k) / 2);
    g.ScaleTransform(k, k);

    const float x0 = 290, x1 = 990, y0 = 40, rowH = 30, gap = 10;
    const float listY = y0 + 102, applyY = listY + rowH * kItemCount + gap, quitY = applyY + 2 * rowH + 14;
    const float footY = quitY + 34 + 14, y1 = footY + 30 + 8;
    const bool dim = g_mode != Mode::List;
    {
      const GraphicsState clip = g.Save();
      g.SetClip(RectF(x0, y0, x1 - x0, y1 - y0));
      st::Grid(g, RectF(x0, y0, x1 - x0, y1 - y0), 34, 0.94f);
      g.Restore(clip);
    }
    st::SteelStrip(g, RectF(x0, y0 + 32, x1 - x0, 42));
    st::Title(g, L"Settings", x0 + 28, y0 + 12, 56);
    st::Rules(g, x0, x1, y0 + 80, x0 + 16);

    for (int i = 0; i < kRows; ++i) {
      const bool sel = i == g_selected && !dim;
      const float y = i < kRowApply ? listY + i * rowH : i == kRowQuit ? quitY : applyY + (i - kRowApply) * rowH;
      const RectF row(x0 + 16, y, x1 - x0 - 32, i == kRowQuit ? 34.0f : rowH - 4);
      const RectF label(row.X + 16, y, 300, row.Height), value(row.X + 300, y, row.Width - 316, row.Height);
      if (i == kRowQuit) {  // a panel of its own at the bottom, in a warning colour
        st::Panel(g, RectF(row.X, row.Y - 4, row.Width, row.Height + 8), 1.0f);
        SolidBrush warn{Color(hp2style::col::red)};
        g.FillRectangle(&warn, row.X, row.Y - 4, 5.0f, row.Height + 8);
        st::Row(g, row, sel);
        st::Outlined(g, L"Quit to Windows", RectF(row.X + 16, row.Y, row.Width - 32, row.Height), st::ItemFamily(), FontStyleBold, 21,
                     sel ? 0xFFFF6A5A : hp2style::col::bad, st::Align::Left, 0.0f);
        continue;
      }
      st::Row(g, row, sel);
      if (i == kRowApply) {
        const bool pending = AnyPending(s);
        const ARGB c = !pending ? hp2style::col::faint : sel ? hp2style::col::orange : hp2style::col::text;
        st::Outlined(g, L"Apply changes", RectF(row.X + 16, y, row.Width - 32, row.Height), st::ItemFamily(), FontStyleBold, 21, c, st::Align::Left, 0.0f);
        continue;
      }
      if (i == kRowBack) {
        st::Item(g, g_fromGame ? L"Back to Display menu" : L"Back to game", RectF(row.X + 16, y, row.Width - 32, row.Height), 21, sel);
        continue;
      }
      const bool changed = Differs(g_pend, s, i);
      if (changed) {  // an amber marker at the row's left edge: this value is pending
        const PointF mk[] = {{row.X + 4, y + 6}, {row.X + 12, y + 6}, {row.X + 9, y + row.Height - 6}, {row.X + 1, y + row.Height - 6}};
        SolidBrush amber{Color(hp2style::col::orangeHi)};
        g.FillPolygon(&amber, mk, 4);
      }
      st::Item(g, kItems[i].label, label, 21, sel);
      std::wstring name = i18n::T(kItems[i].names[g_pend.*kItems[i].field]);
      if (kItems[i].field == &Settings::aspect && (g_pend.aspect == 0) != g_wideActive) name += std::wstring(L" ") + i18n::T(L"(restart)");  // 16:9 <-> 4:3
      st::Item(g, sel ? L"‹  " + name + L"  ›" : name, value, 19, sel || changed, st::Align::Right);
    }
    {  // a faint rule between the settings and the action rows
      Pen rule(Color(90, 200, 200, 200), 1.0f);
      g.DrawLine(&rule, x0 + 16, applyY - gap / 2, x1 - 16, applyY - gap / 2);
    }
    st::SteelStrip(g, RectF(x0, footY, x1 - x0, 30));
    {  // the controls legend: the buttons of the device in use (a controller if one is connected, else the keyboard)
      const int ov = g_legendOverride;
      const glyphs::Device dev = ov >= 0 ? (ov ? glyphs::Device::Pad : glyphs::Device::Keyboard) : glyphs::Current();
      using glyphs::Role;
      std::vector<st::LegendItem> items = {{glyphs::ForRole(dev, Role::Select), i18n::T(L"Select")},
                                           {glyphs::ForRole(dev, Role::Change), i18n::T(L"Change")},
                                           {glyphs::ForRole(dev, Role::Accept), i18n::T(L"Accept")},
                                           {glyphs::ForRole(dev, Role::Back), i18n::T(L"Back")},
                                           {glyphs::ForRole(dev, Role::Apply), i18n::T(L"Apply")}};
      const float gh = 22, lw = st::Legend(g, 0, 0, gh, items, 16, true, false) - 22;
      st::Legend(g, x0 + (x1 - x0 - lw) / 2, footY + 4, gh, items, 16, true);
    }
    if (dim) {
      SolidBrush veil{Color(150, 0, 0, 0)};
      g.FillRectangle(&veil, x0, y0, x1 - x0, y1 - y0);
      const float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
      if (g_mode == Mode::ConfirmApply) {
        const wchar_t* c[] = {L"Apply", L"Discard", L"Cancel"};
        for (const wchar_t*& t : c) t = i18n::T(t);
        Dialog(g, i18n::T(L"Apply the changes?"), L"", c, 3, g_choice, hp2style::col::orange, -1, cx, cy);
      } else {
        const wchar_t* c[] = {L"Keep playing", L"Quit"};
        for (const wchar_t*& t : c) t = i18n::T(t);
        Dialog(g, i18n::T(L"Quit to Windows?"), i18n::T(L"The game closes. Progress since your last save is lost."), c, 2, g_choice,
               hp2style::col::red, 1, cx, cy);
      }
    }
  }
  return true;
}

}  // namespace ui
