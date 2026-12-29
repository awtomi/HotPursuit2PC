// Native settings overlay (ADR 0013). Drawn in Hot Pursuit 2's own front-end style (hp2_style, shared with the launcher):
// a blueprint-grid card with the steel title strip, the outlined italic title, the red and white rules, menu rows with
// the selection in orange and underlined, and a steel ticker with the keys.
#include "overlay.h"

#include "audio_ini.h"
#include "auto_scale.h"
#include "deadzone_ini.h"
#include "rumble_ini.h"
#include "hd_option.h"
#include "hp2_style.h"
#include "i18n.h"
#include "frame_rate.h"
#include "nav_repeat.h"
#include "monitor_enum.h"
#include "adapter_pick.h"  // (after monitor_enum.h: NOMINMAX before windows.h)
#include "hwinfo.h"
#include "overlay_ini.h"
#include "tab_slide.h"
#include "row_help.h"
#include "userdata.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <string>

namespace ui {
namespace {

std::atomic<bool> g_visible{false};
int g_selected = 0;
enum class Mode { List, ConfirmApply, ConfirmQuit };
navrep::TabBar g_tabs{kTabCount, 0, true};  // Display, Performance, Audio, Controls, System (wraps)
tabslide::Underline g_underline;            // the sliding underline of the tab strip (snaps with reduce_motion)
std::atomic<bool> g_showCard{false};        // "Show controls card" chosen (TakeShowCard)
Mode g_mode = Mode::List;
int g_choice = 0;                   // the selected button of a confirmation panel
bool g_fromGame = false;            // opened from the game's Options > Display entry
bool g_sync = true;                 // copy the current settings into g_pend at the next use
std::atomic<bool> g_quit{false};    // quit to Windows confirmed (TakeQuit)
bool g_closeAsked = false;          // the quit question was opened by the window's close button (AskQuit)
std::atomic<bool> g_wideActive{false};  // the game runs with its widescreen patches (chosen at start)
std::atomic<int> g_legendOverride{-1};  // SetLegendDevice

using Item = SettingInfo;
const Item kItems[] = {
    {L"renderer", L"Renderer", &Settings::renderer, 2, {L"Software", L"GPU"}},
    {L"resolution", L"Internal resolution", &Settings::resolution, 8, {L"1x (native)", L"2x", L"3x", L"4x", L"6x", L"8x", L"16x", L"Automatic"}},
    {L"framerate", L"Frame rate", &Settings::frameRate, 7,
     {L"30 (original)", L"60", L"120 FPS (Experimental)", L"180 FPS (3x, Experimental)", L"240 FPS (4x, Experimental)", L"360 FPS (6x, Experimental)",
      L"Auto-match (Experimental)"}},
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
    {L"lowres_dust", L"Low-resolution dust", &Settings::lowResDust, 2, {L"Off", L"On"}},
};
constexpr int kItemCount = static_cast<int>(sizeof kItems / sizeof kItems[0]);
// The HD Textures row (hd_option.h) lives in [textures] (replace, hd_scale), not in [graphics]: it is not in kItems, which the launcher
// indexes and saves; the menu's list puts it after "Anisotropic filtering".
const Item kHdItem = {L"hd_textures", L"HD Textures", &Settings::hdTextures, hdopt::kCount, {L"Original (1x / Off)", L"2x", L"4x", L"8x"}};
// The Controls card at start row ([overlay] startup_controls, overlay_ini.h) is the last list entry, after kItems.
const Item kCardItem = {L"startup_controls", L"Controls card at start", &Settings::controlsCard, 2, {L"Off", L"On"}};
// The Reduce in-game animations row ([overlay] reduce_motion): the card and tab underline snap; it also keeps the 120 FPS mode at 60. Last entry.
const Item kReduceItem = {L"reduce_motion", L"Reduce in-game animations", &Settings::reduceMotion, 2, {L"Off", L"On"}};
constexpr int kHdSlot = 11;
// The Monitor row ([display] monitor, ADR 0040): its options are the connected monitors, so the count and the names are dynamic
// (MonitorOptionCount / MonitorOptionLabel); the saved value is the monitor's identity, written by Save.
const Item kMonitorItem = {L"monitor", L"Monitor", &Settings::monitor, 1, {L"Auto (primary)"}};
constexpr int kListCount = kItemCount + 4;  // the pending settings: kItems, the HD row, the card row, the reduce-motion row and the Monitor row
const Item& Row(int p) {
  return p < kHdSlot ? kItems[p] : p == kHdSlot ? kHdItem : p <= kItemCount ? kItems[p - 1] : p == kItemCount + 1 ? kCardItem : p == kItemCount + 2 ? kReduceItem : kMonitorItem;
}
std::atomic<bool> g_hdLive{true};  // turning HD textures on takes effect at once (else after a restart: the pack was not read)

// The tabs (ADR 0037 A). A tab's body is a list of rows; the footer (Apply changes, Back) follows on every tab.
// Setting: a list entry p (Row(p)), changed with Left/Right/Accept and pending until Apply. Slider: live (no Apply): 0..3 the audio
// volumes, 4 the dead zone, 5 the rumble strength. Action: 0 = Show controls card. Quit: Quit to Windows (confirmation panel).
enum class RowKind : std::uint8_t { Setting, Slider, Action, Quit };
struct TabRow {
  RowKind kind;
  int a;
};
constexpr int kPControllerLayout = 15, kPLanguage = 16, kPMouseMenus = 17, kPLowResDust = 18, kPCardAtStart = 19, kPReduceMotion = 20, kPMonitor = 21;  // list entries (see Row)
// Tabs by task (ADR 0037 addendum "F1 tabs by task"), as in the launcher: Display | Performance | Audio | Controls | System.
constexpr TabRow kDisplayRows[] = {{RowKind::Setting, 6}, {RowKind::Setting, 3}, {RowKind::Setting, kPMonitor},{RowKind::Setting, 5}, {RowKind::Setting, 12},
                                   {RowKind::Setting, 13}, {RowKind::Setting, 7}, {RowKind::Setting, 8}, {RowKind::Setting, 9}};
constexpr TabRow kPerfRows[] = {{RowKind::Setting, 2}, {RowKind::Setting, 4}, {RowKind::Setting, 1}, {RowKind::Setting, 14},
                                {RowKind::Setting, 10}, {RowKind::Setting, kHdSlot}, {RowKind::Setting, kPLowResDust}, {RowKind::Setting, 0}};
constexpr TabRow kAudioRows[] = {{RowKind::Slider, 0}, {RowKind::Slider, 1}, {RowKind::Slider, 2}, {RowKind::Slider, 3}};
constexpr TabRow kControlsRows[] = {{RowKind::Setting, kPControllerLayout}, {RowKind::Setting, kPMouseMenus}, {RowKind::Slider, 4},
                                    {RowKind::Slider, 5}, {RowKind::Action, 0}, {RowKind::Setting, kPCardAtStart}};
constexpr TabRow kSystemRows[] = {{RowKind::Setting, kPLanguage}, {RowKind::Setting, kPReduceMotion}, {RowKind::Quit, 0}};
constexpr int kMaxBody = 9;  // the tallest tab (Display): the card keeps one height
const wchar_t* const kTabNames[kTabCount] = {L"Display", L"Performance", L"Audio", L"Controls", L"System"};
// A tab label that does not fit its tab at the smallest text size falls back to this one (translated in i18n.cpp)
const wchar_t* const kTabShort[kTabCount] = {nullptr, L"Perf.", nullptr, L"Ctrl.", nullptr};
template <std::size_t N>
constexpr int Len(const TabRow (&)[N]) { return static_cast<int>(N); }
static_assert(Len(kDisplayRows) <= kMaxBody && Len(kPerfRows) <= kMaxBody && Len(kAudioRows) <= kMaxBody &&
              Len(kControlsRows) <= kMaxBody && Len(kSystemRows) <= kMaxBody, "kMaxBody is the tallest tab");
int BodyCountOf(int tab) {
  switch (tab) {
    case 0: return Len(kDisplayRows);
    case 1: return Len(kPerfRows);
    case 2: return Len(kAudioRows);
    case 3: return Len(kControlsRows);
    default: return Len(kSystemRows);
  }
}
int BodyCount() { return BodyCountOf(g_tabs.index); }
const TabRow& BodyRow(int tab, int i) {
  switch (tab) {
    case 0: return kDisplayRows[i];
    case 1: return kPerfRows[i];
    case 2: return kAudioRows[i];
    case 3: return kControlsRows[i];
    default: return kSystemRows[i];
  }
}
// The navigable rows of the current tab: the body, then Apply changes (index n) and Back (n + 1).
int RowCount() { return BodyCount() + 2; }
int RowApply() { return BodyCount(); }
int RowBack() { return BodyCount() + 1; }
const TabRow* CurrentRow(int i) { return i >= 0 && i < BodyCount() ? &BodyRow(g_tabs.index, i) : nullptr; }

struct SliderInfo {
  const wchar_t* label;
  int lo, hi, step;
  int* (*ptr)(Settings&);
};
const SliderInfo kSliders[6] = {
    {L"Master volume", 0, 100, audiogain::kStep, [](Settings& s) { return s.vol.Field(0); }},
    {L"Music", 0, 100, audiogain::kStep, [](Settings& s) { return s.vol.Field(1); }},
    {L"Sound effects", 0, 100, audiogain::kStep, [](Settings& s) { return s.vol.Field(2); }},
    {L"Radio and speech", 0, 100, audiogain::kStep, [](Settings& s) { return s.vol.Field(3); }},
    {L"Dead zone", deadzone::kMin, deadzone::kMax, deadzone::kStep, [](Settings& s) { return &s.deadzone; }},
    {L"Rumble", rumble::kMin, rumble::kMax, rumble::kStep, [](Settings& s) { return &s.rumble; }},
};
const wchar_t* const kSliderIds[6] = {L"master_volume", L"music", L"sound_effects", L"radio_speech", L"deadzone", L"rumble"};
// The id of row i of the current tab (body rows, then Apply and Back) for its description (row_help.h)
const wchar_t* RowHelpId(int i) {
  if (const TabRow* r = CurrentRow(i)) {
    switch (r->kind) {
      case RowKind::Setting: return Row(r->a).key;
      case RowKind::Slider: return kSliderIds[r->a];
      case RowKind::Action: return L"show_card";
      default: return L"quit";
    }
  }
  return i == RowApply() ? L"apply" : i == RowBack() ? L"back" : nullptr;
}
Settings g_pend;                    // the values shown; they reach the game only through Apply

// The card's layout in the 1280x720 design space (Render and the mouse hit-testing share it)
constexpr float kX0 = 290, kX1 = 990, kY0 = 16, kRowH = 23.2f, kGap = 10;
constexpr float kTabY = kY0 + 86, kTabH = 30;  // the tab strip
constexpr float kListY = kTabY + kTabH + 12, kBodyEnd = kListY + kRowH * kMaxBody;
constexpr float kApplyY = kBodyEnd + 46;       // (the description strip, two 14 px lines, sits between the body and the footer rows)
constexpr float kFootY = kApplyY + 2 * kRowH + 14, kY1 = kFootY + 30 + 8;
constexpr float kDlgW = 540, kDlgH = 200;
float RowTop(int i) {
  const int n = BodyCount();
  if (i < n) return kListY + i * kRowH + (BodyRow(g_tabs.index, i).kind == RowKind::Quit ? 12.0f : 0.0f);
  return kApplyY + (i - n) * kRowH;
}
bool IsQuitRow(int i) { const TabRow* r = CurrentRow(i); return r && r->kind == RowKind::Quit; }
Gdiplus::RectF RowRect(int i) { return Gdiplus::RectF(kX0 + 16, RowTop(i), kX1 - kX0 - 32, IsQuitRow(i) ? 34.0f : kRowH - 4); }
Gdiplus::RectF DialogButton(int count, int i) {
  const float cx = (kX0 + kX1) / 2, cy = (kY0 + kY1) / 2, x = cx - kDlgW / 2, y = cy - kDlgH / 2, gap = 12;
  const float bw = (kDlgW - 56 - gap * (count - 1)) / count;
  return Gdiplus::RectF(x + 28 + i * (bw + gap), y + kDlgH - 56, bw, 36);
}
// The tab strip: the two key badges at its ends and the five angled tabs between them (design space; Render and the mouse share it)
constexpr float kBadgeW = 64;
Gdiplus::RectF TabRect(int i) {
  const float x0 = kX0 + 16 + kBadgeW + 6, x1 = kX1 - 16 - kBadgeW - 6, w = (x1 - x0) / kTabCount;
  return Gdiplus::RectF(x0 + i * w, kTabY, w - 4, kTabH);
}
// the slider bar: from the row left edge + kBarX0 to its right edge - kBarX1 (design space)
constexpr float kBarX0 = 330, kBarX1 = 96;
float g_splitX = -1;                // the selected value's text centre (design space), measured by Render: left of it = previous value
int g_splitRow = -1;

const wchar_t* Key(int i) { return kItems[i].key; }

// The monitor list (ADR 0040): cached between enumerations. g_iniMon is what hp2native.ini [display] holds (as loaded / last written);
// Settings::monitor is an index into the list, so it is always translated through the identity before it is saved or compared.
std::vector<monenum::Monitor> g_mons;
bool g_monsReady = false;
monpick::Saved g_iniMon;
std::mutex g_autoMutex;
monpick::Saved g_autoSaved;  // g_iniMon's copy for ResolutionScale, which other threads call (under g_autoMutex)
void PublishSavedMonitor() {
  std::lock_guard<std::mutex> lock(g_autoMutex);
  g_autoSaved = g_iniMon;
}
void EnsureMons() {
  if (g_monsReady) return;
  g_mons = monenum::Enumerate();
  g_monsReady = true;
}
int OptionOf(const monpick::Saved& sv) {  // the option naming that identity (0: Auto, or the monitor is not connected)
  if (sv.Empty()) return 0;
  EnsureMons();
  const int i = monpick::FindSaved(monenum::Infos(g_mons), sv.id, sv.device, sv.w, sv.h);
  return i < 0 ? 0 : i + 1;
}

// Automatic internal resolution: the screen's lines and the hardware's cap. Asked from the window, GS and launcher threads.
std::atomic<int> g_outputLines{0};  // SetOutputHeight
std::vector<monpick::MonInfo> g_autoMons;  // (its own list: g_mons is the window thread's)
bool g_autoMonsReady = false, g_autoHwReady = false;
int g_autoLevel = 0;
hw::Preset g_autoPreset = hw::Preset::Ultra;
void SetAutoHardwareLocked(const hw::HwProfile& p) {
  g_autoLevel = p.featureLevel;
  g_autoPreset = autoscale::Hardware(p);
  g_autoHwReady = true;
}

}  // namespace

void SetOutputHeight(int lines) { g_outputLines = lines; }
void SetAutoHardware(const hw::HwProfile& profile) {
  std::lock_guard<std::mutex> lock(g_autoMutex);
  SetAutoHardwareLocked(profile);
}
int ResolutionScale(const Settings& s) {
  if (s.resolution != autoscale::kIndex) return gpuscale::kScales[std::clamp(s.resolution, 0, gpuscale::kScaleCount - 1)];
  std::lock_guard<std::mutex> lock(g_autoMutex);
  if (!g_autoHwReady) {
    hw::HwProfile p;
    gpuadapter::Card card;
    if (gpuadapter::Read(card)) gpuadapter::Apply(card, p);
    p.physicalCores = hw::PhysicalCores();
    p.ramBytes = hw::InstalledRam();
    SetAutoHardwareLocked(p);
  }
  int lines = g_outputLines;
  if (lines <= 0) {
    if (!g_autoMonsReady) {
      g_autoMons = monenum::Infos(monenum::Enumerate());
      g_autoMonsReady = true;
    }
    const int i = monpick::ChooseMonitor(g_autoMons, g_autoSaved.id, g_autoSaved.device, g_autoSaved.w, g_autoSaved.h);
    if (i >= 0) lines = g_autoMons[static_cast<std::size_t>(i)].h;
  }
  return autoscale::Scale(lines, g_autoLevel, g_autoPreset);
}

std::wstring ValueText(const Settings& s, int i) {
  const SettingInfo& si = Setting(i);
  if (si.field == &Settings::resolution && s.resolution == autoscale::kIndex) return L"Automatic (" + std::to_wstring(ResolutionScale(s)) + L"x)";
  const int v = std::clamp(s.*si.field, 0, std::max(0, std::min(si.count, static_cast<int>(std::size(si.names))) - 1));
  return si.names[v] ? si.names[v] : L"";
}

int MonitorOptionCount() {
  EnsureMons();
  return 1 + static_cast<int>(g_mons.size());
}
std::wstring MonitorOptionLabel(int option) {
  EnsureMons();
  if (option <= 0 || option > static_cast<int>(g_mons.size())) return i18n::T(L"Auto (primary)");
  const std::string full = monpick::FormatLabel(option - 1, g_mons[static_cast<std::size_t>(option - 1)].info);
  const std::size_t colon = full.find(": ");
  return i18n::F(L"Monitor {0}: {1}", {std::to_wstring(option), monenum::Widen(colon == std::string::npos ? full : full.substr(colon + 2))});
}
monpick::Saved MonitorSavedFor(int option) {
  EnsureMons();
  if (option <= 0 || option > static_cast<int>(g_mons.size())) return monpick::Saved{};
  return monpick::SavedOf(g_mons[static_cast<std::size_t>(option - 1)].info);
}
bool SavedMonitorMissing() { return !g_iniMon.Empty() && OptionOf(g_iniMon) == 0; }
void RefreshMonitors(Settings& s) {
  const monpick::Saved cur = MonitorSavedFor(s.monitor), pend = MonitorSavedFor(g_pend.monitor);
  g_monsReady = false;
  s.monitor = OptionOf(cur);
  g_pend.monitor = OptionOf(pend);
  std::lock_guard<std::mutex> lock(g_autoMutex);
  g_autoMonsReady = false;
}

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
  s.resolution = LoadResolution(L"graphics", ini, Settings{}.resolution);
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
  s.controlsCard = overlayini::LoadStartupCard(ini);  // [overlay] startup_controls (HP2_STARTUP_CARD wins)
  s.reduceMotion = overlayini::LoadReduceMotion(ini);  // [overlay] reduce_motion (the game's own; the launcher no longer writes it)
  g_iniMon = monenum::LoadSaved(ini);  // [display] monitor: the list is read again (the monitors may have changed since the last Load)
  PublishSavedMonitor();
  g_monsReady = false;
  s.monitor = OptionOf(g_iniMon);      // a monitor that is not connected shows as Auto and the ini keeps its value (see Save)
  {  // hd_filter is never written by the game: no key = automatic (-1)
    const int v = static_cast<int>(GetPrivateProfileIntW(L"graphics", L"hd_filter", s.hdFilter, ini.c_str()));
    s.hdFilter = v < 0 ? -1 : v != 0;
  }
  s.autoResolution = GetPrivateProfileIntW(L"graphics", L"auto_resolution", s.autoResolution, ini.c_str()) ? 1 : 0;
  if (const char* e = std::getenv("HP2_HD_FILTER")) s.hdFilter = std::atoi(e) < 0 ? -1 : std::atoi(e) != 0;
  if (const char* e = std::getenv("HP2_DYNRES")) s.autoResolution = std::atoi(e) ? 1 : 0;
  i18n::Set(s.language);
  if (const char* e = std::getenv("HP2_ASPECT")) s.aspect = std::clamp(std::atoi(e), 0, 3);  // tests: without touching the file
  if (const char* e = std::getenv("HP2_FPS")) s.frameRate = framerate::FromEnv(e);  // 30 | 60 | 120 | 180 | 240 | 360 | auto
  if (const char* e = std::getenv("HP2_SIDEBARS")) s.sideBars = std::atoi(e) ? 1 : 0;
  if (const char* e = std::getenv("HP2_HUD_EDGES")) s.hudEdges = std::atoi(e) ? 1 : 0;
  if (const char* e = std::getenv("HP2_LETTERBOX_WIDE")) s.letterboxWide = std::atoi(e) ? 1 : 0;
  if (const char* e = std::getenv("HP2_ANISO")) s.aniso = std::clamp(std::atoi(e), 0, 4);
  if (const char* e = std::getenv("HP2_AA")) s.antialias = std::clamp(std::atoi(e), 0, 2);  // 2: right half only
  if (const char* e = std::getenv("HP2_RES")) s.resolution = std::clamp(std::atoi(e), 0, autoscale::kIndex);  // 0 1x ... 5 8x, 6 16x, 7 automatic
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

int LoadResolution(const wchar_t* section, const std::wstring& ini, int fallback) {
  // (a number past 16x in the file means 16x, as it always did: only the mark makes it automatic)
  const int v = std::clamp(static_cast<int>(GetPrivateProfileIntW(section, L"resolution", fallback, ini.c_str())), 0, gpuscale::kScaleCount - 1);
  return autoscale::FromIni(v, static_cast<int>(GetPrivateProfileIntW(section, autoscale::kMarkKey, 0, ini.c_str())));
}
void SaveResolution(const Settings& s, const wchar_t* section, const std::wstring& ini) {
  if (s.resolution == autoscale::kIndex) {
    const int real = autoscale::IndexOf(ResolutionScale(s));
    WriteIfChanged(section, L"resolution", std::to_wstring(real), ini);
    WriteIfChanged(section, autoscale::kMarkKey, std::to_wstring(real + 1), ini);
    return;
  }
  WriteIfChanged(section, L"resolution", std::to_wstring(s.resolution), ini);
  wchar_t mark[16] = {};
  if (GetPrivateProfileStringW(section, autoscale::kMarkKey, L"", mark, 16, ini.c_str()))
    WritePrivateProfileStringW(section, autoscale::kMarkKey, nullptr, ini.c_str());
}

void Save(const Settings& s) {
  i18n::Set(s.language);
  const std::wstring ini = IniPath();
  for (int i = 0; i < kItemCount; ++i)
    if (kItems[i].field != &Settings::resolution) WriteIfChanged(L"graphics", Key(i), std::to_wstring(s.*kItems[i].field), ini);
  audioini::Save(ini, s.vol);
  deadzone::Save(ini, s.deadzone);
  rumble::Save(ini, s.rumble);
  overlayini::SaveStartupCard(ini, s.controlsCard);
  overlayini::SaveReduceMotion(ini, s.reduceMotion);
  if (s.monitor != OptionOf(g_iniMon)) {  // only a change of the choice writes [display]: a saved monitor that is unplugged is never overwritten
    g_iniMon = MonitorSavedFor(s.monitor);
    PublishSavedMonitor();
    monenum::SaveSaved(ini, g_iniMon);
  }
  SaveResolution(s, L"graphics", ini);  // (after the monitor: the automatic number is the chosen screen's)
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
  g_tabs.index = 0;  // opens on Display
  g_underline.Reset();  // (the underline starts under the first tab, no slide on opening)
  g_splitRow = -1;  // the value text's middle is measured again by the next Render
  g_fromGame = false;
  g_closeAsked = false;
  g_sync = true;  // the pending values start equal to the current ones (Sync)
}
void AskQuit() {
  if (!g_visible) return;
  g_mode = Mode::ConfirmQuit;
  g_choice = 0;  // Keep playing
  g_closeAsked = true;
}
bool QuitQuestionShowing() { return g_visible && g_mode == Mode::ConfirmQuit; }
void SetOpenedFromGame(bool fromGame) { g_fromGame = fromGame; }

bool TakeQuit() { return g_quit.exchange(false); }
bool TakeShowCard() { return g_showCard.exchange(false); }
int CurrentTab() { return g_tabs.index; }
void SetTab(int tab) {
  g_tabs.index = std::clamp(tab, 0, kTabCount - 1);
  g_selected = 0;
  g_splitRow = -1;
}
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
  mix(static_cast<std::uint64_t>(g_tabs.index));
  {  // the live sliders (volumes, dead zone, rumble)
    Settings a = s, b = g_pend;
    for (const SliderInfo& sl : kSliders) mix(static_cast<std::uint64_t>(*sl.ptr(a) * 256 + *sl.ptr(b)));
  }
  mix(g_fromGame ? 1 : 0);
  mix(g_wideActive ? 1 : 0);
  mix(g_hdLive ? 1 : 0);
  mix(static_cast<std::uint64_t>(g_outputLines.load()));  // (the automatic resolution's number)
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
  if (g_mode != Mode::List) {  // a confirmation panel: only Left/Right, Accept and Back count (tab keys are ignored, not queued)
    const int n = g_mode == Mode::ConfirmApply ? 3 : 2;
    if (in == Input::Left) g_choice = std::max(0, g_choice - 1);
    else if (in == Input::Right) g_choice = std::min(n - 1, g_choice + 1);
    // (the Apply shortcut is off while a dialog is open: the dialog uses its own keys)
    if (in == Input::Back) {  // Cancel / Keep playing
      g_mode = Mode::List;
      if (g_closeAsked) Close();
      g_closeAsked = false;
      return false;
    }
    if (in != Input::Accept) return false;
    if (g_mode == Mode::ConfirmQuit) {
      if (g_choice == 1) g_quit = true;
      g_mode = Mode::List;
      if (g_closeAsked && g_choice == 0) Close();
      g_closeAsked = false;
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
  if (in == Input::PrevTab || in == Input::NextTab) {  // switching keeps the pending values (g_pend covers every tab)
    g_tabs.Move(in == Input::NextTab ? 1 : -1);
    g_selected = 0;
    g_splitRow = -1;
    return false;
  }
  if (in == Input::Apply || (in == Input::Accept && g_selected == RowApply())) {
    if (!AnyPending(s)) return false;
    s = g_pend;
    return true;
  }
  if (in == Input::Back || (in == Input::Accept && g_selected == RowBack())) {
    RequestBack(s);
    return false;
  }
  if (in == Input::Up || in == Input::Down) {  // body -> footer -> body
    g_selected = (g_selected + (in == Input::Up ? RowCount() - 1 : 1)) % RowCount();
    return false;
  }
  const TabRow* row = CurrentRow(g_selected);
  if (!row) return false;
  switch (row->kind) {
    case RowKind::Quit:
      if (in == Input::Accept) {
        g_mode = Mode::ConfirmQuit;
        g_choice = 0;  // Keep playing
      }
      return false;
    case RowKind::Action:  // Show controls card: the menu closes and the game shows it (pending changes: Apply them first)
      if (in == Input::Accept && !AnyPending(s)) {
        g_showCard = true;
        Close();
      }
      return false;
    case RowKind::Slider: {  // live (no Apply): Left / Right by the slider's step
      if (in != Input::Left && in != Input::Right) return false;
      const SliderInfo& sl = kSliders[row->a];
      int& v = *sl.ptr(s);
      const int nv = std::clamp(v + (in == Input::Left ? -sl.step : sl.step), sl.lo, sl.hi);
      if (nv == v) return false;
      v = nv;
      *sl.ptr(g_pend) = nv;
      return true;
    }
    case RowKind::Setting: {
      int& v = g_pend.*Row(row->a).field;
      const int n = Row(row->a).field == &Settings::monitor ? MonitorOptionCount() : Row(row->a).count;
      if (in == Input::Left) v = (v + n - 1) % n;
      else if (in == Input::Right || in == Input::Accept) v = (v + 1) % n;
      return false;
    }
  }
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
  for (int i = 0; i < RowCount(); ++i) {
    Gdiplus::RectF r = RowRect(i);
    if (!IsQuitRow(i)) r.Height = kRowH;
    if (r.Contains(dx, dy)) return i;
  }
  return -1;
}
int TabAt(float dx, float dy) {  // the tab under the pointer (the strip's whole height), or -1
  for (int i = 0; i < kTabCount; ++i) {
    Gdiplus::RectF r = TabRect(i);
    r.Inflate(2, 4);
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
  if (g_mode != Mode::List) {
    const int c = ChoiceAt(dx, dy);
    if (c < 0) return false;
    g_choice = c;
    return Navigate(Input::Accept, s);
  }
  if (const int t = TabAt(dx, dy); t >= 0) {  // a click on a tab shows it
    if (t != g_tabs.index) SetTab(t);
    return false;
  }
  const int r = RowAt(dx, dy);
  if (r < 0) return false;
  g_selected = r;
  const TabRow* tr = CurrentRow(r);
  if (!tr) return Navigate(Input::Accept, s);  // Apply changes / Back
  const Gdiplus::RectF row = RowRect(r);
  if (tr->kind == RowKind::Slider) {  // the click place on the bar, in steps
    const SliderInfo& sl = kSliders[tr->a];
    const float x0 = row.X + kBarX0, x1 = row.GetRight() - kBarX1;
    if (dx < x0 - 10 || dx > x1 + 10) return false;
    const int steps = (sl.hi - sl.lo) / sl.step;
    const int nv = std::clamp(sl.lo + static_cast<int>(std::lround(std::clamp((dx - x0) / (x1 - x0), 0.0f, 1.0f) * static_cast<float>(steps))) * sl.step, sl.lo, sl.hi);
    if (nv == *sl.ptr(s)) return false;
    *sl.ptr(s) = *sl.ptr(g_pend) = nv;
    return true;
  }
  if (tr->kind != RowKind::Setting) return Navigate(Input::Accept, s);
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
  if (g_mode != Mode::List) return Navigate(delta > 0 ? Input::Left : Input::Right, s);
  const int r = RowAt(dx, dy);
  const TabRow* tr = CurrentRow(r);
  if (tr && (tr->kind == RowKind::Slider || tr->kind == RowKind::Setting) && dx >= RowRect(r).X + 300) {  // over a value: change it (wheel up = previous)
    g_selected = r;
    return Navigate(delta > 0 ? Input::Left : Input::Right, s);
  }
  Navigate(delta > 0 ? Input::Up : Input::Down, s);  // moving the selection applies nothing (no SettingsChanged for the caller)
  return false;
}

namespace {
// The label (English key) of the navigable row i of the current tab.
const wchar_t* RowLabel(int i) {
  const TabRow* r = CurrentRow(i);
  if (!r) return i == RowApply() ? L"Apply changes" : g_fromGame ? L"Back to Display menu" : L"Back to game";
  switch (r->kind) {
    case RowKind::Setting: return Row(r->a).label;
    case RowKind::Slider: return kSliders[r->a].label;
    case RowKind::Action: return L"Show controls card";
    case RowKind::Quit: return L"Quit to Windows";
  }
  return L"";
}
}  // namespace

bool GlintNow(int w, int h, Glint& out) {
  if (!g_visible || w < 64 || h < 64) return false;
  using Clock = std::chrono::steady_clock;
  static const Clock::time_point t0 = Clock::now();
  static int lastSel = -1;
  static Mode lastMode = Mode::List;
  static double selSince = 0;
  const double now = std::chrono::duration<double>(Clock::now() - t0).count();
  static int lastTab = -1;
  if (g_selected != lastSel || g_mode != lastMode || g_tabs.index != lastTab) {  // a new selection: its sweep starts at once, then repeats
    lastTab = g_tabs.index;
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
    const wchar_t* label = RowLabel(g_selected);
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

// The tab strip (ADR 0037 A): the key badges ([LB] [RB] / [Q] [E]) at its two ends, four angled smoked-carbon tabs between them, the
// selected one in amber (#FF8C1A) with an underline, and an amber dot on a tab that has pending rows. Always the Game look.
constexpr Gdiplus::ARGB kAmber = 0xFFFF8C1A;
bool TabPending(const Settings& cur, int tab) {
  for (int i = 0; i < BodyCountOf(tab); ++i) {
    const TabRow& r = BodyRow(tab, i);
    if (r.kind == RowKind::Setting && Differs(g_pend, cur, r.a)) return true;
  }
  return false;
}
void DrawTabStrip(Gdiplus::Graphics& g, const Settings& cur) {
  using namespace Gdiplus;
  namespace st = hp2style;
  {  // the carbon plate under the whole strip
    SolidBrush plate{Color(150, 8, 10, 12)};
    g.FillRectangle(&plate, RectF(kX0 + 8, kTabY - 4, kX1 - kX0 - 16, kTabH + 8));
  }
  const int ov = g_legendOverride;
  const glyphs::Device dev = ov >= 0 ? (ov ? glyphs::Device::Pad : glyphs::Device::Keyboard) : glyphs::Current();
  const std::vector<glyphs::Glyph> badge = glyphs::ForRole(dev, glyphs::Role::Tabs);
  const float gh = 22, gy = kTabY + (kTabH - gh) / 2;
  if (badge.size() == 2) {
    const float wl = st::DrawGlyph(g, 0, 0, gh, badge[0], false), wr = st::DrawGlyph(g, 0, 0, gh, badge[1], false);
    st::DrawGlyph(g, kX0 + 16 + (kBadgeW - wl) / 2, gy, gh, badge[0]);
    st::DrawGlyph(g, kX1 - 16 - kBadgeW + (kBadgeW - wr) / 2, gy, gh, badge[1]);
  }
  for (int i = 0; i < kTabCount; ++i) {
    const bool on = i == g_tabs.index;
    const RectF r = TabRect(i);
    const float cut = 9;
    const PointF pts[] = {{r.X + cut, r.Y}, {r.GetRight(), r.Y}, {r.GetRight() - cut, r.GetBottom()}, {r.X, r.GetBottom()}};
    GraphicsPath path;
    path.AddPolygon(pts, 4);
    LinearGradientBrush fill(PointF(r.X, r.Y), PointF(r.X, r.GetBottom()), on ? Color(236, 74, 44, 10) : Color(214, 40, 46, 52),
                             on ? Color(236, 30, 18, 6) : Color(214, 16, 19, 22));
    g.FillPath(&fill, &path);
    Pen edge(on ? Color(kAmber) : Color(0xA0, 0x6A, 0x78, 0x84), on ? 1.6f : 1.2f);
    g.DrawPath(&edge, &path);
    // (a label longer than 8 letters in this language, e.g. Performance / Rendimiento, uses its short key: it would not fit)
    const wchar_t* label = kTabNames[i];
    if (kTabShort[i] && std::wcslen(i18n::T(label)) > 8) label = kTabShort[i];
    const st::FitResult fit = st::FitOutlined(g, label, r.Width - 2 * cut, 19);
    st::Outlined(g, fit.text, RectF(r.X + 4, r.Y, r.Width - 8, r.Height), st::ItemFamily(), FontStyleBold, fit.size,
                 on ? kAmber : hp2style::col::text, st::Align::Center, 0.0f);
    if (TabPending(cur, i)) {
      SolidBrush dot{Color(kAmber)};
      g.FillEllipse(&dot, r.GetRight() - 14, r.Y + 5, 7.0f, 7.0f);
    }
  }
  {  // the underline slides to the selected tab (reduce_motion: at once); reduce_motion is re-read once a second, not per frame
    static std::uint64_t checkedAt = 0;
    static bool reduce = false;
    const std::uint64_t tick = GetTickCount64();
    if (checkedAt == 0 || tick - checkedAt > 1000) {
      reduce = overlayini::LoadReduceMotion(IniPath()) != 0;
      checkedAt = tick;
    }
    const RectF sel = TabRect(g_tabs.index);
    const float x = g_underline.Pos(sel.X, static_cast<double>(tick), reduce);
    SolidBrush underline{Color(kAmber)};
    g.FillRectangle(&underline, x + 1, sel.GetBottom() - 3, sel.Width - 9.0f, 3.0f);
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
    st::Title(g, L"Settings", x0 + 28, y0 + 12, 56);
    st::Rules(g, x0, x1, y0 + 80, x0 + 16);
    DrawTabStrip(g, s);

    for (int i = 0; i < RowCount(); ++i) {
      const bool sel = i == g_selected && !dim;
      const float y = RowTop(i);
      const RectF row = RowRect(i);
      const RectF label(row.X + 16, y, 300, row.Height), value(row.X + 300, y, row.Width - 316, row.Height);
      const TabRow* tr = CurrentRow(i);
      if (tr && tr->kind == RowKind::Quit) {  // a panel of its own, in a warning colour
        st::Panel(g, RectF(row.X, row.Y - 4, row.Width, row.Height + 8), 1.0f);
        SolidBrush warn{Color(hp2style::col::red)};
        g.FillRectangle(&warn, row.X, row.Y - 4, 5.0f, row.Height + 8);
        st::Row(g, row, sel);
        st::Outlined(g, L"Quit to Windows", RectF(row.X + 16, row.Y, row.Width - 32, row.Height), st::ItemFamily(), FontStyleBold, 21,
                     sel ? 0xFFFF6A5A : hp2style::col::bad, st::Align::Left, 0.0f);
        continue;
      }
      st::Row(g, row, sel);
      if (!tr && i == RowApply()) {
        const bool pending = AnyPending(s);
        const ARGB c = !pending ? hp2style::col::faint : sel ? hp2style::col::orange : hp2style::col::text;
        st::Outlined(g, L"Apply changes", RectF(row.X + 16, y, row.Width - 32, row.Height), st::ItemFamily(), FontStyleBold, 21, c, st::Align::Left, 0.0f);
        continue;
      }
      if (!tr) {  // Back
        st::Item(g, g_fromGame ? L"Back to Display menu" : L"Back to game", RectF(row.X + 16, y, row.Width - 32, row.Height), 21, sel);
        continue;
      }
      if (tr->kind == RowKind::Action) {  // Show controls card: needs the pending changes applied first (it closes the menu)
        const bool ok = !AnyPending(s);
        st::Item(g, L"Show controls card", label, 21, sel && ok);
        st::Item(g, sel && ok ? L"‹  ...  ›" : L"...", value, 19, sel && ok, st::Align::Right);
        continue;
      }
      if (tr->kind == RowKind::Slider) {  // live sliders: the bar, the value
        const SliderInfo& sl = kSliders[tr->a];
        Settings cur = g_pend;
        const int v = *sl.ptr(cur);
        st::Item(g, sl.label, RectF(row.X + 16, row.Y, kBarX0 - 24, row.Height), 21, sel);
        const float bx = row.X + kBarX0, bw = row.Width - kBarX0 - kBarX1, by = row.Y + row.Height / 2 - 4;
        SolidBrush track{Color(120, 20, 24, 28)};
        g.FillRectangle(&track, bx, by, bw, 8.0f);
        SolidBrush fillBar{Color(sel ? hp2style::col::orange : hp2style::col::text)};
        g.FillRectangle(&fillBar, bx, by, bw * static_cast<float>(v - sl.lo) / static_cast<float>(sl.hi - sl.lo), 8.0f);
        st::Item(g, std::to_wstring(v) + L" %", RectF(bx + bw + 8, row.Y, kBarX1 - 12, row.Height), 19, sel, st::Align::Right);
        continue;
      }
      const int p = tr->a;
      const bool changed = Differs(g_pend, s, p);
      if (changed) {  // an amber marker at the row's left edge: this value is pending
        const PointF mk[] = {{row.X + 4, y + 6}, {row.X + 12, y + 6}, {row.X + 9, y + row.Height - 6}, {row.X + 1, y + row.Height - 6}};
        SolidBrush amber{Color(hp2style::col::orangeHi)};
        g.FillPolygon(&amber, mk, 4);
      }
      st::Item(g, Row(p).label, label, 21, sel);
      const bool isMonitor = Row(p).field == &Settings::monitor;  // (its names are the connected monitors)
      std::wstring name = isMonitor ? MonitorOptionLabel(g_pend.monitor) : i18n::T(Row(p).names[g_pend.*Row(p).field]);
      if (Row(p).field == &Settings::resolution && g_pend.resolution == autoscale::kIndex) name = i18n::F(L"Automatic ({0})", {std::to_wstring(ResolutionScale(g_pend)) + L"x"});
      if (Row(p).field == &Settings::hdTextures && g_pend.hdTextures > 0 && !g_hdLive) name += std::wstring(L" ") + i18n::T(L"(restart)");
      if (Row(p).field == &Settings::aspect && (g_pend.aspect == 0) != g_wideActive) name += std::wstring(L" ") + i18n::T(L"(restart)");  // 16:9 <-> 4:3
      const std::wstring shown = sel ? L"‹  " + name + L"  ›" : name;
      if (isMonitor) {  // a long monitor name gets the room the short label leaves it, then shrinks / is cut (never clipped)
        const RectF wide(row.X + 150, y, row.Width - 166, row.Height);
        const st::FitResult fit = st::FitOutlined(g, shown, wide.Width, 19);
        st::Item(g, fit.text, wide, fit.size, sel || changed, st::Align::Right);
      } else {
        st::Item(g, shown, value, 19, sel || changed, st::Align::Right);
      }
      if (sel) {  // where the value's text sits: a click left of its middle goes to the previous value, right of it to the next
        Font f(st::ItemFamily(), 19, FontStyleBold, UnitPixel);
        RectF b;
        g.MeasureString(shown.c_str(), -1, &f, PointF(0, 0), &b);
        g_splitX = value.GetRight() - b.Width / 2 - 4;
        g_splitRow = i;
      }
    }
    {  // a faint rule between the body and the footer rows
      Pen rule(Color(90, 200, 200, 200), 1.0f);
      g.DrawLine(&rule, x0 + 16, applyY - gap / 2, x1 - 16, applyY - gap / 2);
    }
    if (const wchar_t* help = dim ? nullptr : rowhelp::Find(RowHelpId(g_selected)))  // the hovered / focused row's description (no fade: reduce_motion safe)
      st::Plain(g, i18n::T(help), RectF(x0 + 28, kBodyEnd + 2, x1 - x0 - 56, 38), 14, hp2style::col::faint, st::Align::Left, true);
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
      const float gh = 22;
      float ts = 16, lw = st::Legend(g, 0, 0, gh, items, ts, true, false) - 22;
      while (lw > x1 - x0 - 24 && ts > 11) lw = st::Legend(g, 0, 0, gh, items, --ts, true, false) - 22;  // long translations: smaller text, never clipped
      st::Legend(g, x0 + (x1 - x0 - lw) / 2, footY + 4, gh, items, ts, true);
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
