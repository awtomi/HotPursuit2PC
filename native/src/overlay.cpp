// Native settings overlay (ADR 0013). Drawn in Hot Pursuit 2's own front-end style (hp2_style, shared with the launcher):
// a blueprint-grid card with the steel title strip, the outlined italic title, the red and white rules, menu rows with
// the selection in orange and underlined, and a steel ticker with the keys.
#include "overlay.h"

#include "audio_ini.h"
#include "deadzone_ini.h"
#include "rumble_ini.h"
#include "hd_option.h"
#include "hp2_style.h"
#include "i18n.h"
#include "userdata.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <string>

namespace ui {
namespace {

std::atomic<bool> g_visible{false};
int g_selected = 0;
enum class Mode { List, ConfirmApply, ConfirmQuit, Audio };
int g_audioSel = 0;  // Audio panel: 0..3 the sliders (Master, Music, Effects, Radio), 4 Back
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
    {L"anisotropic", L"Anisotropic filtering", &Settings::aniso, 5, {L"Off", L"2x", L"4x", L"8x", L"16x"}},
    {L"sharpen", L"Sharpening", &Settings::sharpen, 4, {L"Off", L"Low", L"Medium", L"High"}},
    {L"scanlines", L"Scanlines", &Settings::scanlines, 3, {L"Off", L"Light", L"Strong"}},
    {L"antialiasing", L"Anti-aliasing", &Settings::antialias, 2, {L"Off", L"FXAA"}},
    {L"controller_layout", L"Controller layout", &Settings::padLayout, 3, {L"Classic (PS2)", L"Modern (triggers)", L"Custom"}},
    {L"language", L"Language", &Settings::language, 6, {L"English", L"Español", L"Português (Brasil)", L"Français", L"Deutsch", L"Italiano"}},
    {L"mouse_menus", L"Mouse in game menus", &Settings::mouseMenus, 2, {L"Off", L"On"}},
};
constexpr int kItemCount = static_cast<int>(sizeof kItems / sizeof kItems[0]);
// The HD Textures row (hd_option.h) lives in [textures] (replace, hd_scale), not in [graphics]: it is not in kItems, which the launcher
// indexes and saves; the menu's list puts it after "Anisotropic filtering".
const Item kHdItem = {L"hd_textures", L"HD Textures", &Settings::hdTextures, hdopt::kCount, {L"Original (1x / Off)", L"2x", L"4x", L"8x"}};
constexpr int kHdSlot = 11;
constexpr int kListCount = kItemCount + 1;  // the settings of the list: kItems and the HD row
const Item& Row(int p) { return p < kHdSlot ? kItems[p] : p == kHdSlot ? kHdItem : kItems[p - 1]; }
std::atomic<bool> g_hdLive{true};  // turning HD textures on takes effect at once (else after a restart: the pack was not read)
// the rows: the settings, then Apply changes, Back, and (in a panel of its own) Quit to Windows
// (the "Audio" row opens a panel of live sliders; it sits right under the settings)
constexpr int kRowAudio = kListCount, kRowApply = kListCount + 1, kRowBack = kListCount + 2, kRowQuit = kListCount + 3, kRows = kListCount + 4;
Settings g_pend;                    // the values shown; they reach the game only through Apply

// The card's layout in the 1280x720 design space (Render and the mouse hit-testing share it)
constexpr float kX0 = 290, kX1 = 990, kY0 = 16, kRowH = 23.2f, kGap = 10;  // (18 settings + Audio: the card still ends inside the 720-high design space)
constexpr float kListY = kY0 + 102, kApplyY = kListY + kRowH * (kListCount + 1) + kGap, kQuitY = kApplyY + 2 * kRowH + 14;
constexpr float kFootY = kQuitY + 34 + 14, kY1 = kFootY + 30 + 8;
constexpr float kDlgW = 540, kDlgH = 200;
float RowTop(int i) { return i < kRowApply ? kListY + i * kRowH : i == kRowQuit ? kQuitY : kApplyY + (i - kRowApply) * kRowH; }
Gdiplus::RectF RowRect(int i) { return Gdiplus::RectF(kX0 + 16, RowTop(i), kX1 - kX0 - 32, i == kRowQuit ? 34.0f : kRowH - 4); }
Gdiplus::RectF DialogButton(int count, int i) {
  const float cx = (kX0 + kX1) / 2, cy = (kY0 + kY1) / 2, x = cx - kDlgW / 2, y = cy - kDlgH / 2, gap = 12;
  const float bw = (kDlgW - 56 - gap * (count - 1)) / count;
  return Gdiplus::RectF(x + 28 + i * (bw + gap), y + kDlgH - 56, bw, 36);
}
// the Audio panel slider bar: from the row left edge + kBarX0 to its right edge - kBarX1 (design space)
constexpr float kBarX0 = 330, kBarX1 = 96;
float g_splitX = -1;                // the selected value's text centre (design space), measured by Render: left of it = previous value
int g_splitRow = -1;

const wchar_t* Key(int i) { return kItems[i].key; }

}  // namespace

std::wstring IniPath() { return userdata::IniPath().wstring(); }  // the player's data root (userdata.h)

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
  {  // HD Textures: [textures] replace (0 = original) and hd_scale, the launcher's keys; HP2_TEX_REPLACE / HP2_HD_SCALE win as in the texture pack
    bool replace = GetPrivateProfileIntW(L"textures", L"replace", 1, ini.c_str()) != 0;
    int scale = static_cast<int>(GetPrivateProfileIntW(L"textures", L"hd_scale", hdopt::kDefaultScale, ini.c_str()));
    if (const char* e = std::getenv("HP2_TEX_REPLACE"); e && *e) replace = *e != '0';
    if (const char* e = std::getenv("HP2_HD_SCALE")) scale = std::atoi(e);
    s.hdTextures = hdopt::FromIni(replace, scale);
  }
  s.vol = audioini::Load(ini);  // [audio] (HP2_VOL_* win)
  s.deadzone = deadzone::Load(ini);  // [controls] deadzone (HP2_DEADZONE wins)
  s.rumble = rumble::Load(ini);  // [controls] rumble (HP2_RUMBLE wins)
  s.hdFilter = GetPrivateProfileIntW(L"graphics", L"hd_filter", s.hdFilter, ini.c_str()) ? 1 : 0;
  s.autoResolution = GetPrivateProfileIntW(L"graphics", L"auto_resolution", s.autoResolution, ini.c_str()) ? 1 : 0;
  if (const char* e = std::getenv("HP2_HD_FILTER")) s.hdFilter = std::atoi(e) ? 1 : 0;
  if (const char* e = std::getenv("HP2_DYNRES")) s.autoResolution = std::atoi(e) ? 1 : 0;
  i18n::Set(s.language);
  if (const char* e = std::getenv("HP2_ASPECT")) s.aspect = std::clamp(std::atoi(e), 0, 3);  // tests: without touching the file
  if (const char* e = std::getenv("HP2_FPS")) s.frameRate = std::atoi(e) >= 60 ? 1 : 0;
  if (const char* e = std::getenv("HP2_SIDEBARS")) s.sideBars = std::atoi(e) ? 1 : 0;
  if (const char* e = std::getenv("HP2_HUD_EDGES")) s.hudEdges = std::atoi(e) ? 1 : 0;
  if (const char* e = std::getenv("HP2_LETTERBOX_WIDE")) s.letterboxWide = std::atoi(e) ? 1 : 0;
  if (const char* e = std::getenv("HP2_ANISO")) s.aniso = std::clamp(std::atoi(e), 0, 4);
  if (const char* e = std::getenv("HP2_AA")) s.antialias = std::clamp(std::atoi(e), 0, 2);  // 2: right half only
  if (const char* e = std::getenv("HP2_RES")) s.resolution = std::clamp(std::atoi(e), 0, 6);  // 0 1x ... 5 8x, 6 16x
  if (const char* e = std::getenv("HP2_VSYNC")) s.vsync = std::atoi(e) ? 1 : 0;
  return s;
}

namespace {
// Writes only when the file's value differs (each WritePrivateProfileString rewrites the whole file).
void WriteIfChanged(const wchar_t* section, const wchar_t* key, const std::wstring& value, const std::wstring& ini) {
  wchar_t old[64] = {};
  GetPrivateProfileStringW(section, key, L"\x01", old, 64, ini.c_str());
  if (value != old) WritePrivateProfileStringW(section, key, value.c_str(), ini.c_str());
}
}  // namespace

void Save(const Settings& s) {
  i18n::Set(s.language);
  const std::wstring ini = IniPath();
  for (int i = 0; i < kItemCount; ++i) WriteIfChanged(L"graphics", Key(i), std::to_wstring(s.*kItems[i].field), ini);
  audioini::Save(ini, s.vol);
  deadzone::Save(ini, s.deadzone);
  rumble::Save(ini, s.rumble);
}

void SaveHd(int option) {
  const std::wstring ini = IniPath();
  WriteIfChanged(L"textures", L"replace", hdopt::Enabled(option) ? L"1" : L"0", ini);  // Original (1x / Off): replace=0, the pack stays on disk
  if (hdopt::Enabled(option)) {
    const int current = static_cast<int>(GetPrivateProfileIntW(L"textures", L"hd_scale", hdopt::kDefaultScale, ini.c_str()));
    WriteIfChanged(L"textures", L"hd_scale", std::to_wstring(hdopt::ScaleOf(option, current)), ini);
  }
}

void SetHdLive(bool live) { g_hdLive = live; }

bool Visible() { return g_visible; }
void Toggle() {
  g_visible = !g_visible;
  g_mode = Mode::List;
  g_selected = 0;
  g_splitRow = -1;  // the value text's middle is measured again by the next Render
  g_fromGame = false;
  g_sync = true;  // the pending values start equal to the current ones (Sync)
}
void SetOpenedFromGame(bool fromGame) { g_fromGame = fromGame; }

bool TakeQuit() { return g_quit.exchange(false); }
void SetWidescreenActive(bool wide) { g_wideActive = wide; }
void SetLegendDevice(int device) { g_legendOverride = device; }

namespace {
bool Differs(const Settings& a, const Settings& b, int i) { return a.*Row(i).field != b.*Row(i).field; }
bool AnyPending(const Settings& cur) {
  for (int i = 0; i < kListCount; ++i)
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

std::uint64_t Signature(const Settings& s) {
  Sync(s);
  std::uint64_t h = 1469598103934665603ull;
  auto mix = [&](std::uint64_t v) { h = (h ^ v) * 1099511628211ull; };
  mix(g_visible ? 1 : 0);
  mix(static_cast<std::uint64_t>(g_selected));
  mix(static_cast<std::uint64_t>(g_mode));
  mix(static_cast<std::uint64_t>(g_choice));
  mix(static_cast<std::uint64_t>(g_audioSel));
  {
    audiogain::Volumes v = s.vol, p = g_pend.vol;
    for (int i = 0; i < 4; ++i) mix(static_cast<std::uint64_t>(*v.Field(i) * 256 + *p.Field(i)));
  }
  mix(g_fromGame ? 1 : 0);
  mix(g_wideActive ? 1 : 0);
  mix(g_hdLive ? 1 : 0);
  mix(static_cast<std::uint64_t>(g_legendOverride.load() + 2));
  mix(static_cast<std::uint64_t>(glyphs::Current()));  // (the legend shows the device in use)
  for (int i = 0; i < kListCount; ++i) {
    mix(static_cast<std::uint64_t>(g_pend.*Row(i).field));
    mix(static_cast<std::uint64_t>(s.*Row(i).field));
  }
  return h;
}

bool Navigate(Input in, Settings& s) {
  if (!g_visible) return false;
  Sync(s);
  if (g_mode == Mode::Audio) {  // the sliders change at once (no Apply): Left / Right by 5 %, Back / Accept on the last row return
    if (in == Input::Back || (in == Input::Accept && g_audioSel == 4)) {
      g_mode = Mode::List;
      return false;
    }
    if (in == Input::Up || in == Input::Down) g_audioSel = (g_audioSel + (in == Input::Up ? 4 : 1)) % 5;
    if (g_audioSel >= 4 || (in != Input::Left && in != Input::Right)) return false;
    int& v = *s.vol.Field(g_audioSel);
    const int nv = audiogain::Clamp(v + (in == Input::Left ? -audiogain::kStep : audiogain::kStep));
    if (nv == v) return false;
    v = nv;
    *g_pend.vol.Field(g_audioSel) = nv;
    return true;
  }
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
  if (in == Input::Accept && g_selected == kRowAudio) {
    g_mode = Mode::Audio;
    g_audioSel = 0;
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
  if (g_selected >= kListCount) return false;  // the action rows take no Left/Right
  int& v = g_pend.*Row(g_selected).field;
  const int n = Row(g_selected).count;
  if (in == Input::Left) v = (v + n - 1) % n;
  else if (in == Input::Right || in == Input::Accept) v = (v + 1) % n;
  return false;
}

namespace {
bool ToDesign(int px, int py, int w, int h, float& dx, float& dy) {
  if (w < 64 || h < 64) return false;
  const float k = std::min(h / 720.0f, w / 1280.0f);
  dx = (static_cast<float>(px) - (w - 1280 * k) / 2) / k;
  dy = (static_cast<float>(py) - (h - 720 * k) / 2) / k;
  return true;
}
// The row under the pointer (the settings' rows cover the whole pitch, so there is no dead strip between two), or -1.
int RowAt(float dx, float dy) {
  for (int i = 0; i < kRows; ++i) {
    Gdiplus::RectF r = RowRect(i);
    if (i != kRowQuit) r.Height = kRowH;
    if (r.Contains(dx, dy)) return i;
  }
  return -1;
}
int ChoiceAt(float dx, float dy) {
  const int n = g_mode == Mode::ConfirmApply ? 3 : 2;
  for (int i = 0; i < n; ++i)
    if (DialogButton(n, i).Contains(dx, dy)) return i;
  return -1;
}
}  // namespace

bool MouseMove(int px, int py, int w, int h) {
  float dx, dy;
  if (!g_visible || !ToDesign(px, py, w, h, dx, dy)) return false;
  if (g_mode == Mode::Audio) {
    const int r = RowAt(dx, dy);
    if (r < 0 || r > 4 || r == g_audioSel) return false;
    g_audioSel = r;
    return true;
  }
  if (g_mode != Mode::List) {
    const int c = ChoiceAt(dx, dy);
    if (c < 0 || c == g_choice) return false;
    g_choice = c;
    return true;
  }
  const int r = RowAt(dx, dy);
  if (r < 0 || r == g_selected) return false;
  g_selected = r;
  return true;
}

bool MouseButton(MouseBtn b, int px, int py, int w, int h, Settings& s) {
  float dx, dy;
  if (!g_visible) return false;
  if (b == MouseBtn::Right) return Navigate(Input::Back, s);
  if (!ToDesign(px, py, w, h, dx, dy)) return false;
  Sync(s);
  if (g_mode == Mode::Audio) {
    const int r = RowAt(dx, dy);
    if (r < 0 || r > 4) return false;
    g_audioSel = r;
    if (r == 4) return Navigate(Input::Accept, s);
    const Gdiplus::RectF row = RowRect(r);
    const float x0 = row.X + kBarX0, x1 = row.GetRight() - kBarX1;
    if (dx < x0 - 10 || dx > x1 + 10) return false;
    const int nv = audiogain::Clamp(static_cast<int>(std::lround((dx - x0) / (x1 - x0) * 20.0f)) * audiogain::kStep);  // (the click place, in steps)
    if (nv == *s.vol.Field(r)) return false;
    *s.vol.Field(r) = *g_pend.vol.Field(r) = nv;
    return true;
  }
  if (g_mode != Mode::List) {
    const int c = ChoiceAt(dx, dy);
    if (c < 0) return false;
    g_choice = c;
    return Navigate(Input::Accept, s);
  }
  const int r = RowAt(dx, dy);
  if (r < 0) return false;
  g_selected = r;
  if (r >= kListCount) return Navigate(Input::Accept, s);
  const Gdiplus::RectF row = RowRect(r);
  if (dx >= row.X + 300) {  // the value's area: left of the text's middle = previous, right of it = next
    const float split = g_splitRow == r ? g_splitX : row.X + 300 + (row.Width - 316) * 0.65f;
    return Navigate(dx < split ? Input::Left : Input::Right, s);
  }
  return Navigate(Input::Accept, s);  // the label: toggles / goes to the next value
}

bool MouseWheel(int delta, int px, int py, int w, int h, Settings& s) {
  float dx, dy;
  if (!g_visible || delta == 0 || !ToDesign(px, py, w, h, dx, dy)) return false;
  Sync(s);
  if (g_mode == Mode::Audio) {  // wheel up = previous = lower, as elsewhere in the menu
    const int r = RowAt(dx, dy);
    if (r >= 0 && r < 4) g_audioSel = r;
    return Navigate(delta > 0 ? Input::Left : Input::Right, s);
  }
  if (g_mode != Mode::List) return Navigate(delta > 0 ? Input::Left : Input::Right, s);
  const int r = RowAt(dx, dy);
  if (r >= 0 && r < kListCount && dx >= RowRect(r).X + 300) {  // over a value: change it (wheel up = previous)
    g_selected = r;
    return Navigate(delta > 0 ? Input::Left : Input::Right, s);
  }
  Navigate(delta > 0 ? Input::Up : Input::Down, s);  // moving the selection applies nothing (no SettingsChanged for the caller)
  return false;
}

bool GlintNow(int w, int h, Glint& out) {
  if (!g_visible || w < 64 || h < 64) return false;
  using Clock = std::chrono::steady_clock;
  static const Clock::time_point t0 = Clock::now();
  static int lastSel = -1;
  static Mode lastMode = Mode::List;
  static double selSince = 0;
  const double now = std::chrono::duration<double>(Clock::now() - t0).count();
  if (g_selected != lastSel || g_mode != lastMode) {  // a new selection: its sweep starts at once, then repeats
    lastSel = g_selected;
    lastMode = g_mode;
    selSince = now;
  }
  const float k = std::min(h / 720.0f, w / 1280.0f), ox = (w - 1280 * k) / 2, oy = (h - 720 * k) / 2;
  auto put = [&](int slot, float x0, float y0, float x1, float y1, double cycleT, double cycle, double sweep) {
    out.rect[slot][0] = ox + x0 * k;
    out.rect[slot][1] = oy + y0 * k;
    out.rect[slot][2] = ox + x1 * k;
    out.rect[slot][3] = oy + y1 * k;
    const double u = cycleT < 0 ? -1.0 : std::fmod(cycleT, cycle) / sweep;
    out.phase[slot] = u < 0 || u > 1 ? -1.0f : static_cast<float>(u * u * (3 - 2 * u));  // eased: starts and ends gently
  };
  const std::wstring title = i18n::T(L"Settings");
  put(0, kX0 + 14, kY0 + 8, std::min(kX1, kX0 + 40 + 34.0f * static_cast<float>(title.size())), kY0 + 82, now + 0.4, 4.0, 1.1);
  out.phase[1] = -1;
  for (int a = 0; a < 4; ++a) out.rect[1][a] = 0;
  if (g_mode == Mode::List) {
    const Gdiplus::RectF row = RowRect(g_selected);
    const wchar_t* label = g_selected < kListCount ? Row(g_selected).label
                           : g_selected == kRowAudio ? L"Audio"
                           : g_selected == kRowApply ? L"Apply changes"
                           : g_selected == kRowBack ? (g_fromGame ? L"Back to Display menu" : L"Back to game") : L"Quit to Windows";
    const float len = std::min(300.0f, 11.5f * static_cast<float>(std::wstring(i18n::T(label)).size()) + 24);
    const double since = now - selSince - 0.12;
    put(1, row.X + 8, row.Y, row.X + 16 + len, row.Y + row.Height, since, 4.0, 0.7);
    if (since < 0) out.phase[1] = -1;
  }
  if (const char* e = std::getenv("HP2_GLINT_FREEZE")) {  // tests / screenshots: the sweep stopped at this progress (0..1)
    out.phase[0] = std::clamp(static_cast<float>(std::atof(e)), 0.0f, 1.0f);
    if (g_mode == Mode::List) out.phase[1] = out.phase[0];
  }
  out.halfWidth = std::max(8.0f, 30.0f * k);
  out.slant = 0.3f;
  return true;
}

namespace {
// A confirmation panel in the front end's style: dark angled slab, accent bar, title, text and a row of buttons.
void Dialog(Gdiplus::Graphics& g, const wchar_t* title, const wchar_t* text, const wchar_t* const* choices, int count, int sel,
            Gdiplus::ARGB accent, int dangerChoice, float cx, float cy) {
  using namespace Gdiplus;
  namespace st = hp2style;
  const float w = kDlgW, h = kDlgH, x = cx - w / 2, y = cy - h / 2, cut = 16;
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

    const float x0 = kX0, x1 = kX1, y0 = kY0, gap = kGap, applyY = kApplyY, footY = kFootY, y1 = kY1;
    const bool dim = g_mode == Mode::ConfirmApply || g_mode == Mode::ConfirmQuit;  // (a confirmation panel over the list)
    {
      const GraphicsState clip = g.Save();
      g.SetClip(RectF(x0, y0, x1 - x0, y1 - y0));
      st::Grid(g, RectF(x0, y0, x1 - x0, y1 - y0), 34, 0.94f);
      g.Restore(clip);
    }
    st::SteelStrip(g, RectF(x0, y0 + 32, x1 - x0, 42));
    st::Title(g, g_mode == Mode::Audio ? L"Audio" : L"Settings", x0 + 28, y0 + 12, 56);
    st::Rules(g, x0, x1, y0 + 80, x0 + 16);

    if (g_mode == Mode::Audio) {
      static const wchar_t* const kNames[5] = {L"Master volume", L"Music", L"Sound effects", L"Radio and speech", L"Back"};
      for (int i = 0; i < 5; ++i) {
        const bool sel = i == g_audioSel;
        const RectF row = RowRect(i);
        st::Row(g, row, sel);
        if (i == 4) {
          st::Item(g, kNames[i], RectF(row.X + 16, row.Y, row.Width - 32, row.Height), 21, sel);
          continue;
        }
        const int pct = *g_pend.vol.Field(i);
        st::Item(g, kNames[i], RectF(row.X + 16, row.Y, kBarX0 - 24, row.Height), 21, sel);
        const float bx = row.X + kBarX0, bw = row.Width - kBarX0 - kBarX1, by = row.Y + row.Height / 2 - 4;
        SolidBrush track{Color(120, 20, 24, 28)};
        g.FillRectangle(&track, bx, by, bw, 8.0f);
        SolidBrush fillBar{Color(sel ? hp2style::col::orange : hp2style::col::text)};
        g.FillRectangle(&fillBar, bx, by, bw * static_cast<float>(pct) / 100.0f, 8.0f);
        st::Item(g, std::to_wstring(pct) + L" %", RectF(bx + bw + 8, row.Y, kBarX1 - 12, row.Height), 19, sel, st::Align::Right);
      }
    } else
    for (int i = 0; i < kRows; ++i) {
      const bool sel = i == g_selected && !dim;
      const float y = RowTop(i);
      const RectF row = RowRect(i);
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
      if (i == kRowAudio) {
        st::Item(g, L"Audio", label, 21, sel);
        st::Item(g, sel ? L"‹  ...  ›" : L"...", value, 19, sel, st::Align::Right);
        continue;
      }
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
      st::Item(g, Row(i).label, label, 21, sel);
      std::wstring name = i18n::T(Row(i).names[g_pend.*Row(i).field]);
      if (Row(i).field == &Settings::hdTextures && g_pend.hdTextures > 0 && !g_hdLive) name += std::wstring(L" ") + i18n::T(L"(restart)");
      if (Row(i).field == &Settings::aspect && (g_pend.aspect == 0) != g_wideActive) name += std::wstring(L" ") + i18n::T(L"(restart)");  // 16:9 <-> 4:3
      const std::wstring shown = sel ? L"‹  " + name + L"  ›" : name;
      st::Item(g, shown, value, 19, sel || changed, st::Align::Right);
      if (sel) {  // where the value's text sits: a click left of its middle goes to the previous value, right of it to the next
        Font f(st::ItemFamily(), 19, FontStyleBold, UnitPixel);
        RectF b;
        g.MeasureString(shown.c_str(), -1, &f, PointF(0, 0), &b);
        g_splitX = value.GetRight() - b.Width / 2 - 4;
        g_splitRow = i;
      }
    }
    if (g_mode != Mode::Audio) {  // a faint rule between the settings and the action rows
      Pen rule(Color(90, 200, 200, 200), 1.0f);
      g.DrawLine(&rule, x0 + 16, applyY - gap / 2, x1 - 16, applyY - gap / 2);
    }
    if (!dim && g_selected < kListCount && Row(g_selected).field == &Settings::hdTextures && g_pend.hdTextures == 0)  // what 1x means, above the list
      st::Plain(g, i18n::T(L"Original PS2 textures active (1x). Your generated HD pack is kept on disk."), RectF(x0 + 28, y0 + 82, x1 - x0 - 56, 18), 14,
                hp2style::col::faint, st::Align::Left, false);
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
