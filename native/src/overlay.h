// Native settings overlay (ADR 0013): the graphics options, their storage (hp2native.ini next to the executable) and the
// in-game menu drawn in Hot Pursuit 2's visual language. All functions run on the window thread.
#pragma once
#include "audio_gain.h"
#include "deadzone.h"
#include "monitor_pick.h"
#include "rumble.h"

#include <cstdint>
#include <string>
#include <vector>

namespace hw {
struct HwProfile;
}

namespace ui {

struct Settings {
  int renderer = 1;    // 0 software GS, 1 GPU (ADR 0014)
  int resolution = 3;  // GPU internal resolution: 0 1x (native), 1 2x, 2 3x, 3 4x (default), 4 6x, 5 8x, 6 16x (above the screen's: supersampling), 7 automatic (auto_scale.h)
  int frameRate = 1;   // 0 30 frames per second (the game's own), 1 60 (the game's 60 fps patch, ADR 0015), 2..5 120 / 180 / 240 / 360 (experimental: the same frame presented 2 / 3 / 4 / 6 times per tick, the sim stays 60), 6 Auto-match
  int fullscreen = 1;  // 0 window, 1 borderless full screen (default)
  int vsync = 1;       // 0 off (tearing allowed when the system supports it), 1 on
  int filter = 0;      // 0 sharp bilinear, 1 bilinear, 2 nearest
  int aspect = 0;      // 0 16:9 (the game's widescreen patches, ADR 0015), 1 4:3, 2 4:3 integer scale, 3 stretch to the window
  int sideBars = 1;    // 4:3 content (front end, movies) in a 16:9 picture: 0 black bars, 1 bars matched to the picture's edges
  int hudEdges = 1;    // 16:9 races: 1 the HUD sits at the screen's edges (4:3's physical margins, ADR 0021), 0 where the game's patch squeezes it
  int aniso = 4;         // anisotropic filtering of texture-pack textures (ADR 0023): 0 off, 1 2x, 2 4x, 3 8x, 4 16x
  int lowResDust = 1;    // heavy dust and smoke at half the internal resolution, 4x and up (ADR 0046): 0 off, 1 on
  int letterboxWide = 1; // 16:9: 1 the game's own black bars (pre-race camera, countdown) run to both screen edges, 0 they stay as wide as the 4:3 picture (ADR 0021)
  int sharpen = 0;    // 0 off, 1 low, 2 medium, 3 high
  int scanlines = 0;   // 0 off, 1 light, 2 strong
  int antialias = 1;   // 0 off, 1 FXAA (edge smoothing on the game's picture before it is scaled to the window)
  int language = 0;    // i18n::Lang of the launcher and this menu (first start: Windows' display language)
  int padLayout = 0;   // controller layout (controls.h): 0 Classic (PS2), 1 Modern (triggers), 2 Custom (made in the launcher)
  // ini only ([graphics], not in the menu; the launcher's presets may write them; perf round 3):
  int hdFilter = -1;       // hd_filter: texture-pack textures filtered by 0 the shader (ADR 0023), 1 the GPU's sampler, -1 automatic (ADR 0051)
  int autoResolution = 1;  // auto_resolution: 1 the internal resolution steps down when rendering keeps the game slow (never up)
  int hdTextures = 2;  // [textures] (not saved by Save): 0 Original (1x / Off) = replace=0, 1 2x, 2 4x, 3 8x = replace=1 + hd_scale (hd_option.h)
  audiogain::Volumes vol;  // [audio] master / music / effects / radio, percent: changed live in the menu Audio panel (no Apply)
  int deadzone = deadzone::kDefault;  // [controls] deadzone: percent of the pad sticks' travel ignored around the centre (0..40; launcher Settings; HP2_DEADZONE wins)
  int rumble = rumble::kDefault;  // [controls] rumble: strength of the controller vibration in percent (0 = off, 100 default; launcher Settings; HP2_RUMBLE wins)
  int mouseMenus = 1;  // 1 the mouse drives the game's own menus (hover selects, click accepts, right click goes back, wheel changes values), 0 off
  int reduceMotion = 0;  // [overlay] reduce_motion: instant card / tab underline, and the 120 FPS mode falls back to 60 (F1 System tab; the launcher no longer writes it)
  int controlsCard = 1;  // [overlay] startup_controls: the controls card shown once at the start of the game (F1 Controls tab; overlay_ini.h)
  int monitor = 0;       // [display] monitor (ADR 0040): 0 Auto (primary), n = entry n of the monitor list (MonitorOptionLabel); saved by identity, not by n
};

// The Monitor row (ADR 0040). Option 0 is "Auto (primary)", options 1.. are the connected monitors in Windows' order (cached; the
// caller re-reads them with RefreshMonitors on WM_DISPLAYCHANGE / when a list opens).
int MonitorOptionCount();
std::wstring MonitorOptionLabel(int option);        // "Auto (primary)" / "Monitor 2: name 2560x1440 @240Hz", translated
monpick::Saved MonitorSavedFor(int option);         // what [display] holds for that option (empty for Auto or out of range)
// True when hp2native.ini names a monitor that is not connected (the player uses the primary one; the ini keeps its value).
bool SavedMonitorMissing();
// Re-enumerates the monitors; `s` (and the menu's pending values) keep pointing at the same monitor (by identity), or at Auto if it is gone.
void RefreshMonitors(Settings& s);

// The settings in menu order, with their ini keys (section [graphics]) and value names; shared with the launcher.
struct SettingInfo {
  const wchar_t* key;
  const wchar_t* label;
  int Settings::*field;
  int count;
  const wchar_t* names[8];
};
int SettingCount();
const SettingInfo& Setting(int i);

// hp2native.ini next to the executable (safe to call during static initialisation).
std::wstring IniPath();
Settings Load();
void Save(const Settings& s);
// The internal resolution scale the setting stands for now (auto_scale.h: the automatic one follows the screen and this PC).
int ResolutionScale(const Settings& s);
// The name of setting i's value in `s`, in English (diagnostics): "Automatic (3x)" for the automatic resolution.
std::wstring ValueText(const Settings& s, int i);
// The game: the lines of the screen its window is on. 0 (the default, and the launcher): the chosen monitor's.
void SetOutputHeight(int lines);
// What the automatic choice is capped by; read from this PC at the first need when never set.
void SetAutoHardware(const hw::HwProfile& profile);
// `resolution` and its automatic mark (auto_scale.h) in one ini section.
void SaveResolution(const Settings& s, const wchar_t* section, const std::wstring& ini);
int LoadResolution(const wchar_t* section, const std::wstring& ini, int fallback);
// The HD Textures option ([textures] replace / hd_scale: the launcher's keys; 1x / Off writes replace=0 and leaves the pack on disk).
void SaveHd(int option);
// false: the pack was not read at start (replace=0), so turning HD textures on shows "(restart)".
void SetHdLive(bool live);
// A cheap hash of everything Render draws (selection, pending and current values, mode, language...): the picture is drawn again only
// when it changes.
std::uint64_t Signature(const Settings& s);

bool Visible();
// Opens or closes the menu. Opening starts on the first setting with the pending values equal to the current ones.
void Toggle();
// The menu was opened from the game's Options > Display entry: "Back to game" reads "Back to Display menu".
void SetOpenedFromGame(bool fromGame);
// Menu navigation. Changes are pending until Apply; returns true when they were applied to `s` (the caller applies and saves them).
// PrevTab / NextTab (LB / RB, Q / E) switch the tab strip Display / Performance / Audio / Controls / System (wrapping); ignored while a popup is open.
enum class Input { Up, Down, Left, Right, Accept, Back, Apply, PrevTab, NextTab };
bool Navigate(Input in, Settings& s);
// The tab shown (0 Display, 1 Performance, 2 Audio, 3 Controls, 4 System) and the tab strip's size; tests / screenshots can pick one.
int CurrentTab();
void SetTab(int tab);
constexpr int kTabCount = 5;
// True once after "Show controls card" was chosen in the Controls tab (the menu closed; the game then shows the card).
bool TakeShowCard();
// True once after "Quit to Windows" was confirmed in the menu (the caller closes the window: the game ends as on Alt+F4).
bool TakeQuit();
// The window's close button with progress at risk (close_ask.h): the open menu shows the same question; "Keep playing" closes the menu.
void AskQuit();
bool QuitQuestionShowing();
// The game runs with its widescreen patches (decided at start): a change between 16:9 and 4:3 shows "(restart)".
void SetWidescreenActive(bool wide);
// Tests / screenshots: show the controls legend of the pad (1) or the keyboard (0) whatever is connected; -1 detects it (default).
void SetLegendDevice(int device);
// Mouse (window pixels; w, h = the client size, the same as Render's). The pointer is mapped to the menu's 1280x720 design space
// whatever the window's size and aspect. MouseMove: hover selects (true when the picture changes). MouseButton: left activates the
// row / changes the value (click left or right of the value's text) / presses a confirmation button, right = Back; true when
// changes were applied to `s`, as Navigate. MouseWheel: over a setting's value changes it, elsewhere moves the selection.
enum class MouseBtn { Left, Right };
bool MouseMove(int px, int py, int w, int h);
bool MouseButton(MouseBtn b, int px, int py, int w, int h, Settings& s);
bool MouseWheel(int delta, int px, int py, int w, int h, Settings& s);
// The glint of the menu's lettering (the game's own menu shine): up to two text boxes in window pixels, each with the sweep's
// progress 0..1 (negative: idle). The presenter's overlay shader brightens only the bright lettering inside the boxes.
struct Glint {
  float rect[2][4];  // x0, y0, x1, y1 in window pixels
  float phase[2];
  float halfWidth;   // the band's half width in pixels
  float slant;       // band lean (italic): x shift per pixel of y
};
bool GlintNow(int w, int h, Glint& out);  // false: nothing to animate (menu hidden)
// Draws the menu (when visible) into a premultiplied BGRA image of the given size. Returns false when there is nothing to draw.
bool Render(const Settings& s, int width, int height, std::vector<std::uint32_t>& out);

}  // namespace ui
