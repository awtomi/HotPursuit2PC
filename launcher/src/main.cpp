// HotPursuit2Launcher.exe - the player's front end of the native game (ADR 0016): first-run setup from the user's own
// disc (find, copy, check, prepare), then Play, settings, memory card backups, screenshots, disc & setup, about.
// Drawn in Hot Pursuit 2's own front-end style (hp2_style, shared with the in-game menu): the blueprint grid, steel strips,
// the outlined italic title, menu rows with the orange selection. Mouse, keyboard and an Xbox controller (XInput).
//
// Developer switches:
//   --selftest            draw every screen off-screen, check each has its controls, exit 0/1 (ctest)
//   --screenshot <dir> [scale]   draw every screen into <dir>\launcher-<screen>.png and exit (docs, visual checks; scale 1.0 to 3.0, default 1.5);
//                         also <dir>\theme-<look>-<normal|perf>-<screen>.png: every theme in both modes (HP2_LAUNCHER_ENGLISH=1: English whatever the PC's language,
//                         HP2_SYSTEM_LIGHT=0|1: what System UI's Auto reads)
//                         HP2_LAUNCHER_LANG=0..5: that language (EN ES PT FR DE IT)
//                         HP2_LAUNCHER_TEXUSAGE=0..5: that Hardware Usage preset on the HD Textures page (Maximum High Balanced Moderate Low Background)
//   --setup-from <dir>    run the setup from <dir> as if it were a DVD drive: copy, check, prepare (tests)
//   --iso-test <image> <folder>   validate a disc image and extract it (the "Select an .iso file" step without a window)
//   --hdgen-test <disc folder> <textures folder> [--scale N] [--force] [--esrgan <folder>] [--cancel-after-ms N | --cancel-at-progress N]   (Generate HD Textures without a window)
//   --hdclear-test <textures folder>   (Clear HD Textures without a window or confirmation: tests only)
//   --prepare-test <disc folder>   (Prepare without a window: the game's code, then its letters)
//   --texcache-test <textures folder> [--cancel-after-ms N | --cancel-at-progress N]   (Prepare Textures without a window)
#include <windows.h>
#include <dxgi.h>
#include <d3d11.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <objidl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <xinput.h>
#include <emmintrin.h>

#include "game_running.h"
#include "instance_lock.h"
#include "input_glyphs.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "anim.h"
#include "app_identity.h"
#include "glyph_style.h"
#include "tab_slide.h"
#include "page_transition.h"
#include "branding.h"
#include "cache_clean.h"
#include "esrgan_import.h"
#include "recycle.h"
#include "shots.h"
#include "storage.h"
#include "controls.h"
#include "dropdown.h"
#include "adapter_pick.h"
#include "auto_scale.h"
#include "diagnostics.h"
#include "disk_need.h"
#include "reset_scope.h"
#include "dropclass.h"
#include "crash_log.h"
#include "feedback.h"
#include "file_version.h"
#include "hp2_version.h"
#include "gs_scale.h"
#include "hp2_style.h"
#include "hd_gen_usage.h"
#include "hd_option.h"
#include "hd_estimate.h"
#include "hd_improve.h"
#include "logo_state.h"
#include "hd_upscaler.h"
#include "upscaler_install.h"
#include "upscaler_registry.h"
#include "upscaler_sources.h"
#include "hd_quality.h"
#include "hw_budget.h"
#include "launch_flow.h"
#include "layout.h"
#include "nav_repeat.h"
#include "hwinfo.h"
#include "i18n.h"
#include "quarantine_file.h"
#include "overlay.h"
#include "frame_rate.h"
#include "overlay_ini.h"
#include "tasks.h"
#include "upscale_models.h"
#include "tex_cache.h"
#include "theme.h"
#include "settings_groups.h"
#include "shortcut_plan.h"
#include "shortcuts.h"
#include "ui_scale.h"
#include "units.h"
#include "switch_backup.h"
#include "update_handoff.h"
#include "updater.h"
#include "userdata.h"
#include "versions.h"

using namespace Gdiplus;
using namespace launcher;
using i18n::F;
using i18n::T;

namespace {

constexpr const wchar_t* kVersion = HP2_VERSION_W;  // project(VERSION) in CMakeLists.txt
#define HP2_STR2(x) L#x
#define HP2_STR(x) HP2_STR2(x)
#ifdef HP2_NIGHTLY  // launcher/nightly.txt: shown, and compared by the update check (a nightly is older than its release)
constexpr const wchar_t* kShownVersion = HP2_VERSION_W L"-nightly." HP2_STR(HP2_NIGHTLY);
#else
constexpr const wchar_t* kShownVersion = HP2_VERSION_W;
#endif
// one name for every build: a nightly and a release are one install, so only one runs at a time (the setup's AppMutex too)
constexpr const wchar_t* kWindowClass = L"HotPursuit2PC.Launcher";
constexpr const wchar_t* kRepoUrl = L"https://github.com/awtomi/HotPursuit2PC";
constexpr const wchar_t* kGuideUrl = L"https://github.com/awtomi/HotPursuit2PC/blob/main/docs/GETTING-STARTED.md";
constexpr const wchar_t* kIssuesUrl = L"https://github.com/awtomi/HotPursuit2PC/issues";
constexpr UINT kJobDone = WM_APP + 1, kGameEnded = WM_APP + 2, kThumbsReady = WM_APP + 3, kUpdateChecked = WM_APP + 4, kUpdateInstalled = WM_APP + 5, kStorageMeasured = WM_APP + 6, kStorageDeleted = WM_APP + 7, kPthProbed = WM_APP + 8;
constexpr UINT_PTR kTimer = 1;
constexpr float kW = 1280, kH = 720;            // logical size; everything is laid out in these units
constexpr float kTitleH = 36;                    // the window's own title bar
// Layout (logical 1280x720), after the game's main menu: title strip with the page title, red/white rules, the page
// menu on the left, a translucent panel for the page, the ticker strip and the button hints at the bottom.
constexpr float kStripY = 62, kStripH = 46, kRulesY = 114, kPanelX = 280, kPanelY = 140, kPanelR = 1252, kPanelB = 632;
constexpr float kTickerY = 642, kTickerH = 30;
constexpr float kIn0 = 304, kIn1 = 1228;  // inside the panel
constexpr float kRailPitch = 41, kRailRowH = 37;  // the page rail's rows (11 pages)
constexpr int kShotCols = 5, kShotRows = 3, kThumbCap = 120;  // the Screenshots grid, and how many decoded thumbnails stay in memory

// The rail's order (ADR 0039 addendum, "Settings organization by task"): the transitions and LB / RB follow it.
enum class Page { Home, Display, Performance, Controls, Audio, Textures, Launcher, Saves, Screenshots, Setup, About, Count };
constexpr bool IsSettingsPage(Page p) { return p == Page::Display || p == Page::Performance || p == Page::Audio || p == Page::Launcher; }  // (the pages made of kRows)
// Welcome..Ready: the setup wizard of a PC with no disc. The OOBE (oobe_profile.h) adds Language first and Profile, Look, [Controls],
// Summary after the disc steps (Ready is the wizard without the OOBE).
enum class Step { Welcome, Disc, Copy, Check, Prepare, Ready, Language, Profile, Look, Controls, Summary };
enum class Pkg { Unknown, Checking, Ok, Missing, Stale };

// Control ids (unique per screen).
enum : int {
  kRail = 100,  // + page
  kPlay = 1, kHomeSettings, kHomeFolder, kHomeLog, kHomeReport, kHomeEnhanced, kHomePs2, kHomeStraight,
  kSetRow = 10,  // + row
  kSetReset = 400, kSetGroup = 410,  // (+ group: the Settings group headers; clear of the rows' ids 10..34)
  kSaveBackup = 40, kSaveFolder, kSaveExport, kSaveImport, kSaveDataFolder, kSaveRow = 500,  // + backup (up to 50)
  kShotFolder = 60, kShotAll, kShotRename, kShotCopy, kShotShow, kShotDelete, kShot = 1000,  // + screenshot
  kSetupCheck = 70, kSetupPrepare, kSetupDisc, kSetupFolder, kSetupShortcut, kJobCancel,
  kAboutProject = 80, kAboutGuide, kAboutReport, kAboutLog,
  kTexMethod = 900, kTexFolder, kTexGenerate, kTexClear, kTexOpen, kTexScale, kTexVram, kTexRam, kTexGuide, kGuideClose, kTexGpu, kTexUsage, kTexRetry, kTexImport, kTexGithub, kTexRecycle, kTexQuarantine, kTexUpscaler, kTexAddModel, kTexUpAll, kTexUpUi, kTexUpWorld, kTexActAll, kTexActUi, kTexActWorld,
  kTexImpAll, kTexImpUi, kTexImpWorld, kTexGhAll, kTexGhUi, kTexGhWorld, kTexMvAll, kTexMvUi, kTexMvWorld,  // per slot: Import from Downloads, GitHub page, Move to tools
  kTexImportPth, kTexOmdb, kTexImprove, kImproveYes, kImproveNo, kTexPackImport,                                                                                  // Import .pth model..., OpenModelDB page
  kCtlPad = 600, kCtlKeys, kCtlRestoreKeys, kCtlRestorePad, kCtlMenuConfirm, kCtlGlyphs, kCtlCell = 700,  // + action * 4 + column (key 1, key 2, pad 1, pad 2)
  kWizStart = 90, kWizFolder, kWizPlay, kWizLauncher, kWizRetry, kWizIso, kWizBack, kWizDrive = 300,  // + drive
  kPromptOn = 950, kPromptKeep,                                                           // the first-start Reduce animations and effects prompt
  kUpdNow, kUpdLater, kUpdSkip, kOldMove, kOldKeep, kOldBring,                            // the update prompt, the older-versions prompt
  kSetupCaches = 960, kSetupUpdate, kSetupOlder, kSetupArt, kSetupIcon, kSetupChannel,
  kStorFolder = 980, kStorRefresh, kStorCache, kStorHd, kStorBrand,  // the Storage page
  kFbSystem = 970, kFbLog, kFbOpen, kFbCopy, kFbClose, kHomeFeedback, kAboutFeedback, kAboutDiag,  // the feedback modal and the buttons that open it
  // the OOBE steps (clear of kShot's range 1000..101000)
  kOobeLang = 150000,  // + language (0..5)
  kOobeCard = 150010,  // + profile (0..3)
  kOobe120 = 150020, kOobeBack, kOobeSkip, kOobeNext, kOobeLookYes, kOobeLookNo, kOobeSumLang, kOobeSumProfile, kOobeSumLook, kOobePlay, kOobeLauncher, kOobeSumCtl, kOobeStartCard,
  kOobeHd,
  kHomeSetupAgain, kOobeGlyphXbox, kOobeGlyphPs,  // the Controls step's face-button label style (glyph_style.h)
  kOobeCtl = 150040,  // + controls preset (0..3: Classic, Modern, Keyboard, Custom)
  kDropItem = 200000,                                                                       // + item: the effects of an open list item (not a widget)
};

struct Widget {
  int id;
  RectF r;
  int row, col;  // keyboard/controller movement; col -1: the page rail
  bool option;   // Left/Right change its value
  RectF clip{};  // a scrolled page's viewport (window units): the widget cannot be hit outside it (empty: no clip)
  RectF value{};  // a dropdown row's compact value box (window units; empty: the whole row): its open list hangs right-aligned below it
  float listMinX = 0;  // the left limit of that list (window units): the end of the setting-name column
};

const Widget* Find(int id);
bool NewHome();      // the New layout's first screen is in front (no rail, the panel spans the window)
float PanelLeft();   // the page panel's left edge
void CancelAutoStart();  // any press while "go straight to the game" counts down keeps the launcher

struct Storage {  // the Storage page: what the data root holds, measured on a thread of its own (a texture pack is thousands of files)
  std::mutex m;
  hp2storage::Report report;
  hp2storage::Usage cacheTargets, hdTargets, brandTargets;  // exactly what "Delete all cache" / "Delete all HD textures" / "Delete artwork" would send to the Recycle Bin
  bool have = false;
  std::mutex gate;  // makes "is a pass running? / ask for one more" and "no more asked: stop" one atomic step (no lost request)
  bool measuring = false, again = false;  // (guarded by gate)
  std::thread worker;
  // "Delete all ..." runs on a thread of its own too (thousands of files to the Recycle Bin): the result is read on kStorageDeleted.
  std::atomic<bool> deleting{false};
  std::thread delWorker;
  hp2recycle::Result delResult;     // (guarded by m)
  hp2storage::Usage delUsage;       // what was targeted (guarded by m)
  hp2storage::Category delCat = hp2storage::Category::Cache;
};

struct Thumbs {  // screenshots decoded on a thread of their own (a 4K PNG takes a moment)
  std::mutex m;
  std::map<std::wstring, std::unique_ptr<Bitmap>> ready;  // path -> 448x252 thumbnail (only around the visible rows, at most kThumbCap)
  std::set<std::wstring> failed;                          // pictures that could not be decoded (drawn as such, not retried until the next listing)
  std::unique_ptr<Bitmap> hero;                           // the newest screenshot, 1920x1080 cover
  std::wstring heroPath;
  int heroVersion = 0;
  std::atomic<bool> busy{false}, again{false};  // a pass is running / the grid moved meanwhile: one more pass follows
  std::thread worker;
};

struct App {
  HWND wnd = nullptr;
  float scale = 1;
  int cw = 0, ch = 0;
  Paths paths;
  Config cfg;
  ui::Settings set;
  int speedUnits = 0;          // [game] speed_units in hp2native.ini: 0 auto, 1 kph, 2 mph
  double autoStartAt = 0;      // go straight to the game: -1 waits for the package check, > 0 the Clock() it starts at, 0 off
  bool firstSettings = false;  // there was no hp2native.ini: the recommended picture quality is applied after setup
  bool wizard = false;
  bool oobeOn = false;         // the wizard is the first-run experience (Language first, quick profile, effects, summary)
  int oobeCard = 0;            // the quick profile chosen (oobe::Profile index; Recommended preselected)
  bool oobe120 = false;        // "120 FPS (Experimental)" ticked (never preselected; only offered on a display that can show it)
  unsigned logicalCpus = 0;    // 0: this PC's (the clip audit sets its own)
  bool oobeApplied = false;    // a quick profile was applied in this run (Skip applies Recommended only when none was)
  int oobeCtl = 0;             // the Controls step's card (oobe::ControlsPreset); only meaningful once oobeCtlChosen (else the device's default shows)
  bool oobeCtlChosen = false;  // a card was picked in this run (Skip applies the device's default only when none was)
  bool oobeCtlCustom = false;  // "Custom..." picked: the Controls page opens when the setup ends
  std::uint32_t oobePadMask = 0;  // the Controls step's live test: bit n = ctl::Source n held now
  unsigned oobeKey = 0;        // ... and the last key pressed there (virtual-key code)
  tabslide::Underline ctlSlide;  // the Controls step's tab strip: the amber bar and the diagram slide together (snaps with Reduce animations)
  double refreshHz = 60.0;     // the display's refresh rate (EnumDisplaySettings; HP2_LAUNCHER_REFRESH_HZ overrides it for tests)
  Step step = Step::Welcome;
  Page page = Page::Home;
  int focus = -1;
  bool focusRail = true;
  bool guide = false;  // the Real-ESRGAN guide is open on the HD Textures page
  bool improveAsk = false;    // the "Download Real-ESRGAN?" panel is open on the HD Textures page (nothing is fetched before Download)
  bool improveChain = false;  // that panel came from Improve textures: the HD textures follow the install
  bool improving = false;     // the running upscaler install is Improve textures': generate when it ends well
  std::vector<Widget> widgets;  // of the last drawn frame
  Progress job;
  Pkg pkg = Pkg::Unknown;
  bool playAfter = false;
  HANDLE game = nullptr;
  double gameStarted = 0;
  std::wstring problem;    // why the last game session ended badly
  std::wstring discError;  // setup: what was wrong with the chosen disc
  std::vector<DiscDrive> drives;
  double drivesAt = -10;
  std::wstring toast;
  double toastAt = -10;
  int armed = -1;  // a control waiting for its confirmation press
  bool brandingTried = false;   // the disc artwork job ran (or was skipped) in this session: it runs once, quietly
  bool genAfterBrand = false;   // the HD textures start when the artwork job ends (they were due while it ran)
  bool oobeHd = false;          // the setup's last screen: HD textures were asked for (off until ticked)
  std::wstring gpuName;         // the graphics card the recommendation rates
  bool genAfterGame = false;    // asked for, then Play Now: they are made when the game closes
  std::uint64_t hdFree = diskneed::kUnknownFree;  // free bytes where the HD textures go (RefreshTextures)
  bool brandManual = false;     // the running artwork job came from Refresh Artwork: it says what it did
  bool permWarn = false;  // the armed delete was told "no Recycle Bin: permanent" and now waits for its second confirmation
  std::vector<SaveEntry> saves, backups;
  std::vector<fs::path> shots;
  int viewer = -1;     // screenshot shown full size
  int shotScroll = 0;  // first visible row
  std::vector<hp2shots::Item> shotInfo;  // size and date of g.shots[i]
  hp2shots::Selection sel;               // the multi-selection of the grid
  int shotCur = -1;                      // the thumbnail that last had the focus (the target when nothing is selected)
  std::vector<std::wstring> armSig;      // the screenshots a pressed-once Delete is about to remove
  float clickX = -1, clickY = -1;        // where the mouse click that is being handled landed (-1: keyboard / controller)
  struct {
    bool active = false;
    std::wstring text, error;
    fs::path target;
    double since = 0;
  } ren;                                 // the rename box
  bool controller = false;
  bool perf = false;       // Reduce animations and effects in force: no animation, no translucency or other effects (theme.h)
  ui::Env env;             // what Windows says about light / dark and the accent (read when the launcher starts)
  ui::Theme theme;         // the look in force (ui::Apply wrote it into hp2style::pal / look)
  bool prompt = false;     // the first-start Reduce animations and effects prompt is up
  int promptFocus = -1;    // the focus to give back when it closes
  int promptKind = 0;      // 0 Reduce animations and effects, 1 an update is available, 2 older versions are installed, 3 the feedback modal
  // the feedback modal (feedback.h): both boxes start unchecked; the texts are read when it opens
  bool fbSystem = false, fbLog = false, fbMissing = false;
  int fbScroll = 0;
  std::wstring fbSysText, fbUser, fbPc;
  std::vector<std::wstring> fbLines;  // the game log lines the report sends (feedback::ReportPicker), sanitised
  // updates and older versions (updater.h, versions.h): the worker threads only fill these and post a message
  std::mutex updM;
  update::Release rel;     // the release on offer (updM)
  bool relDowngrade = false;              // it is the way back from a nightly to stable
  std::vector<update::Release> found;     // the last check's releases (updM)
  int foundChannel = 0;                   // the channel they were asked for (updM)
  std::string updError;    // (updM)
  bool updManual = false;  // the check was asked for by the player (a "you have the latest" answer is shown)
  std::wstring backupProblem;  // why the copy before this version's first start failed ("" none): it is tried again at the next start
  std::atomic<bool> updBusy{false}, updCancel{false};
  bool updInstalling = false;  // an update the player asked for is on its way (download, check, waiting for the game to end)
  bool updWaiting = false;     // it is ready and waits for the game to end (updBusy stays set, so g.rel stays its release)
  std::thread updWorker;
  std::vector<versions::Installed> older;
  std::uint64_t cacheBytes = 0;  // what Clean Caches would free (RefreshCaches)
  struct Drop {            // the open dropdown list, if any (one at a time)
    int id = -1;           // the option row it belongs to (-1: none)
    ui::Dropdown dd;
    std::vector<std::wstring> labels, notes;  // an item's text and the small print at its right (why it is off)
    std::vector<char> recommended;            // the amber diamond: what suits this PC
    std::vector<char> off;                    // items that cannot be chosen on this PC
    RectF list;            // the frame of the list, as last drawn (logical units)
    float itemsTop = 0, rowH = 27;
    bool closing = false;  // an item was chosen: the list stays a moment for the press flash
    double closeAt = 0;
  } drop;
  int recommended = 3;  // internal resolution for this screen
  int screenW = 1920, screenH = 1080;
  std::uint64_t vramShared = 0;  // the adapter's shared system memory (an integrated GPU's pool)
  std::uint64_t freeDisk = 0;    // free bytes where the textures folder is (the 8x HD scale needs room)
  std::uint64_t vramBytes = 0;  // dedicated video memory of the adapter the game uses (0: unknown, nothing is gated)
  hw::HwProfile profile;        // what the screen, GPU, CPU and RAM are (the performance preset's recommendation)
  hw::Recommendation rec{hw::Preset::High, hw::Limit::Screen};
  bool dirty = true;
  POINT lastMouse{-1, -1};
  int hoverTitle = 0;  // 1 minimise, 2 close
  Thumbs thumbs;
  Storage stor;
  std::unique_ptr<Bitmap> bg;  // cached background (grid, strips) of the current size
  std::unique_ptr<Bitmap> top;  // slideshow: darkening, grid, strips and the whole interface in one transparent layer (repainted when dirty)
  std::vector<std::uint32_t> topPx;  // its pixels (premultiplied BGRA, read by the slideshow compositor)
  bool overSlides = false;      // the interface is being drawn over the slideshow (it gets a darker plate under the page)
  std::unique_ptr<Bitmap> viewerBmp;  // the screenshot shown full size
  std::wstring viewerPath;
  DiscCheck disc;
  std::wstring ini;  // hp2native.ini (the game's settings, next to the launcher)
  fs::path esrgan;   // realesrgan-ncnn-vulkan.exe when found (the HD texture step; empty: built-in filter)
  HdState hd;                 // what the textures folder holds (ReadHdState)
  bool nomos = false;         // the Nomos upscale model is installed (<data>\upscale-models; refreshed with the textures state)
  bool nomosConverted = false; // the installed Nomos pair was converted locally from an allowlisted .pth (provenance note next to it)
  int makeScale = 4;          // the HD scale of the running / last Generate
  bool playAfterHd = false;   // Play was pressed while HD textures were being made (asked once)
  fs::path esrganZip;         // an unknown-build Real-ESRGAN zip waiting for the second press (kTexImport armed)
  bool packImport = false;    // a texture pack import is followed by Prepare Textures (its progress stays on the HD Textures page)
  std::string esrganHash;     // its SHA-256
  std::wstring texResult;     // how the last HD texture run ended
  bool texBad = false;
  bool pthProbing = false;    // the python / pnnx capability probe of "Import .pth model" is running (kPthProbed ends it)
  texcache::Status texCache;  // the prepared textures (ADR 0024)
  std::wstring prepResult;    // how the last Prepare Textures run ended
  bool prepBad = false;
  ctl::Config ctl;   // the controls (controls.h)
  struct Capture {   // "press a key / button" for one binding
    int action = -1, slot = 0;
    bool pad = false;
    double since = 0;
    ctl::PadState before;
  } capture;              // of cfg.disc (the quick check reads 3 MB: not at every frame)
  HDC memDc = nullptr;
  HBITMAP memBmp = nullptr;  // a top-down 32-bit DIB section
  void* memBits = nullptr;   // its pixels
  int memW = 0, memH = 0;
};
App g;
using Drop = App::Drop;

// ---- Interface Scale and scrolling (Settings, HD Textures) -------------------------------------------------------------------
// These pages are laid out in "page units" and drawn through a transform: scaled by the Interface Scale about the page's top-left
// corner, shifted up by the scroll offset and clipped to the viewport. Text is re-rasterised at its real size by GDI+ (vector paths),
// so it stays sharp. Widgets are stored in window units (what the mouse sees) with the viewport as their clip.
struct PageView {
  bool active = false;   // a scrolled page is being painted this frame
  float s = 1;           // the scale of the page's content (Interface Scale / 100)
  float ox = kIn0, oy = kPanelY;  // the scale's origin, window units
  RectF vp;              // viewport, window units
  float scroll = 0, target = 0;  // current and wanted offset (window units, smoothed by the timer)
  float bottom = 0;      // end of the content, page units (set by the page)
  float dy = 0;          // a vertical shift of what is added from now on, page units (the page also translates its drawing by it)
  float maxScroll = 0;
  Page page = Page::Count;  // the page the scroll belongs to
  int lastFocus = -1;
  bool mouseFocus = false;  // the focus moved with the mouse: the view does not chase it
} vw;
// What Generate still has to make (hd_estimate.h), refreshed when the textures folder or the scale changes.
struct HdEst {
  bool valid = false, known = false;
  std::uint64_t key = 0, pixels = 0;  // pixels: the input pixels still to make
  std::wstring verdict;               // gpu-verdict.ini
} hdEst;
// What "Retry Low-Quality Textures" would redo (hd_quality.h: <replace>\.quality), a cheap directory scan cached until the page opens or a job ends.
struct HdRetry {
  bool valid = false, hasRecord = false;
  std::uint32_t retryable = 0;
  std::uint32_t total = 0, builtinMade = 0;  // replacements found; of them, made without the upscaler
  std::uint32_t oldLogos = 0;  // game logos that are not the 4x ones yet (logo_state.h)
  std::uint32_t quarantined = 0;  // entries in <data root>\quarantine.txt (replacements the game could not use)
} hdRetry;

// ---------------------------------------------------------------------------------------------- drawing helpers ----
// The look comes from hp2_style (shared with the in-game menu): the game's own front-end style.
using hp2style::Align;
namespace st = hp2style;
using hp2style::pal;  // the live palette (the theme in force writes it)

// ------------------------------------------------------------------------------------------------------ focus echo ----
// The original front end does not zoom the highlighted option: it turns orange at once and a red copy of the lettering, a little
// wider and taller, fades out behind it (260 ms, ease-out cubic; solid red letters, no outline). The real lettering is always drawn on top at its own size, so
// it stays sharp and nothing moves. Activating (Enter, A, click) also flashes the band lighter (110 ms) and starts the echo
// again. Each widget has its own state keyed by its id and advanced while painting (dt clamped to 0.1 s), so the keyboard, the
// controller and the mouse behave the same way.
constexpr float kEchoTime = 0.26f;
constexpr float kFlashTime = 0.11f;
constexpr double kPi = 3.14159265358979323846;
struct Fx {
  float echoAge = 100, pressAge = 100;  // seconds since the echo / the press flash started (100: not running)
  unsigned frame = 0;                   // the interface frame that last drew it
  bool focused = false;
};
struct FxState {
  std::map<int, Fx> items;
  unsigned frame = 0;  // interface frames (PaintUi)
  double last = 0;     // Clock() of the previous frame
  float dt = 0;        // seconds since the previous frame, 0..0.1
  bool still = false;  // the self-test pictures: no echo, no flash
} fx;

// The effects the theme in force runs: the red echo (Game UI looks only) and the press flash (every look); Reduce animations and effects runs none.
bool EchoOn() { return !fx.still && !g.perf && g.theme.echo; }
bool FlashOn() { return !fx.still && !g.perf; }
// A colour with another alpha.
Color Ca(ARGB c, int a) { return Color(static_cast<BYTE>(std::clamp(a, 0, 255)), static_cast<BYTE>(c >> 16), static_cast<BYTE>(c >> 8), static_cast<BYTE>(c)); }

// Once per interface frame.
void FxBegin() {
  ++fx.frame;
  const double now = Clock();
  fx.dt = fx.last == 0.0 ? 0.0f : static_cast<float>(std::clamp(now - fx.last, 0.0, 0.1));
  fx.last = now;
}

// The widget was activated: the band flashes and the echo starts again.
void PressFx(int id) {
  Fx& it = fx.items[id];
  it.pressAge = 0;
  it.echoAge = 0;
}

// The press flash of widget `id` in this frame, 0..1 (out and back).
float FxFlash(int id) {
  if (!FlashOn()) return 0.0f;
  const auto it = fx.items.find(id);
  if (it == fx.items.end() || it->second.pressAge >= kFlashTime) return 0.0f;
  return static_cast<float>(std::sin(kPi * static_cast<double>(it->second.pressAge / kFlashTime)));
}

// An echo or a flash drawn in the last interface frame is still running (WM_TIMER asks for frames).
bool FxBusy() {
  for (const auto& [id, it] : fx.items)
    if (it.frame == fx.frame && ((EchoOn() && it.echoAge < kEchoTime) || it.pressAge < kFlashTime)) return true;
  return false;
}

// Advances the state of widget `id` (f: it has the focus) once per frame; returns it, or nullptr when it has nothing running.
Fx* FxStep(int id, bool f) {
  auto it = fx.items.find(id);
  if (it == fx.items.end()) {
    if (!f) return nullptr;
    it = fx.items.emplace(id, Fx{}).first;
  }
  Fx& x = it->second;
  const bool wasFocused = x.focused && x.frame + 1 >= fx.frame;  // (not drawn in the last frame: another page)
  if (x.frame != fx.frame) {
    if (x.frame != 0 || x.echoAge < 100) {
      x.echoAge += fx.dt;
      x.pressAge += fx.dt;
    }
    x.frame = fx.frame;
  }
  if (f && !wasFocused) x.echoAge = 0;  // the focus arrived: orange now, the echo starts
  x.focused = f;
  if (!f && x.echoAge >= kEchoTime && x.pressAge >= kFlashTime) {
    fx.items.erase(it);
    return nullptr;
  }
  return &x;
}

// The outline of menu lettering laid out as st::Outlined lays it (the same layout flags as hp2style's Format(a, false)).
void TextPath(GraphicsPath& path, const std::wstring& s, const RectF& r, float size, Align a, float lean, FontFamily* family) {
  StringFormat fmt(StringFormat::GenericTypographic());
  fmt.SetAlignment(a == Align::Left ? StringAlignmentNear : a == Align::Center ? StringAlignmentCenter : StringAlignmentFar);
  fmt.SetLineAlignment(StringAlignmentCenter);
  fmt.SetFormatFlags(StringFormatFlagsNoWrap | StringFormatFlagsMeasureTrailingSpaces);
  fmt.SetTrimming(StringTrimmingEllipsisCharacter);
  path.AddString(T(s.c_str()), -1, family, FontStyleBold, size, r, &fmt);
  if (lean != 0.0f) {
    const float cy = r.Y + r.Height / 2;
    Matrix m(1, 0, -lean, 1, lean * cy, 0);
    path.Transform(&m);
  }
}

// Menu lettering (st::Outlined, item family, bold): the real text at its own size, over the red echo of a focus that just arrived
// (see above). The echo is a copy scaled about the ink's centre, clipped to the text's row band.
void MenuText(Graphics& gr, int id, const std::wstring& s, RectF r, float size, bool f, ARGB fill, Align a = Align::Left,
              float lean = 0.0f) {
  FontFamily* family = id == kPlay ? st::HeaderFamily() : st::ItemFamily();  // (Bahnschrift for the Play button, the row face for the rest)
  const Fx* x = !FlashOn() || s.empty() ? nullptr : FxStep(id, f);
  if (x && EchoOn() && x->echoAge < kEchoTime) {
    const float u = x->echoAge / kEchoTime, e = 1.0f - (1.0f - u) * (1.0f - u) * (1.0f - u);
    const float fade = u < 0.4f ? 1.0f : 1.0f - (u - 0.4f) / 0.6f;
    const BYTE alpha = static_cast<BYTE>(std::clamp(0.85f * fade, 0.0f, 1.0f) * 255.0f);
    GraphicsPath path(FillModeWinding);
    TextPath(path, s, r, size, a, lean, family);
    RectF ink;
    path.GetBounds(&ink);
    const float cx = ink.X + ink.Width / 2, cy = ink.Y + ink.Height / 2;
    const GraphicsState saved = gr.Save();
    gr.SetClip(RectF(r.X - 40, r.Y, r.Width + 80, r.Height), CombineModeIntersect);
    gr.TranslateTransform(cx, cy);
    gr.ScaleTransform(1.0f + 0.38f * e, 1.0f + 0.12f * e);
    gr.TranslateTransform(-cx, -cy);
    SolidBrush brush(Ca(pal.echo, alpha));  // solid red letterforms, no outline: they stick out past the real lettering
    gr.FillPath(&brush, &path);
    gr.Restore(saved);
  }
  st::Outlined(gr, s, r, family, FontStyleBold, size, fill, a, lean);
}

// st::Item with the focus echo: grey, or orange when focused.
void MenuItem(Graphics& gr, int id, const std::wstring& s, RectF r, float size, bool f, Align a = Align::Left) {
  MenuText(gr, id, s, r, size, f, f ? pal.orange : pal.text, a);
}

// A row's band (st::Row) with the press flash on top: orange turns light gold and back.
void FxRow(Graphics& gr, int id, RectF r, bool f) {
  st::Row(gr, r, f);
  const float k = FxFlash(id);
  if (k > 0.0f) {
    SolidBrush b(Ca(pal.flash, static_cast<int>(k * static_cast<float>(pal.flash >> 24))));
    gr.FillRectangle(&b, r);
  }
}

// The project's mark (the window icon): orange chevrons.
void Chevrons(Graphics& gr, float x, float y, float h, ARGB c, int count, float alphaStep) {
  const float w = h * 0.42f, t = h * 0.22f;
  for (int i = 0; i < count; ++i) {
    const float ox = x + i * (w + t * 0.35f);
    const BYTE a = static_cast<BYTE>(std::max(0.0f, ((c >> 24) & 0xFF) * (1.0f - alphaStep * static_cast<float>(i))));
    SolidBrush b(Color(a, static_cast<BYTE>(c >> 16), static_cast<BYTE>(c >> 8), static_cast<BYTE>(c)));
    const PointF p[6] = {{ox, y}, {ox + w, y + h / 2}, {ox, y + h}, {ox + t, y + h}, {ox + w + t, y + h / 2}, {ox + t, y}};
    gr.FillPolygon(&b, p, 6);
  }
}

// A control: registered for input, drawn by the caller with its state.
bool Add(int id, RectF r, int row, int c, bool option = false, RectF value = RectF(), float listMinX = 0) {
  if (g.prompt && (id < kPromptOn || id > kOldBring) && (id < kFbSystem || id > kFbClose)) return false;  // (the first-start prompt takes every input)
  RectF clip;
  if (vw.active) {  // a scrolled page: page units -> window units (scale about the origin, then the scroll)
    const auto tr = [](const RectF& a) {
      return RectF(vw.ox + (a.X - vw.ox) * vw.s, vw.oy + (a.Y + vw.dy - vw.oy) * vw.s - vw.scroll, a.Width * vw.s, a.Height * vw.s);
    };
    r = tr(r);
    if (value.Width > 0) value = tr(value);
    if (listMinX > 0) listMinX = vw.ox + (listMinX - vw.ox) * vw.s;
    clip = vw.vp;
  }
  g.widgets.push_back({id, r, row, c, option, clip, value, listMinX});
  return g.focus == id;
}

// A button in the game's menu style: a band with the label, orange and underlined when it has the focus.
// Visual weight: Primary = the page's one main action (accent fill), Secondary = everything else, Danger = destructive (red outline).
// The colours come from the theme (ui::ButtonColors); Reduce animations and effects makes them opaque and none of this animates.
enum class Weight { Primary, Secondary, Danger };
void WeightBand(Graphics& gr, const RectF& band, Weight w, bool focused) {
  if (focused || w == Weight::Secondary) return;
  SolidBrush fill(Color(w == Weight::Primary ? g.theme.btn.primaryFill : g.theme.btn.dangerFill));
  gr.FillRectangle(&fill, band);
}
RectF ToRectF(const hp2layout::Rect& r) { return RectF(r.x, r.y, r.w, r.h); }
void Button(Graphics& gr, int id, RectF r, const std::wstring& label, int row, int c, float size = 22, bool enabled = true,
            Align a = Align::Center, Weight weight = Weight::Secondary) {
  const bool f = enabled && Add(id, r, row, c);  // a disabled button takes no focus
  // Hover / focus: the band grows by up to 2 px in 120 ms (the text is never scaled, so it stays sharp); Reduce animations and effects: no zoom.
  float zoom = 0.0f;
  if (f && EchoOn()) {
    const auto it = fx.items.find(id);
    const float u = it == fx.items.end() ? 1.0f : std::min(1.0f, it->second.echoAge / 0.12f);
    zoom = 1.0f - (1.0f - u) * (1.0f - u);
  }
  const RectF band(r.X - 2.0f * zoom, r.Y - 1.0f * zoom, r.Width + 4.0f * zoom, r.Height + 2.0f * zoom);
  FxRow(gr, id, band, f);
  if (enabled) WeightBand(gr, band, weight, f);
  {  // a clean 1 px border: steel at rest (accent for Primary, red for Danger), orange on hover / focus, light gold while pressed, grey when disabled
    const ui::ButtonColors& bt = g.theme.btn;
    const ARGB rest = weight == Weight::Primary ? bt.primaryEdge : weight == Weight::Danger ? bt.dangerEdge : bt.secondaryEdge;
    const ARGB bc = !enabled ? Ca(pal.faint, 70).GetValue() : FxFlash(id) > 0.0f ? pal.orangeHi : f ? pal.orange : rest;
    Pen border(Color(bc), 1.0f);
    gr.DrawRectangle(&border, band.X + 0.5f, band.Y + 0.5f, band.Width - 1.0f, band.Height - 1.0f);
  }
  const RectF t(r.X + 16, r.Y, r.Width - 32, r.Height);
  const st::FitResult fit = st::FitOutlined(gr, label, t.Width, size);  // (every language fits its button: shrink to 78 %, then "...")
  if (enabled) MenuText(gr, id, fit.text, t, fit.size, f, f ? pal.orange : weight == Weight::Primary ? g.theme.btn.primaryText : pal.text, a);
  else st::Outlined(gr, fit.text, t, st::ItemFamily(), FontStyleBold, fit.size, pal.faint, a, 0.0f, 0.0f);
}

// A small orange heading (like the game's section labels).
void Section(Graphics& gr, const std::wstring& s, float x, float y, float w) {
  st::Outlined(gr, s, RectF(x, y, w, 24), st::HeaderFamily(), FontStyleBold, 18, pal.orange, Align::Left, 0.1f, 2.0f);
  Pen rule(Ca(pal.orange, 110), 1.0f);  // a thin amber rule under the heading groups what follows
  gr.DrawLine(&rule, x, y + 25.5f, x + w, y + 25.5f);
}
// Running text.
void Body(Graphics& gr, const std::wstring& s, RectF r, ARGB c = pal.text, float size = 16, bool wrap = true) {
  st::Plain(gr, s, r, size, c, Align::Left, wrap);
}

// ----------------------------------------------------------------------------------------------------- state ----
bool JobIs(Job j) { return g.job.running && g.job.job == j; }
void CloseDrop() {
  g.drop.id = -1;
  g.drop.closing = false;
  g.drop.dd.Close();
}
// The theme and Reduce animations and effects from the launcher.ini choices: resolved, written into the live palette and look, every cache of the
// old look dropped.
void ApplyTheme() {
  g.perf = g.cfg.performance == 1;
  g.theme = ui::Resolve(static_cast<ui::ThemeKind>(std::clamp(g.cfg.theme, 0, ui::kThemeCount - 1)),
                        static_cast<ui::SystemMode>(std::clamp(g.cfg.systemMode, 0, ui::kModeCount - 1)), g.env, g.perf);
  if (g.cfg.layout == 0 && g.theme.look.radius < 5) g.theme.look.radius = 5;  // (New: slightly rounded corners)
  ui::Apply(g.theme);
  g.bg.reset();  // (the background is drawn once per look and size)
  fx.items.clear();
  g.dirty = true;
}
void SetPerformance(bool on) {
  g.cfg.performance = on ? 1 : 0;
  SaveConfig(g.paths, g.cfg);
  ApplyTheme();
}
// Interface Scale in percent (a step of 75..150): saved, the pages are laid out again at once.
void SetUiScale(int pct) {
  g.cfg.uiScale = uiscale::Clamp(pct);
  vw.scroll = vw.target = vw.maxScroll = 0;
  SaveConfig(g.paths, g.cfg);
  g.bg.reset();
  g.dirty = true;
}
void Toast(std::wstring s) {
  g.toast = std::move(s);
  g.toastAt = Clock();
  g.dirty = true;
}
// The internal resolution choices, each with the exact size it renders at: the PS2's 640x448 frame times the scale (computed, never typed).
const wchar_t* const kQualityNames[] = {L"Original", L"Performance", L"Balanced", L"Quality", L"Ultra", L"Maximum", L"Extreme"};
constexpr int kBaseW = 640, kBaseH = 448;
static_assert(std::size(kQualityNames) == static_cast<std::size_t>(gpuscale::kScaleCount), "a name for every internal resolution");
std::wstring ResolutionText(int scale) { return std::to_wstring(kBaseW * scale) + L"×" + std::to_wstring(kBaseH * scale); }
// "Maximum — 8x (5120×3584)". full adds what the size is known for: "· PS2 native" at 1x, "· 4K+" at the first size of 4K or more.
// "Light" of the Appearance theme (light/dark). The plain row "Light" is the scanlines intensity (Suave, ...), so the theme has its own key.
std::wstring ThemeLight() { return i18n::Get() == i18n::kEnglish ? std::wstring(L"Light") : std::wstring(T(L"Light (theme)")); }
// The number "Automatic" stands for on this screen and PC, as "4x" (auto_scale.h).
std::wstring AutomaticNumber() {
  ui::Settings s = g.set;
  s.resolution = autoscale::kIndex;
  return std::to_wstring(ui::ResolutionScale(s)) + L"x";
}
std::wstring QualityLabel(int i, bool full) {
  if (i == autoscale::kIndex) return F(L"Automatic ({0})", {AutomaticNumber()});
  i = std::clamp(i, 0, gpuscale::kScaleCount - 1);
  const int s = gpuscale::kScales[i];
  std::wstring note;
  if (full) {
    if (s == 1) note = std::wstring(L" · ") + T(L"PS2 native");
    else if (kBaseW * s >= 3840 && kBaseW * gpuscale::kScales[i - 1] < 3840) note = std::wstring(L" · ") + T(L"4K+");
  }
  return std::wstring(kQualityNames[i]) + L" — " + std::to_wstring(s) + L"x (" + ResolutionText(s) + note + L")";
}
const wchar_t* const kPresetNames[] = {L"Minimum", L"Low", L"Medium", L"High", L"Ultra", L"Custom"};  // the last: the options match none
constexpr int kPresetCustom = hw::kPresetCount;
// Why the recommendation is what it is: the screen, or the part of this PC that limits it.
std::wstring Reason(const std::wstring& preset) {
  using hw::Limit;
  const hw::HwProfile& p = g.profile;
  const std::wstring card = gpuadapter::ShortName(g.gpuName);  // the card that was rated, by name when it is short enough
  switch (g.rec.limit) {
    case Limit::FeatureLevel:
      return card.empty() ? F(L"{0}: your graphics card is below Direct3D 11", {preset}) : F(L"{0}: {1} is below Direct3D 11", {preset, card});
    case Limit::Gpu: {
      const std::wstring mb = std::to_wstring(p.vramDedicated >> 20);
      return card.empty() ? F(L"{0}: your graphics card has {1} MB of video memory", {preset, mb}) : F(L"{0}: {1} has {2} MB of video memory", {preset, card, mb});
    }
    case Limit::Cpu: return F(L"{0}: your processor has {1} cores", {preset, std::to_wstring(p.physicalCores)});
    case Limit::Ram: return F(L"{0}: your PC has {1} GB of memory", {preset, std::to_wstring((p.ramBytes + (hw::kGiB / 2)) >> 30)});
    default: return F(L"{0} for your {1} × {2} screen", {preset, std::to_wstring(g.screenW), std::to_wstring(g.screenH)});
  }
}
// The picture quality row's recommendation (the preset's internal resolution).
std::wstring Recommendation() { return Reason(QualityLabel(g.recommended, false)); }
// The performance preset row's recommendation.
std::wstring PresetRecommendation() { return Reason(T(kPresetNames[static_cast<int>(g.rec.preset)])); }

// hp2native.ini reads that happen while painting are answered from memory (no disk I/O in WM_PAINT or on a mouse move). The cache is
// emptied by every write the launcher makes (IniPut, IniDirty after ui::Save / the profile) and when the window is activated or a job
// ends (the game's F1 menu may have changed the file meanwhile).
std::map<std::wstring, int> g_iniInts;
void IniDirty() { g_iniInts.clear(); }
int IniInt(const wchar_t* section, const wchar_t* key, int fallback) {
  const std::wstring k = std::wstring(section) + L"|" + key + L"|" + std::to_wstring(fallback);
  const auto it = g_iniInts.find(k);
  if (it != g_iniInts.end()) return it->second;
  const int v = static_cast<int>(GetPrivateProfileIntW(section, key, fallback, g.ini.c_str()));
  g_iniInts.emplace(k, v);
  return v;
}
BOOL IniPut(const wchar_t* section, const wchar_t* key, const wchar_t* value, const wchar_t* file) {
  IniDirty();
  return WritePrivateProfileStringW(section, key, value, file);
}
int TexturesInt(const wchar_t* key, int fallback) { return IniInt(L"textures", key, fallback); }

// ---- the two profiles (profile.h) and the speed units ----
bool Ps2On() { return g.cfg.profile == 1; }
// What a PS2-profile row looks like: the setting is fixed by the profile (greyed; the explanation says why).
bool RowLocked(int setting) { return Ps2On() && (setting == -3 || (setting >= 0 && profiles::Controlled(ui::Setting(setting).field))); }
profiles::Values LiveValues() {
  profiles::Values v;
  v.set = g.set;
  v.hdTextures = TexturesInt(L"replace", 1) != 0 ? 1 : 0;
  v.textSharp = GetPrivateProfileIntW(L"graphics", L"text_sharp", 1, g.ini.c_str()) != 0 ? 1 : 0;
  return v;
}
// Writes the values in force to hp2native.ini (only when its bytes change) and keeps the launcher's copy in step.
void PutLive(const profiles::Values& v) {
  g.set = v.set;
  WriteLiveValues(v);
  IniDirty();
}
// At the launcher's start and before every game start: the PlayStation 2 Native Edition profile is written into hp2native.ini over
// whatever the in-game menu changed; Enhanced leaves the file as the player has it.
void EnforceProfile() {
  if (!Ps2On()) return;
  const profiles::Values live = LiveValues();
  const profiles::Values ps2 = profiles::With(live, profiles::Ps2(live));
  StoreProfile(g.paths, profiles::Kind::Ps2, ps2);
  PutLive(ps2);
}
void SetProfile(profiles::Kind to) {
  const bool toPs2 = to == profiles::Kind::Ps2;
  if (toPs2 == Ps2On()) return;
  profiles::Values live = LiveValues();
  if (toPs2) {
    StoreProfile(g.paths, profiles::Kind::Enhanced, live);  // the player's settings are kept as they are
    live = profiles::With(live, profiles::Ps2(live));
    StoreProfile(g.paths, profiles::Kind::Ps2, live);
  } else {
    profiles::Values saved;
    if (ReadStoredProfile(g.paths, profiles::Kind::Enhanced, saved)) live = profiles::With(live, saved);
  }
  g.cfg.profile = toPs2 ? 1 : 0;
  PutLive(live);
  SaveConfig(g.paths, g.cfg);
  g.dirty = true;
  Toast(toPs2 ? L"PlayStation 2 Native Edition: the game as the console showed it. Your own settings are kept." : L"Enhanced: your own settings are back.");
}
const wchar_t* const kSpeedNames[] = {L"Auto (system region)", L"KPH", L"MPH"};
const wchar_t* const kTransitionNames[] = {L"Game", L"Slide", L"Fade Rise", L"Wipe", L"Off"};  // (pagetrans::Style order)
void ReadSpeedUnits() {
  wchar_t v[16] = {};
  GetPrivateProfileStringW(L"game", L"speed_units", L"auto", v, 16, g.ini.c_str());
  g.speedUnits = static_cast<int>(units::ParseSpeedUnits(std::wstring(v)));
}
void WriteSpeedUnits() {
  IniPut(L"game", L"speed_units", units::IniName(static_cast<units::SpeedUnits>(std::clamp(g.speedUnits, 0, 2))), g.ini.c_str());
}

// ---- Scale and memory (ADR 0025): the HD texture scale, the video memory the pack may take, the RAM caches ----
// The same rules as the game (hw_budget.h) decide what this PC allows; an unknown GPU or RAM gates nothing.
int MemoryInt(const wchar_t* key) { return IniInt(L"memory", key, 0); }
int DrawScaleChosen() { return ui::ResolutionScale(g.set); }
bool IntegratedGpu() { return g.vramBytes < hw::kGiB; }
std::uint64_t VramAuto() { return hw::ResolveHdBudget(0, g.vramBytes, g.vramShared, IntegratedGpu(), DrawScaleChosen()); }
std::uint64_t VramMax() {
  return g.vramBytes ? std::max(VramAuto(), hw::HdVramMax(g.vramBytes, g.vramShared, IntegratedGpu(), DrawScaleChosen())) : 4 * hw::kGiB;
}
std::uint64_t RamAuto() { return hw::RamCacheBudgets(g.profile.ramBytes).texCache; }
std::uint64_t RamMax() { return std::max(RamAuto(), g.profile.ramBytes ? g.profile.ramBytes / 8 : 512 * hw::kMiB); }
bool VramChoiceOk(int mb) { return mb == 0 || static_cast<std::uint64_t>(mb) * hw::kMiB <= VramMax(); }
bool RamChoiceOk(int mb) { return mb == 0 || static_cast<std::uint64_t>(mb) * hw::kMiB <= RamMax(); }
// A preset's memory choice: -1 is the largest one this PC allows.
int PresetVramMb(const hw::PresetValues& v) { return v.hdVramMb >= 0 ? v.hdVramMb : hw::LargestChoice(hw::kVramChoicesMb, static_cast<int>(std::size(hw::kVramChoicesMb)),VramMax()); }
int PresetRamMb(const hw::PresetValues& v) { return v.ramCacheMb >= 0 ? v.ramCacheMb : hw::LargestChoice(hw::kRamChoicesMb, static_cast<int>(std::size(hw::kRamChoicesMb)),RamMax()); }
// Why the 8x HD scale cannot be chosen on this PC (the same gate as Extreme: video memory), or nullptr.
constexpr std::uint64_t kHd8Vram = 6ull << 30, kHd8Disk = 20ull << 30;
const wchar_t* Hd8Lock() {
  if (g.vramBytes && g.vramBytes < kHd8Vram) return L"needs 6 GB video memory";
  if (g.profile.featureLevel && g.profile.featureLevel < 110) return L"needs Direct3D 11";
  if (g.freeDisk && g.freeDisk < kHd8Disk) return L"needs 20 GB free disk";
  return nullptr;
}
// The HD scale the next Make HD Textures uses ([textures] hd_scale: 2, 4 or 8; 8 only where this PC allows it).
int HdScaleSetting() {
  const int v = TexturesInt(L"hd_scale", 4);
  return v == 2 ? 2 : v == 8 && !Hd8Lock() ? 8 : 4;
}
// 1x / Off in the Textures page and the F1 menu (hd_option.h): [textures] replace = 0. The pack on disk is never touched by it.
int HdOption() { return hdopt::FromIni(TexturesInt(L"replace", 1) != 0, HdScaleSetting()); }
bool HdOriginal() { return !hdopt::Enabled(HdOption()); }
// The scale of the HD textures in the textures folder: what the last Generate made (generated.ini), else the prepared cache's
// (a pack made by hand or by an older version); 0 with none.
int PackScale() {
  if (g.hd.generated) return g.hd.scale;
  if (g.texCache.exists && g.texCache.MainScale()) return g.texCache.MainScale();
  return 0;
}
// The scale setting differs from what was generated: Generate Again at Nx (the files are made again, ADR 0026).
bool ScaleChanged() { return g.hd.generated && HdScaleSetting() != g.hd.scale; }
// The upscaling method ([textures] hd_upscaler): the one that is chosen, the one a run really uses (Balanced / Nomos need the Nomos
// model and Real-ESRGAN), and whether the folder was made with another one (then Generate Again redoes only what differs).
upscalers::Setting UpscalerSetting() {
  upscalers::Setting st;
  st.target = upscalers::TargetFromIndex(g.cfg.upscaleTarget);
  st.all = upscalers::Known(g.cfg.upscalerAll);
  st.ui = upscalers::Known(g.cfg.upscalerUi);
  st.world = upscalers::Known(g.cfg.upscalerWorld);
  return st;
}
upscalers::Pair UpscalerChosen() {
  const upscalers::Setting st = UpscalerSetting();
  return upscalers::EffectivePair(st.target, st.all, st.ui, st.world);
}
upscalers::Pair UpscalerEffective() { return upscalers::Demote(UpscalerChosen(), !g.esrgan.empty(), g.nomos); }
bool MethodChanged() {
  return g.hd.generated && upscalers::ChangedMask(UpscalerEffective(), upscalers::RecordedTokens(g.hd.upscaler, g.hd.uiToken, g.hd.worldToken)) != 0;
}
// ---- Upscaler manager (ADR 0037 B): the target, the registry entries, their state and tags (the English strings are the i18n keys) ----
const wchar_t* TargetLabel(upscalers::Target t) {
  switch (t) {
    case upscalers::Target::Off: return L"Off";
    case upscalers::Target::UiOnly: return L"UI only";
    case upscalers::Target::WorldOnly: return L"World only";
    case upscalers::Target::Custom: return L"Custom";
    default: return L"All (UI + World)";
  }
}
const wchar_t* UpscalerName(std::string_view id) {
  if (id == upscalers::kBuiltin) return L"Built-in filter";
  if (id == upscalers::kNomos) return L"Nomos8kSC 4x";
  if (id == upscalers::kAuto) return L"Auto (by texture)";
  return L"Real-ESRGAN x4plus";
}
upscalers::InstallState UpscalerState(std::string_view id) { return ProbeUpscaler(g.paths, g.cfg, id); }
const wchar_t* StateChip(upscalers::InstallState s) { return upscalers::StateChipText(s); }
// The specialty tag shown for `u` in a slot (0 all, 1 UI, 2 World): the tag of the side the upscaler is good at.
const wchar_t* SpecialtyTag(const upscalers::Upscaler& u, int slot) {
  const std::string_view sp = u.specialty;
  if (sp == "soft") return L"Fast, softer";
  if (sp == "ui") return L"Crisp 2D UI & Fonts";
  if (sp == "world") return L"3D World & Car Details";
  return slot == 1 ? L"Crisp 2D UI & Fonts" : slot == 2 ? L"3D World & Car Details" : L"All-round";
}
// The upscalers a slot offers, those that suit it first (the others follow: the registry order inside each part).
std::vector<int> SlotOrder(int slot) {
  std::vector<int> fit, rest;
  for (int i = 0; i < upscalers::kCount; ++i) {
    const std::string_view sp = upscalers::kRegistry[i].specialty;
    const bool suits = slot == 0 || sp == "general" || (slot == 1 && sp == "ui") || (slot == 2 && sp == "world");
    (suits ? fit : rest).push_back(i);
  }
  fit.insert(fit.end(), rest.begin(), rest.end());
  return fit;
}
std::string& SlotId(int slot) { return slot == 1 ? g.cfg.upscalerUi : slot == 2 ? g.cfg.upscalerWorld : g.cfg.upscalerAll; }
// The part of a chosen upscaler that has to be fetched (auto: the first of the two it needs that is not usable); "" = nothing to do.
std::string UpscalerToFetch(std::string_view id) {
  if (id == upscalers::kAuto) {
    if (!upscalers::Usable(UpscalerState(upscalers::kX4plus))) return upscalers::kX4plus;
    if (!upscalers::Usable(UpscalerState(upscalers::kNomos))) return upscalers::kNomos;
    return std::string();
  }
  const upscalers::InstallState st = UpscalerState(id);
  if (st == upscalers::InstallState::Builtin || st == upscalers::InstallState::Installed || st == upscalers::InstallState::Legacy) return std::string();
  if (st == upscalers::InstallState::MissingRuntime) return upscalers::kX4plus;
  return std::string(id);
}
std::wstring VramText(int mb) { return mb ? FormatBytes(static_cast<std::uint64_t>(mb) << 20) : F(L"Auto ({0})", {FormatBytes(VramAuto())}); }
std::wstring RamText(int mb) { return mb ? FormatBytes(static_cast<std::uint64_t>(mb) << 20) : F(L"Auto ({0})", {FormatBytes(RamAuto())}); }
// The preset the options in force match, or kPresetCustom.
int CurrentPreset() {
  const bool pack = TexturesInt(L"replace", 1) != 0;
  const int skip = TexturesInt(L"mip_skip", 0);
  for (int p = 0; p < hw::kPresetCount; ++p) {
    const hw::PresetValues v = hw::PresetFor(static_cast<hw::Preset>(p), g.screenH);
    const bool sameResolution = g.set.resolution == v.resolution || (g.set.resolution == autoscale::kIndex && p == static_cast<int>(g.rec.preset));
    if (sameResolution && g.set.frameRate == v.frameRate && g.set.antialias == v.antialias && g.set.aniso == v.aniso &&
        g.set.sharpen == v.sharpen && pack == v.pack && (!v.pack || skip == v.mipSkip) && MemoryInt(L"hd_vram_mb") == PresetVramMb(v) &&
        MemoryInt(L"ram_cache_mb") == PresetRamMb(v))
      return p;
  }
  return kPresetCustom;
}
// Writes a preset's options (the in-game menu's settings and the texture pack keys of hp2native.ini).
void ApplyPreset(hw::Preset preset) {
  const hw::PresetValues v = hw::PresetFor(preset, g.screenH);
  g.set.resolution = v.resolution;
  g.set.frameRate = v.frameRate;
  g.set.antialias = v.antialias;
  g.set.aniso = v.aniso;
  g.set.sharpen = v.sharpen;
  ui::Save(g.set); IniDirty();
  IniPut(L"textures", L"replace", v.pack ? L"1" : L"0", g.ini.c_str());
  IniPut(L"textures", L"mip_skip", std::to_wstring(v.mipSkip).c_str(), g.ini.c_str());
  IniPut(L"memory", L"hd_vram_mb", std::to_wstring(PresetVramMb(v)).c_str(), g.ini.c_str());
  IniPut(L"memory", L"ram_cache_mb", std::to_wstring(PresetRamMb(v)).c_str(), g.ini.c_str());
}
// The recommendation from what was read of this PC; the picture quality row's diamond follows its resolution.
void UpdateRecommendation() {
  g.profile.screenH = g.screenH;
  g.rec = hw::Recommend(g.profile);
  g.recommended = hw::PresetFor(g.rec.preset, g.screenH).resolution;
}
// Automatic internal resolution is the default of a fresh install only (oobe::IsFreshInstall). Anybody else keeps what they have.
bool FreshInstall() { return oobe::IsFreshInstall(g.firstSettings, g.cfg.oobe); }
void DefaultToAutomatic() {
  if (!FreshInstall()) return;
  g.set.resolution = autoscale::kIndex;
  ui::Save(g.set); IniDirty();
}
// A new installation or "Reset": the recommended picture quality. A PC whose screen alone sets the preset keeps the defaults
// (only the resolution follows the screen, as before presets existed); a PC limited by its hardware gets the whole preset.
void ApplyRecommended() {
  if (g.rec.limit != hw::Limit::Screen) {
    ApplyPreset(g.rec.preset);
    DefaultToAutomatic();
    return;
  }
  g.set.resolution = g.recommended;
  ui::Save(g.set); IniDirty();
  IniPut(L"textures", L"replace", L"1", g.ini.c_str());
  IniPut(L"textures", L"mip_skip", L"0", g.ini.c_str());
  IniPut(L"memory", L"hd_vram_mb", L"0", g.ini.c_str());
  IniPut(L"memory", L"ram_cache_mb", L"0", g.ini.c_str());
  DefaultToAutomatic();
}

// "Extreme (16x)" needs about 4 GiB of video memory for a race (ADR 0020): under 6 GiB it cannot be chosen here.
constexpr std::uint64_t kExtremeVram = 6ull << 30;
constexpr int kExtreme = 6;  // its index in kQuality
bool ExtremeLocked() { return g.vramBytes && g.vramBytes < kExtremeVram; }
// An integer of the environment (tests and screenshots pretend to be another PC), or `fallback`.
long long EnvInt(const wchar_t* name, long long fallback) {
  wchar_t env[32];
  return GetEnvironmentVariableW(name, env, 32) && env[0] ? _wtoi64(env) : fallback;
}
// The card the game draws on (adapter_pick.h). HP2_LAUNCHER_VRAM_MB overrides it (HP2_LAUNCHER_CORES, HP2_LAUNCHER_RAM_MB and
// HP2_LAUNCHER_FL do the same for the processor, the memory and the feature level).
void ReadVideoMemory() {
  g.vramBytes = 0;
  g.vramShared = 0;
  g.gpuName.clear();
  g.profile = hw::HwProfile{};
  const bool vramEnv = EnvInt(L"HP2_LAUNCHER_VRAM_MB", -1) >= 0;
  gpuadapter::Card card;
  if (!vramEnv && gpuadapter::Read(card)) {
    gpuadapter::Apply(card, g.profile);
    g.vramBytes = card.dedicated;
    g.vramShared = card.shared;
    g.gpuName = card.name;
  }
  if (vramEnv) g.vramBytes = static_cast<std::uint64_t>(EnvInt(L"HP2_LAUNCHER_VRAM_MB", 0)) << 20;
  g.profile.vramDedicated = g.vramBytes;
  g.profile.integrated = g.vramBytes != 0 && g.vramBytes < hw::kGiB;  // (shares the system's memory)
  g.profile.physicalCores = static_cast<unsigned>(EnvInt(L"HP2_LAUNCHER_CORES", hw::PhysicalCores()));
  g.profile.ramBytes = static_cast<std::uint64_t>(EnvInt(L"HP2_LAUNCHER_RAM_MB", static_cast<long long>(hw::InstalledRam() >> 20))) << 20;
  if (const long long fl = EnvInt(L"HP2_LAUNCHER_FL", -1); fl >= 0) g.profile.featureLevel = static_cast<int>(fl);
  ui::SetAutoHardware(g.profile);
  UpdateRecommendation();
}

void ReadScreen() {
  HMONITOR mon = MonitorFromWindow(g.wnd, MONITOR_DEFAULTTOPRIMARY);
  MONITORINFOEXW mi{};
  mi.cbSize = sizeof mi;
  if (GetMonitorInfoW(mon, &mi)) {
    g.screenW = mi.rcMonitor.right - mi.rcMonitor.left;
    g.screenH = mi.rcMonitor.bottom - mi.rcMonitor.top;
    DEVMODEW dm{};  // the monitor's current refresh rate (the OOBE offers 120 FPS only where it can be shown)
    dm.dmSize = sizeof dm;
    if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) g.refreshHz = static_cast<double>(dm.dmDisplayFrequency);
  }
  if (const long long hz = EnvInt(L"HP2_LAUNCHER_REFRESH_HZ", 0); hz > 0) g.refreshHz = static_cast<double>(hz);  // (tests pretend)
  // The guide's table: 1080p 4x, 1440p 6x, 4K 8x (the picture is rendered above the screen's size and averaged); the
  // performance presets lower it for a weak GPU, CPU or little memory (hw_budget.h).
  UpdateRecommendation();
}

void StartThumbs();
// Before a screenshot is deleted or renamed: its cached thumbnail (and the hero cover, if it came from it) goes, and the viewer's copy.
void DropShotCaches(const std::vector<fs::path>& files) {
  std::lock_guard l(g.thumbs.m);
  for (const fs::path& p : files) {
    const std::wstring k = p.wstring();
    g.thumbs.ready.erase(k);
    g.thumbs.failed.erase(k);
    if (g.thumbs.heroPath == k) {
      g.thumbs.hero.reset();
      g.thumbs.heroPath.clear();
      ++g.thumbs.heroVersion;
    }
  }
}
void RefreshLists() {
  g.saves = ListSaves(g.paths);
  g.backups = ListBackups(g.paths);
  g.shotInfo = hp2shots::List(g.paths.data / L"screenshots");  // (newest first, like ListScreenshots)
  g.shots.clear();
  for (const hp2shots::Item& i : g.shotInfo) g.shots.push_back(i.path);
  g.sel.Resize(static_cast<int>(g.shots.size()));
  g.sel.Clear();
  g.shotCur = -1;
  g.armSig.clear();
  {
    std::lock_guard l(g.thumbs.m);  // (a new listing: unreadable ones may be readable now; thumbnails of files that are gone are dropped)
    g.thumbs.failed.clear();
    const std::set<std::wstring> now(g.shots.begin(), g.shots.end());
    for (auto it = g.thumbs.ready.begin(); it != g.thumbs.ready.end();)
      it = now.count(it->first) ? std::next(it) : g.thumbs.ready.erase(it);
  }
  g.shotScroll = std::clamp(g.shotScroll, 0, std::max(0, (static_cast<int>(g.shots.size()) + kShotCols - 1) / kShotCols - kShotRows));
  StartThumbs();
}

void RefreshDisc() { g.disc = QuickCheck(g.cfg.disc); }
void RefreshCaches() { g.cacheBytes = cacheclean::Total(cacheclean::Scan(g.paths.data)); }
void StartMeasure() {
  {
    std::lock_guard gl(g.stor.gate);
    if (g.stor.measuring) {
      g.stor.again = true;  // (the running pass measures once more when it ends)
      return;
    }
    g.stor.measuring = true;
    g.stor.again = false;
  }
  if (g.stor.worker.joinable()) g.stor.worker.join();  // (a finished pass: measuring is cleared as its last act)
  const fs::path root = g.paths.data;
  HWND wnd = g.wnd;
  g.stor.worker = std::thread([root, wnd] {
    for (;;) {
      hp2storage::Report rep = hp2storage::Measure(root);
      const hp2storage::Usage c = hp2storage::MeasureTargets(root, hp2storage::Category::Cache);
      const hp2storage::Usage h = hp2storage::MeasureTargets(root, hp2storage::Category::HdTextures);
      const hp2storage::Usage b = hp2storage::MeasureTargets(root, hp2storage::Category::Branding);
      {
        std::lock_guard l(g.stor.m);
        g.stor.report = std::move(rep);
        g.stor.cacheTargets = c;
        g.stor.hdTargets = h;
        g.stor.brandTargets = b;
        g.stor.have = true;
      }
      if (wnd) PostMessageW(wnd, kStorageMeasured, 0, 0);
      std::lock_guard gl(g.stor.gate);  // check-and-clear in one step: a request made now is either seen here or starts a new pass
      if (!g.stor.again) {
        g.stor.measuring = false;
        return;
      }
      g.stor.again = false;
    }
  });
}
std::string Narrow(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(static_cast<std::size_t>(std::max(n, 0)), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}
std::wstring Widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<std::size_t>(std::max(n, 0)), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

// Free bytes where the HD textures go (HP2_LAUNCHER_DISK_MB: tests pretend).
std::uint64_t FreeForHd() {
  if (const long long mb = EnvInt(L"HP2_LAUNCHER_DISK_MB", -1); mb >= 0) return static_cast<std::uint64_t>(mb) << 20;
  return diskneed::FreeAt(g.paths.textures);
}
diskneed::HdAsk HdAskNow() {
  diskneed::HdAsk a;
  a.inSetup = g.wizard;
  a.playAfter = g.playAfter;
  a.realtimeOnly = g.hd.method == 1;
  a.generated = g.hd.generated;
  a.hasDisc = !g.cfg.disc.empty();
  a.hasTool = !g.paths.texup.empty();
  a.packUsed = !HdOriginal();
  a.jobRunning = g.job.running;
  a.freeBytes = g.hdFree;
  a.scale = HdScaleSetting();
  return a;
}
std::wstring HdNoSpaceText(std::uint64_t need) {
  return F(L"Not enough free space for the HD textures: about {0} GB are needed.", {std::to_wstring(std::max<std::uint64_t>(1, need / diskneed::kGB))});
}

void RefreshTextures() {
  g.esrgan = FindRealesrgan(g.paths, g.cfg);
  g.nomos = NomosInstalled(g.paths);
  g.nomosConverted = g.nomos && hp2models::IsConvertedLocally(hp2models::ModelsDir(g.paths.data), hp2models::kKnownModels[0].id);
  g.hd = ReadHdState(g.paths);
  hdEst.valid = false;
  hdRetry.valid = false;
  g.texCache = texcache::Check(g.paths.textures);
  g.hdFree = FreeForHd();
  if (const long long mb = EnvInt(L"HP2_LAUNCHER_DISK_MB", -1); mb >= 0) {
    g.freeDisk = static_cast<std::uint64_t>(mb) << 20;
  } else {  // free space where the textures folder is (or will be)
    fs::path at = g.paths.textures;
    std::error_code ec;
    while (!at.empty() && !fs::exists(at, ec) && at != at.parent_path()) at = at.parent_path();
    ULARGE_INTEGER avail{};
    g.freeDisk = GetDiskFreeSpaceExW(at.c_str(), &avail, nullptr, nullptr) ? avail.QuadPart : 0;
  }
}

void CheckPackage() {
  g.pkg = Pkg::Checking;
  StartCheckPackage(g.job, g.paths, g.cfg.disc, g.wnd, kJobDone);
}

void Launch() {
  std::wstring error;
  EnforceProfile();
  HANDLE h = static_cast<HANDLE>(StartGame(g.paths, g.cfg.disc, error));
  g.playAfter = false;
  if (!h) {
    g.problem = error;
    g.dirty = true;
    return;
  }
  g.game = h;
  g.gameStarted = Clock();
  g.problem.clear();
  ShowWindow(g.wnd, SW_HIDE);
  // The watcher is detached: it touches no GDI+ object and nothing of g (it may outlive the window and the launcher's teardown,
  // where a post to a destroyed window just fails), and waits on its own copy of the process handle, so GameEnded closing g.game
  // can never leave it waiting on a closed or reused handle.
  HWND wnd = g.wnd;
  HANDLE own = nullptr;
  if (!DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &own, SYNCHRONIZE, FALSE, 0)) own = nullptr;
  std::thread([own, h, wnd] {
    WaitForSingleObject(own ? own : h, INFINITE);  // (no copy: g.game is closed only after this posts)
    if (own) CloseHandle(own);
    PostMessageW(wnd, kGameEnded, 0, 0);
  }).detach();
}

bool HdRetryOffered();  // (defined with the HD Textures page)

// Generate HD Textures (ADR 0026): the button, and automatically after the game is prepared.
// `retryLow`: only the textures the quality record marks as weak (hp2-texup --retry-low-quality). A scale increase uses --upgrade
// (the lower-scale files move to _to_delete\<k>x and are made again); a decrease keeps --force (the folder is made again at the new scale).
void StartGenerate(bool retryLow = false) {
  g.texResult.clear();
  g.prepResult.clear();
  g.makeScale = HdScaleSetting();
  const bool bigger = g.hd.generated && g.makeScale > g.hd.scale;
  const bool offered = retryLow && HdRetryOffered();
  if (!retryLow || offered) {  // the whole pack (less what a stopped run already made at this scale) must fit
    const std::uint64_t present = ScaleChanged() || offered ? 0 : diskneed::BytesIn(g.paths.textures / L"replace");
    std::uint64_t need = diskneed::HdStillNeeded(g.makeScale, present);
    // (the redone textures are written beside the old ones, which move to _to_delete: their share of a pack)
    if (offered && hdRetry.total) need = need * hdRetry.builtinMade / hdRetry.total;
    g.hdFree = FreeForHd();
    if (!diskneed::Fits(g.hdFree, need)) {
      g.playAfterHd = false;
      g.texResult = HdNoSpaceText(need);
      g.texBad = true;
      g.dirty = true;
      return Toast(g.texResult);
    }
  }
  StartHdGenerate(g.job, g.paths, g.cfg.disc, g.esrgan, static_cast<unsigned>(g.makeScale), ScaleChanged() && !bigger && !retryLow, g.wnd, kJobDone, {},
                  g.cfg.esrganGpu == 1, bigger && !retryLow, retryLow);
}

void StartWizard(Step s);
// The HD textures asked for on the setup's last screen: now, or right after the artwork job that is reading the disc.
void StartSetupHd() {
  g.genAfterGame = false;
  RefreshTextures();
  diskneed::HdAsk a = HdAskNow();
  const bool artwork = g.job.running && g.job.job == Job::Branding;
  if (artwork) a.jobRunning = false;
  if (diskneed::OfferHd(a) != diskneed::Hd::Make) return;
  if (artwork) g.genAfterBrand = true;
  else StartGenerate();
}

void Play() {
  if (g.game) return;
  if (g.disc.state != DiscState::Ok && !g.job.running) {  // no disc yet: "Choose your disc"
    StartWizard(Step::Disc);
    return;
  }
  if (g.job.running && g.job.job == Job::HdGenerate && g.pkg == Pkg::Ok) {  // HD textures are being made: asks once, then stops it (it resumes later)
    if (g.armed != kPlay) {
      g.armed = kPlay;
      Toast(L"Stop making HD textures and play? It resumes later. Press Play again to confirm.");
      return;
    }
    g.armed = -1;
    g.playAfterHd = true;
    g.job.cancel = true;
    return;
  }
  if (g.job.running && g.job.job == Job::Branding) {  // a few seconds of artwork: the game starts right after it
    g.playAfter = true;
    return;
  }
  if (g.job.running && g.job.job != Job::CheckPackage) return;
  if (g.pkg == Pkg::Ok) return Launch();
  g.playAfter = true;
  if (g.pkg == Pkg::Checking) return;  // continues when the check ends
  StartPrepare(g.job, g.paths, g.cfg.disc, g.wnd, kJobDone);
  g.dirty = true;
}

// Page transitions (page_transition.h): the old page is drawn once into `oldBmp` when the page changes; while the engine runs the new page is
// drawn into `newBmp` each frame and both are composed clipped to the panel (PtPaint). Nothing runs when idle.
struct PageFx {
  pagetrans::Engine eng;
  std::unique_ptr<Bitmap> oldBmp, newBmp;
  int ox = 0, oy = 0, bw = 0, bh = 0;  // the panel's device rectangle the bitmaps cover
  int forCw = 0, forCh = 0;            // the window size they were made for (a resize cancels the transition)
  bool running = false;                // frames are being asked for (WM_TIMER draws one more after the end: the settled page)
  bool disabled = false;               // --selftest / --screenshot / --clip-audit: the pictures show the settled state
  double freezeMs = -1;                // the preview pictures: hold the transition at this time (>= 0)
} pt;
void PtBegin(Page from, Page to);

void GoPage(Page p, bool toRail) {
  if (p != g.page) PtBegin(g.page, p);  // (before anything of the old page changes)
  g.guide = g.improveAsk = false;
  CloseDrop();
  if (p != g.page) {
    g.page = p;
    vw.scroll = vw.target = vw.maxScroll = 0;
    g.armed = -1;
    g.viewer = -1;
    g.shotScroll = 0;
    if (p == Page::Saves || p == Page::Screenshots || p == Page::Home) RefreshLists();
    if (p == Page::Setup) {
      RefreshDisc();
      RefreshCaches();
      if (hp2groups::IsOpen(g.cfg.groupsOpen, hp2groups::kStorage)) StartMeasure();  // (the Storage group, when it was left open)
    }
    if (p == Page::Textures) RefreshTextures();
  }
  if (NewHome()) toRail = false;  // (no rail there)
  g.focusRail = toRail;
  g.focus = toRail ? kRail + static_cast<int>(p) : -1;
  g.dirty = true;
}

void StartWizard(Step s) {
  g.wizard = true;
  g.step = s;
  g.focus = -1;
  g.focusRail = false;
  g.dirty = true;
}

// ---- the first-run experience (oobe_profile.h): the wizard's Language, Profile, Look (effects) and Summary steps ----
bool OobeDiscValid() { return g.disc.state == DiscState::Ok; }
// The OOBE stage a wizard screen belongs to (the disc screens are all the Disc stage), and back.
oobe::Step OobeStageOf(Step s) {
  switch (s) {
    case Step::Language: return oobe::kLanguage;
    case Step::Profile: return oobe::kProfile;
    case Step::Look: return oobe::kLook;
    case Step::Controls: return oobe::kControls;
    case Step::Summary: return oobe::kSummary;
    default: return oobe::kDisc;
  }
}
Step OobeScreenOf(oobe::Step s) {
  switch (s) {
    case oobe::kLanguage: return Step::Language;
    case oobe::kProfile: return Step::Profile;
    case oobe::kLook: return Step::Look;
    case oobe::kControls: return Step::Controls;
    case oobe::kSummary: return Step::Summary;
    default: return Step::Disc;
  }
}
void SaveControls();  // (the Controls page's save: g.ctl to hp2native.ini, the in-game menu's copy of the layout)
// The Controls step's card in effect: the one picked in this run, else the device's default (a controller found -> Classic, else Keyboard).
oobe::ControlsPreset OobeCtlSel() {
  return g.oobeCtlChosen ? static_cast<oobe::ControlsPreset>(std::clamp(g.oobeCtl, 0, oobe::kControlsPresetCount - 1))
                         : oobe::DefaultControlsPreset(g.controller);
}
// Goes to a stage: the screen, the focus on what is chosen there, and the step remembered ([oobe] step) for a restart.
void OobeGo(oobe::Step s) {
  g.step = OobeScreenOf(s);
  g.drivesAt = -10;  // (the Disc screen looks for drives again)
  g.ctlSlide.Reset();  // (the Controls step opens on its tab without sliding)
  g.focusRail = false;
  g.armed = -1;
  g.dirty = true;
  g.focus = s == oobe::kLanguage ? kOobeLang + std::clamp(g.set.language, 0, i18n::kLangCount - 1)
            : s == oobe::kProfile ? kOobeCard + g.oobeCard
            : s == oobe::kLook    ? (g.perf ? kOobeLookYes : kOobeLookNo)
            : s == oobe::kControls ? kOobeCtl + static_cast<int>(OobeCtlSel())
            : s == oobe::kSummary ? kOobePlay
                                  : -1;
  if (g.cfg.oobe.version != oobe::kOobeVersion || g.cfg.oobe.step != static_cast<int>(s)) {
    g.cfg.oobe.version = oobe::kOobeVersion;
    g.cfg.oobe.step = static_cast<int>(s);
    SaveConfig(g.paths, g.cfg);
  }
}
void StartOobe(oobe::Step at) {
  g.oobeOn = true;
  g.oobeCard = 0;
  g.oobe120 = false;
  g.oobeApplied = false;
  g.oobeCtlChosen = g.oobeCtlCustom = false;
  g.oobeCtl = 0;
  g.wizard = true;
  OobeGo(at);
}
// The chosen language, at once (the whole launcher is drawn again in it) and saved with the game's settings.
void OobeSetLanguage(int lang) {
  g.set.language = std::clamp(lang, 0, i18n::kLangCount - 1);
  i18n::Set(g.set.language);
  ui::Save(g.set);
  IniDirty();
  g.dirty = true;
}
// The chosen quick profile written as the settings it stands for: the preset (resolution, frame rate, effects, texture keys) through
// ApplyPreset, then the card's aspect and V-Sync, and 120 FPS only when it was ticked and the display can show it.
void OobeApplyProfile() {
  const oobe::ProfileCard c = oobe::Select(static_cast<oobe::Profile>(std::clamp(g.oobeCard, 0, oobe::kProfileCount - 1)), g.profile, g.refreshHz);
  ApplyPreset(c.preset);
  g.set.aspect = c.aspect;
  g.set.vsync = c.vsync ? 1 : 0;
  if (g.oobe120 && oobe::Allow120(g.refreshHz)) g.set.frameRate = 2;
  ui::Save(g.set);
  IniDirty();
  if (c.id == oobe::Profile::Recommended) DefaultToAutomatic();  // (the other cards set their own resolution)
  g.oobeApplied = true;
}
// A controls card picked (or the default one confirmed): written as the keys the Controls page saves (same save path), applied at once.
void OobeApplyControls(oobe::ControlsPreset p) {
  oobe::ApplyControlsPreset(g.ctl, p);
  SaveControls();
  g.oobeCtl = static_cast<int>(p);
  g.oobeCtlChosen = true;
  g.oobeCtlCustom = p == oobe::ControlsPreset::Custom;
}
// Done (Play Now, Open the Launcher, Skip): completed for good, the old first-start question never asked afterwards.
// "Custom..." in the Controls step opens the Controls page instead of Home.
void OobeFinish() {
  oobe::Finish(g.cfg.oobe, OobeDiscValid());
  if (g.cfg.performance < 0) g.cfg.performance = 0;  // (not answered in the Effects step: the effects stay)
  SaveConfig(g.paths, g.cfg);
  g.oobeOn = false;
  g.wizard = false;
  g.armed = -1;
  const bool custom = g.oobeCtlCustom;
  g.oobeCtlCustom = false;
  GoPage(custom ? Page::Controls : Page::Home, false);
}
// Skip Setup on any step: the recommended profile unless one was chosen, the controls card of the device unless one was chosen,
// a running disc job stopped, then the launcher.
void OobeSkip() {
  if (g.job.running && g.job.job != Job::CheckPackage) g.job.cancel = true;
  if (!g.oobeApplied) {
    ApplyRecommended();  // (saves the settings, language included)
    g.oobeApplied = true;
  }
  const oobe::ControlsPreset c = oobe::ControlsOnSkip(g.oobeCtlChosen, static_cast<oobe::ControlsPreset>(std::clamp(g.oobeCtl, 0, oobe::kControlsPresetCount - 1)), g.controller);
  OobeApplyControls(c);
  g.oobeCtlCustom = false;  // (Skip never opens a page)
  ui::Save(g.set);
  IniDirty();
  OobeFinish();
}
bool IsOobeScreen(Step s) { return s == Step::Language || s == Step::Profile || s == Step::Look || s == Step::Controls || s == Step::Summary; }
void OobeNext() {
  const oobe::Step now = OobeStageOf(g.step);
  if (!IsOobeScreen(g.step) || g.step == Step::Summary) return;  // (the disc screens and the Summary go on by themselves)
  if (g.step == Step::Language) OobeSetLanguage(g.set.language);
  else if (g.step == Step::Profile) OobeApplyProfile();
  else if (g.step == Step::Look && g.cfg.performance < 0) SetPerformance(false);
  else if (g.step == Step::Controls && !g.oobeCtlChosen) OobeApplyControls(OobeCtlSel());  // (Next on the preselected card confirms it)
  OobeGo(oobe::NextStep(now, OobeDiscValid()));
}
bool OobeCanBack() { return g.step == Step::Disc || g.step == Step::Profile || g.step == Step::Look || g.step == Step::Controls || g.step == Step::Summary; }
void OobeBack() {
  if (!OobeCanBack()) return;
  OobeGo(g.step == Step::Disc ? oobe::kLanguage : oobe::PrevStep(OobeStageOf(g.step), OobeDiscValid()));
}

void UseDiscFolder(const fs::path& folder) {
  g.discError.clear();
  if (IsOpticalDrive(folder)) {  // a DVD or a mounted .iso: copy it, so the disc need not stay in
    StartCopy(g.job, folder, g.paths.copiedDisc, g.wnd, kJobDone);
    g.step = Step::Copy;
    return;
  }
  const DiscCheck c = QuickCheck(folder);
  if (c.state != DiscState::Ok) {
    g.discError = c.detail;
    g.step = Step::Disc;
    return;
  }
  g.cfg.disc = folder.wstring();
  g.cfg.verified = 0;
  SaveConfig(g.paths, g.cfg);
  StartVerify(g.job, folder, g.wnd, kJobDone);
  g.step = Step::Check;
}

std::wstring PickFolder(const wchar_t* title) {  // the system's folder chooser; empty when cancelled
  std::wstring result;
  IFileOpenDialog* dlg = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return result;
  DWORD opts = 0;
  dlg->GetOptions(&opts);
  dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
  dlg->SetTitle(title);
  if (SUCCEEDED(dlg->Show(g.wnd))) {
    IShellItem* item = nullptr;
    if (SUCCEEDED(dlg->GetResult(&item))) {
      PWSTR path = nullptr;
      if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        result = path;
        CoTaskMemFree(path);
      }
      item->Release();
    }
  }
  dlg->Release();
  g.dirty = true;
  return result;
}

void ChooseFolder() {
  const std::wstring path = PickFolder(L"Folder with the contents of your Hot Pursuit 2 disc (SYSTEM.CNF, SLUS_203.62, NFSHP2)");
  if (path.empty()) return;
  if (!g.wizard) StartWizard(Step::Disc);
  UseDiscFolder(path);
}

// A disc image the user already dumped: read directly (no mounting), validated, its files copied as a drive's are.
std::wstring PickIsoFile() {  // the system's file chooser filtered to disc images; empty when cancelled
  std::wstring result;
  IFileOpenDialog* dlg = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return result;
  DWORD opts = 0;
  dlg->GetOptions(&opts);
  dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST);
  const std::wstring images = T(L"Disc images"), all = T(L"All files");
  const COMDLG_FILTERSPEC types[] = {{images.c_str(), L"*.iso;*.bin;*.img"}, {all.c_str(), L"*.*"}};
  dlg->SetFileTypes(2, types);
  dlg->SetTitle(T(L"Your Hot Pursuit 2 disc image (.iso)"));
  if (!g.cfg.iso.empty()) {  // starts where the last image was
    const fs::path last = g.cfg.iso;
    std::error_code ec;
    IShellItem* folder = nullptr;
    if (fs::exists(last.parent_path(), ec) &&
        SUCCEEDED(SHCreateItemFromParsingName(last.parent_path().c_str(), nullptr, IID_PPV_ARGS(&folder)))) {
      dlg->SetFolder(folder);
      folder->Release();
    }
    if (fs::exists(last, ec)) dlg->SetFileName(last.filename().c_str());
  }
  if (SUCCEEDED(dlg->Show(g.wnd))) {
    IShellItem* item = nullptr;
    if (SUCCEEDED(dlg->GetResult(&item))) {
      PWSTR path = nullptr;
      if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        result = path;
        CoTaskMemFree(path);
      }
      item->Release();
    }
  }
  dlg->Release();
  g.dirty = true;
  return result;
}

// The developer tool of the nightly builds (texpack_import.h): a texture pack .zip into textures\replace\best, then Prepare Textures.
fs::path PickTexturePack() {
  fs::path result;
  IFileOpenDialog* dlg = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return result;
  DWORD opts = 0;
  dlg->GetOptions(&opts);
  dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST);
  const std::wstring zips = T(L"Texture packs (.zip)");
  const COMDLG_FILTERSPEC types[] = {{zips.c_str(), L"*.zip"}};
  dlg->SetFileTypes(1, types);
  dlg->SetTitle(T(L"Import texture pack (.zip)"));
  if (SUCCEEDED(dlg->Show(g.wnd))) {
    IShellItem* item = nullptr;
    if (SUCCEEDED(dlg->GetResult(&item))) {
      PWSTR path = nullptr;
      if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        result = path;
        CoTaskMemFree(path);
      }
      item->Release();
    }
  }
  dlg->Release();
  g.dirty = true;
  return result;
}
void ImportTexturePack() {
  if (g.job.running && g.job.job != Job::CheckPackage) return;
  if (hp2::GameRunning(g.game)) {
    g.texBad = true;
    g.texResult = T(L"Close the game before importing textures.");
    return Toast(g.texResult);
  }
  const fs::path zip = PickTexturePack();
  if (zip.empty()) return;
  g.armed = -1;
  g.texResult.clear();
  g.texBad = false;
  // (the job asks for the game's window; a game this launcher started is refused above)
  if (StartTexturePackImport(g.job, g.paths, zip, [] { return hp2::GameRunning(nullptr); }, g.wnd, kJobDone)) g.focus = kJobCancel;
}

// A memory card backup (.zip) chosen with the system's file chooser, starting in the exports folder; empty when cancelled.
fs::path PickBackupZip() {
  fs::path result;
  IFileOpenDialog* dlg = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return result;
  DWORD opts = 0;
  dlg->GetOptions(&opts);
  dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST);
  const std::wstring zips = T(L"Memory card backups (.zip)"), all = T(L"All files");
  const COMDLG_FILTERSPEC types[] = {{zips.c_str(), L"*.zip"}, {all.c_str(), L"*.*"}};
  dlg->SetFileTypes(2, types);
  dlg->SetTitle(T(L"Restore a memory card backup"));
  std::error_code ec;
  const fs::path start = SavesFolder(g.paths) / L"exports";
  IShellItem* folder = nullptr;
  if (fs::exists(start, ec) && SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&folder)))) {
    dlg->SetFolder(folder);
    folder->Release();
  }
  if (SUCCEEDED(dlg->Show(g.wnd))) {
    IShellItem* item = nullptr;
    if (SUCCEEDED(dlg->GetResult(&item))) {
      PWSTR path = nullptr;
      if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        result = path;
        CoTaskMemFree(path);
      }
      item->Release();
    }
  }
  dlg->Release();
  g.dirty = true;
  return result;
}

void UseIsoFile(const fs::path& iso) {
  g.discError.clear();
  g.cfg.iso = iso.wstring();
  SaveConfig(g.paths, g.cfg);
  StartCopyIso(g.job, iso, g.paths.copiedDisc, g.wnd, kJobDone);
  g.step = Step::Copy;
}

void ChooseIso() {
  const std::wstring path = PickIsoFile();
  if (path.empty()) return;
  if (!g.wizard) StartWizard(Step::Disc);
  UseIsoFile(path);
}

// A disc folder or image dropped on the window: the same start functions as the pickers; one item only, never while a job runs.
void HandleDrop(HDROP drop) {
  std::vector<dropclass::Item> items;
  const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
  for (UINT i = 0; i < n && i < 2; ++i) {
    const UINT len = DragQueryFileW(drop, i, nullptr, 0);
    std::wstring path(len + 1, L'\0');
    path.resize(DragQueryFileW(drop, i, path.data(), len + 1));
    std::error_code ec;
    items.push_back({path, fs::is_directory(path, ec)});
  }
  DragFinish(drop);
  if (n > 2) items.resize(2);
  if (g.job.running || g.game) return Toast(T(L"Wait for the current task to finish before dropping a disc."));
  switch (dropclass::Classify(items)) {
    case dropclass::Kind::Folder:
      if (!g.wizard) StartWizard(Step::Disc);
      UseDiscFolder(items[0].path);
      break;
    case dropclass::Kind::Iso:
      if (!g.wizard) StartWizard(Step::Disc);
      UseIsoFile(items[0].path);
      break;
    case dropclass::Kind::Multiple: Toast(T(L"Drop a single disc folder or image.")); break;
    case dropclass::Kind::Unsupported: Toast(T(L"Only a disc folder or an .iso, .bin or .img image can be dropped.")); break;
    case dropclass::Kind::None: break;
  }
}

// The Real-ESRGAN zip the player downloaded, chosen with the system's file chooser (where it opens is the system's choice); empty when cancelled.
fs::path PickEsrganZip() {
  fs::path result;
  IFileOpenDialog* dlg = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return result;
  DWORD opts = 0;
  dlg->GetOptions(&opts);
  dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST);
  const std::wstring zips = T(L"Real-ESRGAN download (.zip, .rar)"), all = T(L"All files");
  const COMDLG_FILTERSPEC types[] = {{zips.c_str(), L"*.zip;*.rar"}, {all.c_str(), L"*.*"}};
  dlg->SetFileTypes(2, types);
  dlg->SetTitle(T(L"Import the Real-ESRGAN file you downloaded"));
  {  // opens in Downloads (the known folder; only the path is asked for, the folder is never listed by the launcher)
    const fs::path dl = hp2esrgan::DownloadsFolder();
    IShellItem* folder = nullptr;
    if (!dl.empty() && SUCCEEDED(SHCreateItemFromParsingName(dl.c_str(), nullptr, IID_PPV_ARGS(&folder)))) {
      dlg->SetDefaultFolder(folder);
      folder->Release();
    }
  }
  if (SUCCEEDED(dlg->Show(g.wnd))) {
    IShellItem* item = nullptr;
    if (SUCCEEDED(dlg->GetResult(&item))) {
      PWSTR path = nullptr;
      if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        result = path;
        CoTaskMemFree(path);
      }
      item->Release();
    }
  }
  dlg->Release();
  g.dirty = true;
  return result;
}

// "Import Real-ESRGAN zip...": pick, hash; a zip whose SHA-256 is a known official release is imported at once, any other waits
// for a second press (the hash is shown in the note under the buttons).
void ImportEsrgan() {
  if (g.job.running || g.game) return;
  fs::path zip;
  if (g.armed == kTexImport && !g.esrganZip.empty()) {
    zip = g.esrganZip;
  } else {
    zip = PickEsrganZip();
    if (zip.empty()) return;
    std::string hex;
    if (!hp2esrgan::Sha256Hex(zip, hex)) return Toast(T(L"The zip could not be read."));
    if (!hp2esrgan::IsKnownOfficial(hex)) {
      g.esrganZip = zip;
      g.esrganHash = hex;
      g.armed = kTexImport;
      return;
    }
    Toast(T(L"This zip matches the official release."));
  }
  g.armed = -1;
  g.esrganZip.clear();
  g.texResult.clear();
  StartEsrganImport(g.job, g.paths, zip, g.wnd, kJobDone, g.cfg.recycleImport);
}

// "Add upscale model...": the system's file chooser for the model download (.zip) or one of its files (.param / .bin: the folder they are
// in is the source). Only the allowlisted models are installed (upscale_models.h); an unknown file is refused with a message.
fs::path PickModelSource(bool pthOnly = false) {
  fs::path result;
  IFileOpenDialog* dlg = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return result;
  DWORD opts = 0;
  dlg->GetOptions(&opts);
  dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST);
  const std::wstring models = T(pthOnly ? L"PyTorch model (.pth)" : L"Upscale model (.zip, .param, .bin, .pth)"), all = T(L"All files");
  const COMDLG_FILTERSPEC types[] = {{models.c_str(), pthOnly ? L"*.pth" : L"*.zip;*.param;*.bin;*.pth"}, {all.c_str(), L"*.*"}};
  dlg->SetFileTypes(2, types);
  dlg->SetTitle(T(pthOnly ? L"Choose the PyTorch .pth model" : L"Choose the upscale model file or folder"));
  {  // opens in Downloads (only the path is asked for here)
    const fs::path dl = hp2esrgan::DownloadsFolder();
    IShellItem* folder = nullptr;
    if (!dl.empty() && SUCCEEDED(SHCreateItemFromParsingName(dl.c_str(), nullptr, IID_PPV_ARGS(&folder)))) {
      dlg->SetDefaultFolder(folder);
      folder->Release();
    }
  }
  if (SUCCEEDED(dlg->Show(g.wnd))) {
    IShellItem* item = nullptr;
    if (SUCCEEDED(dlg->GetResult(&item))) {
      PWSTR path = nullptr;
      if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        result = path;
        CoTaskMemFree(path);
      }
      item->Release();
    }
  }
  dlg->Release();
  g.dirty = true;
  if (!result.empty()) {
    std::wstring ext = result.extension().wstring();
    for (wchar_t& c : ext) c = static_cast<wchar_t>(std::towlower(c));
    if (ext == L".param" || ext == L".bin") result = result.parent_path();
  }
  return result;
}

// The slot's Download / Repair / Import... button: Download (a pinned url + zip hash) runs the background install flow; without a pinned download the
// import of what the player downloaded (the same dialogs as the Advanced buttons below) is the way.
void AddUpscaleModel();
void AskDownload(bool chain);
void UpscalerAction(int slot) {
  if (g.job.running || g.game) return;
  const std::string fetch = UpscalerToFetch(SlotId(slot));
  const upscalers::Upscaler* u = upscalers::Find(fetch);
  if (!u) return;
  g.texResult.clear();
  if (upscalers::Downloadable(*u)) return AskDownload(false);  // (only the Real-ESRGAN entry is pinned)
  Toast(T(L"This upscaler can only be imported."));
  if (fetch == upscalers::kNomos) AddUpscaleModel();
  else ImportEsrgan();
}

// The registry entry whose official GitHub releases page the slot's card links to (the one that would be fetched; auto: the tool); null: none.
const upscalers::Upscaler* SlotGithubEntry(int slot) {
  const std::string id = SlotId(slot);
  const std::string fetch = UpscalerToFetch(id);
  const upscalers::Upscaler* u = upscalers::Find(!fetch.empty() ? fetch : id == upscalers::kAuto ? std::string(upscalers::kX4plus) : id);
  return u && hp2sources::HasReleasesPage(*u) ? u : nullptr;
}
// The id the probe reports as Legacy for a slot (auto: the tool, else the model); "" when nothing is in a legacy place.
std::string LegacyOfSlot(const std::string& id) {
  if (id == upscalers::kAuto) {
    for (const char* k : {upscalers::kX4plus, upscalers::kNomos})
      if (UpscalerState(k) == upscalers::InstallState::Legacy) return k;
    return std::string();
  }
  return UpscalerState(id) == upscalers::InstallState::Legacy ? id : std::string();
}

// "Import from Downloads...": the one matching zip / complete folder in the Downloads folder is installed into tools\<id>; with none or several the
// system's file chooser opens in Downloads. The source is only read.
void UpscalerImportDownloads(int slot) {
  if (g.job.running || g.game) return;
  const std::string fetch = UpscalerToFetch(SlotId(slot));
  if (fetch.empty()) return;
  g.texResult.clear();
  const std::vector<fs::path> found = hp2sources::FindCandidates(fetch, hp2esrgan::DownloadsFolder(), hp2sources::DiskLister());
  const fs::path src = found.size() == 1 ? found[0] : fetch == upscalers::kNomos ? PickModelSource() : PickEsrganZip();
  if (src.empty()) return;
  StartUpscalerInstall(g.job, g.paths, fetch, src, g.wnd, kJobDone, hp2upscalers::DownloadFn());
}

// "GitHub / Releases": the official page in the default browser, only on press and only for a github.com releases url.
void UpscalerOpenGithub(int slot) {
  const upscalers::Upscaler* u = SlotGithubEntry(slot);
  if (!u) return;
  const std::string url = u->releasesUrl;
  ShellExecuteW(g.wnd, L"open", std::wstring(url.begin(), url.end()).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// "Move to tools folder": copies the legacy install into tools\<id> (background job); the original stays where it was.
void UpscalerMigrate(int slot) {
  if (g.job.running || g.game) return;
  const std::string id = LegacyOfSlot(SlotId(slot));
  if (id.empty()) return;
  g.texResult.clear();
  StartUpscalerInstall(g.job, g.paths, id, fs::path(), g.wnd, kJobDone, hp2upscalers::DownloadFn(), true, fs::path(g.cfg.esrganFolder));
}

void AddUpscaleModel() {
  if (g.job.running || g.game) return;
  const fs::path src = PickModelSource();
  if (src.empty()) return;
  g.texResult.clear();
  std::wstring ext = src.extension().wstring();
  for (wchar_t& c : ext) c = static_cast<wchar_t>(std::towlower(c));
  if (ext == L".pth") StartPthConvert(g.job, g.paths, g.cfg, src, g.wnd, kJobDone);  // python / pnnx are looked up now, not at start-up
  else StartModelImport(g.job, g.paths, src, g.wnd, kJobDone);
}

// ---- "Import .pth model...": the PyTorch weights are converted on this PC. The Python tools come from the player (python_path / pnnx_path, PATH) or,
// after an explicit Yes in the dialog below, from a pinned portable runtime in <data>\tmp\pth-runtime that is only used for this conversion. ----
std::wstring PortableRuntimeQuestion(bool foundUnusable) {
  std::wstring list;
  for (const hp2pth::Component& c : hp2pth::kManifest) {
    const std::string host = hp2pth::HostOf(c.url);
    list += F(L"- {0}  ({1}, {2})", {Widen(c.name), Widen(host), FormatBytes(c.size)}) + L"\n";
  }
  const std::wstring lacks = foundUnusable ? std::wstring(T(L"The Python found on this PC lacks torch, spandrel or pnnx, so it cannot convert models.")) + L"\n\n" : std::wstring();
  return lacks + F(L"To convert this .pth model the launcher needs Python, PyTorch and pnnx. They are not part of the game. If you press Yes, these files are "
           L"downloaded:\n\n{0}\nDownload: about {1} MB. On disk: about {2} MB.\nFolder: {3}\n\nThey are only needed for the conversion and can be deleted "
           L"afterwards (the launcher will offer it). Nothing is downloaded if you press No.",
           {list, std::to_wstring(hp2pth::kApproxDownloadMb), std::to_wstring(hp2pth::kApproxDiskMb), hp2pth::RuntimeDir(g.paths.data).wstring()});
}
// State of the python / pnnx capability probe (worker thread -> UI thread through kPthProbed).
struct PthProbeState {
  fs::path src;
  hp2pth::Plan plan = hp2pth::Plan::OfferRuntime;
  bool foundUnusable = false;
} g_pth;
std::thread g_pthThread;
void JoinPthProbe() {
  if (g_pthThread.joinable()) g_pthThread.join();
}
void PthProbeDone();
void ImportPth() {
  if (g.job.running || g.game || g.pthProbing) return;
  const fs::path src = PickModelSource(true);
  if (src.empty()) return;
  g.texResult.clear();
  g.texBad = true;
  // Only an allowlisted .pth is ever converted: judged BEFORE anything is downloaded.
  std::error_code ec;
  std::string hex;
  const std::uintmax_t sz = fs::is_regular_file(src, ec) ? fs::file_size(src, ec) : 0;
  if (ec || sz == 0 || !hp2esrgan::Sha256Hex(src, hex)) return Toast(g.texResult = T(L"That .pth file could not be read."));
  if (!hp2models::MatchPth(hex, sz)) return Toast(g.texResult = T(L"This .pth is not one of the models the launcher can convert. Only the listed models can be added."));
  g.texBad = false;
  // Capability probe (a PATH python may be the Store stub or lack torch / spandrel): on a worker thread, the UI only shows a status line.
  hp2pth::PlanInput in;
  in.pythonConfigured = !g.cfg.pythonPath.empty();
  in.pnnxConfigured = !g.cfg.pnnxPath.empty();
  in.runtimeReady = hp2pth::RuntimeReady(g.paths.data);
  g.texResult = T(L"Checking Python tools...");
  g.pthProbing = true;
  g_pth.src = src;
  g_pth.plan = hp2pth::Plan::OfferRuntime;
  g_pth.foundUnusable = false;
  JoinPthProbe();
  g_pthThread = std::thread([in, wnd = g.wnd, data = g.paths.data, py = fs::path(g.cfg.pythonPath), pn = fs::path(g.cfg.pnnxPath)]() mutable {
    if (!in.runtimeReady || in.pythonConfigured) {  // (a ready runtime fills whatever the player did not configure: PATH is not looked at)
      const fs::path python = !py.empty() ? py : hp2models::FindOnPath(L"python");
      in.python = hp2pth::ProbePython(python, hp2pth::DefaultProbeRunner(data));
    }
    if (!in.runtimeReady || in.pnnxConfigured) in.pnnx = hp2pth::ProbePnnx(!pn.empty() ? pn : hp2models::FindOnPath(L"pnnx"));
    const hp2pth::Decision d = hp2pth::DecidePlan(in);
    g_pth.plan = d.plan;
    g_pth.foundUnusable = d.foundUnusable;
    PostMessageW(wnd, kPthProbed, 0, 0);
  });
}
// UI-thread end of the probe (kPthProbed): use the tools, report a broken override, or offer the portable runtime.
void PthProbeDone() {
  JoinPthProbe();
  g.pthProbing = false;
  const fs::path src = g_pth.src;
  g.texResult.clear();
  if (g_pth.plan == hp2pth::Plan::ErrorPython || g_pth.plan == hp2pth::Plan::ErrorPnnx) {
    g.texBad = true;
    const bool py = g_pth.plan == hp2pth::Plan::ErrorPython;
    g.texResult = py ? F(L"The configured python_path cannot be used (it needs Python with torch and spandrel): {0}", {g.cfg.pythonPath})
                     : F(L"The configured pnnx_path was not found: {0}", {g.cfg.pnnxPath});
    Toast(g.texResult);
    return;
  }
  if (g_pth.plan == hp2pth::Plan::UseExisting || g_pth.plan == hp2pth::Plan::UseRuntime) {
    StartPthConvert(g.job, g.paths, g.cfg, src, g.wnd, kJobDone);
    return;
  }
  if (hp2pth::EntryGate(hp2pth::kManifest, false) != hp2pth::Gate::AskConfirm) {  // not every file is pinned: no download is offered
    g.texBad = true;
    return Toast(g.texResult = T(L"The temporary Python tools are not pinned yet in this version. Set python_path / pnnx_path in launcher.ini or add Python and pnnx to PATH."));
  }
  if (MessageBoxW(g.wnd, PortableRuntimeQuestion(g_pth.foundUnusable).c_str(), T(L"Download the temporary Python tools?"), MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) {
    g.texBad = true;
    g.texResult = T(L"Import cancelled: the temporary Python tools were not downloaded, nothing was installed.");
    return;
  }
  const hp2pth::DownloadFn dl = [](const std::string& url, const fs::path& dest, const std::atomic<bool>& cancel,
                                  const std::function<void(std::uint64_t, std::uint64_t)>& progress, std::string& err) {
    return update::Download(url, dest, progress, cancel, err);
  };
  StartPthConvert(g.job, g.paths, g.cfg, src, g.wnd, kJobDone, true, dl);
}
// After a conversion (done, failed or cancelled): the temporary runtime folder is offered for deletion (Yes is the default). Only the exact folder
// <data>\tmp\pth-runtime is ever removed (hp2pth::RemoveRuntime).
void OfferRuntimeCleanup() {
  const fs::path dir = hp2pth::RuntimeDir(g.paths.data);
  std::error_code ec;
  if (hp2pth::PlanCleanup(fs::exists(dir, ec), hp2pth::CleanupMode::Ask) != hp2pth::CleanupAction::Ask) return;
  const std::wstring q = F(L"The temporary Python tools ({0}) are no longer needed. Delete them now to free the space?\nFolder: {1}", {FormatBytes(hp2pth::FolderBytes(dir)), dir.wstring()});
  if (MessageBoxW(g.wnd, q.c_str(), T(L"Delete the temporary Python tools?"), MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON1) != IDYES) return;
  const hp2pth::Removal r = hp2pth::RemoveRuntime(g.paths.data, dir);
  if (r == hp2pth::Removal::Removed || r == hp2pth::Removal::NotThere) Toast(T(L"Temporary Python tools deleted."));
  else Toast(F(L"The temporary folder could not be deleted: {0}", {dir.wstring()}));
}

// "Open GitHub page": the official Real-ESRGAN releases page in the default browser, only when the player presses it.
void OpenEsrganGithub() { ShellExecuteW(g.wnd, L"open", L"https://github.com/xinntao/Real-ESRGAN/releases", nullptr, nullptr, SW_SHOWNORMAL); }
// The model's page on OpenModelDB (the url THIRD_PARTY_NOTICES.md already lists), only when the player presses it.
void OpenNomosPage() { ShellExecuteW(g.wnd, L"open", L"https://openmodeldb.info/models/4x-Nomos8kSC", nullptr, nullptr, SW_SHOWNORMAL); }

void ToggleRecycleImport() {
  g.cfg.recycleImport = !g.cfg.recycleImport;
  SaveConfig(g.paths, g.cfg);
}

void ChooseEsrganFolder() {
  const std::wstring path = PickFolder(L"Folder with realesrgan-ncnn-vulkan.exe and its models folder");
  if (path.empty()) return;
  g.cfg.esrganFolder = path;
  SaveConfig(g.paths, g.cfg);
  RefreshTextures();
  Toast(g.esrgan.empty() ? L"realesrgan-ncnn-vulkan.exe (with its models folder) was not found there: the built-in filter is used"
                         : L"Real-ESRGAN found: it will be used");
}

// Does the .lnk at `link` exist and point at `exe`? (reads the link, never changes it)
bool ShortcutPointsAt(const fs::path& link, const wchar_t* exe) {
  std::error_code ec;
  if (!fs::exists(link, ec)) return false;
  IShellLinkW* sl = nullptr;
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) return false;
  IPersistFile* pf = nullptr;
  bool same = false;
  if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf))) && SUCCEEDED(pf->Load(link.c_str(), STGM_READ))) {
    wchar_t target[MAX_PATH] = {};
    if (SUCCEEDED(sl->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH))) same = _wcsicmp(target, exe) == 0;
  }
  if (pf) pf->Release();
  sl->Release();
  return same;
}

// Desktop shortcut to the launcher (the user presses the button for it). Same name as the installer's icon; an existing one is
// refreshed, an own legacy "Hot Pursuit 2 (PC).lnk" is never deleted or duplicated. Returns 0 failed, 1 made / refreshed,
// 2 made / refreshed with the legacy one left in place, 3 only the legacy one exists (nothing written).
int MakeShortcut() {
  PWSTR desktop = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktop))) return 0;
  const fs::path dir = desktop;
  CoTaskMemFree(desktop);
  const fs::path link = dir / shortcutplan::kName;
  wchar_t self[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, self, MAX_PATH);
  std::error_code ec;
  const shortcutplan::Plan plan = shortcutplan::Decide(fs::exists(link, ec), ShortcutPointsAt(dir / shortcutplan::kLegacyName, self));
  if (plan.action == shortcutplan::Action::KeepLegacy) return 3;
  IShellLinkW* sl = nullptr;
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) return 0;
  sl->SetPath(self);
  sl->SetWorkingDirectory(fs::path(self).parent_path().c_str());
  sl->SetDescription(L"Need for Speed: Hot Pursuit 2, native PC version (HotPursuit2PC)");
  IPersistFile* pf = nullptr;
  bool ok = SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf))) && SUCCEEDED(pf->Save(link.c_str(), TRUE));
  if (pf) pf->Release();
  sl->Release();
  return ok ? (plan.legacyLeft ? 2 : 1) : 0;
}

// ------------------------------------------------------------------------------------------------ thumbnails ----
void DrawCover(Graphics& gr, Bitmap* src, RectF dst) {
  const float sw = static_cast<float>(src->GetWidth()), sh = static_cast<float>(src->GetHeight());
  const float s = std::max(dst.Width / sw, dst.Height / sh);
  const float w = dst.Width / s, h = dst.Height / s;
  gr.DrawImage(src, dst, (sw - w) / 2, (sh - h) / 2, w, h, UnitPixel);
}

// Thumbnails: only for the rows on screen and a little around them (a folder can hold thousands), decoded off the UI thread, the
// rest dropped once more than kThumbCap are held. A pass already running is followed by one more (kThumbsReady asks for it).
void StartThumbs() {
  if (g.thumbs.busy) {
    g.thumbs.again = true;
    return;
  }
  if (g.thumbs.worker.joinable()) g.thumbs.worker.join();
  const int n = static_cast<int>(g.shots.size());
  const int first = std::clamp((g.shotScroll - 1) * kShotCols, 0, n), last = std::clamp((g.shotScroll + kShotRows + 2) * kShotCols, 0, n);
  std::vector<fs::path> todo;
  {
    std::lock_guard l(g.thumbs.m);
    if (static_cast<int>(g.thumbs.ready.size()) > kThumbCap) {  // keep the window (and the hero's source) only
      std::set<std::wstring> keep;
      for (int i = first; i < last; ++i) keep.insert(g.shots[static_cast<std::size_t>(i)].wstring());
      for (auto it = g.thumbs.ready.begin(); it != g.thumbs.ready.end();)
        it = keep.count(it->first) ? std::next(it) : g.thumbs.ready.erase(it);
    }
    for (int i = first; i < last; ++i) {
      const std::wstring k = g.shots[static_cast<std::size_t>(i)].wstring();
      if (!g.thumbs.ready.count(k) && !g.thumbs.failed.count(k)) todo.push_back(g.shots[static_cast<std::size_t>(i)]);
    }
    if (!g.shots.empty() && g.thumbs.heroPath != g.shots[0].wstring() && !g.thumbs.failed.count(g.shots[0].wstring()) &&
        std::find(todo.begin(), todo.end(), g.shots[0]) == todo.end())
      todo.insert(todo.begin(), g.shots[0]);
  }
  if (todo.empty()) return;
  const std::wstring heroPath = g.shots.empty() ? L"" : g.shots[0].wstring();
  HWND wnd = g.wnd;
  g.thumbs.busy = true;
  g.thumbs.worker = std::thread([todo, heroPath, wnd] {
    for (const fs::path& p : todo) {
      // Decoded from a memory copy: the file is closed again right away, so a delete or rename never meets a handle of ours.
      IStream* mem = nullptr;
      {
        std::vector<char> bytes;
        if (FILE* f = _wfopen(p.c_str(), L"rb")) {
          char buf[65536];
          std::size_t got;
          while ((got = fread(buf, 1, sizeof buf, f)) > 0) bytes.insert(bytes.end(), buf, buf + got);
          fclose(f);
        }
        if (!bytes.empty() && CreateStreamOnHGlobal(nullptr, TRUE, &mem) == S_OK) {
          ULONG put = 0;
          mem->Write(bytes.data(), static_cast<ULONG>(bytes.size()), &put);
          LARGE_INTEGER zero{};
          mem->Seek(zero, STREAM_SEEK_SET, nullptr);
        } else if (mem) {
          mem->Release();
          mem = nullptr;
        }
      }
      struct Rel {
        IStream* s;
        ~Rel() { if (s) s->Release(); }
      } rel{mem};  // (declared before src, so it is released after the bitmap)
      Bitmap src(mem);
      if (!mem || src.GetLastStatus() != Ok || !src.GetWidth() || !src.GetHeight()) {  // corrupt, not an image, or gone: drawn as unreadable
        {
          std::lock_guard l(g.thumbs.m);
          g.thumbs.failed.insert(p.wstring());
        }
        PostMessageW(wnd, kThumbsReady, 0, 0);
        continue;
      }
      auto make = [&](int w, int h) {
        auto b = std::make_unique<Bitmap>(w, h, PixelFormat32bppPARGB);
        Graphics tg(b.get());
        tg.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        tg.SetPixelOffsetMode(PixelOffsetModeHalf);
        DrawCover(tg, &src, RectF(0, 0, static_cast<float>(w), static_cast<float>(h)));
        return b;
      };
      std::unique_ptr<Bitmap> hero = p.wstring() == heroPath ? make(1920, 1080) : nullptr;
      std::unique_ptr<Bitmap> thumb = make(448, 252);
      {
        std::lock_guard l(g.thumbs.m);
        if (hero) {
          g.thumbs.hero = std::move(hero);
          g.thumbs.heroPath = heroPath;
          ++g.thumbs.heroVersion;
        }
        g.thumbs.ready[p.wstring()] = std::move(thumb);
      }
      PostMessageW(wnd, kThumbsReady, 0, 0);
    }
    g.thumbs.busy = false;
    PostMessageW(wnd, kThumbsReady, 0, 0);  // (the handler starts the follow-up pass when the grid moved meanwhile)
  });
}

// ------------------------------------------------------------------------------------------------ background ----

constexpr float kNewPanelX = 28;  // the New layout's first screen
bool NewHome() { return g.cfg.layout == 0 && g.page == Page::Home && !g.wizard; }
float PanelLeft() { return NewHome() ? kNewPanelX : kPanelX; }

void PaintBackground(Graphics& gr, float gridAlpha = 1.0f) {
  if (g.cfg.layout == 0) st::Grid(gr, RectF(0, 0, kW, kH), 80, gridAlpha * 0.7f);  // (calmer in the New layout)
  else st::Grid(gr, RectF(0, 0, kW, kH), 40, gridAlpha);
  st::SteelStrip(gr, RectF(0, kStripY, kW, kStripH));
  st::Rules(gr, 0, kW, kRulesY, 250);
  st::SteelStrip(gr, RectF(250, kTickerY, kW - 250, kTickerH), 0.95f);
}

// --------------------------------------------------------------------------------------------------- chrome ----
const wchar_t* kPageTitles[] = {L"Hot Pursuit 2", L"Display", L"Performance", L"Controls", L"Audio", L"HD Textures", L"Launcher", L"Memory Card", L"Screenshots", L"Disc & Setup", L"About"};

void PaintTitleBar(Graphics& gr) {
  SolidBrush dark{Color(pal.titleBar)};
  gr.FillRectangle(&dark, 0.0f, 0.0f, kW, kTitleH);
  Chevrons(gr, 14, 9, 15, pal.orange, 2, 0.35f);
  st::Outlined(gr, L"HotPursuit2PC", RectF(42, 0, 200, kTitleH), st::HeaderFamily(), FontStyleBold, 17, pal.silver, Align::Left, 0.0f, 0.0f);
  st::Plain(gr, std::wstring(L"v") + kShownVersion, RectF(42 + st::ItemWidth(gr, L"HotPursuit2PC", 17) + 8, 0, 200, kTitleH), 13, pal.faint);  // (beside the name, whatever face and size it has)
  const float bw = 46;
  for (int i = 0; i < 2; ++i) {
    const float x = kW - bw * (2 - i);
    if (g.hoverTitle == i + 1) {
      SolidBrush hb{Color(i == 1 ? pal.closeHover : pal.titleHover)};
      gr.FillRectangle(&hb, x, 0.0f, bw, kTitleH);
    }
    Pen p(Color(pal.silver), 1.3f);
    const float cx = x + bw / 2, cy = kTitleH / 2;
    if (i == 0) gr.DrawLine(&p, cx - 5, cy, cx + 5, cy);
    else {
      gr.DrawLine(&p, cx - 5, cy - 5, cx + 5, cy + 5);
      gr.DrawLine(&p, cx + 5, cy - 5, cx - 5, cy + 5);
    }
  }
}

void PaintPageTitle(Graphics& gr, const std::wstring& title) { st::Title(gr, title, NewHome() ? 52.0f : 300.0f, kStripY - 22, 62); }

void PaintRail(Graphics& gr) {
  const wchar_t* names[] = {L"Play", L"Display", L"Performance", L"Controls", L"Audio", L"HD Textures", L"Launcher", L"Saves", L"Screenshots", L"Setup", L"About"};
  for (int i = 0; i < static_cast<int>(Page::Count); ++i) {
    const RectF r(18, kPanelY + 6 + i * kRailPitch, 240, kRailRowH);
    const bool sel = static_cast<int>(g.page) == i;
    const bool f = Add(kRail + i, r, i, -1);
    FxRow(gr, kRail + i, r, sel || f);  // the page shown keeps its band; only the focus is orange (as in the game, one at a time)
    const RectF t(r.X + 16, r.Y, r.Width - 24, r.Height);
    const st::FitResult fit = st::FitOutlined(gr, names[i], t.Width - 8, 25);  // (the wider row face shrinks a long name before it cuts it)
    MenuText(gr, kRail + i, fit.text, t, fit.size, f, f ? pal.orange : sel ? pal.silver : pal.text, Align::Left, 0.1f);  // (a slight lean, as the game's lettering)
  }
  if (!g.wizard) {  // the tab keys (ADR 0037 A): [LB] / [Q] above the first row, [RB] / [E] under the last (the device in use)
    const glyphs::Device dev = g.controller ? glyphs::Device::Pad : glyphs::Device::Keyboard;
    const std::vector<glyphs::Glyph> tabs = glyphs::ForRole(dev, glyphs::Role::Tabs);
    if (tabs.size() == 2) {
      const float gh = 22, cx = 18 + 240.0f / 2;
      const float lastBottom = kPanelY + 6 + (static_cast<int>(Page::Count) - 1) * kRailPitch + kRailRowH;
      const float wl = st::DrawGlyph(gr, 0, 0, gh, tabs[0], false), wr = st::DrawGlyph(gr, 0, 0, gh, tabs[1], false);
      st::DrawGlyph(gr, cx - wl / 2, kPanelY - gh - 2, gh, tabs[0]);
      st::DrawGlyph(gr, cx - wr / 2, lastBottom + hp2layout::kGapXS, gh, tabs[1]);
    }
  }
}

void PaintTicker(Graphics& gr) {
  std::wstring s;
  if (g.job.running && g.job.job != Job::CheckPackage) s = g.job.Status();
  else if (g.wizard) s = L"Your disc is only read. Nothing is downloaded and nothing leaves this PC.";
  else if (g.page == Page::Controls) s = L"Select a box and press a key or button for it. Esc cancels, Delete clears a key.";
  else if (g.page == Page::Textures) s = L"Choose how HD textures are made: from your disc (before playing), in real time, or both.";
  else if (g.disc.state != DiscState::Ok) s = L"Choose your disc to play.";
  else if (g.pkg == Pkg::Checking) s = L"Checking the game files...";
  else if (g.page == Page::Home && g.profile.featureLevel > 0 && g.profile.featureLevel < 110)  // (the game's message shows only once)
    s = L"No Direct3D 11 graphics card: the game uses the slower software renderer.";
  else if (g.pkg == Pkg::Stale || g.pkg == Pkg::Missing) s = L"The game needs preparing (about a minute) - press Play.";
  else s = L"Ready to race! In the game: F1 settings, F12 screenshot, Alt+Enter full screen.";
  st::Outlined(gr, s, RectF(270, kTickerY, kW - 300, kTickerH), st::HeaderFamily(), FontStyleBold, 19, pal.silver, Align::Left, 0.2f, 2.4f);
}

// The legend at the bottom: the buttons of the device in use (a controller when one is connected, else the keyboard).
void PaintHints(Graphics& gr) {
  using glyphs::Role;
  const glyphs::Device dev = g.controller ? glyphs::Device::Pad : glyphs::Device::Keyboard;
  std::vector<st::LegendItem> items = {{glyphs::ForRole(dev, Role::Accept), L"Choose"}, {glyphs::ForRole(dev, Role::Back), L"Go back"}};
  if (!g.controller) items.push_back({glyphs::ForRole(dev, Role::Change), L"Change"});
  if (g.wizard && g.oobeOn && IsOobeScreen(g.step)) items.push_back({glyphs::ForRole(dev, Role::Tabs), L"Steps"});  // (LB / RB, Q / E: Back / Next, ADR 0037 A)
  if (!g.wizard) items.push_back({glyphs::ForRole(dev, Role::Pages), L"Pages"});
  if (!g.wizard) items.push_back({glyphs::ForRole(dev, Role::Play), L"Play"});
  st::Legend(gr, 640, 684, 26, items, 15, false);
}

void PaintToast(Graphics& gr) {
  const double age = Clock() - g.toastAt;
  if (g.toast.empty() || age > 3.5) return;
  const float a = g.perf ? 1.0f : static_cast<float>(age > 3.0 ? (3.5 - age) / 0.5 : 1.0);  // (Reduce animations and effects: no fade)
  const float w = std::min(940.0f, st::PlainWidth(gr, g.toast, 16) + 48), h = 40, x = kPanelR - w - 16, y = kPanelB - h - 14;
  SolidBrush b(Ca(pal.toast, static_cast<int>(static_cast<float>(pal.toast >> 24) * a)));
  gr.FillRectangle(&b, x, y, w, h);
  SolidBrush o(Ca(pal.orange, static_cast<int>(255 * a)));
  gr.FillRectangle(&o, x, y + h - 2, w, 2.0f);
  st::Plain(gr, g.toast, RectF(x + 24, y, w - 30, h), 16, Ca(pal.toastText, static_cast<int>(255 * a)).GetValue());
}

// ----------------------------------------------------------------------------------------------------- pages ----
// ---------------------------------------------------------------------------------------- disc artwork on Home ----
// The title logo and the dimmed hero picture read from the player's own disc (branding.h). Decoded and baked once on a worker (the same
// memory-copy pattern as the thumbnails: the file is never held open), kept as two ready-to-draw bitmaps. A missing, corrupt or
// switched-off set simply draws nothing: the page keeps its drawn backdrop.
struct DiscArt {
  std::mutex m;
  std::unique_ptr<Bitmap> hero;  // the panel at 1.5x, already dimmed, tinted and vignetted
  std::unique_ptr<Bitmap> logo;  // the title logo at half its extracted size
  std::atomic<bool> busy{false}, again{false};
  std::thread worker;
  fs::path dir;  // the branding folder; empty: <data root>\branding (tests point it at a synthetic folder)
};
DiscArt discArt;

// A PNG into a PARGB bitmap of its own (decoded from a memory copy; nullptr when unreadable or absurdly large).
std::unique_ptr<Bitmap> LoadPngCopy(const fs::path& p) {
  std::vector<char> bytes;
  if (FILE* f = _wfopen(p.c_str(), L"rb")) {
    char buf[65536];
    std::size_t got;
    while ((got = fread(buf, 1, sizeof buf, f)) > 0) bytes.insert(bytes.end(), buf, buf + got);
    fclose(f);
  }
  IStream* mem = nullptr;
  if (bytes.empty() || CreateStreamOnHGlobal(nullptr, TRUE, &mem) != S_OK) return nullptr;
  ULONG put = 0;
  mem->Write(bytes.data(), static_cast<ULONG>(bytes.size()), &put);
  LARGE_INTEGER zero{};
  mem->Seek(zero, STREAM_SEEK_SET, nullptr);
  std::unique_ptr<Bitmap> out;
  {
    Bitmap src(mem);
    const int w = static_cast<int>(src.GetWidth()), h = static_cast<int>(src.GetHeight());
    if (src.GetLastStatus() == Ok && w > 0 && h > 0 && w <= 8192 && h <= 8192) {
      out = std::make_unique<Bitmap>(w, h, PixelFormat32bppPARGB);
      Graphics tg(out.get());
      tg.SetCompositingMode(CompositingModeSourceCopy);
      tg.DrawImage(&src, Rect(0, 0, w, h), 0, 0, w, h, UnitPixel);
    }
  }
  mem->Release();
  return out;
}

// The washed-out photograph becomes a backdrop: cover-fitted to the panel, ~70 % dark, a steel-blue tint along the diagonal, a vignette.
std::unique_ptr<Bitmap> BakeHero(Bitmap& src) {
  const int w = static_cast<int>((kPanelR - kPanelX) * 1.5f), h = static_cast<int>((kPanelB - kPanelY) * 1.5f);
  auto out = std::make_unique<Bitmap>(w, h, PixelFormat32bppPARGB);
  Graphics gr(out.get());
  gr.SetInterpolationMode(InterpolationModeHighQualityBicubic);
  gr.SetPixelOffsetMode(PixelOffsetModeHalf);
  const RectF all(0, 0, static_cast<float>(w), static_cast<float>(h));
  DrawCover(gr, &src, all);
  SolidBrush dark(Color(125, 6, 10, 15));
  gr.FillRectangle(&dark, all);
  LinearGradientBrush tint(PointF(0, 0), PointF(static_cast<float>(w), static_cast<float>(h)), Color(75, 52, 84, 118), Color(60, 4, 8, 12));
  gr.FillRectangle(&tint, all);
  GraphicsPath ring;
  ring.AddEllipse(-0.25f * all.Width, -0.25f * all.Height, 1.5f * all.Width, 1.5f * all.Height);
  PathGradientBrush vig(&ring);
  vig.SetCenterColor(Color(0, 0, 0, 0));
  const Color edge(170, 0, 0, 0);
  int n = 1;
  vig.SetSurroundColors(&edge, &n);
  gr.FillRectangle(&vig, all);
  return out;
}

std::unique_ptr<Bitmap> BakeLogo(Bitmap& src) {
  const int w = std::max(1, static_cast<int>(src.GetWidth()) / 2), h = std::max(1, static_cast<int>(src.GetHeight()) / 2);
  auto out = std::make_unique<Bitmap>(w, h, PixelFormat32bppPARGB);
  Graphics gr(out.get());
  gr.SetInterpolationMode(InterpolationModeHighQualityBicubic);
  gr.SetPixelOffsetMode(PixelOffsetModeHalf);
  gr.SetCompositingMode(CompositingModeSourceCopy);
  gr.DrawImage(&src, Rect(0, 0, w, h), 0, 0, static_cast<int>(src.GetWidth()), static_cast<int>(src.GetHeight()), UnitPixel);
  return out;
}

// (Re)loads the artwork on a worker; a request while one runs is repeated afterwards. Off or absent: whatever was held is dropped.
void StartDiscArt() {
  const fs::path dir = discArt.dir.empty() ? branding::Folder(g.paths.data) : discArt.dir;
  if (!g.cfg.useDiscArt || !branding::Available(dir)) {
    if (!discArt.busy) {
      std::lock_guard l(discArt.m);
      discArt.hero.reset();
      discArt.logo.reset();
    }
    return;
  }
  if (discArt.busy) {
    discArt.again = true;
    return;
  }
  if (discArt.worker.joinable()) discArt.worker.join();
  discArt.busy = true;
  HWND wnd = g.wnd;
  discArt.worker = std::thread([dir, wnd] {
    std::unique_ptr<Bitmap> hero, logo;
    if (auto src = LoadPngCopy(dir / branding::HeroFile())) hero = BakeHero(*src);
    if (auto src = LoadPngCopy(dir / branding::LogoFile())) logo = BakeLogo(*src);
    {
      std::lock_guard l(discArt.m);
      discArt.hero = std::move(hero);
      discArt.logo = std::move(logo);
    }
    discArt.busy = false;
    PostMessageW(wnd, kThumbsReady, 0, 0);
  });
}

// The baked hero as the panel's backdrop (the player has no screenshots), with the same left shade the screenshot hero has.
void DiscHero(Graphics& gr, const RectF& r) {
  std::lock_guard l(discArt.m);
  if (!g.cfg.useDiscArt || !discArt.hero) return;
  const GraphicsState s = gr.Save();
  gr.SetClip(r);
  gr.SetInterpolationMode(InterpolationModeHighQualityBicubic);
  gr.DrawImage(discArt.hero.get(), r, 0, 0, static_cast<float>(discArt.hero->GetWidth()), static_cast<float>(discArt.hero->GetHeight()), UnitPixel);
  LinearGradientBrush shade(PointF(r.X, 0), PointF(r.GetRight(), 0), Ca(pal.hero, 175), Ca(pal.hero, 20));  // (lighter than the screenshot hero's: the picture is already dimmed)
  gr.FillRectangle(&shade, r);
  gr.Restore(s);
}

// The title logo, fitted into `box` and right aligned, with a thin amber line under it (the game's accent). Nothing without artwork.
void DiscLogo(Graphics& gr, const RectF& box) {
  std::lock_guard l(discArt.m);
  if (!g.cfg.useDiscArt || !discArt.logo) return;
  const float aw = static_cast<float>(discArt.logo->GetWidth()), ah = static_cast<float>(discArt.logo->GetHeight());
  const float sc = std::min(box.Width / aw, (box.Height - 6.0f) / ah);
  const float w = aw * sc, h = ah * sc;
  const RectF dst(box.GetRight() - w, box.Y + (box.Height - 6.0f - h) / 2, w, h);
  const GraphicsState s = gr.Save();
  gr.SetInterpolationMode(InterpolationModeHighQualityBicubic);
  gr.SetPixelOffsetMode(PixelOffsetModeHalf);
  gr.DrawImage(discArt.logo.get(), dst, 0, 0, aw, ah, UnitPixel);
  gr.Restore(s);
  LinearGradientBrush line(PointF(dst.X, 0), PointF(dst.GetRight(), 0), Ca(pal.orange, 0), Color(pal.orange));
  gr.FillRectangle(&line, dst.X, box.GetBottom() - 3.0f, dst.Width, 2.0f);
}

void HeroInPanel(Graphics& gr) {  // the player's newest screenshot inside the panel, like the game's video panel
  if (g.overSlides || g.perf) return;  // (the slideshow behind the window already shows the screenshots; Reduce animations and effects draws none)
  std::lock_guard l(g.thumbs.m);
  const RectF r(PanelLeft(), kPanelY, kPanelR - PanelLeft(), kPanelB - kPanelY);
  if (!g.thumbs.hero) {
    if (g.shots.empty()) DiscHero(gr, r);  // no screenshots of the player's: the disc's own picture, dimmed
    return;
  }
  const GraphicsState s = gr.Save();
  gr.SetClip(r);
  DrawCover(gr, g.thumbs.hero.get(), r);
  LinearGradientBrush shade(PointF(r.X, 0), PointF(r.GetRight(), 0), Color(pal.hero), Ca(pal.hero, 70));
  gr.FillRectangle(&shade, r);
  gr.Restore(s);
}

// The profile switch beside Play: two segments, the one in force lit in amber. Enhanced is the player's own settings; PlayStation 2
// Native Edition plays the game as the console showed it (4:3, 30 fps, 1x, no HD textures or filters).
void PaintProfileSwitch(Graphics& gr, const RectF& box) {
  const float gap = 4, w = (box.Width - gap) / 2;
  const struct { int id; RectF r; const wchar_t* top; const wchar_t* bottom; bool on; } seg[2] = {
      {kHomeEnhanced, RectF(box.X, box.Y, w, box.Height), L"Enhanced", L"", !Ps2On()},
      {kHomePs2, RectF(box.X + w + gap, box.Y, w, box.Height), L"PlayStation 2", L"Native Edition", Ps2On()}};  // both lines go through T() when drawn
  for (int i = 0; i < 2; ++i) {
    const auto& s = seg[i];
    const bool f = Add(s.id, s.r, 0, 1 + i);
    FxRow(gr, s.id, s.r, f);
    st::Cell(gr, s.r, s.on);
    if (s.on && hp2style::look.kind != hp2style::LookKind::System) {  // the profile in force: an amber bar along the top
      SolidBrush top{Color(pal.orangeHi)};
      gr.FillRectangle(&top, s.r.X, s.r.Y, s.r.Width, 4.0f);
    } else if (s.on) {
      SolidBrush top{Color(pal.orange)};
      gr.FillRectangle(&top, s.r.X + 10, s.r.GetBottom() - 8, s.r.Width - 20, 3.0f);
    }
    const ARGB c = f ? pal.orangeHi : s.on ? pal.text : pal.dim;
    const bool two = s.bottom[0] != 0;
    st::Outlined(gr, T(s.top), RectF(s.r.X + 6, s.r.Y + (two ? 14 : 28), s.r.Width - 12, 30), st::HeaderFamily(), FontStyleBold, two ? 18.0f : 24.0f, c, Align::Center, 0.0f);
    if (two) st::Outlined(gr, T(s.bottom), RectF(s.r.X + 6, s.r.Y + 42, s.r.Width - 12, 30), st::HeaderFamily(), FontStyleBold, 18.0f, c, Align::Center, 0.0f);
    st::Plain(gr, s.on ? T(L"In use") : T(L"Switch"), RectF(s.r.X + 6, s.r.GetBottom() - 26, s.r.Width - 12, 20), 13, s.on ? pal.orangeHi : pal.faint, Align::Center);
  }
}

void PaintHome(Graphics& gr) {
  HeroInPanel(gr);
  const bool preparing = JobIs(Job::Prepare);
  const bool noDisc = g.disc.state != DiscState::Ok;
  const bool needPrep = !noDisc && (g.pkg == Pkg::Missing || g.pkg == Pkg::Stale);
  const RectF play(kIn0, 166, 600, 96);
  const bool f = Add(kPlay, play, 0, 0);
  FxRow(gr, kPlay, play, f);
  if (!preparing) {  // the one Primary of the page
    WeightBand(gr, play, Weight::Primary, f);
    if (!f) {
      Pen edge(Color(g.theme.btn.primaryEdge), 1.0f);
      gr.DrawRectangle(&edge, play.X + 0.5f, play.Y + 0.5f, play.Width - 1.0f, play.Height - 1.0f);
    }
  }
  if (preparing) {
    st::Item(gr, L"Preparing...", RectF(play.X + 24, play.Y + 4, 560, 56), 44, true);
    st::Progress(gr, RectF(play.X + 24, play.Y + 64, 540, 16), g.job.fraction);
  } else {
    MenuText(gr, kPlay, noDisc ? L"Choose your disc" : needPrep ? L"Prepare & Play" : L"Play", RectF(play.X + 24, play.Y, 560, play.Height),
             noDisc || needPrep ? 52.0f : 66.0f, f, f ? pal.orange : g.theme.btn.primaryText, Align::Left, 0.12f);
    Chevrons(gr, play.GetRight() - 96, play.Y + 30, 36, f ? pal.orange : g.theme.btn.primaryText, 3, 0.3f);
  }
  PaintProfileSwitch(gr, RectF(kIn0 + 620, 166, 304, 96));
  {  // the secondary row: Settings, Game Folder, Run Setup Again, Send Feedback (equal, kGapM apart), kGapL under the Play band
    const auto row = hp2layout::HStack({kIn0, 262.0f + hp2layout::kGapM, 910.0f, static_cast<float>(hp2layout::kBtnH)}, 4,
                                       static_cast<float>(hp2layout::kGapM));
    Button(gr, kHomeSettings, ToRectF(row[0]), L"Settings", 1, 0, 21, true, Align::Left);
    Button(gr, kHomeFolder, ToRectF(row[1]), L"Game Folder", 1, 1, 21, true, Align::Left);
    Button(gr, kHomeSetupAgain, ToRectF(row[2]), L"Run Setup Again", 1, 2, 21, true, Align::Left);
    Button(gr, kHomeFeedback, ToRectF(row[3]), L"Send Feedback", 1, 3, 21, true, Align::Left);
  }
  const std::wstring stats = g.cfg.sessions ? F(L"Last played {0}  ·  {1} behind the wheel",
                                                {FormatAgo(g.cfg.lastPlayed), FormatDuration(g.cfg.playedSeconds)})
                                            : L"Not played yet - have a good race!";
  Body(gr, stats, RectF(kIn0 + 4, 282.0f + hp2layout::kBtnH + hp2layout::kGapL, 600, 26), pal.dim, 16, false);  // (kGapL under the buttons)
  DiscLogo(gr, RectF(kIn1 - 300, 330, 300, 60));  // (the disc's title logo, when the player has it and wants it)

  // status, in cells like the game's music list
  Section(gr, L"Status", kIn0, 396, 300);
  float y = 424;
  auto cell = [&](const std::wstring& s, int ok) {  // ok: 1 tick, 0 cross, -1 none
    st::Cell(gr, RectF(kIn0, y, 400, 34), false);  // 400: "HD textures off · VRAM Auto (3.0 GB)" fits in es/fr/pt/it too
    if (ok >= 0) st::Mark(gr, kIn0 + 10, y + 8, 18, ok == 1);
    st::Plain(gr, s, RectF(kIn0 + (ok >= 0 ? 38 : 14), y, ok >= 0 ? 356.0f : 380.0f, 34), 16, pal.text);
    y += 36;
  };
  const bool disc = g.disc.state == DiscState::Ok;
  cell(!disc ? L"No disc chosen" : g.cfg.verified ? L"Disc checked" : L"Disc found", disc ? 1 : 0);
  if (!disc) cell(L"Not prepared yet", 0);
  else if (g.pkg == Pkg::Ok) cell(L"Game prepared", 1);
  else if (g.pkg == Pkg::Checking || g.pkg == Pkg::Unknown) cell(L"Checking the game...", -1);
  else cell(g.pkg == Pkg::Missing ? L"Not prepared yet" : L"New version: prepare again", 0);
  cell(F(L"Internal resolution {0}x  ·  {1} fps  ·  {2}",
         {std::to_wstring(DrawScaleChosen()), framerate::FpsText(g.set.frameRate), T(ui::Setting(6).names[g.set.aspect])}), -1);
  {  // the HD texture pack's scale and the video memory it may take; what the last race really drew at when the game lowered it
    const int pack = TexturesInt(L"replace", 1) != 0 ? PackScale() : 0;
    cell(F(L"HD textures {0}  ·  VRAM {1}", {pack ? std::to_wstring(pack) + L"x" : std::wstring(T(L"off")), VramText(MemoryInt(L"hd_vram_mb"))}), -1);
    const int last = IniInt(L"status", L"draw_scale", 0);
    if (last > 0 && last < DrawScaleChosen())
      st::Plain(gr, F(L"(last race: {0}x, lowered automatically)", {std::to_wstring(last)}), RectF(kIn0 + 4, y + 2, 360, 22), 14, pal.orangeHi);
  }

  const float rx = kIn0 + 420, rw = kIn1 - rx;
  if (!g.problem.empty()) {
    Section(gr, L"Something went wrong", rx, 396, rw);
    st::Cell(gr, RectF(rx, 424, rw, 70), false);
    st::Mark(gr, rx + 10, 436, 18, false);
    st::Plain(gr, g.problem, RectF(rx + 38, 426, rw - 50, 66), 15, pal.text, Align::Left, true);
    // (About has the same two actions; they stay here too, Secondary, while there is a problem to report)
    Button(gr, kHomeLog, RectF(rx, 494 + hp2layout::kGapS, 220, 40), L"Open Log", 2, 0, 20);
    Button(gr, kHomeReport, RectF(rx + 220 + hp2layout::kGapS, 494 + hp2layout::kGapS, 250, 40), L"Report a Problem", 2, 1, 20);
  } else {
    Section(gr, L"In the game", rx, 396, rw);
    const wchar_t* keys[][2] = {{L"F1", L"Settings and Quit game"}, {L"F12", L"Screenshot"}, {L"Alt+Enter", L"Full screen"},
                                {L"Select + Start", L"Settings (controller)"}};
    float ky = 424;
    for (const auto& k : keys) {
      st::Cell(gr, RectF(rx, ky, rw, 34), false);
      st::Item(gr, k[0], RectF(rx + 14, ky, 150, 34), 18, false);
      st::Plain(gr, k[1], RectF(rx + 170, ky, rw - 180, 34), 16, pal.text);
      ky += 36;
    }
  }
}

void RoundedEdge(Graphics& gr, const RectF& r, float radius, ARGB c, float width) {
  GraphicsPath p;
  const float d = radius * 2;
  p.AddArc(r.X, r.Y, d, d, 180, 90);
  p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
  p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
  p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
  p.CloseFigure();
  Pen pen(Color(c), width);
  gr.DrawPath(&pen, &p);
}

// The New layout's first screen: one large Play, one status block, and a button for everything the launcher has (the Classic
// rail's pages and the Classic first screen's actions). The inner pages are the same in both layouts.
void PaintHomeNew(Graphics& gr) {
  HeroInPanel(gr);
  const bool preparing = JobIs(Job::Prepare);
  const bool noDisc = g.disc.state != DiscState::Ok;
  const bool needPrep = !noDisc && (g.pkg == Pkg::Missing || g.pkg == Pkg::Stale);
  const float x0 = kNewPanelX + 24, x1 = kPanelR - 24, w = x1 - x0;

  const RectF play(x0, 156, 752, 112);
  const bool f = Add(kPlay, play, 0, 0);
  FxRow(gr, kPlay, play, f);
  if (!preparing && !f) {
    GraphicsPath p;
    const float d = 12;
    p.AddArc(play.X, play.Y, d, d, 180, 90);
    p.AddArc(play.GetRight() - d, play.Y, d, d, 270, 90);
    p.AddArc(play.GetRight() - d, play.GetBottom() - d, d, d, 0, 90);
    p.AddArc(play.X, play.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
    SolidBrush fill{Color(g.theme.btn.primaryFill)};
    gr.FillPath(&fill, &p);
  }
  RoundedEdge(gr, play, 6, f ? pal.orange : g.theme.btn.primaryEdge, f ? 2.0f : 1.0f);
  if (preparing) {
    st::Item(gr, L"Preparing...", RectF(play.X + 28, play.Y + 12, 690, 56), 44, true);
    st::Progress(gr, RectF(play.X + 28, play.Y + 76, 690, 16), g.job.fraction);
  } else {
    MenuText(gr, kPlay, noDisc ? L"Choose your disc" : needPrep ? L"Prepare & Play" : L"Play", RectF(play.X + 28, play.Y, 600, play.Height),
             noDisc || needPrep ? 56.0f : 74.0f, f, f ? pal.orange : g.theme.btn.primaryText, Align::Left, 0.12f);
    Chevrons(gr, play.GetRight() - 104, play.Y + 34, 44, f ? pal.orange : g.theme.btn.primaryText, 3, 0.3f);
  }
  PaintProfileSwitch(gr, RectF(x0 + 768, 156, w - 768, 112));

  // status: what matters, in three lines
  const bool disc = !noDisc;
  const std::wstring state =
      std::wstring(T(!disc ? L"No disc chosen" : g.cfg.verified ? L"Disc checked" : L"Disc found")) + L"  ·  " +
      T(!disc ? L"Not prepared yet" : g.pkg == Pkg::Ok ? L"Game prepared" : g.pkg == Pkg::Checking || g.pkg == Pkg::Unknown ? L"Checking the game..."
        : g.pkg == Pkg::Missing ? L"Not prepared yet" : L"New version: prepare again");
  const int pack = TexturesInt(L"replace", 1) != 0 ? PackScale() : 0;
  const std::wstring picture =
      F(L"Internal resolution {0}x  ·  {1} fps  ·  {2}",
        {std::to_wstring(DrawScaleChosen()), framerate::FpsText(g.set.frameRate), T(ui::Setting(6).names[g.set.aspect])}) +
      L"  ·  " + F(L"HD textures {0}  ·  VRAM {1}", {pack ? std::to_wstring(pack) + L"x" : std::wstring(T(L"off")), VramText(MemoryInt(L"hd_vram_mb"))});
  std::wstring stats = g.cfg.sessions ? F(L"Last played {0}  ·  {1} behind the wheel", {FormatAgo(g.cfg.lastPlayed), FormatDuration(g.cfg.playedSeconds)})
                                      : std::wstring(T(L"Not played yet - have a good race!"));
  const int last = IniInt(L"status", L"draw_scale", 0);
  if (last > 0 && last < DrawScaleChosen()) stats += L"  " + F(L"(last race: {0}x, lowered automatically)", {std::to_wstring(last)});
  st::Cell(gr, RectF(x0, 280, w, 84), false);
  st::Mark(gr, x0 + 14, 290, 18, disc && g.pkg == Pkg::Ok);
  st::Plain(gr, state, RectF(x0 + 42, 285, w - 56, 28), 18, pal.text);
  st::Plain(gr, picture, RectF(x0 + 42, 312, w - 56, 24), 16, pal.text);
  st::Plain(gr, stats, RectF(x0 + 42, 336, w - 56, 24), 16, pal.dim);

  // every page of the launcher, in the rail's order
  const struct { Page page; const wchar_t* name; } pages[] = {
      {Page::Display, L"Display"}, {Page::Performance, L"Performance"}, {Page::Controls, L"Controls"}, {Page::Audio, L"Audio"},
      {Page::Textures, L"HD Textures"}, {Page::Launcher, L"Launcher"}, {Page::Saves, L"Saves"}, {Page::Screenshots, L"Screenshots"},
      {Page::Setup, L"Setup"}, {Page::About, L"About"}};
  const float gap = 10, bw = (w - 4 * gap) / 5;
  for (int i = 0; i < 10; ++i)
    Button(gr, kRail + static_cast<int>(pages[i].page), RectF(x0 + static_cast<float>(i % 5) * (bw + gap), 376 + static_cast<float>(i / 5) * 56.0f, bw, 48),
           pages[i].name, 1 + i / 5, i % 5, 22);
  const auto tool = [&](int i) { return RectF(x0 + static_cast<float>(i) * (bw + gap), 494, bw, 40); };
  Button(gr, kHomeFolder, tool(0), L"Game Folder", 3, 0, 19);
  Button(gr, kHomeSetupAgain, tool(1), L"Run Setup Again", 3, 1, 19);
  Button(gr, kHomeFeedback, tool(2), L"Send Feedback", 3, 2, 19);
  if (!g.problem.empty()) {
    Button(gr, kHomeLog, tool(3), L"Open Log", 3, 3, 19);
    Button(gr, kHomeReport, tool(4), L"Report a Problem", 3, 4, 19);
  }
  Button(gr, kHomeStraight, RectF(x0, 546, 560, 40),
         std::wstring(T(L"Go straight to the game next time")) + L":  " + T(g.cfg.straightToGame ? L"On" : L"Off"), 4, 0, 19, true, Align::Left);
  st::Plain(gr, T(L"Hold Shift while the launcher opens to stay in it."), RectF(x0 + 576, 546, w - 576, 40), 16, pal.dim, Align::Left, true);
  if (!g.problem.empty()) {
    st::Mark(gr, x0 + 4, 598, 18, false);
    st::Plain(gr, g.problem, RectF(x0 + 32, 590, w - 32, 40), 14, pal.text, Align::Left, true);
  } else {
    st::Plain(gr, std::wstring(T(L"In the game")) + L":  F1  " + T(L"Settings and Quit game") + L"  ·  F12  " + T(L"Screenshot") + L"  ·  Alt+Enter  " +
                      T(L"Full screen") + L"  ·  Select + Start  " + T(L"Settings (controller)"),
              RectF(x0 + 4, 592, w - 8, 36), 16, pal.dim, Align::Left, true);
  }
}

// Starts a scrolled, scaled page: clips to `vp` and applies the Interface Scale and the scroll offset to what is drawn next (the
// widgets added meanwhile follow, see Add). Returns the state to give back to EndView.
GraphicsState BeginView(Graphics& gr, const RectF& vp) {
  if (vw.page != g.page) {
    vw.page = g.page;
    vw.scroll = vw.target = vw.maxScroll = 0;
    vw.lastFocus = -1;
  }
  vw.active = true;
  vw.dy = 0;
  vw.s = uiscale::Factor(g.cfg.uiScale);
  vw.vp = vp;
  vw.ox = kIn0;
  vw.oy = vp.Y;
  vw.scroll = std::clamp(vw.scroll, 0.0f, vw.maxScroll);
  vw.target = std::clamp(vw.target, 0.0f, vw.maxScroll);
  const GraphicsState saved = gr.Save();
  gr.SetClip(vp, CombineModeIntersect);
  gr.TranslateTransform(vw.ox * (1.0f - vw.s), vw.oy * (1.0f - vw.s) - vw.scroll);
  gr.ScaleTransform(vw.s, vw.s);
  return saved;
}
// Ends it: the discreet scrollbar at the panel's right edge, and the scroll limit for the next frame (vw.bottom: the content's end).
void EndView(Graphics& gr, GraphicsState saved) {
  gr.Restore(saved);
  vw.active = false;
  vw.dy = 0;
  const float contentH = (vw.bottom - vw.oy) * vw.s;
  const float maxScroll = uiscale::MaxScroll(contentH, vw.vp.Height);
  if (std::fabs(maxScroll - vw.maxScroll) > 0.5f) {
    vw.maxScroll = maxScroll;
    vw.scroll = std::min(vw.scroll, maxScroll);  // (a group closed: the page never stays scrolled past its new end)
    vw.target = std::min(vw.target, maxScroll);
    g.dirty = true;
  }
  if (maxScroll <= 0.0f) return;
  const float trackY = vw.vp.Y + 4, trackH = vw.vp.Height - 8, x = kPanelR - 11;
  const float thumbH = std::max(28.0f, trackH * vw.vp.Height / (vw.vp.Height + maxScroll));
  const float thumbY = trackY + (trackH - thumbH) * (maxScroll > 0 ? vw.scroll / maxScroll : 0.0f);
  SolidBrush track(Ca(pal.steel, 80)), thumb(Ca(pal.orange, 190));
  gr.FillRectangle(&track, x, trackY, 4.0f, trackH);
  gr.FillRectangle(&thumb, x, thumbY, 4.0f, thumbH);
}
// Brings the focused control into the viewport (keyboard / controller movement; the mouse never chases its own hover).
void FollowFocus() {
  const bool wasMouse = vw.mouseFocus;
  vw.mouseFocus = false;
  const Widget* w = Find(g.focus);
  if (!w || w->clip.Width <= 0) return;
  if (g.focus != vw.lastFocus && !wasMouse) {
    const float top = vw.vp.Y + 6, bottom = vw.vp.GetBottom() - 6;
    if (w->r.Y < top) vw.target = std::clamp(vw.scroll + (w->r.Y - top), 0.0f, vw.maxScroll);
    else if (w->r.GetBottom() > bottom) vw.target = std::clamp(vw.scroll + (w->r.GetBottom() - bottom), 0.0f, vw.maxScroll);
    if (vw.target != vw.scroll) g.dirty = true;
  }
  vw.lastFocus = g.focus;
}

struct SettingRow {
  int setting;        // index into ui::Setting(), -1: the launcher's own "after the game", -2: its background
  const wchar_t* key; // the setting's ini key (checked against ui::Setting() by the self-test: the indices cannot drift)
  Page page;          // the page it is shown on: Display, Performance, Controls (below the key table), Audio, Launcher
  const wchar_t* help;
};
// The frame-rate row's help while "120 FPS (Experimental)" is chosen (in place of the 30 / 60 text).
const wchar_t* const kHelpFrameRate120 =
    L"Experimental: shows the same frame again at 120+ Hz; game speed stays 60, no interpolation. Falls back to 60 if the screen can't.";
const SettingRow kRows[] = {
    {-3, L"", Page::Performance,
     L"Sets resolution, frame rate, filtering and the texture pack's quality together for a kind of PC. Minimum suits two-core PCs "
     L"and older graphics, Ultra needs a fast graphics card. The diamond marks what suits this PC; changing any option below by hand "
     L"shows Custom."},
    {1, L"resolution", Page::Performance,
     L"Renders the game at a multiple of the PS2's resolution and averages it down to your screen (supersampling): "
     L"higher is sharper and smoother, and needs a faster graphics card. If the game stutters, choose a lower one."},
    {2, L"framerate", Page::Performance, L"60 doubles the PlayStation 2's 30 frames per second in races, with the game at its normal speed. 30 is the original."},
    {6, L"aspect_ratio", Page::Display,
     L"16:9 shows a wider view in races and keeps the menus' shape. Changing between 16:9 and 4:3 takes effect the next "
     L"time the game starts."},
    {3, L"fullscreen", Page::Display, L"Full screen covers the whole monitor. In the game, Alt+Enter or F11 switches at any time."},
    {-19, L"", Page::Display,
     L"Which monitor the game opens on. Auto uses your main monitor. If the chosen monitor is unplugged, the main one is used and your "
     L"choice is kept for when it returns. In the game, F1 changes it at once."},
    {4, L"vsync", Page::Performance, L"On: steady motion without tearing. Off: slightly lower delay; the picture may tear."},
    {-7, L"", Page::Display,
     L"Km/h or mph on the speedometer and in the menus. Auto follows your PC's region (the United Kingdom and the United States "
     L"use mph). Takes effect the next time the game starts; a profile the game already saved keeps its own choice with Auto."},
    {5, L"filter", Page::Display, L"How the picture is scaled to your screen. Sharp bilinear keeps it crisp without jagged edges."},
    {11, L"sharpen", Page::Display, L"Adds contrast to edges. Off or Low suits most screens; higher values can make edges shimmer."},
    {12, L"scanlines", Page::Display, L"Darkens alternate lines like a CRT television."},
    {13, L"antialiasing", Page::Performance,
     L"Smooths jagged edges (FXAA). Works at every internal resolution; at the highest ones the picture is already "
     L"smooth, so the difference is small."},
    {10, L"anisotropic", Page::Performance,
     L"Keeps textures on the road and other surfaces at a slant sharp into the distance instead of smearing them (texture packs "
     L"only). Off is the old smoother look; higher costs a little speed."},
    {7, L"side_bars", Page::Display,
     L"In 16:9, the menus and movies keep their 4:3 shape. Matched edges continues the picture's own edge colours into the side "
     L"bars; Black leaves them plain."},
    {8, L"hud_edges", Page::Display,
     L"In 16:9 races, puts the speedometer and the other HUD elements at the screen's edges, where the 4:3 picture had them, "
     L"instead of squeezed towards the middle."},
    {9, L"letterbox_wide", Page::Display,
     L"In 16:9, the game's own black bars (pre-race camera, countdown) run across the whole screen. Off keeps them as wide as "
     L"the 4:3 picture."},
    {17, L"lowres_dust", Page::Performance,
     L"Draws thick dust and smoke at half the internal resolution, so that 4x and higher keep their frame rate through a cloud. The "
     L"edges of the cloud look a little softer. Off draws everything at full resolution. Also in the game's F1 menu."},
    {0, L"renderer", Page::Performance,
     L"GPU draws the game with your graphics card (fast, with every picture option). Software is a slower reference "
     L"kept for comparison."},
    {15, L"language", Page::Launcher, L"The language of the launcher and of the in-game settings menu. The game's own text stays as it is on your disc."},
    {16, L"mouse_menus", Page::Controls,
     L"With the mouse, the game's own menus follow the pointer: hovering a line selects it, a left click accepts, a right click goes "
     L"back, and the wheel changes the selected value. The keyboard and the controller still work and take over at once."},
    {-1, L"", Page::Launcher, L"What happens when you quit the game: come back to this launcher, or close it too."},
    {-2, L"", Page::Launcher, L"Behind this window: a slow slideshow of your screenshots (the picture follows the mouse a little), or the plain blueprint grid."},
    {-4, L"", Page::Launcher,
     L"The look of the launcher. Game UI Inspired is the style of the game's own menus; Simple Game UI keeps its colours, flat and clean; "
     L"System UI follows Windows 11, with your accent colour."},
    {-5, L"", Page::Launcher, L"Light or dark for System UI. Auto follows Windows (read when the launcher starts). The other two looks are always dark."},
    {-8, L"", Page::Launcher,
     L"Scales the launcher's text, buttons and spacing inside the window (75% to 150%). Larger values render sharper, bigger text; "
     L"smaller values fit more options on screen."},
    {-9, L"", Page::Launcher,
     L"A slow, looping camera movement over the background pictures, with a dark vignette that keeps the text easy to read. Off "
     L"keeps the picture still. Not used while Reduce animations and effects is on."},
    {-14, L"", Page::Controls,
     L"How far a controller stick must move from the centre before the game notices it (0% to 40%). Raise it if the car drifts or the menu "
     L"moves by itself; lower it for a very precise stick. Past the dead zone the stick still reaches its full range."},
    {-16, L"", Page::Controls,
     L"How strongly the controller vibrates when the game asks for it, in crashes and on rough ground. Off turns the vibration off here; the game's own Vibration option must be on as well."},
    {-17, L"", Page::Controls,
     L"Shows the game's controls (for your keyboard or controller) for a few seconds each time the game starts. In the game: F1, Controls tab."},
    {-10, L"", Page::Audio, L"The overall loudness of the game: music, sound effects and radio together. Changes apply at once in the game."},
    {-11, L"", Page::Audio, L"The loudness of the music, including the sound of the movies. 0% turns it off."},
    {-12, L"", Page::Audio, L"The loudness of engines, tyres, crashes and the other sound effects."},
    {-13, L"", Page::Audio, L"The loudness of the police radio and the other spoken voices."},
    {-6, L"", Page::Launcher,
     L"Turns off the launcher's background motion, zoom effects and translucency for snappier menus on slow PCs. Applies to the "
     L"launcher only. In the game, F1 sets animations (System) and frame rate (Performance)."},
    {-18, L"", Page::Launcher,
     L"How the launcher changes from one page to another. Slide is the subtle default; Game imitates the game's own menus, with the "
     L"rows landing one after another. Off is instant, and Reduce animations and effects turns every transition off."},
    {-15, L"", Page::Launcher,
     L"Artwork is read from your own disc and kept only on this PC. Off: the launcher uses only its own drawn art."},
    {-20, L"", Page::Launcher, L"New has a first screen with a large Play button and a button for every page. Classic is the earlier arrangement, with the menu at the left."},
    {-21, L"", Page::Launcher, L"Opening the launcher starts the game. To stay in the launcher, hold Shift while it opens, or press any key or button in the first moment."},
};
constexpr int kRowCount = static_cast<int>(sizeof kRows / sizeof kRows[0]);

// The Audio group's rows (-10 .. -13): Master, Music, Effects, Radio; the value is shown in steps of 5 % (hp2native.ini [audio]).
const wchar_t* const kAudioLabels[4] = {L"Master Volume", L"Music Volume", L"Effects Volume", L"Radio Volume"};
bool IsAudioRow(int setting) { return setting <= -10 && setting >= -13; }
bool IsDeadzoneRow(int setting) { return setting == -14; }  // General: the pad sticks' dead zone, 0..40 % in 5 % steps ([controls] deadzone)
bool IsRumbleRow(int setting) { return setting == -16; }  // General: controller vibration strength, Off / 25 .. 100 % ([controls] rumble)
bool IsCardRow(int setting) { return setting == -17; }  // General: the controls card shown at the start of the game ([overlay] startup_controls)
bool StartupCardOn() { return IniInt(L"overlay", L"startup_controls", 1) != 0; }  // (cached: no disk read while painting)
void SetStartupCard(bool on) {
  overlayini::SaveStartupCard(g.ini, on ? 1 : 0);
  IniDirty();
}
void SetRumble(int percent) {
  g.set.rumble = rumble::Clamp(percent);
  ui::Save(g.set);
  IniDirty();
}
void SetDeadzone(int percent) {
  g.set.deadzone = deadzone::Clamp(percent);
  ui::Save(g.set);
  IniDirty();
}
void SetVolume(int which, int percent) {
  *g.set.vol.Field(which) = audiogain::Clamp(percent);
  ui::Save(g.set);
  IniDirty();
}

// Disc Artwork switched (Settings): on starts the extraction when it was not done this session; off only stops the UI using it.
void DiscArtToggled();
int SetShortcutIcons(bool disc);
void ApplyWindowIcon();  // (defined after MakeIcon)

int RowValue(int row, int** field, int* count) {
  if (IsCardRow(kRows[row].setting)) {  // Off / On ([overlay] startup_controls)
    if (field) *field = nullptr;
    if (count) *count = 2;
    return StartupCardOn() ? 1 : 0;
  }
  if (IsRumbleRow(kRows[row].setting)) {
    if (field) *field = nullptr;
    if (count) *count = rumble::kMax / rumble::kStep + 1;
    return (rumble::Clamp(g.set.rumble) + rumble::kStep / 2) / rumble::kStep;
  }
  if (IsDeadzoneRow(kRows[row].setting)) {
    if (field) *field = nullptr;
    if (count) *count = deadzone::kMax / deadzone::kStep + 1;
    return (deadzone::Clamp(g.set.deadzone) + deadzone::kStep / 2) / deadzone::kStep;  // (the 21 % default shows as the nearest step, 20 %)
  }
  if (IsAudioRow(kRows[row].setting)) {
    if (field) *field = nullptr;
    if (count) *count = audiogain::kMax / audiogain::kStep + 1;
    return *g.set.vol.Field(-10 - kRows[row].setting) / audiogain::kStep;
  }
  if (kRows[row].setting == -3) {  // the performance preset: derived from the options (no field of its own)
    if (field) *field = nullptr;
    if (count) *count = hw::kPresetCount + 1;
    return CurrentPreset();
  }
  if (kRows[row].setting == -6) {  // Reduce animations and effects: on / off (the ini holds a third state, "not asked yet", which shows as off)
    if (field) *field = nullptr;
    if (count) *count = 2;
    return g.perf ? 1 : 0;
  }
  if (kRows[row].setting == -18) {  // Page Transitions: pagetrans::Style index ([launcher] page_transition)
    if (field) *field = &g.cfg.pageTransition;
    if (count) *count = pagetrans::kStyleCount;
    return std::clamp(g.cfg.pageTransition, 0, pagetrans::kStyleCount - 1);
  }
  if (kRows[row].setting == -8) {  // Interface Scale: the index of the step (cfg.uiScale holds the percent)
    if (field) *field = nullptr;
    if (count) *count = uiscale::kStepCount;
    return uiscale::IndexOf(g.cfg.uiScale);
  }
  if (kRows[row].setting == -15) {  // Disc Artwork: Off / On
    if (field) *field = &g.cfg.useDiscArt;
    if (count) *count = 2;
    return g.cfg.useDiscArt ? 1 : 0;
  }
  if (kRows[row].setting == -9) {  // Cinematic Background: Off / On
    if (field) *field = &g.cfg.cinematic;
    if (count) *count = 2;
    return g.cfg.cinematic ? 1 : 0;
  }
  if (kRows[row].setting == -19) {  // Monitor: Auto + the connected monitors; saved by identity in [display] (ui::Save)
    const int n = ui::MonitorOptionCount();
    g.set.monitor = std::clamp(g.set.monitor, 0, n - 1);
    if (field) *field = &g.set.monitor;
    if (count) *count = n;
    return g.set.monitor;
  }
  if (kRows[row].setting == -20 || kRows[row].setting == -21) {  // layout (New / Classic), straight to the game
    int& v = kRows[row].setting == -20 ? g.cfg.layout : g.cfg.straightToGame;
    if (field) *field = &v;
    if (count) *count = 2;
    return v;
  }
  if (kRows[row].setting == -7) {  // speed units: [game] speed_units in hp2native.ini
    if (field) *field = &g.speedUnits;
    if (count) *count = 3;
    return g.speedUnits;
  }
  if (kRows[row].setting < 0) {
    int& v = kRows[row].setting == -2 ? g.cfg.classicBackground : kRows[row].setting == -4 ? g.cfg.theme : kRows[row].setting == -5 ? g.cfg.systemMode : g.cfg.afterGame;
    if (field) *field = &v;
    if (count) *count = kRows[row].setting == -4 || kRows[row].setting == -5 ? 3 : 2;
    return v;
  }
  const ui::SettingInfo& s = ui::Setting(kRows[row].setting);
  if (field) *field = &(g.set.*s.field);
  if (count) *count = s.count;
  return g.set.*s.field;
}

std::wstring RowLabel(int r) {
  if (kRows[r].setting == -20) return L"Layout";
  if (kRows[r].setting == -21) return L"Go straight to the game";
  return kRows[r].setting == 1 ? L"Picture Quality" : kRows[r].setting == -3 ? L"Performance Preset" : kRows[r].setting == -2 ? L"Launcher Background"
         : kRows[r].setting == -19 ? L"Monitor" : kRows[r].setting == -7 ? L"Speed Units" : kRows[r].setting == -4 ? L"Theme" : kRows[r].setting == -5 ? L"Appearance" : kRows[r].setting == -6 ? L"Reduce animations and effects"
         : kRows[r].setting == -18 ? L"Page Transitions"
         : kRows[r].setting == -8 ? L"Interface Scale" : kRows[r].setting == -9 ? L"Cinematic Background" : kRows[r].setting == -15 ? L"Disc Artwork"
         : IsAudioRow(kRows[r].setting) ? kAudioLabels[-10 - kRows[r].setting]
         : IsDeadzoneRow(kRows[r].setting) ? L"Stick Deadzone"
         : IsRumbleRow(kRows[r].setting) ? L"Vibration"
         : IsCardRow(kRows[r].setting) ? L"Controls card at start"
         : kRows[r].setting < 0 ? L"After the Game Closes" : ui::Setting(kRows[r].setting).label;
}

// The arrow at the right end of a dropdown row (up while its list is open).
void DropArrow(Graphics& gr, int id, const RectF& r, bool focused) {
  const bool open = g.drop.id == id;
  st::Arrow(gr, r.GetRight() - 16, r.Y + r.Height / 2, 9, focused || open ? pal.orangeHi : pal.dim, open);
}

// The compact box of a dropdown row's value, right-aligned in the row (page units): as wide as the value needs, never wider than the
// room after `colLeft` (the end of the setting-name column).
RectF ValueBox(Graphics& gr, const RectF& row, const std::wstring& value, float size, float colLeft) {
  const float room = std::max(100.0f, row.GetRight() - 6 - colLeft);
  const float wBox = std::clamp(st::ItemWidth(gr, value, size) + 46, 100.0f, room);
  return RectF(row.GetRight() - 6 - wBox, row.Y, wBox, row.Height);
}
// Draws the box (a quiet cell) behind the value.
void ValueBoxFrame(Graphics& gr, const RectF& box, bool focused) {
  Pen edge(Ca(focused ? pal.orange : pal.steelHi, focused ? 200 : 110), 1.0f);
  gr.DrawRectangle(&edge, box.X + 0.5f, box.Y + 2.5f, box.Width - 1.0f, box.Height - 5.0f);
}

// A small padlock (the options PlayStation 2 Native Edition fixes).
void LockIcon(Graphics& gr, float x, float y, ARGB c) {
  Pen arc(Color(c), 1.6f);
  gr.DrawArc(&arc, x + 2, y, 8.0f, 9.0f, 180.0f, 180.0f);
  SolidBrush body{Color(c)};
  gr.FillRectangle(&body, x, y + 5.0f, 12.0f, 8.0f);
}

int g_settingsFocusRow = -1;    // the row under the focus (the explanation plate is drawn outside the scrolled view)

// Opens / closes a collapsible group (Setup's Versions and Storage, Textures' Advanced; the choice is kept in launcher.ini).
void ToggleGroup(int group) {
  if (!hp2groups::Collapsible(group)) return;
  CloseDrop();
  g.armed = -1;  // (a "press again" button inside a group that folds away is disarmed)
  g.cfg.groupsOpen = hp2groups::Toggle(g.cfg.groupsOpen, group);
  SaveConfig(g.paths, g.cfg);
  if (group == hp2groups::kStorage && hp2groups::IsOpen(g.cfg.groupsOpen, group)) StartMeasure();  // (the numbers are measured when the group is shown)
  g.dirty = true;
}

// A group's header: the triangle (right: closed, down: open), the title with its option count, a thin rule under it. The Picture group
// is always open: no triangle, nothing to press. `note` is a short remark at the right end.
void GroupHeader(Graphics& gr, int group, int count, bool open, const RectF& r, bool f, const std::wstring& note) {
  const bool fold = hp2groups::Collapsible(group);
  const int id = kSetGroup + group;
  const ARGB tone = f ? pal.orangeHi : pal.orange;
  if (fold) FxRow(gr, id, r, f);
  const float cx = r.X + 11, cy = r.Y + r.Height / 2;
  SolidBrush mark(fold ? Color(tone) : Ca(pal.steelHi, 200));
  if (!fold) {
    gr.FillRectangle(&mark, cx - 3, cy - 3, 6.0f, 6.0f);
  } else if (open) {
    const PointF tri[] = {{cx - 5, cy - 3}, {cx + 5, cy - 3}, {cx, cy + 4}};
    gr.FillPolygon(&mark, tri, 3);
  } else {
    const PointF tri[] = {{cx - 3, cy - 5}, {cx - 3, cy + 5}, {cx + 4, cy}};
    gr.FillPolygon(&mark, tri, 3);
  }
  const std::wstring title = T(hp2groups::Title(group));
  const RectF text(r.X + 22, r.Y, r.Width - 22, r.Height);
  MenuText(gr, id, title, text, 22, f, tone, Align::Left);
  if (fold) st::Plain(gr, L"(" + std::to_wstring(count) + L")", RectF(r.X + 22 + st::ItemWidth(gr, title, 22) + 10, r.Y, 60, r.Height), 16, pal.dim);
  if (!note.empty()) st::Plain(gr, note, RectF(r.GetRight() - 230, r.Y, 224, r.Height), 14, pal.dim, Align::Right);
  Pen rule(Ca(tone, f ? 170 : 110), 1.0f);
  gr.DrawLine(&rule, r.X, r.GetBottom() + 1.5f, r.GetRight(), r.GetBottom() + 1.5f);
}

// The 16:9 layout rows (side bars, HUD at the edges, wide letterbox): dimmed while the picture is 4:3.
bool IsLayoutRow(int setting) { return setting >= 7 && setting <= 9; }

// One settings row: the name at the left, the value box at the right, a padlock when PlayStation 2 Native Edition fixes it. `nav` is
// its keyboard / controller order. Returns true when it has the focus.
bool PaintSettingRow(Graphics& gr, int r, const RectF& row, int nav, bool dim169) {
  const float x = row.X, y = row.Y, w = row.Width, rowH = row.Height;
  int count = 0;
  const int v = RowValue(r, nullptr, &count);
  const int setting = kRows[r].setting;
  std::wstring value = setting == 1    ? QualityLabel(v, false)
                       : setting == -3 ? kPresetNames[v]
                       : setting == -2 ? (v ? L"Classic" : L"Screenshots")
                       : setting == -20 ? (v ? L"Classic" : L"New")
                       : setting == -21 ? (v ? L"On" : L"Off")
                       : setting == -4 ? ui::ThemeAt(static_cast<ui::ThemeKind>(v)).name
                       : setting == -5 ? (v == 1 ? ThemeLight() : v == 2 ? L"Dark" : L"Auto")
                       : setting == -6 ? (v ? L"On" : L"Off")
                       : setting == -8 ? std::to_wstring(uiscale::kSteps[std::clamp(v, 0, uiscale::kStepCount - 1)]) + L"%"
                       : setting == -9 ? (v ? L"On" : L"Off")
                       : setting == -15 ? (v ? L"On" : L"Off")
                       : setting == -19 ? ui::MonitorOptionLabel(v)
                       : setting == -7 ? kSpeedNames[v]
                       : setting == -18 ? kTransitionNames[v]
                       : IsAudioRow(setting) ? std::to_wstring(v * audiogain::kStep) + L"%"
                       : IsDeadzoneRow(setting) ? std::to_wstring(v * deadzone::kStep) + L"%"
                       : IsRumbleRow(setting) ? (v == 0 ? L"Off" : std::to_wstring(v * rumble::kStep) + L"%")
                       : IsCardRow(setting) ? (v ? L"On" : L"Off")
                       : setting < 0   ? (v ? L"Close the launcher" : L"Show the launcher")
                                       : ui::Setting(setting).names[v];
  const float nameEnd = x + w * 0.34f;  // the setting-name column ends here: a list never reaches left of it
  const RectF boxR = ValueBox(gr, row, value, 20, nameEnd);
  const RectF valueR(boxR.X + 6, y, boxR.Width - 36, rowH);
  const bool f = Add(kSetRow + r, row, nav, 0, true, boxR, nameEnd);
  FxRow(gr, kSetRow + r, row, f);
  if (f && hp2style::look.kind != hp2style::LookKind::System) {  // the selection: an amber bar at the left edge on top of the orange lettering and underline
    SolidBrush bar{Color(pal.orangeHi)};
    gr.FillRectangle(&bar, row.X, row.Y, 4.0f, row.Height);
  }
  const bool locked = RowLocked(setting);  // PlayStation 2 Native Edition fixes it: greyed, with a small padlock instead of the arrow
  const bool dimmed = !locked && dim169 && IsLayoutRow(setting);
  // the label gets the room the value leaves it (a long translation shrinks to 78 %, then is cut with "...")
  const float labW = std::max(80.0f, boxR.X - 12 - (x + 16));  // the room the value box leaves the label; it is fitted into it and drawn in it
  const st::FitResult lab = st::FitOutlined(gr, RowLabel(r), labW, 20);
  if (locked) {
    st::Outlined(gr, lab.text, RectF(x + 16, y, labW, rowH), st::ItemFamily(), FontStyleBold, lab.size, f ? pal.dim : pal.faint, Align::Left, 0.0f);
    st::Outlined(gr, value, RectF(x + w * 0.34f, y, w * 0.66f - 34, rowH), st::ItemFamily(), FontStyleBold, 20, f ? pal.dim : pal.faint, Align::Right, 0.0f);
    LockIcon(gr, row.GetRight() - 22, y + rowH / 2 - 7, f ? pal.dim : pal.faint);
  } else if (dimmed) {  // still changeable, drawn quiet
    st::Outlined(gr, lab.text, RectF(x + 16, y, labW, rowH), st::ItemFamily(), FontStyleBold, lab.size, f ? pal.dim : pal.faint, Align::Left, 0.0f);
    ValueBoxFrame(gr, boxR, f || g.drop.id == kSetRow + r);
    st::Outlined(gr, value, valueR, st::ItemFamily(), FontStyleBold, 20, f ? pal.dim : pal.faint, Align::Right, 0.0f);
    DropArrow(gr, kSetRow + r, boxR, false);
  } else {
    MenuItem(gr, kSetRow + r, lab.text, RectF(x + 16, y, labW, rowH), lab.size, f, Align::Left);
    // the value is the brightest text of the row (white-silver), so it reads at a glance against the dimmer label
    ValueBoxFrame(gr, boxR, f || g.drop.id == kSetRow + r);
    st::Outlined(gr, value, valueR, st::ItemFamily(), FontStyleBold, 20, f ? pal.orangeHi : pal.value, Align::Right, 0.0f);
    DropArrow(gr, kSetRow + r, boxR, f);
  }
  if (((setting == 1 && v == g.recommended) || (setting == -3 && v == static_cast<int>(g.rec.preset))) && !f) {  // a small amber diamond: the choice recommended for this PC
    const float cy = y + rowH / 2;
    const PointF d[] = {{x + 8, cy}, {x + 12, cy - 4}, {x + 16, cy}, {x + 12, cy + 4}};
    SolidBrush amber{Color(pal.orangeHi)};
    gr.FillPolygon(&amber, d, 4);
  }
  if (f) g_settingsFocusRow = r;
  return f;
}

// The first row of kRows shown on `page` (-1: none).
int FirstRowOf(Page page) {
  for (int r = 0; r < kRowCount; ++r)
    if (kRows[r].page == page) return r;
  return -1;
}

// Display, Performance, Audio and Launcher: the rows of kRows that belong to the page (ADR 0039 addendum, settings by task), in two
// columns in reading order (Up/Down walk them in that order; one column when a large Interface Scale stacks them); the explanation of
// the focused row on a plate along the bottom. Display and Performance end with Reset to Defaults (or the Native Edition note).
void PaintSettings(Graphics& gr) {
  const RectF viewport(kPanelX, kPanelY + 4, kPanelR - kPanelX, 524 - (kPanelY + 4));
  const GraphicsState view = BeginView(gr, viewport);
  const float availW = (kIn1 - kIn0) / vw.s;  // the width of the page in page units
  const bool stack = uiscale::StackColumns(kIn1 - kIn0, 900.0f, vw.s);
  const float colGap = hp2layout::kGapM, colWide = stack ? availW : (availW - colGap) / 2;
  const float colX[2] = {kIn0, stack ? kIn0 : kIn0 + colWide + colGap}, w = colWide;
  const float rowH = static_cast<float>(hp2layout::kRowH), pitch = rowH + 2;
  std::vector<int> rows;
  for (int r = 0; r < kRowCount; ++r)
    if (kRows[r].page == g.page) rows.push_back(r);
  const int n = static_cast<int>(rows.size());
  const bool twoCols = !stack && n > 5;
  const int left = twoCols ? (n + 1) / 2 : n;
  float top = 150;
  if (g.page == Page::Launcher) {  // its note: these options change only this window
    const std::wstring sub = T(L"Applies to the launcher only. In the game, F1 sets animations (System) and frame rate (Performance).");
    const float subH = st::PlainHeight(gr, sub, availW - 4, 14);
    Body(gr, sub, RectF(kIn0 + 4, top, availW - 4, subH), pal.dim, 14);
    top += subH + 10;
  }
  const bool dim169 = g.set.aspect != 0;  // the 16:9 layout options do nothing in 4:3 (dimmed only)
  float colEnd[2] = {top, top};
  int nav = 0;
  g_settingsFocusRow = -1;
  for (int i = 0; i < n; ++i) {
    const int c = i < left ? 0 : 1;
    const float y = top + (c == 0 ? i : i - left) * pitch;
    PaintSettingRow(gr, rows[static_cast<std::size_t>(i)], RectF(colX[c], y, w, rowH), nav++, dim169);
    colEnd[c] = y + pitch;
  }
  float bottom = std::max(colEnd[0], colEnd[1]);
  if (g.page == Page::Display || g.page == Page::Performance) {
    const wchar_t* const ps2Note = L"PlayStation 2 Native Edition is on: the greyed options are fixed. Switch back to Enhanced on Home.";
    bottom += hp2layout::kGapS;
    if (Ps2On()) {  // (the profile fixes the picture; Reset would fight it)
      const float h = std::max(48.0f, st::PlainHeight(gr, ps2Note, availW, 14) + 2.0f);
      Body(gr, ps2Note, RectF(kIn0, bottom, availW, h), pal.orangeHi, 14);
      bottom += h;
    } else {
      Button(gr, kSetReset, RectF(kIn0, bottom, 300, rowH), L"Reset to Defaults", nav++, 0, 19, true, Align::Left);
      bottom += rowH;
    }
  }
  vw.bottom = bottom + hp2layout::kGapM;
  EndView(gr, view);
}

// The focused row's recommendation, on the right of the plate's title line, in all the room the title leaves. A picture-quality line too
// long for it names the resolution by its scale alone ("Quality — 4x"), without its size in pixels (the row itself shows that).
void PlateRecommendation(Graphics& gr, const RectF& plate, int row) {
  const float x = plate.X + 16 + st::OutlinedWidth(gr, RowLabel(row), st::HeaderFamily(), FontStyleBold, 18) + 16;
  const RectF box(x, plate.Y + 10, plate.GetRight() - 16 - x, 22);
  std::wstring text = F(L"Recommended: {0}.", {kRows[row].setting == 1 ? Recommendation() : PresetRecommendation()});
  if (kRows[row].setting == 1 && st::PlainWidth(gr, text, 16) > box.Width) {
    const int i = std::clamp(g.recommended, 0, gpuscale::kScaleCount - 1);
    text = F(L"Recommended: {0}.", {Reason(std::wstring(kQualityNames[i]) + L" — " + std::to_wstring(gpuscale::kScales[i]) + L"x")});
  }
  st::Plain(gr, text, box, 16, pal.orangeHi, Align::Right);
}

// The explanation of the focused row, on a plate along the bottom of the panel (not scrolled, not scaled).
void PaintSettingsPlate(Graphics& gr, const wchar_t* idle = L"Pick a setting to see what it does.") {
  const int focusedRow = g_settingsFocusRow;
  const RectF plate(kIn0, 530, kIn1 - kIn0, 98);
  {
    SolidBrush shade{Color(pal.shade)};
    gr.FillRectangle(&shade, plate);
    st::Panel(gr, plate);
    SolidBrush top{Color(pal.orange)};
    gr.FillRectangle(&top, plate.X, plate.Y, plate.Width, 3.0f);
  }
  if (focusedRow >= 0) {
    Section(gr, RowLabel(focusedRow), plate.X + 16, plate.Y + 8, 300);
    Body(gr, RowLocked(kRows[focusedRow].setting) ? T(L"Fixed by PlayStation 2 Native Edition, which plays the game as the console showed it. "
                                                       L"Switch to Enhanced on Home to change it.")
                                                  : kRows[focusedRow].setting == 2 && g.set.frameRate >= framerate::kExperimental ? T(kHelpFrameRate120)
                                                                                                                      : T(kRows[focusedRow].help),
         RectF(plate.X + 16, plate.Y + 34, plate.Width - 32, 64), pal.body, 16);
    const int setting = kRows[focusedRow].setting;
    if ((setting == -3 || setting == 1) && !RowLocked(setting)) PlateRecommendation(gr, plate, focusedRow);
  } else {
    Body(gr, idle, RectF(plate.X + 16, plate.Y + 12, plate.Width - 32, 40), pal.dim, 17);
  }
}

// ---- Controls: the layouts, every binding, "press a key / button", restore defaults ----
const wchar_t* kPadLayouts[] = {L"Classic (PS2)", L"Modern (triggers)", L"Custom"};
const wchar_t* kKeyLayouts[] = {L"Default", L"Custom"};
const wchar_t* kGlyphStyles[] = {L"Xbox", L"PlayStation"};  // [controls] glyphs (label-only: A B X Y or Cross Circle Square Triangle)

void SaveControls() {
  ctl::SetGlyphStyle(g.ctl.glyphStyle);  // (the legends of this window draw the style at once)
  g.set.padLayout = g.ctl.padLayout;  // (the in-game menu's copy of the controller layout)
  ui::Save(g.set); IniDirty();
  ctl::Save(g.ini, g.ctl);
}

// Changing a binding while a preset is in use starts a custom layout from that preset.
void Assign(bool pad, int action, int slot, int value) {
  if (pad) {
    if (g.ctl.padLayout != ctl::kPadCustom) {
      g.ctl.customPad = g.ctl.padLayout == ctl::kModern ? ctl::ModernPad() : ctl::ClassicPad();
      g.ctl.padLayout = ctl::kPadCustom;
      Toast(L"Now using your custom controller layout - Restore Defaults goes back");
    }
    g.ctl.customPad.pad[action][slot] = static_cast<std::uint8_t>(value);
  } else {
    if (g.ctl.keyLayout != ctl::kKeyCustom) {
      g.ctl.customKeys = ctl::DefaultKeys();
      g.ctl.keyLayout = ctl::kKeyCustom;
      Toast(L"Now using your custom keyboard layout - Restore Defaults goes back");
    }
    g.ctl.customKeys.keys[action][slot] = static_cast<std::uint16_t>(value);
  }
  SaveControls();
}

void PaintControls(Graphics& gr) {
  // The pickers and the key table, then the game's controller / mouse options (kRows of this page); the page scrolls above the plate.
  const RectF viewport(kPanelX, kPanelY + 4, kPanelR - kPanelX, 524 - (kPanelY + 4));
  const GraphicsState view = BeginView(gr, viewport);
  g_settingsFocusRow = -1;
  const float x = kIn0, w = kIn1 - kIn0;
  auto option = [&](int id, float ox, float ow, const std::wstring& label, const std::wstring& value, int col, float lw = 160) {
    const RectF r(ox, 150, ow, 34);
    const bool f = Add(id, r, 0, col, true);
    FxRow(gr, id, r, f);
    const RectF valueR(r.X + lw + 10, r.Y, ow - lw - 46, r.Height);
    MenuItem(gr, id, label, RectF(r.X + 14, r.Y, lw, r.Height), 20, f, Align::Left);
    st::Item(gr, value, valueR, 20, f, Align::Right);
    DropArrow(gr, id, r, f);
  };
  const float cw3 = (w - 20) / 3;  // Controller | Keyboard | Button labels (Xbox / PlayStation: the names of the face buttons, nothing remapped)
  option(kCtlPad, x, cw3, L"Controller", kPadLayouts[g.ctl.padLayout], 0, 110);
  option(kCtlKeys, x + cw3 + 10, cw3, L"Keyboard", kKeyLayouts[g.ctl.keyLayout], 1, 90);
  option(kCtlGlyphs, x + 2 * (cw3 + 10), cw3, L"Labels", kGlyphStyles[std::clamp(g.ctl.glyphStyle, 0, 1)], 2, 120);

  const float cAction = x, cK1 = x + 330, cK2 = x + 478, cP1 = x + 626, cP2 = x + 776, cw = 140, top = 206, rh = 24.6f;
  st::Plain(gr, L"Action (the game's Configuration A)", RectF(cAction + 4, 188, 320, 18), 13, pal.dim);
  st::Plain(gr, L"Key", RectF(cK1, 188, cw, 18), 13, pal.dim, Align::Center);
  st::Plain(gr, L"Key 2", RectF(cK2, 188, cw, 18), 13, pal.dim, Align::Center);
  st::Plain(gr, L"Controller", RectF(cP1, 188, cw, 18), 13, pal.dim, Align::Center);
  st::Plain(gr, L"Controller 2", RectF(cP2, 188, cw, 18), 13, pal.dim, Align::Center);
  const auto keys = g.ctl.Keys();
  const auto pad = g.ctl.Pad();
  auto used = [&](bool isPad, int value) {  // the same key / input on more than one action
    if (!value) return 0;
    int n = 0;
    for (int a = 0; a < ctl::kActionCount; ++a)
      for (int k = 0; k < ctl::kBindings; ++k) n += isPad ? pad[a][k] == value : keys[a][k] == value;
    return n;
  };
  for (int a = 0; a < ctl::kActionCount; ++a) {
    const float y = top + a * rh;
    st::Cell(gr, RectF(cAction, y, w, rh - 1.5f), false);
    st::Plain(gr, ctl::ActionName(a), RectF(cAction + 12, y, 250, rh - 1.5f), 15, pal.text);
    st::Outlined(gr, ctl::Ps2Button(a), RectF(cAction + 262, y, 60, rh - 1.5f), st::ItemFamily(), FontStyleBold, 15, pal.silver,
                 Align::Center, 0.0f, 0.0f);
    const float cols[4] = {cK1, cK2, cP1, cP2};
    for (int c = 0; c < 4; ++c) {
      const bool isPad = c >= 2;
      const int slot = c % 2, value = isPad ? pad[a][slot] : keys[a][slot];
      const int id = kCtlCell + a * 4 + c;
      const RectF r(cols[c], y + 1, cw, rh - 3.5f);
      const bool f = Add(id, r, a + 1, c);
      const bool capturing = g.capture.action == a && g.capture.slot == slot && g.capture.pad == isPad;
      st::Cell(gr, r, f || capturing);
      std::wstring text = capturing ? (isPad ? L"press a button" : L"press a key") : isPad ? ctl::SourceName(value) : ctl::KeyName(static_cast<std::uint16_t>(value));
      const ARGB colr = capturing ? pal.orangeHi : f ? pal.orange : used(isPad, value) > 1 ? pal.bad : value ? pal.text : pal.faint;
      st::Plain(gr, text, r, 14.5f, colr, Align::Center, false, f || capturing);
    }
  }
  const float by = top + static_cast<float>(ctl::kActionCount) * rh + 6;
  Button(gr, kCtlRestoreKeys, RectF(x, by, w / 2 - 10, 30), L"Restore Default Keyboard", ctl::kActionCount + 1, 0, 19);
  Button(gr, kCtlRestorePad, RectF(x + w / 2 + 10, by, w / 2 - 10, 30), L"Restore Default Controller", ctl::kActionCount + 1, 1, 19);
  if (g.ctl.padLayout == ctl::kModern) {  // (what TranslatePad does: a menu table out of the race, the preset's table in it)
    Body(gr, L"Modern: A accepts and B goes back in menus; the triggers drive in a race.", RectF(x, by + 38, 570, 22), pal.dim, 13, false);
    const std::wstring label = std::wstring(i18n::T(L"Modern menu buttons")) + L": " + i18n::T(g.ctl.modernMenuConfirm ? L"PS2 (A/Y)" : L"Xbox (A/B)");
    Button(gr, kCtlMenuConfirm, RectF(x + 590, by + 34, w - 590, 30), label, ctl::kActionCount + 2, 0, 17);
  }
  float y = by + 76;
  Section(gr, L"Game controls", x, y, w);
  y += 34;
  std::vector<int> rows;
  for (int r = 0; r < kRowCount; ++r)
    if (kRows[r].page == Page::Controls) rows.push_back(r);
  const float colGap = hp2layout::kGapM, colW = (w - colGap) / 2, rowH = static_cast<float>(hp2layout::kRowH), pitch = rowH + 2;
  const int half = (static_cast<int>(rows.size()) + 1) / 2;
  float end = y;
  for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
    const int c = i < half ? 0 : 1;
    const float ry = y + (c == 0 ? i : i - half) * pitch;
    PaintSettingRow(gr, rows[static_cast<std::size_t>(i)], RectF(x + c * (colW + colGap), ry, colW, rowH), ctl::kActionCount + 3 + i, false);
    end = std::max(end, ry + pitch);
  }
  vw.bottom = end + hp2layout::kGapM;
  EndView(gr, view);
}

void PaintSaves(Graphics& gr) {
  const float lw = 480;
  Section(gr, L"On the Card", kIn0, 154, lw);
  float y = 182;
  if (g.saves.empty())
    Body(gr, L"Nothing yet. Saves show up here once the game has saved (career progress, settings).", RectF(kIn0, y, lw, 60), pal.dim);
  for (std::size_t i = 0; i < g.saves.size() && i < 6; ++i, y += 40) {
    const SaveEntry& s = g.saves[i];
    st::Cell(gr, RectF(kIn0, y, lw, 38), false);
    st::Plain(gr, s.name, RectF(kIn0 + 14, y, lw - 180, 38), 16, pal.text, Align::Left, false, true);
    st::Plain(gr, FormatBytes(s.bytes) + L" · " + FormatAgo(s.time), RectF(kIn0 + lw - 180, y, 166, 38), 14, pal.dim, Align::Right);
  }
  Body(gr, L"The game keeps progress only with autosave on, or after you save by hand (Options > Save/Load).",
       RectF(kIn0, 426, lw, 44), pal.dim, 14);  // (under six rows at most)
  // the buttons: a backup (folder) or an export (.zip) now, the two folders, a restore from a file
  const float gap = static_cast<float>(hp2layout::kGapS), bh = 34;  // (kGapS between every pair of buttons)
  const float bw = (lw - gap) / 2, y1 = 472, y2 = y1 + bh + gap, y3 = y2 + bh + gap;
  Button(gr, kSaveBackup, RectF(kIn0, y1, bw, bh), L"Back Up Now", 1, 0, 19, !g.saves.empty(), Align::Center, Weight::Primary);
  Button(gr, kSaveExport, RectF(kIn0 + bw + gap, y1, bw, bh), L"Export Backup", 1, 1, 19, !g.saves.empty());
  Button(gr, kSaveFolder, RectF(kIn0, y2, bw, bh), L"Open Saves Folder", 2, 0, 19);
  Button(gr, kSaveDataFolder, RectF(kIn0 + bw + gap, y2, bw, bh), L"Open Data Folder", 2, 1, 19);
  Button(gr, kSaveImport, RectF(kIn0, y3, lw, bh), L"Restore From a .zip...", 3, 0, 19);  // (a file dialog, no "press again": Secondary)
  Body(gr, L"A restore keeps the card as it was (the last 10 are kept).", RectF(kIn0 + 4, y3 + bh + gap - 2, kIn1 - kIn0 - 8, 20), pal.dim, 13, false);  // (a whole line: the Backups list above ends higher)

  const float bx = kIn0 + lw + 40, bw2 = kIn1 - bx;
  Section(gr, L"Backups", bx, 154, bw2);
  y = 182;
  if (g.backups.empty())
    Body(gr, L"No backups yet. A backup is a copy of the whole card, and restoring one keeps the current card as a backup "
             L"too - so nothing gets lost.", RectF(bx, y, bw2, 80), pal.dim);
  for (std::size_t i = 0; i < g.backups.size() && i < 10; ++i, y += 40) {
    const int id = kSaveRow + static_cast<int>(i);
    const RectF r(bx, y, bw2, 38);
    const bool f = Add(id, r, static_cast<int>(i) + 1, 2);
    st::Cell(gr, r, f);
    MenuItem(gr, id, g.backups[i].name, RectF(bx + 14, y, bw2 - 250, 38), 17, f);
    st::Plain(gr, f ? (g.armed == id ? L"Press again to restore" : L"Restore") : FormatBytes(g.backups[i].bytes),
              RectF(bx + bw2 - 230, y, 216, 38), 15, f ? (g.armed == id ? pal.orangeHi : pal.text) : pal.dim, Align::Right, false, f);
  }
}

// ---- Screenshots manager (C1) -------------------------------------------------------------------------------------------
fs::path ShotsFolder() { return g.paths.data / L"screenshots"; }

// What an action applies to: the picture in the viewer, else the selection, else the thumbnail that last had the focus.
std::vector<int> ShotTargets() {
  const int n = static_cast<int>(g.shots.size());
  if (g.viewer >= 0 && g.viewer < n) return {g.viewer};
  if (g.sel.Count() > 0) return g.sel.Indices();
  if (g.shotCur >= 0 && g.shotCur < n) return {g.shotCur};
  return {};
}
std::wstring ShotCount(int n) { return n == 1 ? std::wstring(T(L"1 screenshot")) : F(L"{0} screenshots", {std::to_wstring(n)}); }
std::uint64_t ShotBytes(const std::vector<int>& t) {
  std::uint64_t b = 0;
  for (int i : t)
    if (i >= 0 && i < static_cast<int>(g.shotInfo.size())) b += g.shotInfo[static_cast<std::size_t>(i)].bytes;
  return b;
}
std::vector<std::wstring> ShotSig(const std::vector<int>& t) {
  std::vector<std::wstring> v;
  for (int i : t) v.push_back(g.shots[static_cast<std::size_t>(i)].wstring());
  return v;
}
// The line under an armed Delete (page and viewer): what goes where, and the one more press it needs.
std::wstring ShotDeleteNote() {
  const std::vector<int> t = ShotTargets();
  const std::wstring what = ShotCount(static_cast<int>(t.size())) + L" (" + FormatBytes(ShotBytes(t)) + L")";
  return g.permWarn ? F(L"This drive has no Recycle Bin: {0} would be deleted PERMANENTLY. Press again to confirm.", {what})
                    : F(L"{0} will go to the Recycle Bin. Press again to confirm.", {what});
}

void PaintScreenshots(Graphics& gr) {
  Button(gr, kShotFolder, RectF(kIn1 - 190, 142, 190, 36), L"Open Folder", 0, 5, 19);
  const int n = static_cast<int>(g.shots.size());
  {  // how many, how big, how many selected; and the folder itself (the player's pictures live there)
    std::wstring info = n == 0 ? std::wstring(T(L"No screenshots yet")) : n == 1 ? std::wstring(T(L"1 screenshot")) + L"  ·  " + FormatBytes(hp2shots::TotalBytes(g.shotInfo))
                                                                         : F(L"{0} screenshots  ·  {1}", {std::to_wstring(n), FormatBytes(hp2shots::TotalBytes(g.shotInfo))});
    if (g.sel.Count() > 0) info += L"  ·  " + F(L"{0} selected", {std::to_wstring(g.sel.Count())});
    Section(gr, info, kIn0, 148, kIn1 - kIn0 - 210);
    const st::FitResult p = st::FitPlain(gr, ShotsFolder().wstring(), kIn1 - kIn0, 14);
    st::Plain(gr, p.text, RectF(kIn0, 180, kIn1 - kIn0, 22), p.size, pal.dim);
  }
  if (n == 0) {
    Body(gr, L"Press F12 while you play. Your newest one also shows up on the Play page.", RectF(kIn0, 220, 640, 60), pal.dim);
    return;
  }
  const std::vector<int> targets = ShotTargets();
  {  // the actions (on the selection, else the focused picture)
    const float bw = (kIn1 - kIn0 - 4 * 10.0f) / 5.0f, by = 206, bh = 36;
    const bool one = targets.size() == 1, some = !targets.empty();
    auto x = [&](int i) { return kIn0 + i * (bw + 10.0f); };
    Button(gr, kShotAll, RectF(x(0), by, bw, bh), g.sel.AllSelected() ? L"Clear selection" : L"Select all", 1, 0, 18);
    Button(gr, kShotRename, RectF(x(1), by, bw, bh), L"Rename", 1, 1, 18, one);
    Button(gr, kShotCopy, RectF(x(2), by, bw, bh), L"Copy image", 1, 2, 18, one);
    Button(gr, kShotShow, RectF(x(3), by, bw, bh), L"Show in Explorer", 1, 3, 18, some);
    Button(gr, kShotDelete, RectF(x(4), by, bw, bh),
           g.armed == kShotDelete ? F(L"Press again to delete ({0})", {std::to_wstring(targets.size())}) : std::wstring(T(L"Delete")), 1, 4, 18, some,
           Align::Center, Weight::Danger);
  }
  const float gapX = 12, tw = (kIn1 - kIn0 - (kShotCols - 1) * gapX) / kShotCols, th = tw * 9.0f / 16.0f, top = 252, stepY = th + 14;
  const bool marks = g.sel.Count() > 0;
  std::lock_guard l(g.thumbs.m);
  for (int i = 0; i < n; ++i) {
    const int row = i / kShotCols, c = i % kShotCols;
    if (row < g.shotScroll || row >= g.shotScroll + kShotRows) {
      g.widgets.push_back({kShot + i, RectF(-1000, -1000, 1, 1), row + 2, c, false});  // reachable by keys
      continue;
    }
    const float x = kIn0 + c * (tw + gapX), y = top + (row - g.shotScroll) * stepY;
    const bool f = Add(kShot + i, RectF(x, y, tw, th), row + 2, c);
    if (f) g.shotCur = i;
    const bool picked = g.sel.Has(i);
    const std::wstring key = g.shots[static_cast<std::size_t>(i)].wstring();
    auto it = g.thumbs.ready.find(key);
    if (it != g.thumbs.ready.end()) {
      gr.DrawImage(it->second.get(), RectF(x, y, tw, th));
    } else {
      st::Cell(gr, RectF(x, y, tw, th), false);
      if (g.thumbs.failed.count(key)) st::Plain(gr, T(L"Could not read this picture"), RectF(x + 6, y, tw - 12, th), 13, pal.dim, Align::Center);
    }
    if (picked) {  // amber wash and a thick amber edge
      SolidBrush wash(Ca(pal.orange, 70));
      gr.FillRectangle(&wash, x, y, tw, th);
    }
    Pen border(Color(f || picked ? (f ? pal.orangeHi : pal.orange) : 0x66000000), f || picked ? 3.0f : 1.0f);
    gr.DrawRectangle(&border, x, y, tw, th);
    if (f || picked || marks) {  // the tick box (also the mouse's way to select without a key)
      const RectF cb(x + 5, y + 5, 20, 20);
      SolidBrush back(Color(picked ? pal.orange : 0xA0000000));
      gr.FillRectangle(&back, cb);
      Pen cbp(Color(f ? pal.orangeHi : pal.silver), 1.5f);
      gr.DrawRectangle(&cbp, cb.X, cb.Y, cb.Width, cb.Height);
      if (picked) {
        Pen tick(Color(0xFF101418), 2.5f);
        const PointF pts[3] = {{cb.X + 4, cb.Y + 10}, {cb.X + 8.5f, cb.Y + 15}, {cb.X + 16, cb.Y + 5}};
        gr.DrawLines(&tick, pts, 3);
      }
    }
    if (f) {
      std::wstring name = g.shots[static_cast<std::size_t>(i)].stem().wstring();
      if (name.rfind(L"Hot Pursuit 2 ", 0) == 0) name = name.substr(14);
      st::Cell(gr, RectF(x, y + th - 22, tw, 22), true);
      st::Plain(gr, name, RectF(x + 6, y + th - 22, tw - 10, 22), 12, pal.text);
    }
  }
  {  // the line under the grid: the Delete confirmation, else how to select, and which rows are shown
    const int rows = (n + kShotCols - 1) / kShotCols;
    if (g.armed == kShotDelete) {
      Body(gr, ShotDeleteNote(), RectF(kIn0, 584, kIn1 - kIn0, 40), pal.orange, 15);
    } else {
      Body(gr, T(L"Click opens a picture. Ctrl-click or Shift-click selects several; X toggles one."), RectF(kIn0, 584, kIn1 - kIn0 - 220, 40), pal.dim, 14);
      if (rows > kShotRows)
        st::Plain(gr, F(L"Row {0}-{1} of {2}", {std::to_wstring(g.shotScroll + 1), std::to_wstring(std::min(rows, g.shotScroll + kShotRows)), std::to_wstring(rows)}),
                  RectF(kIn1 - 210, 584, 210, 24), 14, pal.faint, Align::Right);
    }
  }
}

void PaintViewer(Graphics& gr) {
  SolidBrush dark{Ca(pal.titleBar, 0xF0)};
  gr.FillRectangle(&dark, 0.0f, kTitleH, kW, kH - kTitleH);
  const fs::path& p = g.shots[static_cast<std::size_t>(g.viewer)];
  if (g.viewerPath != p.wstring()) {
    g.viewerBmp = std::make_unique<Bitmap>(p.c_str());
    g.viewerPath = p.wstring();
  }
  Bitmap* full = g.viewerBmp.get();
  if (full && full->GetLastStatus() == Ok && full->GetWidth() && full->GetHeight()) {
    const float sw = static_cast<float>(full->GetWidth()), sh = static_cast<float>(full->GetHeight());
    const float s = std::min(1200 / sw, 610 / sh);
    gr.SetInterpolationMode(InterpolationModeHighQualityBilinear);
    gr.DrawImage(full, RectF((kW - sw * s) / 2, 48, sw * s, sh * s));
  } else {
    st::Plain(gr, T(L"Could not read this picture"), RectF(40, 300, kW - 80, 40), 22, pal.dim, Align::Center);
  }
  if (g.armed == kShotDelete) {
    st::Plain(gr, ShotDeleteNote(), RectF(40, 672, kW - 80, 32), 16, pal.orange, Align::Center);
    return;
  }
  st::Plain(gr, F(L"{0}   ·   {1} of {2}   ·   ← → browse   ·   Del delete   ·   Ctrl+C copy   ·   F2 rename   ·   Ctrl+E show   ·   Esc close",
                  {p.filename().wstring(), std::to_wstring(g.viewer + 1), std::to_wstring(g.shots.size())}),
            RectF(40, 672, kW - 80, 32), 15, pal.dim, Align::Center);
}

// The rename box: a themed popup over the dimmed page with a text field; the keys are handled in WM_CHAR / WM_KEYDOWN.
void PaintRename(Graphics& gr) {
  if (!g.ren.active) return;
  SolidBrush scrim{Color(pal.scrim)};
  gr.FillRectangle(&scrim, 0.0f, kTitleH, kW, kH - kTitleH);
  const RectF b(330, 214, 620, 262);
  st::Popup(gr, b);
  if (hp2style::look.kind != hp2style::LookKind::System) {
    SolidBrush top{Color(pal.orange)};
    gr.FillRectangle(&top, b.X, b.Y, b.Width, 3.0f);
  }
  Section(gr, T(L"Rename screenshot"), b.X + 28, b.Y + 20, b.Width - 56);
  Body(gr, F(L"Type the new name. The extension {0} is kept.", {g.ren.target.extension().wstring()}), RectF(b.X + 28, b.Y + 58, b.Width - 56, 44), pal.body, 16);
  const RectF box(b.X + 28, b.Y + 112, b.Width - 56, 44);
  st::Cell(gr, box, true);
  Pen edge(Color(pal.orange), 1.5f);
  gr.DrawRectangle(&edge, box.X, box.Y, box.Width, box.Height);
  const st::FitResult fit = st::FitPlain(gr, g.ren.text + L"|", box.Width - 24 - 56, 20);
  st::Plain(gr, fit.text, RectF(box.X + 12, box.Y, box.Width - 24 - 56, box.Height), fit.size, pal.text);
  st::Plain(gr, g.ren.target.extension().wstring(), RectF(box.X + box.Width - 68, box.Y, 56, box.Height), 18, pal.dim, Align::Right);
  if (!g.ren.error.empty()) Body(gr, g.ren.error, RectF(b.X + 28, b.Y + 164, b.Width - 56, 44), pal.bad, 15);
  st::Plain(gr, T(L"Enter: rename   ·   Esc: cancel"), RectF(b.X + 28, b.Y + 218, b.Width - 56, 26), 15, pal.dim);
}

void PaintJob(Graphics& gr, float x, float y, float w) {  // a running job: bar and status
  st::Progress(gr, RectF(x, y, w, 20), g.job.fraction);
  std::wstring s = g.job.Status();
  if (g.job.job == Job::UpscalerInstall && g.job.total && g.job.bytes < g.job.total) {
    s += L"  " + F(L"{0} of {1}", {FormatBytes(g.job.bytes), FormatBytes(g.job.total)});
  } else if (g.job.job == Job::Copy && g.job.total) {
    const double el = std::max(0.5, Clock() - g.job.started);
    const double rate = static_cast<double>(g.job.bytes) / el;
    s = F(L"{0} of {1}  ·  {2} MB/s", {FormatBytes(g.job.bytes), FormatBytes(g.job.total), std::to_wstring(static_cast<int>(rate / 1048576.0))});
    if (rate > 0 && el > 3)
      s += L"  ·  " + F(L"about {0} left", {FormatDuration(static_cast<std::int64_t>((g.job.total - g.job.bytes) / rate) + 30)});
  }
  if (g.job.job == Job::HdGenerate && g.job.running) {  // the live ETA (hd_eta.h), once hp2-texup has printed its plan
    const double left = g.job.EtaLeft(Clock());
    if (left >= 0.0) {  // (its own line under the status: the status can be long and is cut at its end)
      const st::FitResult eta = st::FitPlain(gr, F(L"Estimated time left: {0}", {hdest::FormatTime(left)}), w - 124, 15);
      st::Plain(gr, eta.text, RectF(x, y + 52, w - 120, 22), eta.size, pal.orangeHi);
    }
  }
  {
    const st::FitResult fit = st::FitPlain(gr, s, w - 124, 15);
    st::Plain(gr, fit.text, RectF(x, y + 28, w - 120, 26), fit.size, pal.dim);
  }
  wchar_t pct[16];
  swprintf(pct, 16, L"%.0f%%", g.job.fraction * 100);
  st::Item(gr, pct, RectF(x + w - 120, y + 26, 120, 28), 22, false, Align::Right);
}

// The HD Textures page (ADR 0026, which replaces ADR 0018's Collect step): how the HD textures are made - from the player's own
// disc before playing (Generate HD Textures: hp2-texup reads the disc, makes the textures, prepares them), in real time while
// playing, or both - with Real-ESRGAN when the user has installed it, else the built-in filter.
// Hardware Usage of the HD generation (hd_gen_usage.h, [textures] hd_gen_usage): six presets, balanced by default.
const wchar_t* const kUsageNames[hw::kGenUsageCount] = {L"Maximum (90%)", L"High (75%)", L"Balanced (60%)", L"Moderate (45%)", L"Low (30%)", L"Background (15%)"};
const wchar_t* const kUsageText[hw::kGenUsageCount] = {
    L"Maximum (90%): fastest generation using nearly full CPU and GPU capacity while keeping safe headroom so Windows stays responsive.",
    L"High (75%): fast generation while leaving enough CPU and GPU headroom for browsing, video or chat.",
    L"Balanced (60%): recommended default \u2014 strong speed with moderate temperatures and quiet fans.",
    L"Moderate (45%): leaves over half of your hardware free for heavier multitasking or laptops on battery/AC.",
    L"Low (30%): low resource usage to keep heat and fan noise to a minimum.",
    L"Background (15%): minimal CPU, VRAM and I/O priority so textures build quietly while you work or play something else."};
int UsageIndex() { return std::clamp(g.cfg.hdGenUsage, 0, hw::kGenUsageCount - 1); }
hw::GenPreset UsageNow(int k) { return hw::GenPresetFor(static_cast<hw::GenUsage>(k), g.logicalCpus ? g.logicalCpus : hw::LogicalCpus(), g.vramBytes >> 20); }

std::wstring ShortPath(const std::wstring& s) { return s.size() > 28 ? L"..." + s.substr(s.size() - 25) : s; }

// The live estimate of Generate (hd_estimate.h): what is still to make, and which Real-ESRGAN device the run will use.
void RefreshEstimate() {
  const bool all = ScaleChanged() || MethodChanged();
  const std::uint64_t key = (static_cast<std::uint64_t>(g.hd.count) << 20) ^ (static_cast<std::uint64_t>(all) << 3) ^ (g.hd.extracted ? 1u : 0u) ^
                            (g.hd.generated ? 2u : 0u) ^ (static_cast<std::uint64_t>(g.hd.scale) << 40) ^
                            (static_cast<std::uint64_t>(HdScaleSetting()) << 50);
  if (hdEst.valid && hdEst.key == key) return;
  hdEst.valid = true;
  hdEst.key = key;
  hdEst.known = g.hd.extracted;
  hdEst.pixels = 0;
  hdEst.verdict.clear();
  const fs::path replace = g.paths.textures / L"replace" / L"disc";
  if (hdEst.known) hdEst.pixels = hdest::PendingInputPixels(g.paths.textures / L"disc", replace, all || !g.hd.generated);
  if (std::FILE* f = _wfopen((replace / L"gpu-verdict.ini").c_str(), L"rb")) {  // (plain ASCII, see hp2-texup)
    char buf[4096];
    std::size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0)
      for (std::size_t i = 0; i < n; ++i) hdEst.verdict.push_back(static_cast<wchar_t>(static_cast<unsigned char>(buf[i])));
    std::fclose(f);
  }
}
std::wstring EstimateText() {
  RefreshEstimate();
  if (!hdEst.known) return std::wstring();
  const bool nativeDiscrete = !g.profile.integrated && !g.profile.softwareAdapter && g.profile.vramDedicated > 0;
  const bool native = hdest::UsesNative(g.cfg.esrganGpu == 1, nativeDiscrete, hdEst.verdict);
  if (g.esrgan.empty()) return std::wstring();  // (the built-in filter takes seconds: nothing to estimate)
  const double outMpx = static_cast<double>(hdEst.pixels) * HdScaleSetting() * HdScaleSetting() / 1.0e6;
  const upscalers::Pair upPair = UpscalerEffective();
  const double toolSec = hdest::Seconds(hdEst.pixels, HdScaleSetting(), UsageIndex(), native);
  double s = upscalers::UsesTool(upPair) ? toolSec * upscalers::ToolShare(upPair)
                                         : outMpx / (hdup::kCpuMpxPerSecPerThread * static_cast<double>(std::max(1u, UsageNow(UsageIndex()).threads)));
  if (MethodChanged() && !ScaleChanged()) s *= 0.4;  // (only the textures whose model differs are made again: about 25-45 %, spec section 4)
  return hdest::Estimate(s);
}

void RefreshRetry() {
  if (hdRetry.valid) return;
  hdRetry = {};
  hdRetry.valid = true;
  const fs::path replace = g.paths.textures / L"replace" / L"disc";
  std::error_code ec;
  hdRetry.hasRecord = fs::exists(replace / L".quality", ec);
  {
    std::vector<std::uint8_t> q;
    if (userdata::ReadWholeFile(userdata::Root() / quarantinefile::kFileName, q))
      hdRetry.quarantined = static_cast<std::uint32_t>(quarantinefile::Count(std::string(q.begin(), q.end())));
  }
  hdRetry.oldLogos = texup::CountOldLogos(g.paths.textures / L"disc", replace);
  if (hdRetry.hasRecord) {
    const hdquality::Summary s = hdquality::CountLowQuality(g.paths.textures / L"disc", replace, static_cast<std::uint32_t>(g.hd.scale));
    hdRetry.retryable = s.retryable;
    hdRetry.total = s.total;
    hdRetry.builtinMade = s.builtinOnly;
  }
}
// The pack holds textures the built-in filter made and the upscaler is there now (hd_upscaler.h): the main button redoes those.
bool HdRetryOffered() {
  hdup::RetryState s;
  s.generated = g.hd.generated;
  s.realTime = g.hd.method == 1;
  s.original = HdOriginal();
  s.scaleChanged = ScaleChanged();
  s.haveTool = !g.esrgan.empty();
  s.usesTool = upscalers::UsesTool(UpscalerEffective());
  if (!s.generated || !s.haveTool) return false;
  RefreshRetry();  // (cached: a directory scan only after the page opens or a job ends)
  s.builtinMade = hdRetry.builtinMade;
  return hdup::OfferRetry(s);
}

// ---- Improve textures (hd_improve.h): one press gets Real-ESRGAN (after the player says Download) and makes the HD textures ----
hdimprove::State ImproveState() {
  hdimprove::State s;
  s.haveTool = !g.esrgan.empty();
  s.generated = g.hd.generated;
  s.scaleChanged = g.hd.generated && ScaleChanged();
  s.methodChanged = s.haveTool && g.hd.generated && MethodChanged();
  if (s.haveTool && s.generated && !s.scaleChanged) {
    RefreshRetry();  // (cached)
    s.lowQuality = std::max(hdRetry.retryable, hdRetry.builtinMade);
  }
  s.realTime = g.hd.method == 1;
  s.original = HdOriginal();
  if (s.generated) {
    RefreshRetry();  // (cached)
    s.oldLogos = hdimprove::LogosDue(true, UpscalerChosen().ui == upscalers::kBuiltin, hdRetry.oldLogos);
  }
  return s;
}
// The generation Improve textures starts (Real-ESRGAN is there): everything that is missing, or only the weak textures of a finished pack.
void ImproveGenerate() {
  if (g.hd.method == 1 || HdOriginal() || g.cfg.disc.empty() || g.game) return;
  if (!upscalers::UsesTool(UpscalerChosen())) {  // (Upscale target Off / built-in: the press asks for better textures)
    g.cfg.upscaleTarget = static_cast<int>(upscalers::Target::All);
    g.cfg.upscalerAll = upscalers::kX4plus;
    SaveConfig(g.paths, g.cfg);
  }
  const hdimprove::State s = ImproveState();
  const bool redo = HdRetryOffered() || (s.generated && !s.scaleChanged && !s.methodChanged && s.lowQuality > 0);
  StartGenerate(redo);
  if (g.job.running) g.focus = kJobCancel;
}
std::uint64_t FreeForTool() {
  if (const long long mb = EnvInt(L"HP2_LAUNCHER_DISK_MB", -1); mb >= 0) return static_cast<std::uint64_t>(mb) << 20;
  return diskneed::FreeAt(g.paths.data);
}
// Opens the question (licence, source, size). Nothing is downloaded here; too little room is said instead.
void AskDownload(bool chain) {
  if (g.job.running || g.game) return;
  std::uint64_t hdNeed = 0;
  if (chain) hdNeed = diskneed::HdStillNeeded(HdScaleSetting(), ScaleChanged() ? 0 : diskneed::BytesIn(g.paths.textures / L"replace"));
  g.texResult.clear();
  g.texBad = false;
  if (!hdimprove::Fits(FreeForTool(), chain ? FreeForHd() : diskneed::kUnknownFree, g.paths.data.root_name() == g.paths.textures.root_name(), hdNeed)) {
    g.texBad = true;
    g.texResult = chain ? F(L"Not enough free space for Real-ESRGAN and the HD textures: about {0} GB are needed.",
                            {std::to_wstring((hdNeed + hdimprove::kToolBytes + diskneed::kGB - 1) / diskneed::kGB)})
                        : F(L"Not enough free space for Real-ESRGAN: about {0} MB are needed.", {std::to_wstring(hdimprove::kToolBytes / 1000000)});
    return Toast(g.texResult);
  }
  g.improveAsk = true;
  g.improveChain = chain;
  g.focusRail = false;
  g.focus = kImproveNo;  // (the safe answer has the focus)
}
void DownloadUpscaler() {  // the player pressed Download
  g.improveAsk = false;
  g.focus = -1;
  const hp2upscalers::DownloadFn dl = [](const std::string& url, const fs::path& dest, const std::atomic<bool>& cancel,
                                         const std::function<void(std::uint64_t, std::uint64_t)>& progress, std::string& err) {
    return update::Download(url, dest, progress, cancel, err);
  };
  const bool started = StartUpscalerInstall(g.job, g.paths, upscalers::kX4plus, fs::path(), g.wnd, kJobDone, dl);
  g.improving = started && g.improveChain;
  if (started) g.focus = kJobCancel;  // (the page scrolls to the progress and Cancel)
}
void Improve() {
  if (g.job.running || g.game || g.hd.method == 1 || HdOriginal() || g.cfg.disc.empty() || g.paths.texup.empty()) return;
  g.texResult.clear();
  if (g.esrgan.empty()) return AskDownload(true);
  ImproveGenerate();
}

void PaintTextures(Graphics& gr) {
  const RectF viewport(kPanelX, kPanelY + 4, kPanelR - kPanelX, kPanelB - 2 - (kPanelY + 4));
  const GraphicsState view = BeginView(gr, viewport);
  // Two columns while they fit (Interface Scale up to 100%), one column stacked below (a larger scale); the page scrolls.
  const float availW = (kIn1 - kIn0) / vw.s;
  const bool narrow = uiscale::StackColumns(kIn1 - kIn0, 924.0f, vw.s);
  const float x = kIn0, w = narrow ? availW : 576, rh = 32;
  const bool busy = JobIs(Job::HdGenerate) || JobIs(Job::EsrganImport) || JobIs(Job::ModelImport) || JobIs(Job::UpscalerInstall) ||
                    JobIs(Job::TexturePackImport) || (g.packImport && JobIs(Job::TextureCache));
  auto row =[&](int id, int r, float y, const std::wstring& label, std::wstring value, bool option) {
    const RectF rc(x, y, w, rh - 3);
    const RectF box = option ? ValueBox(gr, rc, value, 21, x + 270) : RectF();
    const bool f = Add(id, rc, r, 0, option, box, x + 270);
    FxRow(gr, id, rc, f);
    const RectF valueR = option ? RectF(box.X + 6, y, box.Width - 36, rh - 3) : RectF(x + 270, y, w - 286, rh - 3);
    const st::FitResult fit = st::FitOutlined(gr, label, 250, 21);
    MenuItem(gr, id, fit.text, RectF(x + 16, y, 250, rh - 3), fit.size, f, Align::Left);  // (16 px inset, as Settings and the rail)
    if (option) ValueBoxFrame(gr, box, f || g.drop.id == id);
    st::Item(gr, value, valueR, 21, f, Align::Right);
    if (option) DropArrow(gr, id, box, f);
  };
  // The first row of the page: how the HD textures are used, Original (1x / Off) to 8x ([textures] replace + hd_scale, as the F1 menu).
  const bool hdOff = HdOriginal();  // 1x: the generated pack stays on disk, nothing is made or retried
  row(kTexScale, 0, 150, L"HD Scale", hdOff ? L"Original (1x / Off)" : std::to_wstring(HdScaleSetting()) + L"x", true);
  // Improve textures: the one-press button, at the top so that it is seen without scrolling (right of HD Scale; under it when stacked),
  // there while it has something to improve (hd_improve.h). Disabled exactly when Generate is.
  const hdimprove::State improve = ImproveState();
  const bool offer = hdimprove::Offer(improve);
  if (offer) {
    const bool can = !(g.job.running && g.job.job != Job::CheckPackage) && !g.game && !g.paths.texup.empty() && !g.cfg.disc.empty();
    Button(gr, kTexImprove, narrow ? RectF(x, 188, std::min(w, 360.0f), 36) : RectF(x + w + 30, 149, availW - (w + 30), 34), L"Improve textures",
           0, 1, 20, can, Align::Center, Weight::Primary);
  }
  float logoNoteH = 0.0f;  // why the button is there, when it is for the logos (under it)
  if (offer && improve.oldLogos > 0) {
    const std::wstring why = T(L"Your HD textures do not have the sharper 4x game logos yet. Improve textures makes them.");
    const float wx = narrow ? x : x + w + 30, ww = narrow ? availW : availW - (w + 30), wy = narrow ? 228.0f : 187.0f;
    logoNoteH = st::PlainHeight(gr, why, ww, 15) + 6.0f;
    Body(gr, why, RectF(wx, wy, ww, logoNoteH), pal.orangeHi, 15);
  }
  vw.dy = (offer && narrow ? 82.0f : 38.0f) + logoNoteH;  // everything below is shifted down by one row (two with the stacked button)
  gr.TranslateTransform(0.0f, vw.dy);
  // the page's vertical plan (page units): the right-hand block (Scale and Memory) sits beside Method, or below it when stacked; the Method text may need
  // more than its two lines in some languages (dyM: the left column and, stacked, the right block move down by the extra)
  const int method = g.hd.method;
  const std::wstring methodText = method == 1 ? L"Real Time: the game makes the HD textures while you play, from what it draws. Nothing to wait for; "
                                              L"a little processor time, and the quality is a step below the disc method."
                                : method == 2 ? L"Both: the textures of your disc, made before you play, plus real time for whatever they do not cover."
                                              : L"From Your Disc: the HD textures are made before you play, from the textures on your disc. Best quality; "
                                                L"nothing to do while racing.";
  const float dyM = std::max(0.0f, st::PlainHeight(gr, methodText, w, 15) - 48.0f);
  const float dyR = narrow ? 116.0f + dyM : 0.0f;
  const float hx = narrow ? x : x + w + 30, hw = narrow ? w : availW - (w + 30);
  const std::wstring scaleGuide = T(L"2x: fast build for 720p/1080p screens and 2-4 GB VRAM. 4x (recommended): best balance of sharp text, HUD and car detail for 1080p/1440p (6+ GB VRAM). 8x: ultra detail for 4K screens and 10+ GB VRAM, with longer build time.");
  const float guideH = st::PlainHeight(gr, scaleGuide, availW, 14) + 4.0f;
  const float guideY = narrow ? 388.0f + dyR : 478.0f;
  const float afterGuide = guideY + guideH + 6.0f;
  const float dyU = narrow ? afterGuide - 262.0f : dyM;  // the Upscaler block (left column; below the guide text when stacked)
  const float dyT = narrow ? 518.0f + dyU + 12.0f - 456.0f : std::max(dyM, std::max(0.0f, afterGuide - 456.0f));  // everything from the status line down
  Section(gr, L"Method", x, 154, std::min(300.0f, w));
  row(kTexMethod, 1, 180, L"HD Textures", method == 1 ? L"Real Time" : method == 2 ? L"Both" : L"From Your Disc", true);
  Body(gr, methodText, RectF(x, 214, w, 48 + dyM), pal.text, 15);
  // Scale and memory (ADR 0025): the HD scale of the next Generate, the video memory the textures may take, the RAM caches
  Section(gr, L"Scale and Memory", hx, 154 + dyR, hw);
  auto sideRow = [&](int id, int r, float y, const wchar_t* label, const std::wstring& value) {
    const RectF rc(hx, y + dyR, hw, 30);
    const RectF box = ValueBox(gr, rc, value, 18, hx + 142);
    const bool f = Add(id, rc, r, 1, true, box, hx + 142);
    FxRow(gr, id, rc, f);
    const RectF valueR(box.X + 6, y + dyR, box.Width - 36, 30);
    const st::FitResult fit = st::FitOutlined(gr, label, 134, 18);
    MenuItem(gr, id, fit.text, RectF(hx + 16, y + dyR, 152, 30), fit.size, f, Align::Left);  // (16 px inset at both ends, as the other rows)
    ValueBoxFrame(gr, box, f || g.drop.id == id);
    st::Item(gr, value, valueR, 18, f, Align::Right);
    DropArrow(gr, id, box, f);
  };
  sideRow(kTexVram, 1, 180, L"Video Memory", VramText(MemoryInt(L"hd_vram_mb")));
  sideRow(kTexRam, 2, 213, L"RAM Caches", RamText(MemoryInt(L"ram_cache_mb")));
  st::Plain(gr, F(L"Video: Auto = {0}, up to {1}", {FormatBytes(VramAuto()), FormatBytes(VramMax())}), RectF(hx, 249 + dyR, hw, 20), 14, pal.dim);
  st::Plain(gr, F(L"RAM: Auto = {0}, up to {1}", {FormatBytes(RamAuto()), FormatBytes(RamMax())}), RectF(hx, 269 + dyR, hw, 20), 14, pal.dim);
  st::Plain(gr, PackScale() ? F(L"The textures in the folder are {0}x.", {std::to_wstring(PackScale())}) : std::wstring(T(L"No HD textures made yet.")),
            RectF(hx, 289 + dyR, hw, 20), 14, pal.dim);
  {  // the live estimate (changes with the scale, the Hardware Usage, the GPU choice and what is left to make)
    const std::wstring est = EstimateText();
    if (!est.empty()) {
      const st::FitResult fit = st::FitPlain(gr, est, hw - 4, 15);
      st::Plain(gr, fit.text, RectF(hx, 309 + dyR, hw, 20), fit.size, pal.orangeHi);
    }
  }
  if (const wchar_t* lock = Hd8Lock())  // (8x greyed out, with its reason)
    st::Plain(gr, F(L"8x: {0}", {T(lock)}), RectF(hx, 329 + dyR, hw, 20), 14, pal.orangeHi);
  Body(gr, scaleGuide, RectF(x, guideY, availW, guideH), pal.dim, 14);  // (the 2x / 4x / 8x guide, under the scale selector)
  Section(gr, L"Upscaler", x, 262 + dyU, std::min(300.0f, w));
  // (the Real-ESRGAN Folder row lives in the Advanced group below Generate)
  row(kTexGpu, 6, 288 + dyU, L"Real-ESRGAN GPU", g.cfg.esrganGpu == 1 ? L"Fast (native Vulkan)" : L"Automatic (recommended)", true);
  Body(gr, L"Automatic picks the fastest device and redoes black textures or GPU errors on a slower, safer one.", RectF(x, 320 + dyU, w, 44), pal.dim, 14);  // (two lines of the 16 px floor)
  {  // Hardware Usage: the share of this PC the generation may use (threads, video memory per batch)
    const int k = UsageIndex();
    row(kTexUsage, 7, 362 + dyU, L"Hardware Usage", kUsageNames[k], true);
    const auto up = UsageNow(k);
    const std::wstring uses = i18n::Plural(up.threads, L"Uses 1 CPU thread and up to {1} of video memory per batch", L"Uses {0} CPU threads and up to {1} of video memory per batch",
                                           {std::to_wstring(up.threads), FormatBytes(static_cast<std::uint64_t>(up.vramBudgetMb) << 20)});
    if (narrow) {
      Body(gr, kUsageText[k], RectF(x, 394 + dyU, w, 44), pal.dim, 14);
      Body(gr, uses, RectF(x, 438 + dyU, w, 44), pal.dim, 14);
      Button(gr, kTexGuide, RectF(x, 484 + dyU, std::min(w, 360.0f), 34), L"Real-ESRGAN Guide", 8, 0, 18);  // (narrow: drawn under Hardware Usage, before Generate: row 8, Generate moves to row 9)
    } else {
      Button(gr, kTexGuide, RectF(hx, 386, std::min(hw, 360.0f), 34), L"Real-ESRGAN Guide", 5, 1, 18);
      Body(gr, uses, RectF(hx, 424, hw, 48), pal.dim, 14);  // (right column, under the Guide button)
      Body(gr, kUsageText[k], RectF(x, 394 + dyU, w, 44), pal.dim, 14);  // (left column only: never under the right column)
    }
  }
  // Status: what the folder holds now (the prepared cache is part of Generate)
  const texcache::Status& tc = g.texCache;
  std::wstring status;
  if (method == 1) {
    status = L"Real time: made while you play";
  } else if (g.hd.generated) {
    status = F(L"{0} textures from your disc  ·  {1}x", {std::to_wstring(g.hd.count), std::to_wstring(g.hd.scale)});
    if (ScaleChanged()) status += L"  ·  " + F(L"not generated for {0}x yet", {std::to_wstring(HdScaleSetting())});
    else if (MethodChanged()) status += L"  ·  " + std::wstring(T(L"made with another upscaling method"));
    else if (tc.valid && tc.upToDate) status += L"  ·  " + F(L"prepared ({0})", {FormatBytes(tc.bytes)});
    else if (tc.valid && tc.outdated) status += L"  ·  " + std::wstring(T(L"out of date"));
    else status += L"  ·  " + std::wstring(T(L"not prepared"));
  } else {
    status = g.hd.extracted ? L"The textures of your disc are read; the HD textures are not made yet" : L"Not generated yet";
  }
  st::Plain(gr, status, RectF(x, 456 + dyT, availW, 22), 16, pal.text);
  const bool anyJob = g.job.running && g.job.job != Job::CheckPackage;
  const bool canGenerate = !anyJob && !g.game && !g.paths.texup.empty() && !g.cfg.disc.empty() && method != 1 && !hdOff;
  const bool canClear = !anyJob && !g.game && (g.hd.generated || g.hd.extracted || tc.exists);
  // The main flow stays in view: Generate (or the running job and Cancel). Under it the collapsible Advanced group (closed by default):
  // Real-ESRGAN Folder, Retry Low-Quality, Clear HD Textures and Open Textures Folder.
  const bool wrapCancel = availW < 860.0f;  // (Cancel goes under the progress bar when the page is narrow)
  const int rg = narrow ? 1 : 0;  // (the narrow layout's Guide button takes row 7 above the action buttons)
  const float y0 = 482 + dyT;
  float flowEnd = y0 + 42.0f;
  if (busy) {
    PaintJob(gr, x, y0, std::min(640.0f, availW));
    Button(gr, kJobCancel, RectF(wrapCancel ? x : x + 680, y0 - 8 + (wrapCancel ? 82.0f : 0.0f), 180, 40), L"Cancel", 8 + rg, 0, 21);
    flowEnd = y0 + (wrapCancel ? 82.0f + 32.0f : 78.0f);
  } else {
    const bool redo = HdRetryOffered();
    Button(gr, kTexGenerate, RectF(x, y0, 290, 42),
           ScaleChanged() ? F(L"Generate Again at {0}x", {std::to_wstring(HdScaleSetting())})
                          : redo || MethodChanged() ? std::wstring(T(L"Generate Again")) : std::wstring(T(L"Generate HD Textures")), 8 + rg, 0, 21, canGenerate);
    if (redo) {  // (under the button, outside Advanced)
      const std::wstring why = i18n::Plural(hdRetry.builtinMade, L"1 texture was made with the built-in filter. Generate Again redoes only the low-quality ones with Real-ESRGAN.",
                                            L"{0} textures were made with the built-in filter. Generate Again redoes only the low-quality ones with Real-ESRGAN.",
                                            {std::to_wstring(hdRetry.builtinMade)});
      const float whyW = std::min(900.0f, availW), whyH = st::PlainHeight(gr, why, whyW, 15) + 4.0f;
      Body(gr, why, RectF(x, y0 + 50.0f, whyW, whyH), pal.orangeHi, 15);
      flowEnd = y0 + 50.0f + whyH;
    }
  }
  const bool advOpen = hp2groups::IsOpen(g.cfg.groupsOpen, hp2groups::kAdvanced) || g.armed == kTexClear || g.armed == kTexImport;  // (an armed Clear or Import stays in sight)
#ifdef HP2_NIGHTLY  // the developer tool: a ready-made texture pack from a .zip (nightly builds only, said under the button)
  {
    flowEnd += hp2layout::kGapM;
    Button(gr, kTexPackImport, RectF(x, flowEnd, std::min(availW, 520.0f), 38), L"Import texture pack (.zip)", 9 + rg, 0, 19, !anyJob && !g.game, Align::Left);
    flowEnd += 38.0f + 4.0f;
    const std::wstring warn = T(L"Developer tool, for testing: it adds a texture pack you made from your own disc. Not a supported feature.");
    const float warnW = std::min(900.0f, availW), warnH = st::PlainHeight(gr, warn, warnW, 14) + 4.0f;
    Body(gr, warn, RectF(x, flowEnd, warnW, warnH), pal.orangeHi, 14);
    flowEnd += warnH;
  }
#endif
  const RectF advHead(x, flowEnd + hp2layout::kGapM, std::min(w, 600.0f), static_cast<float>(hp2layout::kRowH));
  {
    const bool hf = Add(kSetGroup + static_cast<int>(hp2groups::kAdvanced), advHead, 10 + rg, 0);
    GroupHeader(gr, hp2groups::kAdvanced, 4, advOpen, advHead, hf, std::wstring());
  }
  float contentEnd = advHead.GetBottom();
  if (advOpen) {
    const float gap = static_cast<float>(hp2layout::kGapS);
    float ay = advHead.GetBottom() + gap;
    int nr = 11 + rg;
    {  // Upscaler manager (ADR 0037 B): the target, then one (All) or two (Custom) upscaler rows with their state, tag and action
      const upscalers::Target tg = upscalers::TargetFromIndex(g.cfg.upscaleTarget);
      row(kTexUpscaler, nr++, ay, L"Upscale target", TargetLabel(tg), true);
      ay += rh + gap - 3.0f;
      const float noteW = std::min(availW - 16.0f, 800.0f);  // (wraps: a long translation takes a second line, the rows below move)
      const auto slotRow = [&](int slot, int dropId, int actId, const wchar_t* label) {
        const std::string& id = SlotId(slot);
        const upscalers::Upscaler* u = upscalers::Find(id);
        row(dropId, nr++, ay, label, T(UpscalerName(id)), true);
        ay += rh + gap - 3.0f;
        if (!u) return;
        const upscalers::InstallState st = UpscalerState(id);
        std::wstring line = F(L"{0}  ·  {1}", {T(StateChip(st)), T(SpecialtyTag(*u, slot))});
        if (g.nomosConverted && id == upscalers::kNomos) line += L"  ·  " + std::wstring(T(L"Converted locally"));
        const float lh = std::max(22.0f, st::PlainHeight(gr, line, noteW, 15));
        st::Plain(gr, line, RectF(x + 16, ay, noteW, lh), 15, upscalers::Usable(st) ? pal.dim : pal.orangeHi, Align::Left, true);
        ay += lh + gap;
        const std::string fetch = UpscalerToFetch(id);
        const float bw = std::min(availW, 520.0f);
        const auto btn = [&](int bid, const wchar_t* lab) {
          Button(gr, bid, RectF(x, ay, bw, 38), lab, nr++, 0, 19, !busy && !g.game, Align::Left);
          ay += 38.0f + gap;
        };
        if (!fetch.empty()) {
          const upscalers::Upscaler* fu = upscalers::Find(fetch);
          const upscalers::InstallState fstate = UpscalerState(fetch);
          if (fu && upscalers::Downloadable(*fu)) btn(actId, fstate == upscalers::InstallState::Damaged ? L"Repair" : L"Download");
          btn(kTexImpAll + slot, L"Import from Downloads...");
        }
        const upscalers::Upscaler* gh = SlotGithubEntry(slot);
        if (gh) btn(kTexGhAll + slot, L"GitHub / Releases");
        if (!LegacyOfSlot(id).empty()) btn(kTexMvAll + slot, L"Move to tools folder");
      };
      if (upscalers::ShowsAll(tg)) slotRow(0, kTexUpAll, kTexActAll, L"Upscaler");
      if (upscalers::ShowsUi(tg)) slotRow(1, kTexUpUi, kTexActUi, L"UI upscaler");
      if (upscalers::ShowsWorld(tg)) slotRow(2, kTexUpWorld, kTexActWorld, L"World upscaler");
      if (upscalers::UsesTool(UpscalerChosen()) && UpscalerEffective() != UpscalerChosen()) {  // (a part is missing: the run would use another, said once)
        const std::wstring hint = T(g.nomos && g.esrgan.empty() ? L"Nomos8kSC is installed but needs Real-ESRGAN: install it first."
                                    : g.esrgan.empty()          ? L"Real-ESRGAN is needed for this method."
                                                                : L"Nomos8kSC is not installed: add it below to use this method.");
        const float hintH = std::max(22.0f, st::PlainHeight(gr, hint, noteW, 15));
        st::Plain(gr, hint, RectF(x + 16, ay, noteW, hintH), 15, pal.orangeHi, Align::Left, true);
        ay += hintH + gap;
      }
    }
    // Where each kind of upscaler comes from: three labelled cards (built-in, downloadable ncnn, the player's own .pth / ncnn folder).
    const float cardW = std::min(availW, 600.0f), cardTextW = std::min(availW - 16.0f, 800.0f);
    const auto card = [&](const wchar_t* title, const wchar_t* text) {
      Section(gr, T(title), x, ay, cardW);
      ay += 32.0f;
      const std::wstring body = T(text);
      const float bh = st::PlainHeight(gr, body, cardTextW, 15) + 4.0f;
      Body(gr, body, RectF(x + 8, ay, cardTextW, bh), pal.dim, 15);
      ay += bh + gap;
    };
    card(L"Built-in (bundled)",
         L"Built-in filter (Lanczos): part of the launcher, nothing to download and no graphics card needed. Fast, but softer than an AI upscaler.");
    card(L"Downloadable (ncnn, ready to use)",
         L"Real-ESRGAN x4plus (ncnn-vulkan build, .zip, BSD-3-Clause): get it from github.com/xinntao/Real-ESRGAN (Releases, "
         L"realesrgan-ncnn-vulkan-20220424-windows.zip), then import it below. Nomos8kSC 4x (ncnn pair, about 33 MB, CC BY 4.0): see openmodeldb.info "
         L"(4xNomos8kSC), then import it with the buttons at the end.");
    row(kTexFolder, nr++, ay, L"Real-ESRGAN Folder", g.cfg.esrganFolder.empty() ? L"(not set)" : ShortPath(g.cfg.esrganFolder), false);
    ay += rh + gap - 3.0f;  // (the row band is rh - 3 high)
    {  // Installed / Not installed: the upscaler the launcher uses (tools\realesrgan, complete) or the one in the folder chosen above
      const bool installed = hp2esrgan::ValidateInstall(g.paths.dir / L"tools" / L"realesrgan") || !g.esrgan.empty();
      st::Plain(gr, installed ? std::wstring(T(L"Upscaler: Installed")) : std::wstring(T(L"Upscaler: Not installed")), RectF(x + 16, ay, std::min(availW, 520.0f), 24), 19,
                installed ? pal.text : pal.orangeHi);
      ay += 26.0f + gap;
    }
    Button(gr, kTexImport, RectF(x, ay, std::min(availW, 520.0f), 38),
           g.armed == kTexImport ? L"Press again to import (unknown build)" : L"Import downloaded upscaler...", nr++, 0, 19, !busy && !g.game, Align::Left);
    ay += 38.0f + gap;
    Button(gr, kTexGithub, RectF(x, ay, std::min(availW, 520.0f), 38), L"Open GitHub page", nr++, 0, 19, !g.game, Align::Left);
    ay += 38.0f + gap;
    Button(gr, kTexOmdb, RectF(x, ay, std::min(availW, 520.0f), 38), L"Open OpenModelDB page (Nomos8kSC)", nr++, 0, 19, !g.game, Align::Left);
    ay += 38.0f + gap;
    Button(gr, kTexRecycle, RectF(x, ay, std::min(availW, 520.0f), 38),
           g.cfg.recycleImport ? L"Recycle the downloaded file after import: On" : L"Recycle the downloaded file after import: Off", nr++, 0, 19,
           !busy && !g.game, Align::Left);
    ay += 38.0f + gap;
    card(L"Import your own (.pth / ncnn folder)",
         L".pth: PyTorch weights, converted to ncnn on this PC (needs Python and pnnx: yours, or temporary ones the launcher downloads only after you "
         L"confirm). ncnn folder or .zip: a ready .param + .bin pair. Only the models the launcher lists are accepted.");
    {
      const float bw = std::min(availW, 520.0f), badgeW = 58.0f;
      Button(gr, kTexImportPth, RectF(x, ay, bw - badgeW - 8.0f, 38), L"Import .pth model...", nr++, 0, 19, !busy && !g.game, Align::Left);
      const RectF badge(x + bw - badgeW, ay + 4.0f, badgeW, 30.0f);  // the format this button takes
      Pen bp(Ca(pal.orange, 200), 1.5f);
      gr.DrawRectangle(&bp, badge.X + 0.5f, badge.Y + 0.5f, badge.Width - 1.0f, badge.Height - 1.0f);
      st::Outlined(gr, L".pth", badge, st::ItemFamily(), FontStyleBold, 16, pal.orange, Align::Center, 0.0f, 0.0f);
      ay += 38.0f + gap;
      Button(gr, kTexAddModel, RectF(x, ay, bw, 38), L"Import ncnn model folder...", nr++, 0, 19, !busy && !g.game, Align::Left);
      ay += 38.0f + gap;
      if (hp2pth::Evaluate(hp2pth::kManifest) != hp2pth::Availability::Ready) {  // the download of the temporary tools stays hidden until every file is pinned
        const std::wstring hint = T(L"Temporary Python tools: not available yet in this version. Use your own Python and pnnx (python_path / pnnx_path in launcher.ini).");
        const float hh = std::max(22.0f, st::PlainHeight(gr, hint, cardTextW, 14));
        st::Plain(gr, hint, RectF(x + 8, ay, cardTextW, hh), 14, pal.faint, Align::Left, true);
        ay += hh + gap;
      }
    }
    // Retry Low-Quality Textures: only for a pack with a quality record at the scale chosen (a legacy pack has none: nothing is offered),
    // needs the upscaler (the retry is for the model's textures). Zero weak textures: a line saying so instead of the button.
    if (!busy && method != 1 && !hdOff && g.hd.generated && !ScaleChanged() && !g.esrgan.empty()) {
      RefreshRetry();
      if (hdRetry.hasRecord) {
        if (hdRetry.retryable > 0) {
          Button(gr, kTexRetry, RectF(x, ay, std::min(availW, 520.0f), 38), F(L"Retry Low-Quality Textures ({0})", {std::to_wstring(hdRetry.retryable)}), nr++, 0, 19, canGenerate,
                 Align::Left);
          ay += 38.0f + gap;
        } else {
          const st::FitResult fit = st::FitPlain(gr, L"All generated textures already meet the target quality.", availW - 8, 15);
          st::Plain(gr, fit.text, RectF(x, ay, availW, 22), fit.size, pal.dim);
          ay += 22.0f + gap;
        }
      }
    }
    if (!busy && method != 1 && !hdOff) {  // replacements the game skipped (quarantine.txt): the full Generate makes them again
      RefreshRetry();
      if (hdRetry.quarantined > 0) {
        const st::FitResult fit = st::FitPlain(gr, F(L"{0} unreadable replacement(s) were skipped. Regenerate to fix.", {std::to_wstring(hdRetry.quarantined)}), availW - 8, 15);
        st::Plain(gr, fit.text, RectF(x, ay, availW, 22), fit.size, pal.orangeHi);
        ay += 22.0f + gap;
        Button(gr, kTexQuarantine, RectF(x, ay, std::min(availW, 520.0f), 38), L"Regenerate Skipped Textures", nr++, 0, 19, canGenerate, Align::Left);
        ay += 38.0f + gap;
      }
    }
    const auto bc = hp2layout::HStack({x, ay, std::min(availW, 2 * 290.0f + gap), 42}, 2, gap);
    Button(gr, kTexClear, ToRectF(bc[0]), g.armed == kTexClear ? L"Press again to delete" : L"Clear HD Textures", nr, 0, 21, canClear, Align::Center, Weight::Danger);
    Button(gr, kTexOpen, ToRectF(bc[1]), L"Open Textures Folder", nr, 1, 21);
    contentEnd = ay + 42.0f;
  }
  const float noteY = contentEnd + hp2layout::kGapM;
  std::wstring note;
  ARGB colour = pal.text;
  if (g.armed == kTexClear) {  // (the one button that deletes: only what Generate can make again from the disc)
    note = L"Delete the HD textures made from your disc and the prepared copy? Generate makes them again. Your own files, "
           L"screenshots and saves are not touched. Press the button again to confirm.";
    colour = pal.orangeHi;
  } else if (g.armed == kTexImport) {  // an unknown zip: its hash, and one more press to go on
    note = F(L"Unknown build: this zip is not a release the launcher knows. SHA-256 {0}. Press Import again to continue.", {Widen(g.esrganHash)});
    colour = pal.orangeHi;
  } else if (!g.texResult.empty()) {
    note = g.texResult;
    if (g.texBad) colour = pal.bad;
  } else if (hdOff) {  // 1x: the pack on disk is left alone
    note = T(L"Original PS2 textures active (1x). Your generated HD pack is kept on disk.");
    colour = pal.orangeHi;
  } else if (g.paths.texup.empty()) {
    note = L"hp2-texup.exe was not found next to the launcher. Install the game again (docs/GETTING-STARTED.md).";
  } else if (method == 1) {
    note = L"Real time needs nothing here. The textures it makes are kept in textures\\replace\\auto for the next time.";
    colour = pal.dim;
  } else {
    note = L"This reads your disc (about a minute), then makes the HD textures: seconds with the built-in filter, longer with "
           L"Real-ESRGAN. You can stop it and play: it continues where it stopped.";
    colour = pal.dim;
  }
  const float textW = std::min(900.0f, availW);
  float footY = contentEnd + hp2layout::kGapM;
  if (!busy) {
    const float noteH = st::PlainHeight(gr, note, textW, 15) + 4.0f;
    Body(gr, note, RectF(x, noteY, textW, noteH), colour, 15);
    footY = std::max(footY, noteY + noteH + 6.0f);
  }
  // (no Real-ESRGAN found: the footnote says where to get it; three lines at most in every language)
  const std::wstring foot = g.esrgan.empty() ? L"Real-ESRGAN is not included with the game. Improve textures downloads it after you confirm, or get it from the GitHub "
                                               L"page yourself and press Import downloaded upscaler. Licence: see About. Your disc and files are never sent."
                                             : L"Real-ESRGAN is not included with the game: it was added on this PC (see About for its licence). Your disc and "
                                               L"files are never sent; the launcher only checks GitHub for updates.";
  const float footH = st::PlainHeight(gr, foot, textW, 14) + 6.0f;
  Body(gr, foot, RectF(x, footY, textW, footH), pal.faint, 14);
  vw.bottom = footY + footH + 8.0f + vw.dy;
  EndView(gr, view);
}

// The Real-ESRGAN guide: a panel over the HD Textures page (Esc, B or Close returns). Every text is a translated string; the
// steps are numbered by the code and the heights follow the text (a language may need more lines).
// The panel both Real-ESRGAN overlays of the HD Textures page stand on.
void OverlayPanel(Graphics& gr) {
  const RectF box(kIn0 - 8, 146, kIn1 - kIn0 + 8, 478);
  const float cut = 26;  // the angled corners of the game's panels
  const PointF poly[6] = {{box.X + cut, box.Y}, {box.GetRight(), box.Y}, {box.GetRight(), box.GetBottom() - cut},
                          {box.GetRight() - cut, box.GetBottom()}, {box.X, box.GetBottom()}, {box.X, box.Y + cut}};
  if (hp2style::look.kind == hp2style::LookKind::Game) {
    LinearGradientBrush fill(PointF(box.X, box.Y), PointF(box.X, box.GetBottom()), Color(pal.boxA), Color(pal.boxB));
    gr.FillPolygon(&fill, poly, 6);
    Pen edge(Ca(pal.orange, 150), 1.5f);
    gr.DrawLines(&edge, poly, 6);
    gr.DrawLine(&edge, poly[5].X, poly[5].Y, poly[0].X, poly[0].Y);
  } else {
    st::Popup(gr, box);  // (the other looks have no angled corners)
  }
}

void PaintGuide(Graphics& gr) {
  const float x = kIn0 + 16, w = kIn1 - kIn0 - 32;
  OverlayPanel(gr);
  Section(gr, L"Real-ESRGAN Guide", x, 158, w);
  float y = 192;
  auto text = [&](const std::wstring& s, float indent, ARGB c) {
    const float sz = 15, avail = w - indent;
    const float h = st::PlainHeight(gr, s, avail, sz) + 2;
    Body(gr, s, RectF(x + indent, y, avail, h), c, sz);
    y += h + 5;
  };
  text(L"Real-ESRGAN is an optional AI upscaler that makes the HD textures sharper. It is not included: Improve textures downloads it after "
         L"you confirm, or follow these steps to add it yourself. It needs a Vulkan graphics card.", 0, pal.text);
  y += 4;
  const wchar_t* steps[] = {L"In Advanced, press Open GitHub page and download the .zip.",
                            L"Press Import downloaded upscaler and choose that file. Nothing to unzip.",
                            L"Choose the HD Scale, then the Method.",
                            L"Press Generate HD Textures. You can stop and play; it continues where it stopped.", L"Play."};
  for (int i = 0; i < 5; ++i) {
    st::Outlined(gr, std::to_wstring(i + 1), RectF(x, y - 2, 26, 26), st::HeaderFamily(), FontStyleBold, 20, pal.orange, Align::Left, 0.0f, 2.0f);
    text(steps[i], 30, pal.text);
  }
  y += 4;
  text(L"2x is the quickest and smallest. 4x is sharper but takes more time, disk (about 4 GB) and video memory. 8x (about 17 GB; needs "
         L"6 GB video memory and 20 GB free disk, so only if your PC allows it) takes the most. Recommended: internal resolution 8x "
         L"with 4x Real-ESRGAN textures.", 0, pal.orangeHi);
  y += 4;
  text(L"Changed the HD Scale? The button becomes Generate Again at Nx. Clear HD Textures (press twice) removes the HD textures made "
         L"from your disc.", 0, pal.text);
  text(L"Real-ESRGAN GPU: Automatic redoes black textures on a slower, safer device; Fast always uses the native Vulkan driver.", 0, pal.text);
  text(L"Without Real-ESRGAN the built-in Lanczos filter is used.", 0, pal.dim);
  Button(gr, kGuideClose, RectF(x, 570, 220, 42), L"Close", 0, 0, 21);
}

// "Download Real-ESRGAN?": what it is, its licence, where it comes from and how big it is. Only Download fetches anything.
void PaintImproveAsk(Graphics& gr) {
  const float x = kIn0 + 16, w = kIn1 - kIn0 - 32;
  OverlayPanel(gr);
  Section(gr, L"Download Real-ESRGAN?", x, 158, w);
  float y = 194;
  auto text = [&](const std::wstring& s, ARGB c) {
    const float h = st::PlainHeight(gr, s, w, 15) + 2;
    Body(gr, s, RectF(x, y, w, h), c, 15);
    y += h + 10;
  };
  text(T(L"Real-ESRGAN is an AI upscaler that makes the HD textures sharper. It is not part of the game: it is downloaded only if you press Download. It needs a Vulkan graphics card."), pal.text);
  text(T(L"Licence: BSD 3-Clause (Xintao Wang). Its program realesrgan-ncnn-vulkan is MIT; the ncnn library inside it is BSD 3-Clause (Tencent). Full texts: THIRD_PARTY_NOTICES.md."), pal.text);
  text(T(L"Source: the official release v0.2.5.0 of xinntao/Real-ESRGAN on GitHub."), pal.text);
  text(L"github.com/xinntao/Real-ESRGAN/releases/download/v0.2.5.0/\nrealesrgan-ncnn-vulkan-20220424-windows.zip", pal.dim);
  text(F(L"Size: about {0} MB to download, about 100 MB of disk. The file is checked (SHA-256) before anything is installed.", {std::to_wstring(hdimprove::kToolMb)}), pal.text);
  if (g.improveChain)
    text(F(L"Then the HD textures are made at {0}x and prepared (about {1} GB). You can cancel at any time; press Improve textures again to go on.",
           {std::to_wstring(HdScaleSetting()), std::to_wstring(diskneed::HdBytes(HdScaleSetting()) / diskneed::kGB)}),
         pal.orangeHi);
  Button(gr, kImproveYes, RectF(x, 570, 240, 42), L"Download", 0, 0, 21, true, Align::Center, Weight::Primary);
  Button(gr, kTexGithub, RectF(x + 256, 570, 280, 42), L"GitHub / Releases", 0, 1, 21);
  Button(gr, kImproveNo, RectF(x + 552, 570, 220, 42), L"Cancel", 0, 2, 21);
}

float PaintStorage(Graphics& gr, float y0, int nav);

void PaintSetup(Graphics& gr) {
  // Scrolls only when the Versions / Storage groups are open (closed, everything fits the panel as before).
  const GraphicsState view = BeginView(gr, RectF(kPanelX, kPanelY + 4, kPanelR - kPanelX, kPanelB - 2 - (kPanelY + 4)));
  float y = 154;
  // ok: 1 tick, 0 cross, -1 none. wrap: a value longer than the row is shown whole and the row grows (a refusal of the disc).
  auto row = [&](const std::wstring& label, const std::wstring& value, int ok, bool wrap = false) {
    const float valueW = kIn1 - kIn0 - 260;
    const float h = wrap ? std::max(36.0f, st::PlainHeight(gr, value, valueW, 16) + 8) : 36.0f;
    st::Cell(gr, RectF(kIn0, y, kIn1 - kIn0, h), false);
    st::Item(gr, label, RectF(kIn0 + 14, y, 200, 36), 19, false);
    if (ok >= 0) st::Mark(gr, kIn0 + 214, y + 8, 20, ok == 1);
    st::Plain(gr, value, RectF(kIn0 + (ok >= 0 ? 244 : 214), y, valueW, h), 16, pal.text, st::Align::Left, h > 36.0f);
    y += h + 3;
  };
  const DiscCheck& dc = g.disc;
  row(L"Disc Folder", g.cfg.disc.empty() ? L"(none)" : g.cfg.disc, dc.state == DiscState::Ok ? 1 : 0);
  row(L"Edition", dc.state == DiscState::Ok ? L"North America, SLUS-20362 (supported)" : dc.detail, dc.state == DiscState::Ok ? 1 : 0, true);
  row(L"Disc Files", g.cfg.verified ? F(L"All files match the original disc (checked {0})", {FormatAgo(g.cfg.verified)})
                                    : L"Not checked file by file yet", g.cfg.verified ? 1 : -1);
  std::error_code ec;
  static bool hasPkg = false;  // (read from the disk at most every 2 s, not at every frame)
  static std::uint64_t pkgBytes = 0;
  static double pkgAt = -10;
  if (Clock() - pkgAt > 2.0) {
    pkgAt = Clock();
    hasPkg = fs::exists(g.paths.package, ec);
    pkgBytes = hasPkg ? static_cast<std::uint64_t>(fs::file_size(g.paths.package, ec)) : 0;
  }
  std::wstring pkg = g.pkg == Pkg::Ok ? L"Prepared for this version" : g.pkg == Pkg::Checking ? L"Checking..."
                     : hasPkg ? L"Made by another version: prepare again" : L"Not prepared yet";
  if (hasPkg && g.pkg == Pkg::Ok) pkg = std::wstring(T(pkg.c_str())) + L" (" + FormatBytes(pkgBytes) + L")";
  row(L"Game", pkg, g.pkg == Pkg::Ok ? 1 : g.pkg == Pkg::Checking ? -1 : 0);
  row(L"Game Folder", g.paths.dir.wstring(), -1);
  row(L"Recompiler", g.paths.recomp.empty() ? L"hp2recomp.exe not found" : g.paths.recomp.filename().wstring(), g.paths.recomp.empty() ? 0 : 1);
  const bool busy = g.job.running && g.job.job != Job::CheckPackage;
  const bool versionsOpen = hp2groups::IsOpen(g.cfg.groupsOpen, hp2groups::kVersions);
  // What a wrapped row added: everything below moves down by it, less the spare space above the buttons (down to kGapXS), so that the
  // closed page still fits without scrolling and its last line is not cut.
  const float grown = std::max(0.0f, y - (154.0f + 6 * 39) - (400.0f - (154.0f + 6 * 39 - 3) - hp2layout::kGapXS));
  float noteY = 598.0f + grown;
  if (busy) {
    PaintJob(gr, kIn0, 412 + grown, 640);
    Button(gr, kJobCancel, RectF(kIn0 + 680, 404 + grown, 180, 40), L"Cancel", 0, 0, 21);
  } else {
    // 4 x 2 grid (kGapM between columns, kGapS between rows); under it the collapsible Versions group (closed by default)
    const float gridY = 400 + grown, gridH = 2 * 42 + hp2layout::kGapS;
    const auto cells = hp2layout::Grid({kIn0, gridY, 910, gridH}, 4, 2, static_cast<float>(hp2layout::kGapM), static_cast<float>(hp2layout::kGapS));
    auto at = [&](int i) { return ToRectF(cells[static_cast<std::size_t>(i)]); };
    Button(gr, kSetupCheck, at(0), L"Check All Files", 0, 0, 21, dc.state == DiscState::Ok, Align::Center, Weight::Primary);
    Button(gr, kSetupPrepare, at(1), L"Prepare Again", 0, 1, 21, dc.state == DiscState::Ok);
    Button(gr, kSetupDisc, at(2), L"Change Disc...", 0, 2, 21);
    Button(gr, kSetupArt, at(3), L"Refresh Artwork", 0, 3, 21, dc.state == DiscState::Ok && g.cfg.useDiscArt != 0);
    Button(gr, kSetupFolder, at(4), L"Open Game Folder", 1, 0, 21);
    Button(gr, kSetupIcon, at(7), L"Restore Default Icon", 1, 3, 21);
    Button(gr, kSetupShortcut, at(5), L"Desktop Shortcut", 1, 1, 21);
    Button(gr, kSetupCaches, at(6),
           g.armed == kSetupCaches ? std::wstring(T(L"Press again to clean")) : g.cacheBytes ? F(L"Clean Caches ({0})", {FormatBytes(g.cacheBytes)}) : std::wstring(T(L"Clean Caches")),
           1, 2, 21, g.cacheBytes != 0, Align::Center, Weight::Danger);  // (confirms with "press again")
    const RectF head(kIn0, gridY + gridH + hp2layout::kGapS, 910, static_cast<float>(hp2layout::kRowH));
    const bool hf = Add(kSetGroup + static_cast<int>(hp2groups::kVersions), head, 2, 0);
    GroupHeader(gr, hp2groups::kVersions, 3, versionsOpen, head, hf, std::wstring());
    if (versionsOpen) {
      const auto vc = hp2layout::HStack({kIn0, head.GetBottom() + hp2layout::kGapS, 910, 42}, 3, static_cast<float>(hp2layout::kGapM));
      Button(gr, kSetupUpdate, ToRectF(vc[0]), L"Check for Updates", 3, 0, 21, !g.updBusy);
      Button(gr, kSetupOlder, ToRectF(vc[1]), L"Older Versions", 3, 1, 21);
      Button(gr, kSetupChannel, ToRectF(vc[2]), g.cfg.updateChannel == 1 ? L"Channel: Nightly" : L"Channel: Stable", 3, 2, 21, !g.updBusy);
    }
    // the collapsible Storage group (Open Data Folder, Refresh, what the data folder holds and the deletes; closed by default)
    const float storY = (versionsOpen ? 608.0f : 554.0f) + grown;
    const bool storOpen = hp2groups::IsOpen(g.cfg.groupsOpen, hp2groups::kStorage);
    const int storNav = versionsOpen ? 4 : 3;
    const RectF sh(kIn0, storY, 910, static_cast<float>(hp2layout::kRowH));
    const bool sf = Add(kSetGroup + static_cast<int>(hp2groups::kStorage), sh, storNav, 0);
    GroupHeader(gr, hp2groups::kStorage, 2, storOpen, sh, sf, std::wstring());
    noteY = sh.GetBottom() + hp2layout::kGapS;
    if (storOpen) {
      noteY = PaintStorage(gr, sh.GetBottom() + hp2layout::kGapS, storNav + 1) + hp2layout::kGapS;
    }
  }
  Body(gr, L"Your disc is only ever read. The launcher checks GitHub for updates and downloads only what you ask for.", RectF(kIn0, noteY, 900, 22), pal.faint, 14, false);
  vw.bottom = noteY + 22 + hp2layout::kGapM;
  EndView(gr, view);
}

// Storage (ADR 0026 addendum): what the data root holds by category, and the two deletes. Only regenerable data (cache, HD
// textures) is ever offered; the buttons confirm with "press again" naming the size and the Recycle Bin.
float PaintStorage(Graphics& gr, float y0, int nav) {  // the Storage group of the Setup page, from y0; returns the y after it
  using hp2storage::Category;
  hp2storage::Report rep;
  hp2storage::Usage cacheT, hdT, brandT;
  bool have = false;
  {
    std::lock_guard l(g.stor.m);
    rep = g.stor.report;
    cacheT = g.stor.cacheTargets;
    hdT = g.stor.hdTargets;
    brandT = g.stor.brandTargets;
    have = g.stor.have;
  }
  bool measuring;
  {
    std::lock_guard gl(g.stor.gate);
    measuring = g.stor.measuring;
  }
  const bool deleting = g.stor.deleting;
  float y = y0;
  const float w = kIn1 - kIn0;
  st::Cell(gr, RectF(kIn0, y, w, 36), false);
  st::Item(gr, L"Data Folder", RectF(kIn0 + 14, y, 200, 36), 19, false);
  st::Plain(gr, g.paths.data.wstring(), RectF(kIn0 + 214, y, w - 230, 36), 16, pal.text);
  y += 43;
  for (Category c : hp2storage::kAllCategories) {
    st::Cell(gr, RectF(kIn0, y, w, 33), false);
    st::Item(gr, hp2storage::CategoryName(c), RectF(kIn0 + 14, y, 220, 33), 19, false);
    const hp2storage::Usage u = rep.count(c) ? rep[c] : hp2storage::Usage{};
    st::Plain(gr, have ? FormatBytes(u.bytes) : std::wstring(T(L"Measuring...")), RectF(kIn0 + 240, y, 150, 33), 16, pal.text);
    st::Plain(gr, have ? i18n::Plural(static_cast<unsigned>(std::min<std::uint64_t>(u.files, 1000000u)), L"{0} file", L"{0} files", {std::to_wstring(u.files)}) : std::wstring(),
              RectF(kIn0 + 400, y, 170, 33), 16, pal.silver);
    const bool del = hp2storage::IsDeletable(c);
    st::Plain(gr, T(del ? L"Can be deleted" : L"Protected"), RectF(kIn0 + 590, y, w - 606, 33), 16, del ? pal.orange : pal.silver);
    y += 36;
  }
  const auto top = hp2layout::HStack({kIn0, y + 4, w, 40}, 2, static_cast<float>(hp2layout::kGapM));
  Button(gr, kStorFolder, ToRectF(top[0]), L"Open Data Folder", nav, 0, 21);
  Button(gr, kStorRefresh, ToRectF(top[1]), L"Refresh", nav, 1, 21, !measuring && !deleting);
  const bool busy = (g.job.running && g.job.job != Job::CheckPackage) || deleting;
  const auto low = hp2layout::HStack({kIn0, y + 52, w, 42}, 3, static_cast<float>(hp2layout::kGapM));
  Button(gr, kStorCache, ToRectF(low[0]),
         g.armed == kStorCache ? F(L"Press again to delete ({0})", {FormatBytes(cacheT.bytes)}) : std::wstring(T(L"Delete all cache")), nav + 1, 0, 21,
         have && !busy && cacheT.files != 0, Align::Center, Weight::Danger);
  Button(gr, kStorHd, ToRectF(low[1]),
         g.armed == kStorHd ? F(L"Press again to delete ({0})", {FormatBytes(hdT.bytes)}) : std::wstring(T(L"Delete all HD textures")), nav + 1, 1, 21,
         have && !busy && hdT.files != 0, Align::Center, Weight::Danger);
  Button(gr, kStorBrand, ToRectF(low[2]),
         g.armed == kStorBrand ? F(L"Press again to delete ({0})", {FormatBytes(brandT.bytes)}) : std::wstring(T(L"Delete disc artwork")), nav + 1, 2, 21,
         have && !busy && brandT.files != 0, Align::Center, Weight::Danger);
  std::wstring note = T(L"Deleted items go to the Recycle Bin. Saves, screenshots, your disc copy and the base game are never touched.");
  ARGB nc = pal.faint;
  if (g.armed == kStorCache || g.armed == kStorHd || g.armed == kStorBrand) {
    const hp2storage::Usage& u = g.armed == kStorCache ? cacheT : g.armed == kStorBrand ? brandT : hdT;
    nc = pal.orange;
    note = g.permWarn ? F(L"This drive has no Recycle Bin: {0} in {1} files would be deleted PERMANENTLY. Press again to confirm.", {FormatBytes(u.bytes), std::to_wstring(u.files)})
                      : F(L"{0} in {1} files will go to the Recycle Bin. Saves, screenshots, your disc copy and the base game are never touched. Press again to confirm.",
                          {FormatBytes(u.bytes), std::to_wstring(u.files)});
  }
  Body(gr, note, RectF(kIn0, y + 102, w, 44), nc, 14);
  return y + 102 + 44;
}

// Delete all cache / Delete all HD textures: the first press arms (the page names size and Recycle Bin), the second sends the
// category's targets (storage.h CollectTargets: deletable categories only, all inside the data root) to the Recycle Bin. On a
// drive without one nothing happens until a further explicit press (permWarn), never a silent permanent delete.
void StorageDelete(int id) {
  const hp2storage::Category c = id == kStorCache ? hp2storage::Category::Cache : id == kStorBrand ? hp2storage::Category::Branding : hp2storage::Category::HdTextures;
  if (!hp2storage::IsDeletable(c)) return;  // (always true here; the guard stays if a third button is ever added)
  if (g.armed != id) {
    g.armed = id;
    g.permWarn = false;
    return;
  }
  if (g.stor.deleting) return;
  if (g.stor.delWorker.joinable()) g.stor.delWorker.join();
  g.stor.deleting = true;  // (the buttons are disabled while it runs; kStorageDeleted ends it)
  const fs::path root = g.paths.data;
  const bool permanent = g.permWarn;
  HWND wnd = g.wnd;
  g.stor.delWorker = std::thread([root, c, permanent, wnd] {
    const std::vector<fs::path> targets = hp2storage::CollectTargets(root, c);
    const hp2storage::Usage u = hp2storage::MeasureTargets(root, c);
    const hp2recycle::Result r = hp2recycle::Recycle(root, targets, permanent);
    {
      std::lock_guard l(g.stor.m);
      g.stor.delResult = r;
      g.stor.delUsage = u;
      g.stor.delCat = c;
    }
    g.stor.deleting = false;
    if (wnd) PostMessageW(wnd, kStorageDeleted, 0, 0);
  });
}

// UI-thread end of StorageDelete (kStorageDeleted): the follow-ups and the toast.
void StorageDeleteDone() {
  if (g.stor.delWorker.joinable()) g.stor.delWorker.join();
  hp2recycle::Result r;
  hp2storage::Usage u;
  hp2storage::Category c;
  {
    std::lock_guard l(g.stor.m);
    r = g.stor.delResult;
    u = g.stor.delUsage;
    c = g.stor.delCat;
  }
  g.dirty = true;
  if (r.status == hp2recycle::Status::NoRecycleBin) {
    g.permWarn = true;
    return Toast(T(L"This drive has no Recycle Bin: the files would be deleted permanently. Press again to confirm."));
  }
  g.armed = -1;
  g.permWarn = false;
  RefreshCaches();
  if (c == hp2storage::Category::HdTextures) RefreshTextures();
  StartMeasure();
  if (r.status == hp2recycle::Status::Refused) return Toast(T(L"Some files are outside the data folder and were not touched. Nothing was removed."));
  if (r.status == hp2recycle::Status::Failed) return Toast(F(L"Some items could not be removed ({0} left).", {std::to_wstring(r.failed.size())}));
  Toast(r.permanent ? F(L"{0} deleted permanently.", {FormatBytes(u.bytes)}) : F(L"{0} sent to the Recycle Bin.", {FormatBytes(u.bytes)}));
}

void PaintAbout(Graphics& gr) {
  const float w = kIn1 - kIn0;
  float y = 150;
  auto block = [&](const wchar_t* title, const wchar_t* body, float h) {
    Section(gr, title, kIn0, y, w);
    const float bh = std::max(h, st::PlainHeight(gr, body, w, 15) + 2.0f);  // (the text decides: a language or the credits may need another line)
    Body(gr, body, RectF(kIn0, y + 26, w, bh), pal.text, 15);
    y += bh + 25;
  };
  block(L"What this is",
        L"HotPursuit2PC runs Need for Speed: Hot Pursuit 2 (PlayStation 2, 2002) natively on Windows. The game's program on "
        L"your own disc is translated into PC code right on your computer: no emulator, and no game files come with it. It is actively maintained by a fan who has played the game for over ten years and plans to keep supporting and updating it.",
        0);
  block(L"Made with AI",
        L"I started this project to get hands-on with building software together with AI. Almost all of the code was written "
        L"by an AI coding agent (Claude, in Claude Code) under my direction. AI isn't going away - it's a tool, and a pretty "
        L"good one for bringing the games of my childhood to the PC. More in the project's README.",
        0);
  block(L"Credits",
        L"Widescreen and 60 fps values from the PCSX2 community patches by nemesis2000, Aero_ and asasega - thank you! Code "
        L"generation by LLVM (Apache 2.0 with LLVM exceptions). The Play! emulator (BSD 2-Clause) was a reference during "
        L"development; none of it is in the native game.\n"
        L"Optional, not included: HD Textures can use Real-ESRGAN (BSD 3-Clause, Xintao Wang), realesrgan-ncnn-vulkan (MIT) and "
        L"ncnn (BSD 3-Clause, Tencent) once you add them. Licences: THIRD_PARTY_NOTICES.md.",
        0);
  block(L"Legal",
        L"Not affiliated with, sponsored by or endorsed by Electronic Arts or Sony. Need for Speed and Hot Pursuit 2 are "
        L"trademarks of Electronic Arts Inc.; PlayStation is a trademark of Sony Interactive Entertainment.",
        0);
  // (the artwork notice belongs to the Legal section: it follows the legal text, 72 px under the section's top; y is 78 below it now)
  Body(gr, L"Artwork shown in the launcher is read from your own disc on your PC and is never distributed.", RectF(kIn0, y - 6, w, 24), pal.text, 15);
  // the version line and Send Feedback, then (kGapS lower) the row of links: all Secondary, 16 px apart
  st::Plain(gr, F(L"HotPursuit2PC {0}  ·  MIT license", {kShownVersion}), RectF(kIn0, 548, 400, 24), 14, pal.faint);
  Button(gr, kAboutDiag, RectF(kIn0 + 458, 540, 240, 32), L"Copy Diagnostics", -1, 2, 18);
  Button(gr, kAboutFeedback, RectF(kIn0 + 706, 540, 214, 32), L"Send Feedback", -1, 3, 18);
  const float rowY = 540 + 32 + static_cast<float>(hp2layout::kGapS);
  Button(gr, kAboutProject, RectF(kIn0, rowY, 214, 40), L"Project Page", 0, 0, 20);
  Button(gr, kAboutGuide, RectF(kIn0 + 230, rowY, 214, 40), L"Getting Started", 0, 1, 20);
  Button(gr, kAboutReport, RectF(kIn0 + 460, rowY, 230, 40), L"Report a Problem", 0, 2, 20);
  Button(gr, kAboutLog, RectF(kIn0 + 706, rowY, 214, 40), L"Open Log", 0, 3, 20);
}

// --------------------------------------------------------------------------------------------------- the wizard ----
// The OOBE's strip of steps: Language, Disc, Profile, Effects, [Controls], Summary (Controls only once part 3 makes it ready).
void PaintOobeSteps(Graphics& gr, float x0) {
  struct StepCell { oobe::Step stage; const wchar_t* name; };
  std::vector<StepCell> cells = {{oobe::kLanguage, L"Language"}, {oobe::kDisc, L"Disc"}, {oobe::kProfile, L"Profile"}, {oobe::kLook, L"Effects"}};
  if constexpr (oobe::kOobeControlsStepReady) cells.push_back({oobe::kControls, L"Controls"});
  cells.push_back({oobe::kSummary, L"Summary"});
  const float pitch = 980.0f / static_cast<float>(cells.size()), w = pitch - 10;
  const oobe::Step cur = OobeStageOf(g.step);
  for (std::size_t i = 0; i < cells.size(); ++i) {
    const RectF r(x0 + static_cast<float>(i) * pitch, kPanelY, w, 36);
    const bool on = cells[i].stage == cur, done = cells[i].stage < cur;
    st::Cell(gr, r, on);
    const st::FitResult fit = st::FitOutlined(gr, std::to_wstring(i + 1) + L"  " + T(cells[i].name), r.Width - 24, 19);
    st::Outlined(gr, fit.text, RectF(r.X + 14, r.Y, r.Width - 20, r.Height), st::HeaderFamily(), FontStyleBold, fit.size,
                 on ? pal.orange : done ? pal.text : pal.faint, Align::Left, 0.0f, 2.0f);
  }
}
// Back / Skip Setup / Next along the bottom of a step (first = no Back; the last step has its own buttons). `row` follows the content's rows.
void PaintOobeBar(Graphics& gr, float x0, float x1, int row, bool back) {
  const float y = 574, h = 42;
  Button(gr, kOobeBack, RectF(x0, y, 200, h), L"Back", row, 0, 22, back);
  Button(gr, kOobeSkip, RectF((x0 + x1) / 2 - 130, y, 260, h), L"Skip Setup", row, 1, 20);
  Button(gr, kOobeNext, RectF(x1 - 240, y, 240, h), L"Next", row, 2, 24, true, Align::Center, Weight::Primary);
}
// The disc screens' buttons (their content fills the width): Back (Disc screen only) and Skip Setup, on the title's line at the right.
void PaintOobeSide(Graphics& gr, float x1) {
  const float y = 204, h = 40;
  if (g.step == Step::Disc) Button(gr, kOobeBack, RectF(x1 - 340, y, 164, h), L"Back", -1, 1, 20);
  Button(gr, kOobeSkip, RectF(x1 - 164, y, 164, h), L"Skip Setup", -1, 2, 20);
}
// A card-like selectable band: the focus band, an orange frame when chosen, and a tick.
void OobeChoice(Graphics& gr, int id, const RectF& r, bool f, bool chosen) {
  FxRow(gr, id, r, f);
  if (chosen) {
    Pen frame(Ca(pal.orange, 235), 2.0f);
    gr.DrawRectangle(&frame, r.X + 1.0f, r.Y + 1.0f, r.Width - 2.0f, r.Height - 2.0f);
  }
}

// ---- the Controls step (ADR 0039 addendum): Classic / Modern / Keyboard / Custom as tabs, a large diagram of the chosen layout under them ----
glyphstyle::Style CtlStyle() { return glyphstyle::FromInt(g.ctl.glyphStyle); }
void SetCtlStyle(glyphstyle::Style s) {  // label-only: the face buttons are named A B X Y or Cross Circle Square Triangle; nothing is remapped
  if (g.ctl.glyphStyle == glyphstyle::ToInt(s)) return;
  g.ctl.glyphStyle = glyphstyle::ToInt(s);
  SaveControls();  // ([controls] glyphs; the legends of this window follow at once)
  g.dirty = true;
}

// Where a controller input sits on the diagram's pad (local space 380 x 190): top-left corner and size (a circle when round).
struct PadSpot { float x, y, w, h; bool round; };
bool PadSpotOf(int src, PadSpot& s) {
  switch (src) {
    case ctl::kLT: s = {44, 0, 70, 18, false}; return true;
    case ctl::kRT: s = {266, 0, 70, 18, false}; return true;
    case ctl::kLB: s = {36, 22, 92, 16, false}; return true;
    case ctl::kRB: s = {252, 22, 92, 16, false}; return true;
    case ctl::kLS: s = {74, 54, 44, 44, true}; return true;
    case ctl::kRS: s = {210, 106, 44, 44, true}; return true;
    case ctl::kBack: s = {164, 66, 16, 16, true}; return true;
    case ctl::kStart: s = {200, 66, 16, 16, true}; return true;
    case ctl::kDUp: s = {141, 101, 18, 18, false}; return true;
    case ctl::kDDown: s = {141, 137, 18, 18, false}; return true;
    case ctl::kDLeft: s = {123, 119, 18, 18, false}; return true;
    case ctl::kDRight: s = {159, 119, 18, 18, false}; return true;
    case ctl::kY: s = {278, 40, 28, 28, true}; return true;
    case ctl::kA: s = {278, 92, 28, 28, true}; return true;
    case ctl::kX: s = {252, 66, 28, 28, true}; return true;
    case ctl::kB: s = {304, 66, 28, 28, true}; return true;
    default: return false;
  }
}
// The input a held stick direction counts as on the diagram (the stick itself), else the input.
int PadBaseSource(int s) { return s >= ctl::kLStickLeft && s <= ctl::kLStickDown ? ctl::kLS : s >= ctl::kRStickLeft && s <= ctl::kRStickDown ? ctl::kRS : s; }
int FaceOf(int src) { return src == ctl::kA ? 0 : src == ctl::kB ? 1 : src == ctl::kX ? 2 : src == ctl::kY ? 3 : -1; }
std::wstring PadMark(int src, glyphstyle::Style st) {  // a button's name on the chosen console's pad (the sources are XInput's)
  if (src == ctl::kBack) return glyphstyle::BackName(st);
  if (src == ctl::kStart) return glyphstyle::StartName(st);
  return ctl::SourceName(src);
}

// The actions the diagram names, in reading order (the six of oobe::kDiagramActions plus the steering).
constexpr int kCalloutActions[] = {ctl::kAccelerate, ctl::kBrake, ctl::kHandbrake, ctl::kBoost, ctl::kView, ctl::kPause, ctl::kSteerLeft};
const wchar_t* CalloutLabel(int a) {
  switch (a) {
    case ctl::kAccelerate: return L"Accelerate";
    case ctl::kBrake: return L"Brake";
    case ctl::kHandbrake: return L"Handbrake";
    case ctl::kBoost: return L"Nitro";
    case ctl::kView: return L"Camera";
    case ctl::kPause: return L"Pause";
    default: return L"Steer";
  }
}

// One label of the diagram: the action, the button's mark (a face glyph, or its name), the spot it points at, and whether it is held now.
struct Callout { int action; std::wstring mark; int face; PointF at; bool on; bool dot = true; };

// The labels in two columns (left of the diagram's centre / right), each at the height of its spot, pushed apart to stay readable; a
// leader line from the label to its spot. colW: the width of a column.
void DrawCallouts(Graphics& gr, const RectF& area, float colW, const std::vector<Callout>& cs, int parts = 3) {  // parts: 1 leaders, 2 labels and dots
  const float cx = area.X + area.Width / 2, rowH = 34, pillH = 24;
  // Which column each label goes to: its spot's side of the centre, then moved so the columns stay balanced (the label nearest the centre of
  // the heavier column crosses over; at most two apart), so one column is never left empty while the other is crowded.
  std::vector<bool> toLeft(cs.size());
  for (std::size_t i = 0; i < cs.size(); ++i) toLeft[i] = cs[i].at.X < cx;
  for (;;) {
    int nl = 0, nr = 0;
    for (const bool l : toLeft) (l ? nl : nr) += 1;
    const bool fromRight = nr - nl > 2, fromLeft = nl - nr > 2;
    if (!fromRight && !fromLeft) break;
    int pick = -1;
    for (std::size_t i = 0; i < cs.size(); ++i)
      if (toLeft[i] == fromLeft && (pick < 0 || std::fabs(cs[i].at.X - cx) < std::fabs(cs[static_cast<std::size_t>(pick)].at.X - cx))) pick = static_cast<int>(i);
    toLeft[static_cast<std::size_t>(pick)] = !toLeft[static_cast<std::size_t>(pick)];
  }
  for (int side = 0; side < 2; ++side) {
    const bool left = side == 0;
    std::vector<const Callout*> v;
    for (std::size_t i = 0; i < cs.size(); ++i)
      if (toLeft[i] == left) v.push_back(&cs[i]);
    std::sort(v.begin(), v.end(), [](const Callout* a, const Callout* b) { return a->at.Y < b->at.Y; });
    std::vector<float> ys;
    for (const Callout* c : v) ys.push_back(std::clamp(c->at.Y, area.Y + 20, area.GetBottom() - 20));
    for (std::size_t i = 1; i < ys.size(); ++i) ys[i] = std::max(ys[i], ys[i - 1] + rowH);
    if (!ys.empty() && ys.back() > area.GetBottom() - 20) {
      const float up = ys.back() - (area.GetBottom() - 20);
      for (float& y : ys) y -= up;
    }
    for (std::size_t i = 0; i < v.size(); ++i) {
      const Callout& c = *v[i];
      const float y = ys[i];
      const float pillW = c.face >= 0 ? pillH : std::clamp(st::PlainWidth(gr, c.mark, 14, true) + 16, 40.0f, 84.0f);
      const float edge = left ? area.X + 14 + colW : area.GetRight() - 14 - colW;  // the label's edge towards the diagram
      const RectF pill(left ? edge - pillW : edge, y - pillH / 2, pillW, pillH);
      Pen lead(Ca(c.on ? pal.orangeHi : pal.orange, c.on ? 255 : 170), c.on ? 2.2f : 1.4f);
      if (parts & 1) gr.DrawLine(&lead, PointF(left ? pill.GetRight() : pill.X, y), c.at);
      if (!(parts & 2)) continue;
      SolidBrush dot(Ca(c.on ? pal.orangeHi : pal.orange, 240));
      if (c.dot) gr.FillEllipse(&dot, c.at.X - 3.5f, c.at.Y - 3.5f, 7.0f, 7.0f);
      if (c.face >= 0) {
        glyphs::Glyph gl{static_cast<glyphs::Kind>(static_cast<int>(glyphs::Kind::FaceA) + c.face), L"", 0};
        st::DrawGlyph(gr, pill.X, pill.Y, pillH, gl);
      } else {
        SolidBrush fill(c.on ? Color(pal.orangeHi) : Ca(pal.ink, 200));
        Pen edgePen(c.on ? Color(pal.white) : Ca(pal.orange, 210), 1.3f);
        gr.FillRectangle(&fill, pill);
        gr.DrawRectangle(&edgePen, pill.X, pill.Y, pill.Width, pill.Height);
        st::Plain(gr, c.mark, RectF(pill.X, pill.Y + 1, pill.Width, pill.Height), 14, c.on ? pal.ink : pal.orangeHi, Align::Center, false, true);
      }
      const float tw = colW - pillW - 10;
      const RectF tr(left ? area.X + 14 : pill.GetRight() + 10, y - 12, tw, 24);
      const st::FitResult fit = st::FitPlain(gr, T(CalloutLabel(c.action)), tw, 17, true);
      st::Plain(gr, fit.text, tr, fit.size, c.on ? pal.orangeHi : pal.text, left ? Align::Right : Align::Left, false, true);
    }
  }
}

// The generic pad: a silhouette, sticks, D-pad, four face buttons, bumpers and triggers, Back / Start. The inputs the labels point at are outlined
// in amber, the ones held now (the live test) filled. `area` is the diagram's rectangle (the pad sits in its middle).
void DrawPadView(Graphics& gr, const RectF& area, const ctl::Layout& lay, std::uint32_t held, glyphstyle::Style st) {
  const float S = (area.Height - 12) / 190.0f;
  const float ox = area.X + area.Width / 2 - 190 * S, oy = area.Y + 6;
  const std::uint32_t hit = oobe::ActionsForSources(lay, held);
  std::uint32_t heldBase = 0, used = 0;
  for (int s = 1; s < ctl::kSourceCount; ++s)
    if (held >> s & 1u) heldBase |= 1u << PadBaseSource(s);
  std::vector<Callout> cs;
  for (const int a : kCalloutActions) {
    const int src = lay.pad[a][0];
    PadSpot sp;
    if (src == ctl::kNone || !PadSpotOf(PadBaseSource(src), sp)) continue;
    used |= 1u << PadBaseSource(src);
    cs.push_back({a, PadMark(src, st), FaceOf(src), PointF(ox + S * (sp.x + sp.w / 2), oy + S * (sp.y + sp.h / 2)), (hit >> a & 1u) != 0});
  }
  {
    const GraphicsState gs = gr.Save();
    gr.TranslateTransform(ox, oy, MatrixOrderPrepend);
    gr.ScaleTransform(S, S, MatrixOrderPrepend);
    GraphicsPath body, gripL, gripR;
    {
      const float x = 14, y = 34, w = 352, h = 98, d = 70;
      body.AddArc(x, y, d, d, 180, 90);
      body.AddArc(x + w - d, y, d, d, 270, 90);
      body.AddArc(x + w - d, y + h - d, d, d, 0, 90);
      body.AddArc(x, y + h - d, d, d, 90, 90);
      body.CloseFigure();
      gripL.AddEllipse(22.0f, 84.0f, 110.0f, 104.0f);
      gripR.AddEllipse(248.0f, 84.0f, 110.0f, 104.0f);
    }
    Pen outline(Ca(pal.silverLo, 230), 3.0f);
    gr.DrawPath(&outline, &gripL);
    gr.DrawPath(&outline, &gripR);
    gr.DrawPath(&outline, &body);
    SolidBrush fill(Color(0xFF, 0x2A, 0x36, 0x44));  // (opaque: it hides the inner halves of the outlines, leaving one silhouette)
    gr.FillPath(&fill, &gripL);
    gr.FillPath(&fill, &gripR);
    gr.FillPath(&fill, &body);
    {  // the D-pad's cross
      SolidBrush cross(Ca(pal.ink, 235));
      Pen crossEdge(Ca(pal.silverLo, 200), 1.2f);
      gr.FillRectangle(&cross, 141.0f, 101.0f, 18.0f, 54.0f);
      gr.FillRectangle(&cross, 123.0f, 119.0f, 54.0f, 18.0f);
      gr.DrawRectangle(&crossEdge, 141.0f, 101.0f, 18.0f, 54.0f);
      gr.DrawRectangle(&crossEdge, 123.0f, 119.0f, 54.0f, 18.0f);
    }
    const int order[] = {ctl::kLT, ctl::kRT, ctl::kLB, ctl::kRB, ctl::kLS, ctl::kRS, ctl::kBack, ctl::kStart, ctl::kDUp, ctl::kDDown, ctl::kDLeft,
                         ctl::kDRight, ctl::kY, ctl::kA, ctl::kX, ctl::kB};
    for (const int s : order) {
      PadSpot p;
      if (!PadSpotOf(s, p)) continue;
      const bool on = (heldBase >> s & 1u) != 0, use = (used >> s & 1u) != 0;
      const RectF r(p.x, p.y, p.w, p.h);
      const int face = FaceOf(s);
      if (face >= 0) {
        glyphs::Glyph gl{static_cast<glyphs::Kind>(static_cast<int>(glyphs::Kind::FaceA) + face), L"", 0};
        st::DrawGlyph(gr, p.x, p.y, p.h, gl);
        if (use || on) {
          Pen ring(on ? Color(pal.white) : Color(pal.orange), on ? 3.2f : 2.4f);
          gr.DrawEllipse(&ring, p.x - 2.5f, p.y - 2.5f, p.w + 5, p.h + 5);
        }
        if (on) {
          SolidBrush glow(Ca(pal.orangeHi, 120));
          gr.FillEllipse(&glow, r);
        }
        continue;
      }
      SolidBrush spotFill(on ? Color(pal.orangeHi) : use ? Ca(pal.orange, 90) : Ca(pal.ink, 215));
      Pen spotEdge(on ? Color(pal.white) : use ? Color(pal.orange) : Ca(pal.silverLo, 200), use || on ? 2.2f : 1.2f);
      if (p.round) {
        gr.FillEllipse(&spotFill, r);
        gr.DrawEllipse(&spotEdge, r);
        if (s == ctl::kLS || s == ctl::kRS) {  // a stick's cap
          SolidBrush cap(on ? Ca(pal.white, 160) : Ca(pal.steelHi, 150));
          gr.FillEllipse(&cap, p.x + 9, p.y + 9, p.w - 18, p.h - 18);
        }
      } else {
        gr.FillRectangle(&spotFill, r);
        gr.DrawRectangle(&spotEdge, r.X, r.Y, r.Width, r.Height);
      }
      const wchar_t* shoulder = s == ctl::kLT ? L"LT" : s == ctl::kRT ? L"RT" : s == ctl::kLB ? L"LB" : s == ctl::kRB ? L"RB" : nullptr;
      if (shoulder) st::Plain(gr, shoulder, RectF(r.X, r.Y + (r.Height > 17 ? 0.5f : -0.5f), r.Width, r.Height), 12, on ? pal.ink : use ? pal.orangeHi : pal.silver, Align::Center, false, true);
    }
    gr.Restore(gs);
  }
  DrawCallouts(gr, area, 250, cs);
}

// The generic keyboard: the letter block, Enter, Shift, Space and the arrows, in key caps (local space 606 x 156).
struct KeySpot { unsigned vk; float x, y, w; const wchar_t* label; };
const std::vector<KeySpot>& KeySpots() {
  static const std::vector<KeySpot> keys = [] {
    std::vector<KeySpot> k;
    static const wchar_t* const r0 = L"QWERTYUIOP";
    static const wchar_t* const r1 = L"ASDFGHJKL";
    static const wchar_t* const r2 = L"ZXCVBNM";
    static wchar_t names[26][2];
    auto letter = [&](wchar_t c, float x, float y) {
      names[c - L'A'][0] = c;
      names[c - L'A'][1] = 0;
      k.push_back({static_cast<unsigned>(c), x, y, 36, names[c - L'A']});
    };
    for (int i = 0; i < 10; ++i) letter(r0[i], static_cast<float>(i) * 40, 0);
    for (int i = 0; i < 9; ++i) letter(r1[i], 14 + static_cast<float>(i) * 40, 40);
    for (int i = 0; i < 7; ++i) letter(r2[i], 56 + static_cast<float>(i) * 40, 80);
    k.push_back({VK_RETURN, 374, 40, 76, L"Enter"});
    k.push_back({0, 0, 80, 52, L"Shift"});
    k.push_back({VK_SPACE, 100, 120, 240, L"Space"});
    k.push_back({VK_UP, 530, 80, 36, L"↑"});
    k.push_back({VK_LEFT, 490, 120, 36, L"←"});
    k.push_back({VK_DOWN, 530, 120, 36, L"↓"});
    k.push_back({VK_RIGHT, 570, 120, 36, L"→"});
    return k;
  }();
  return keys;
}
void DrawKeysView(Graphics& gr, const RectF& area, const ctl::Layout& lay, unsigned heldKey) {
  const float colW = 190;
  const float S = std::min((area.Width - 2 * (colW + 34)) / 606.0f, (area.Height - 24) / 156.0f);
  const float ox = area.X + (area.Width - 606 * S) / 2, oy = area.Y + (area.Height - 156 * S) / 2;
  const std::uint32_t hit = oobe::ActionsForKey(lay, heldKey);
  std::vector<Callout> cs;
  std::vector<unsigned> used;
  for (const int a : kCalloutActions) {
    const unsigned vk = lay.keys[a][0];
    for (const KeySpot& k : KeySpots()) {
      if (!vk || k.vk != vk) continue;
      used.push_back(vk);
      cs.push_back({a, ctl::KeyName(static_cast<std::uint16_t>(vk)), -1, PointF(ox + S * (k.x + k.w / 2), oy + S * (k.y + 18)), (hit >> a & 1u) != 0, false});
    }
  }
  DrawCallouts(gr, area, colW, cs, 1);  // (the leaders run under the key caps)
  const GraphicsState gs = gr.Save();
  gr.TranslateTransform(ox, oy, MatrixOrderPrepend);
  gr.ScaleTransform(S, S, MatrixOrderPrepend);
  for (const KeySpot& k : KeySpots()) {
    const bool use = std::find(used.begin(), used.end(), k.vk) != used.end() && k.vk != 0;
    const bool on = k.vk != 0 && heldKey == k.vk;
    const RectF r(k.x, k.y, k.w, 36);
    SolidBrush fill(on ? Color(pal.orangeHi) : use ? Color(0xFF, 0x6B, 0x45, 0x15) : Color(0xFF, 0x2A, 0x36, 0x44));
    Pen edge(on ? Color(pal.white) : use ? Color(pal.orange) : Ca(pal.silverLo, 200), use || on ? 2.2f : 1.2f);
    gr.FillRectangle(&fill, r);
    gr.DrawRectangle(&edge, r.X, r.Y, r.Width, r.Height);
    st::Plain(gr, k.label, RectF(r.X, r.Y + 2, r.Width, r.Height), k.w > 40 ? 15.0f : 17.0f, on ? pal.ink : use ? pal.orangeHi : pal.silver, Align::Center, false, true);
  }
  gr.Restore(gs);
  DrawCallouts(gr, area, colW, cs, 2);
}

// The Controls step's content between the heading and the Back / Next bar: the tabs, the diagram, the labels row, the startup card row.
void PaintControlsStep(Graphics& gr, float x0, float x1) {
  const oobe::ControlsPreset sel = OobeCtlSel();
  const float pos = g.ctlSlide.Pos(static_cast<float>(sel), Clock() * 1000.0, g.perf);  // (snaps with Reduce animations and effects)
  const float tabY = 270, tabH = 34, gap = 8, chipW = (x1 - x0 - 3 * gap) / 4;
  const wchar_t* const names[oobe::kControlsPresetCount] = {L"Classic", L"Modern", L"Keyboard", L"Custom"};
  for (int i = 0; i < oobe::kControlsPresetCount; ++i) {
    const RectF r(x0 + static_cast<float>(i) * (chipW + gap), tabY, chipW, tabH);
    const bool f = Add(kOobeCtl + i, r, 0, i);
    FxRow(gr, kOobeCtl + i, r, f);
    MenuText(gr, kOobeCtl + i, T(names[i]), RectF(r.X + 8, r.Y, r.Width - 16, r.Height - 3), 22, f, static_cast<int>(sel) == i ? pal.orange : pal.text, Align::Center);
  }
  {  // the amber bar under the chips slides with the diagram
    SolidBrush bar(Color(pal.orange));
    gr.FillRectangle(&bar, x0 + pos * (chipW + gap), tabY + tabH - 4, chipW, 4.0f);
  }
  const RectF D(x0, 312, x1 - x0, 210);
  st::Cell(gr, D, false);
  {
    const GraphicsState gs = gr.Save();
    gr.SetClip(D, CombineModeIntersect);
    for (int i = 0; i < oobe::kControlsPresetCount; ++i) {
      if (!glyphstyle::PanelVisible(i, pos)) continue;
      const RectF pr(D.X + glyphstyle::PanelOffset(i, pos, D.Width), D.Y, D.Width, D.Height);
      const ctl::Layout* lay = oobe::LayoutOf(static_cast<oobe::ControlsPreset>(i));
      if (!lay) Body(gr, L"Set every button yourself on the Controls page, which opens when the setup ends.", RectF(pr.X + 80, pr.Y + 76, pr.Width - 160, 70), pal.dim, 20);
      else if (i == static_cast<int>(oobe::ControlsPreset::Keyboard)) DrawKeysView(gr, pr, *lay, g.oobeKey);
      else DrawPadView(gr, pr, *lay, g.oobePadMask, CtlStyle());
    }
    gr.Restore(gs);
  }
  const float ya = 527;  // the detected device on the left, the face-button labels on the right
  st::Plain(gr, g.controller ? F(L"Detected: {0}", {T(L"Xbox-style controller (A B X Y)")}) : T(L"No controller found"), RectF(x0 + 2, ya, 460, 22), 15, pal.text, Align::Left, false, true);
  st::Plain(gr, T(L"Button labels"), RectF(x0 + 470, ya, 190, 22), 15, pal.dim, Align::Right);
  const RectF cx(x0 + 672, ya, 140, 22), cp(x0 + 820, ya, 160, 22);
  const bool fxb = Add(kOobeGlyphXbox, cx, 1, 1), fpb = Add(kOobeGlyphPs, cp, 1, 2);
  OobeChoice(gr, kOobeGlyphXbox, cx, fxb, CtlStyle() == glyphstyle::Style::Xbox);
  OobeChoice(gr, kOobeGlyphPs, cp, fpb, CtlStyle() == glyphstyle::Style::PlayStation);
  MenuItem(gr, kOobeGlyphXbox, T(L"Xbox"), cx, 16, fxb, Align::Center);
  MenuItem(gr, kOobeGlyphPs, T(L"PlayStation"), cp, 16, fpb, Align::Center);
  const RectF sr(x0, 550, 460, 22);  // the startup card's switch, the test hint beside it
  const bool fs = Add(kOobeStartCard, sr, 2, 0);
  FxRow(gr, kOobeStartCard, sr, fs);
  const RectF box(sr.X + 8, sr.Y + 3, 16, 16);
  Pen boxEdge(Ca(fs ? pal.orange : pal.silver, 255), 1.5f);
  gr.DrawRectangle(&boxEdge, box);
  if (StartupCardOn()) {
    SolidBrush on(Color(pal.orange));
    gr.FillRectangle(&on, box.X + 3, box.Y + 3, 10.0f, 10.0f);
  }
  MenuItem(gr, kOobeStartCard, T(L"Controls card at start"), RectF(sr.X + 36, sr.Y, sr.Width - 42, sr.Height), 18, fs);
  st::Plain(gr, g.controller ? T(L"Press a button on your controller to test it.") : T(L"Press a key to test it."), RectF(x0 + 480, 550, x1 - x0 - 480, 22), 15, pal.dim, Align::Right);
}

void PaintWizard(Graphics& gr) {
  const float x0 = 150, x1 = 1130;
  const wchar_t* steps[] = {L"Disc", L"Check", L"Prepare", L"Ready"};
  const int cur = g.step == Step::Welcome ? -1 : g.step == Step::Disc || g.step == Step::Copy ? 0 : g.step == Step::Check ? 1
                  : g.step == Step::Prepare ? 2 : 3;
  if (g.oobeOn) {
    PaintOobeSteps(gr, x0);
  } else {
    for (int i = 0; i < 4; ++i) {
      const RectF r(x0 + i * 248.0f, kPanelY, 236, 36);
      st::Cell(gr, r, i == cur);
      st::Outlined(gr, std::to_wstring(i + 1) + L"  " + T(steps[i]), RectF(r.X + 16, r.Y, r.Width - 20, r.Height), st::HeaderFamily(),
                   FontStyleBold, 20, i == cur ? pal.orange : i < cur ? pal.text : pal.faint, Align::Left, 0.0f, 2.0f);
    }
  }
  st::Panel(gr, RectF(x0 - 20, 190, x1 - x0 + 40, kPanelB - 190));
  const float ty = 210;
  auto heading = [&](const std::wstring& t, const std::wstring& sub) {
    st::Outlined(gr, t, RectF(x0, ty, x1 - x0, 50), st::HeaderFamily(), FontStyleBold, 40, pal.text, Align::Left, 0.12f);
    Body(gr, sub, RectF(x0 + 2, ty + 56, x1 - x0 - 120, 60), pal.dim, 16.5f);
  };
  auto oheading = [&](const std::wstring& t, const std::wstring& sub) {  // the OOBE steps' compact heading (the content needs the room)
    st::Outlined(gr, t, RectF(x0, 198, x1 - x0, 44), st::HeaderFamily(), FontStyleBold, 34, pal.text, Align::Left, 0.12f);
    Body(gr, sub, RectF(x0 + 2, 244, x1 - x0 - 4, 44), pal.dim, 16);
  };
  switch (g.step) {
    case Step::Welcome:
      st::Title(gr, L"Welcome!", x0, ty - 6, 64);
      Body(gr, L"Let's get Hot Pursuit 2 ready to race on this PC. It takes a few minutes, just once.\n\nYou'll need your own "
               L"disc of the North American release (SLUS-20362) - in a DVD drive, or as an .iso image of your disc. Its files "
               L"are copied and checked, then the game's program is translated for your processor. Nothing is downloaded.",
           RectF(x0 + 2, ty + 90, 760, 160), pal.text, 17);
      Button(gr, kWizStart, RectF(x0, 500, 320, 60), L"Let's Go", 0, 0, 34, true, Align::Left, Weight::Primary);
      break;
    case Step::Disc: {
      st::Outlined(gr, L"Your Disc", RectF(x0, ty, x1 - x0, 50), st::HeaderFamily(), FontStyleBold, 40, pal.text, Align::Left, 0.12f);
      Body(gr, L"Insert your disc and it shows up here by itself. Already have an image of it? Select the .iso file: "
               L"it is read as it is, with no need to mount it.", RectF(x0 + 2, ty + 50, x1 - x0 - 120, 46), pal.dim, 16.5f);
      Body(gr, L"The game needs about 4 GB on this drive, or about 8 GB with HD textures.", RectF(x0 + 2, ty + 94, x1 - x0 - 4, 22), pal.text, 16);
      float y = 326;
      int row = 0;
      for (std::size_t i = 0; i < g.drives.size() && i < 3; ++i, y += 72, ++row) {
        const DiscDrive& d = g.drives[i];
        const RectF r(x0, y, 760, 64);
        const bool f = Add(kWizDrive + static_cast<int>(i), r, row, 0);
        FxRow(gr, kWizDrive + static_cast<int>(i), r, f);
        MenuItem(gr, kWizDrive + static_cast<int>(i), F(L"Copy from {0}", {d.root.substr(0, 2) + (d.label.empty() ? L"" : L"  " + d.label)}),
                 RectF(x0 + 18, y + 2, 720, 34), 26, f);
        st::Plain(gr, F(L"{0}  ·  copies {1} to the game folder (recommended)",
                        {T(d.optical ? L"Your disc or a mounted .iso" : L"A removable drive"), FormatBytes(DiscBytes())}),
                  RectF(x0 + 20, y + 34, 720, 26), 14.5f, pal.dim);
      }
      if (g.drives.empty()) {
        st::Cell(gr, RectF(x0, y, 760, 56), false);
        st::Plain(gr, L"Looking for the disc in your drives...", RectF(x0 + 18, y, 700, 56), 16, pal.dim);
        y += 70;
      }
      Button(gr, kWizIso, RectF(x0, y + 6, 520, 46), L"Select an .iso file...", row, 0, 22, true, Align::Left);
      if (!g.cfg.iso.empty())  // the image chosen last time (the dialog opens there)
        st::Plain(gr, F(L"Last image: {0}", {g.cfg.iso}), RectF(x0 + 536, y + 6, x1 - x0 - 540, 100), 14, pal.faint, st::Align::Left, true);  // (wraps: real paths are long)
      Button(gr, kWizFolder, RectF(x0, y + 52 + hp2layout::kGapS, 520, 46), L"Choose a Folder With the Disc's Files...", row + 1, 0, 22, true, Align::Left);
      if (!g.discError.empty()) {
        st::Mark(gr, x0, y + 130, 20, false);
        Body(gr, g.discError, RectF(x0 + 30, y + 128, 900, 60), pal.bad, 16);
      }
      if (!g.oobeOn && g.disc.state == DiscState::Ok)  // opened from Change Disc: the disc in use stays unless another is chosen
        Button(gr, kWizBack, RectF(x1 - 164, 204, 164, 40), L"Back", -1, 1, 20);
      break;
    }
    case Step::Copy:
      heading(L"Copying Your Disc", L"The files go to the game folder, so the disc doesn't have to stay in the drive.");
      PaintJob(gr, x0, 320, 760);
      Button(gr, kJobCancel, RectF(x0, 400, 180, 42), L"Cancel", 0, 0, 22);
      break;
    case Step::Check:
      heading(L"Checking the Files", L"Every file is compared with the original disc, so the game runs exactly as it should.");
      PaintJob(gr, x0, 320, 760);
      Button(gr, kJobCancel, RectF(x0, 400, 180, 42), L"Cancel", 0, 0, 22);
      break;
    case Step::Prepare:
      heading(L"Preparing the Game", L"The game's program is translated into code for your processor. This takes about a "
                                     L"minute and only happens again after an update.");
      if (g.job.running) {
        PaintJob(gr, x0, 320, 760);
        Button(gr, kJobCancel, RectF(x0, 400, 180, 42), L"Cancel", 0, 0, 22);
      } else {
        st::Mark(gr, x0, 324, 20, false);
        Body(gr, g.job.Error(), RectF(x0 + 30, 320, 900, 60), pal.bad, 16);
        Button(gr, kWizRetry, RectF(x0, 400, 220, 44), L"Try Again", 0, 0, 24, true, Align::Center, Weight::Primary);
      }
      break;
    case Step::Ready: {
      heading(L"Ready to Race!", L"Everything is in place. You can change any of this later in the launcher.");
      float y = 310;
      auto line = [&](const std::wstring& s) {
        st::Cell(gr, RectF(x0, y, 760, 36), false);
        st::Mark(gr, x0 + 10, y + 8, 20, true);
        st::Plain(gr, s, RectF(x0 + 42, y, 700, 36), 16, pal.text);
        y += 38;
      };
      line(L"Disc checked: North America, SLUS-20362");
      line(L"Game prepared for your processor");
      line(F(L"Picture quality: {0}, {1} fps, {2}, {3}", {QualityLabel(g.set.resolution, false), framerate::FpsText(g.set.frameRate),
                                                           T(ui::Setting(6).names[g.set.aspect]),
                                                           T(g.set.fullscreen ? L"full screen" : L"in a window")}));
      Button(gr, kWizPlay, RectF(x0, 452, 300, 60), L"Play Now", 0, 0, 34, true, Align::Left, Weight::Primary);
      Button(gr, kWizLauncher, RectF(x0 + 300 + hp2layout::kGapM, 460, 300, 46), L"Open the Launcher", 0, 1, 22, true, Align::Left);
      break;
    }
    case Step::Language: {
      oheading(L"Choose Your Language", L"The language of the launcher and of the in-game settings menu. The game's own text stays as it is on your disc.");
      for (int i = 0; i < i18n::kLangCount; ++i) {  // two columns in reading order: EN ES / PT FR / DE IT
        const RectF r(x0 + static_cast<float>(i % 2) * 500.0f, 306 + static_cast<float>(i / 2) * 66.0f, 480, 56);
        const bool f = Add(kOobeLang + i, r, i / 2, i % 2);
        OobeChoice(gr, kOobeLang + i, r, f, g.set.language == i);
        if (g.set.language == i) st::Mark(gr, r.X + 18, r.Y + 18, 20, true);
        MenuItem(gr, kOobeLang + i, i18n::LangName(i), RectF(r.X + 56, r.Y, r.Width - 76, r.Height), 26, f);
      }
      PaintOobeBar(gr, x0, x1, 3, false);
      break;
    }
    case Step::Profile: {
      oheading(L"Quick Setup", L"Pick how the game should look and run on this PC. You can change every option later in Settings.");
      const wchar_t* const names[oobe::kProfileCount] = {L"Recommended", L"Balanced", L"Quality", L"Low-end"};
      for (int i = 0; i < oobe::kProfileCount; ++i) {  // 2 x 2 cards; each lists six values
        const oobe::ProfileCard c = oobe::Select(static_cast<oobe::Profile>(i), g.profile, g.refreshHz);
        const RectF r(x0 + static_cast<float>(i % 2) * 500.0f, 290 + static_cast<float>(i / 2) * 104.0f, 480, 96);
        const bool f = Add(kOobeCard + i, r, i / 2, i % 2);
        OobeChoice(gr, kOobeCard + i, r, f, g.oobeCard == i);
        MenuItem(gr, kOobeCard + i, T(names[i]), RectF(r.X + 14, r.Y + 2, r.Width - 56, 32), 24, f);
        if (g.oobeCard == i) st::Mark(gr, r.GetRight() - 36, r.Y + 8, 20, true);
        const int level = oobe::EffectsLevel(c);
        const std::wstring values[6] = {
            F(L"{0}: {1}", {T(L"Internal resolution"), FreshInstall() && c.id == oobe::Profile::Recommended
                                                          ? F(L"Auto ({0})", {AutomaticNumber()})  // (short: the card line holds 228 px)
                                                          : std::to_wstring(gpuscale::kScales[std::clamp(c.resolution, 0, gpuscale::kScaleCount - 1)]) + L"x"}),
            F(L"{0}: {1}", {L"FPS", framerate::FpsText(c.fps)}),
            F(L"{0}: {1}", {T(L"Aspect ratio"), T(ui::Setting(6).names[std::clamp(c.aspect, 0, 3)])}),
            F(L"{0}: {1}", {T(L"V-Sync"), T(c.vsync ? L"On" : L"Off")}),
            F(L"{0}: {1}", {T(L"HD textures"), T(c.textures ? L"On" : L"Off")}),
            F(L"{0}: {1}", {T(L"Effects"), T(level >= 3 ? L"Full" : level == 2 ? L"Medium" : level == 1 ? L"Light" : L"Off")})};
        for (int k = 0; k < 6; ++k)
          st::Plain(gr, values[k], RectF(r.X + 14 + static_cast<float>(k % 2) * 232.0f, r.Y + 36 + static_cast<float>(k / 2) * 19.0f, 228, 19), 13, pal.text);
      }
      Body(gr, F(L"Recommended for this PC: {0}", {PresetRecommendation()}), RectF(x0 + 2, 502, x1 - x0 - 4, 22), pal.dim, 15, false);
      int row = 2;
      if (oobe::Allow120(g.refreshHz)) {  // never preselected; only where the display can show it
        const RectF r(x0, 530, 520, 34);
        const bool f = Add(kOobe120, r, row++, 0);
        FxRow(gr, kOobe120, r, f);
        const RectF box(r.X + 10, r.Y + 7, 20, 20);
        Pen edge(Ca(f ? pal.orange : pal.silver, 255), 1.5f);
        gr.DrawRectangle(&edge, box);
        if (g.oobe120) {
          SolidBrush on(Color(pal.orange));
          gr.FillRectangle(&on, box.X + 4, box.Y + 4, 12.0f, 12.0f);
        }
        MenuItem(gr, kOobe120, T(L"120 FPS (Experimental)"), RectF(r.X + 42, r.Y, r.Width - 48, r.Height), 20, f);
        st::Plain(gr, F(L"Experimental: your display runs at {0} Hz.", {std::to_wstring(static_cast<int>(g.refreshHz + 0.5))}), RectF(x0 + 536, r.Y, x1 - x0 - 536, r.Height), 14, pal.dim);
      }
      PaintOobeBar(gr, x0, x1, row, true);
      break;
    }
    case Step::Look: {
      oheading(L"Reduce animations and effects", L"Smoother on slow PCs — turns off the launcher's animations and effects");
      Body(gr, L"Applies to the launcher only. In the game, F1 sets animations (System) and frame rate (Performance).", RectF(x0 + 2, 296, x1 - x0 - 4, 44), pal.dim, 15);
      const RectF yes(x0, 360, 640, 60), no(x0, 432, 640, 60);
      const bool fy = Add(kOobeLookYes, yes, 0, 0), fn = Add(kOobeLookNo, no, 1, 0);
      OobeChoice(gr, kOobeLookYes, yes, fy, g.perf);
      OobeChoice(gr, kOobeLookNo, no, fn, !g.perf);
      if (g.perf) st::Mark(gr, yes.X + 18, yes.Y + 20, 20, true);
      else st::Mark(gr, no.X + 18, no.Y + 20, 20, true);
      MenuItem(gr, kOobeLookYes, T(L"Yes, reduce them"), RectF(yes.X + 56, yes.Y, yes.Width - 76, yes.Height), 26, fy);
      MenuItem(gr, kOobeLookNo, T(L"No, keep them"), RectF(no.X + 56, no.Y, no.Width - 76, no.Height), 26, fn);
      PaintOobeBar(gr, x0, x1, 2, true);
      break;
    }
    case Step::Controls: {
      st::Outlined(gr, T(L"Controls"), RectF(x0, 198, x1 - x0, 44), st::HeaderFamily(), FontStyleBold, 34, pal.text, Align::Left, 0.12f);
      {  // (one line: the tabs and the large diagram need the room)
        const st::FitResult fit = st::FitPlain(gr, T(L"Pick a layout for your keyboard or controller. You can change every button later on the Controls page."), x1 - x0 - 4, 16);
        st::Plain(gr, fit.text, RectF(x0 + 2, 242, x1 - x0 - 4, 24), fit.size, pal.dim);
      }
      PaintControlsStep(gr, x0, x1);
      PaintOobeBar(gr, x0, x1, 3, true);
      break;
    }
    case Step::Summary: {
      oheading(L"Ready to Race!", L"Everything is in place. You can change any of this later in the launcher.");
      Section(gr, T(L"Change something"), x0, 290, 760);
      float y = 324;
      int row = 0;
      auto line = [&](const std::wstring& s, bool ok) {  // a fact (not selectable)
        st::Cell(gr, RectF(x0, y, 760, 28), false);
        st::Mark(gr, x0 + 10, y + 4, 20, ok);
        st::Plain(gr, s, RectF(x0 + 42, y, 700, 28), 16, pal.text);
        y += 31;
      };
      auto choice = [&](int id, const std::wstring& s) {  // a line that jumps back to its step
        const RectF r(x0, y, 760, 28);
        const bool f = Add(id, r, row++, 0);
        FxRow(gr, id, r, f);
        MenuItem(gr, id, s, RectF(x0 + 14, y, 600, 28), 19, f);
        st::Plain(gr, T(L"Change"), RectF(r.GetRight() - 140, y, 126, 28), 15, f ? pal.orange : pal.dim, Align::Right);
        y += 31;
      };
      const wchar_t* const names[oobe::kProfileCount] = {L"Recommended", L"Balanced", L"Quality", L"Low-end"};
      const diskneed::Hd hdOffer = OobeDiscValid() && g.pkg == Pkg::Ok ? diskneed::OfferHd(HdAskNow()) : diskneed::Hd::No;
      choice(kOobeSumLang, F(L"{0}: {1}", {T(L"Language"), i18n::LangName(g.set.language)}));
      choice(kOobeSumProfile, F(L"{0}: {1}", {T(L"Profile"), T(names[std::clamp(g.oobeCard, 0, oobe::kProfileCount - 1)])}));
      choice(kOobeSumLook, T(g.perf ? L"Reduce animations and effects: On" : L"Reduce animations and effects: Off"));
      if constexpr (oobe::kOobeControlsStepReady) {
        const wchar_t* const ctlNames[oobe::kControlsPresetCount] = {L"Classic (PS2)", L"Modern (triggers)", L"Keyboard (default)", L"Custom"};
        choice(kOobeSumCtl, F(L"{0}: {1}", {T(L"Controls"), T(ctlNames[static_cast<int>(OobeCtlSel())])}));
      }
      line(F(L"Picture quality: {0}, {1} fps, {2}, {3}", {QualityLabel(g.set.resolution, false), framerate::FpsText(g.set.frameRate),
                                                           T(ui::Setting(6).names[g.set.aspect]), T(g.set.fullscreen ? L"full screen" : L"in a window")}),
           true);
      if (OobeDiscValid()) line(L"Disc checked: North America, SLUS-20362", true);
      // The last fact's place asks about the HD textures when they can be made (a large write the player chooses).
      if (hdOffer == diskneed::Hd::Make) {
        const RectF r(x0, y, 760, 28);
        const bool f = Add(kOobeHd, r, row++, 0);
        FxRow(gr, kOobeHd, r, f);
        const RectF box(r.X + 12, r.Y + 6, 16, 16);
        Pen edge(Ca(f ? pal.orange : pal.silver, 255), 1.5f);
        gr.DrawRectangle(&edge, box);
        if (g.oobeHd) {
          SolidBrush on(Color(pal.orange));
          gr.FillRectangle(&on, box.X + 3, box.Y + 3, 10.0f, 10.0f);
        }
        MenuItem(gr, kOobeHd, F(L"Make HD textures while you are not playing (about {0} GB)", {std::to_wstring(diskneed::HdBytes(HdScaleSetting()) / diskneed::kGB)}),
                 RectF(r.X + 42, r.Y, r.Width - 50, r.Height), 17, f);
      } else if (hdOffer == diskneed::Hd::NoSpace) {
        line(HdNoSpaceText(diskneed::HdBytes(HdScaleSetting())), false);
      } else if (OobeDiscValid()) {
        line(L"Game prepared for your processor", g.pkg == Pkg::Ok);
      }
      Button(gr, kOobePlay, RectF(x0, 548, 300, 60), L"Play Now", row, 0, 34, true, Align::Left, Weight::Primary);
      Button(gr, kOobeLauncher, RectF(x0 + 300 + hp2layout::kGapM, 555, 300, 46), L"Open the Launcher", row, 1, 22, true, Align::Left);
      Button(gr, kOobeBack, RectF(x1 - 160, 555, 160, 46), L"Back", row, 2, 22);
      break;
    }
  }
  if (g.oobeOn && (g.step == Step::Disc || g.step == Step::Copy || g.step == Step::Check || g.step == Step::Prepare)) PaintOobeSide(gr, x1);
}

// ---------------------------------------------------------------------------------------------------- dropdowns ----
// The open list of a dropdown row, over the page: the items with the focus echo on the highlighted one (and the press flash on a
// chosen one), the chosen item ticked, the amber diamond on what suits this PC, the small print of an item that is off. Below its row
// when there is room, else above; at most eight rows with a scroll bar for more (ui::LayoutList).
void PaintDrop(Graphics& gr) {
  Drop& d = g.drop;
  if (d.id < 0) return;
  const Widget* w = Find(d.id);
  if (!w || (!d.dd.IsOpen() && !d.closing)) {  // the page changed under it
    CloseDrop();
    return;
  }
  if (d.closing && Clock() >= d.closeAt) {
    CloseDrop();
    g.dirty = true;
    return;
  }
  const int n = d.dd.Count();
  const float pad = 4, rowH = 27;
  float textW = 0;
  for (int i = 0; i < n; ++i) {
    const std::size_t k = static_cast<std::size_t>(i);
    textW = std::max(textW, st::PlainWidth(gr, d.labels[k], 17, true) + (d.notes[k].empty() ? 0.0f : st::PlainWidth(gr, d.notes[k], 13) + 18));
  }
  // Anchored under the VALUE: right-aligned with its compact box, strictly below it, and not reaching left into the name column.
  const RectF anchor = w->value.Width > 0 ? w->value : w->r;
  const float minX = std::max(kPanelX + 8, w->listMinX > 0 ? w->listMinX : w->r.X);
  const ui::DropX place = ui::PlaceList(anchor.GetRight(), std::max(textW + 70, 180.0f), minX, kPanelR - 8);
  const float width = place.width, x = place.x;
  const ui::DropLayout lay = ui::LayoutList(anchor.Y, anchor.GetBottom(), rowH, n, 8, kPanelY + 4, kTickerY - 8, pad);
  if (lay.rows != d.dd.Visible()) d.dd.SetVisibleRows(lay.rows);
  const int vis = d.dd.Visible();
  d.list = RectF(x, lay.y, width, lay.height);
  d.itemsTop = lay.y + pad;
  d.rowH = rowH;
  st::Popup(gr, d.list);
  const bool bar = n > vis;
  for (int r = 0; r < vis; ++r) {
    const int i = d.dd.ItemAt(r);
    if (i < 0) break;
    const std::size_t k = static_cast<std::size_t>(i);
    const RectF row(x + pad, d.itemsTop + static_cast<float>(r) * rowH, width - 2 * pad - (bar ? 10.0f : 0.0f), rowH);
    const bool hl = i == d.dd.Highlighted(), chosen = i == d.dd.Selected(), off = d.dd.Disabled(i);
    if (hl) FxRow(gr, kDropItem + i, row, true);
    if (chosen) {  // a tick
      Pen tick(Color(pal.orangeHi), 2.0f);
      tick.SetStartCap(LineCapRound);
      tick.SetEndCap(LineCapRound);
      const PointF t[3] = {{row.X + 12, row.Y + 14}, {row.X + 16, row.Y + 18}, {row.X + 23, row.Y + 9}};
      gr.DrawLines(&tick, t, 3);
    }
    const float noteW = d.notes[k].empty() ? 0.0f : st::PlainWidth(gr, d.notes[k], 13) + 14;
    MenuText(gr, kDropItem + i, d.labels[k], RectF(row.X + 32, row.Y, row.Width - 40 - noteW, rowH), 19, hl,
             off ? pal.faint : hl ? pal.orange : chosen ? pal.orangeHi : pal.text);
    if (noteW > 0) st::Plain(gr, d.notes[k], RectF(row.X + 32, row.Y, row.Width - 40, rowH), 13, pal.faint, Align::Right);
    else if (d.recommended[k]) {  // the amber diamond
      const float cx = row.GetRight() - 14, cy = row.Y + rowH / 2;
      const PointF dm[] = {{cx - 4, cy}, {cx, cy - 4}, {cx + 4, cy}, {cx, cy + 4}};
      SolidBrush amber{Color(pal.orangeHi)};
      gr.FillPolygon(&amber, dm, 4);
    }
  }
  if (bar) st::ScrollBar(gr, RectF(x + width - 9, d.itemsTop, 5, static_cast<float>(vis) * rowH), d.dd.Scroll(), vis, n);
}

// The update prompt (three buttons) and the older-versions prompt (two), stacked in a themed box over the dimmed page.
// The older copy whose saves, settings and disc this one can take: the newest with saves, while this one has none of its own.
const versions::Installed* BringSource() {
  std::error_code ec;
  const fs::path card = g.paths.data / L"saves" / L"mc0";
  if (fs::exists(card, ec) && !fs::is_empty(card, ec)) return nullptr;
  for (auto it = g.older.rbegin(); it != g.older.rend(); ++it)
    if (it->hasSaves) return &*it;
  return nullptr;
}

void PaintUpdatePrompt(Graphics& gr) {
  const bool isUpdate = g.promptKind == 1;
  const bool tall = isUpdate || BringSource();  // (a third button)
  const RectF b(330, tall ? 190.0f : 214.0f, 620, isUpdate ? 346.0f : tall ? 340.0f : 292.0f);
  st::Popup(gr, b);
  if (hp2style::look.kind != hp2style::LookKind::System) {
    SolidBrush top{Color(pal.orange)};
    gr.FillRectangle(&top, b.X, b.Y, b.Width, 3.0f);
  }
  if (isUpdate) {
    std::wstring tag;
    {
      std::lock_guard l(g.updM);
      tag = std::wstring(g.rel.tag.begin(), g.rel.tag.end());
    }
    Section(gr, g.relDowngrade ? L"Return to stable" : L"Update available", b.X + 28, b.Y + 20, b.Width - 56);
    Body(gr, F(g.relDowngrade ? L"The latest stable version is {0} (you have {1}). Install it? Your saves and settings stay."
                              : L"Version {0} is available (you have {1}). Install it now?",
               {tag, kShownVersion}),
         RectF(b.X + 28, b.Y + 52, b.Width - 56, 78), pal.body, 19);
    st::Plain(gr, L"The download is checked against its SHA-256 before anything is installed.", RectF(b.X + 28, b.Y + 130, b.Width - 56, 44), 14, pal.dim, Align::Left, true);
    Button(gr, kUpdNow, RectF(b.X + 28, b.Y + 176, 564, 44), L"Install now", 0, 0, 22);
    Button(gr, kUpdLater, RectF(b.X + 28, b.Y + 226, 564, 44), L"Install later", 1, 0, 22);
    Button(gr, kUpdSkip, RectF(b.X + 28, b.Y + 276, 564, 44), L"Skip and don't remind me again", 2, 0, 22);
  } else {
    Section(gr, L"Older versions found", b.X + 28, b.Y + 20, b.Width - 56);
    Body(gr, F(L"{0} older version(s) use {1} ({2} free on this disk). Move them to the _old_versions folder? Nothing is deleted.",
               {std::to_wstring(g.older.size()), FormatBytes(versions::TotalBytes(g.older)), FormatBytes(versions::FreeSpace(g.paths.dir))}),
         RectF(b.X + 28, b.Y + 54, b.Width - 56, 72), pal.body, 17);
    if (std::any_of(g.older.begin(), g.older.end(), [](const versions::Installed& v) { return v.hasSaves; }))
      Body(gr, L"They hold saved games: a folder that is moved takes its saves with it.", RectF(b.X + 28, b.Y + 126, b.Width - 56, 44), pal.orangeHi, 16);
    Button(gr, kOldMove, RectF(b.X + 28, b.Y + 172, 564, 44), L"Move them", 0, 0, 22);
    Button(gr, kOldKeep, RectF(b.X + 28, b.Y + 222, 564, 44), L"Keep them", 1, 0, 22);
    if (const versions::Installed* from = BringSource())
      Button(gr, kOldBring, RectF(b.X + 28, b.Y + 272, 564, 44), F(L"Bring my saves, settings and disc from {0}", {L"v" + Widen(from->version)}).c_str(), 2, 0, 19);
  }
}

// The feedback modal (kind 3): two opt-in boxes, the exact text that would be used in a scrollable preview, and the buttons.
constexpr float kFbRowH = 17, kFbRows = 11;
std::wstring FeedbackPreviewText() {
  const std::wstring body = feedback::Body(g.fbSystem, g.fbSysText, g.fbLog, g.fbLines, g.fbMissing, T(L"No game log found yet."));
  return body.empty() ? std::wstring(T(L"No system data or logs will be included. A blank issue template will open on GitHub.")) : body;
}
void PaintFeedback(Graphics& gr) {
  const RectF b(170, 96, 940, 502);
  st::Popup(gr, b);
  if (hp2style::look.kind != hp2style::LookKind::System) {
    SolidBrush top{Color(pal.orange)};
    gr.FillRectangle(&top, b.X, b.Y, b.Width, 3.0f);
  }
  Section(gr, L"Feedback & Bug Report", b.X + 28, b.Y + 16, b.Width - 56);
  Body(gr, T(L"Nothing is sent automatically. Review the exact text below before opening GitHub or copying it."),
       RectF(b.X + 28, b.Y + 50, b.Width - 56, 40), pal.body, 16);
  const struct { int id; const wchar_t* label; bool on; } boxes[2] = {
      {kFbSystem, L"Include anonymous system & settings summary", g.fbSystem}, {kFbLog, L"Include sanitized lines from the game log", g.fbLog}};
  for (int i = 0; i < 2; ++i) {
    const RectF r(b.X + 28, b.Y + 92 + 40.0f * static_cast<float>(i), b.Width - 56, 36);
    const bool f = Add(boxes[i].id, r, i, 0);
    FxRow(gr, boxes[i].id, r, f);
    Pen frame(Color(f ? pal.orange : pal.steelHi), 1.5f);
    gr.DrawRectangle(&frame, r.X + 10, r.Y + 8, 20.0f, 20.0f);
    if (boxes[i].on) {
      Pen tick(Color(pal.orangeHi), 2.5f);
      tick.SetStartCap(LineCapRound);
      tick.SetEndCap(LineCapRound);
      const PointF t[3] = {{r.X + 14, r.Y + 19}, {r.X + 19, r.Y + 24}, {r.X + 27, r.Y + 12}};
      gr.DrawLines(&tick, t, 3);
    }
    const st::FitResult fit = st::FitOutlined(gr, boxes[i].label, r.Width - 58, 18);
    MenuText(gr, boxes[i].id, fit.ellipsized ? fit.text : std::wstring(T(boxes[i].label)), RectF(r.X + 44, r.Y, r.Width - 54, r.Height), fit.size, f, f ? pal.orange : pal.text);
  }
  st::Plain(gr, T(L"Preview (what will be included):"), RectF(b.X + 28, b.Y + 176, b.Width - 56, 22), 15, pal.dim);
  const RectF pv(b.X + 28, b.Y + 202, b.Width - 56, kFbRowH * kFbRows + 10);
  st::Cell(gr, pv, false);
  const std::vector<std::wstring> rows = feedback::WrapRows(FeedbackPreviewText(), 118);
  const int n = static_cast<int>(rows.size()), vis = static_cast<int>(kFbRows);
  g.fbScroll = std::clamp(g.fbScroll, 0, std::max(0, n - vis));
  for (int i = 0; i < vis && g.fbScroll + i < n; ++i)
    st::Plain(gr, rows[static_cast<std::size_t>(g.fbScroll + i)], RectF(pv.X + 10, pv.Y + 5 + kFbRowH * static_cast<float>(i), pv.Width - 30, kFbRowH), 13, pal.text);
  if (n > vis) st::ScrollBar(gr, RectF(pv.GetRight() - 12, pv.Y + 5, 5, kFbRowH * kFbRows), g.fbScroll, vis, n);
  const float by = b.Y + 202 + kFbRowH * kFbRows + 10 + 16;
  Button(gr, kFbOpen, RectF(b.X + 28, by, 360, 44), L"Open GitHub Issue", 2, 0, 21);
  Button(gr, kFbCopy, RectF(b.X + 404, by, 300, 44), L"Copy Summary", 2, 1, 21);
  Button(gr, kFbClose, RectF(b.X + 720, by, 192, 44), L"Close", 2, 2, 21);
}

// The first-start prompt (Reduce animations and effects): a small themed box over the dimmed page.
void PaintPrompt(Graphics& gr) {
  if (!g.prompt) return;
  SolidBrush scrim{Color(pal.scrim)};
  gr.FillRectangle(&scrim, 0.0f, kTitleH, kW, kH - kTitleH);
  if (g.promptKind == 3) return PaintFeedback(gr);
  if (g.promptKind != 0) return PaintUpdatePrompt(gr);
  const RectF b(330, 244, 620, 222);
  st::Popup(gr, b);
  if (hp2style::look.kind != hp2style::LookKind::System) {
    SolidBrush top{Color(pal.orange)};
    gr.FillRectangle(&top, b.X, b.Y, b.Width, 3.0f);
  }
  Section(gr, L"Reduce animations and effects", b.X + 28, b.Y + 20, b.Width - 56);
  Body(gr, L"Smoother on slow PCs — turns off the launcher's animations and effects", RectF(b.X + 28, b.Y + 58, b.Width - 56, 64), pal.body, 19);
  st::Plain(gr, L"You can change this any time in Settings.", RectF(b.X + 28, b.Y + 120, b.Width - 56, 22), 14, pal.dim);
  Button(gr, kPromptOn, RectF(b.X + 28, b.Y + 158, 250, 44), L"Turn on", 0, 0, 22);
  Button(gr, kPromptKeep, RectF(b.X + 300, b.Y + 158, 292, 44), L"Keep effects", 0, 1, 22);
}

// ------------------------------------------------------------------------------------------------------ frame ----
// The page inside the panel (the part a page transition moves).
void PaintPageBody(Graphics& gr) {
  switch (g.page) {
    case Page::Home: g.cfg.layout == 0 ? PaintHomeNew(gr) : PaintHome(gr); break;
    case Page::Display: case Page::Performance: case Page::Audio: case Page::Launcher: PaintSettings(gr); PaintSettingsPlate(gr); break;
    case Page::Controls: PaintControls(gr); PaintSettingsPlate(gr, L"Select a box and press a key or button for it. Esc cancels, Delete clears a key."); break;
    case Page::Saves: PaintSaves(gr); break;
    case Page::Screenshots: PaintScreenshots(gr); break;
    case Page::Textures: g.improveAsk ? PaintImproveAsk(gr) : g.guide ? PaintGuide(gr) : PaintTextures(gr); break;
    case Page::Setup: PaintSetup(gr); break;
    case Page::About: PaintAbout(gr); break;
    case Page::Count: break;
  }
}

// ---- page transitions: the drawing side (the timing and the styles are pagetrans:: in page_transition.h) ----
// What is really used: Reduce animations and effects, and the modes that draw settled pictures, force Off.
pagetrans::Style PtStyle() { return pagetrans::Effective(pagetrans::FromInt(g.cfg.pageTransition), g.perf, pt.disabled); }

void PtLayout() {
  pt.ox = static_cast<int>(std::lround(kPanelX * g.scale));
  pt.oy = static_cast<int>(std::lround(kPanelY * g.scale));
  pt.bw = std::max(1, static_cast<int>(std::lround(kPanelR * g.scale)) - pt.ox);
  pt.bh = std::max(1, static_cast<int>(std::lround(kPanelB * g.scale)) - pt.oy);
}

// The current page's body drawn on a transparent bitmap that covers the panel (the same pixels as drawing it straight into the window).
void PtRender(std::unique_ptr<Bitmap>& b) {
  if (!b || static_cast<int>(b->GetWidth()) != pt.bw || static_cast<int>(b->GetHeight()) != pt.bh) b = std::make_unique<Bitmap>(pt.bw, pt.bh, PixelFormat32bppPARGB);
  Graphics bg(b.get());
  bg.Clear(Color(0, 0, 0, 0));
  bg.SetSmoothingMode(SmoothingModeAntiAlias);
  bg.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
  bg.SetPixelOffsetMode(PixelOffsetModeHalf);
  bg.SetInterpolationMode(InterpolationModeHighQualityBilinear);
  bg.ScaleTransform(g.scale, g.scale);
  bg.TranslateTransform(static_cast<float>(-pt.ox), static_cast<float>(-pt.oy), MatrixOrderAppend);  // (device px: the panel's corner is the origin)
  PaintPageBody(bg);
}

// The page changes from `from` to `to` (g.page still names `from`): the old page is kept as a picture and the engine starts. A transition
// already running is snapped (the old picture is then the page it was heading to), so navigating again is never held up.
void PtBegin(Page from, Page to) {
  pt.eng.Cancel();
  pt.running = false;
  const pagetrans::Style s = PtStyle();
  if (g.cfg.layout == 0 && (from == Page::Home || to == Page::Home)) return;  // (that screen's panel has another size)
  if (s == pagetrans::Style::Off || g.wizard || g.cw <= 0 || g.ch <= 0) return;
  PtLayout();
  auto widgets = g.widgets;  // (drawing the old page registers its controls: the frame in progress keeps its own)
  PtRender(pt.oldBmp);
  g.widgets = std::move(widgets);
  pt.forCw = g.cw;
  pt.forCh = g.ch;
  pt.eng.Start(s, static_cast<int>(to) >= static_cast<int>(from), Clock() * 1000.0);
  pt.running = true;
  g.dirty = true;
}

bool PtRunning() {
  if (!pt.running) return false;
  const bool alive = pt.freezeMs >= 0 || pt.eng.Active(Clock() * 1000.0);
  if (!alive || PtStyle() == pagetrans::Style::Off || g.wizard || pt.forCw != g.cw || pt.forCh != g.ch || !pt.oldBmp) {
    pt.eng.Cancel();  // (the end, Reduce animations switched on, a resize: the settled page)
    return false;
  }
  return true;
}

constexpr float kGameRowH = 56.0f;  // the game style's strip height (logical px): about one row of a page

// One transition frame: the new page is drawn (it registers the controls), then old and new are composed over the panel, clipped to it.
void PtPaint(Graphics& gr) {
  PtRender(pt.newBmp);
  const double ms = pt.freezeMs >= 0 ? pt.freezeMs : pt.eng.Elapsed(Clock() * 1000.0);
  const pagetrans::Style style = pt.eng.style();
  const bool fwd = pt.eng.forward();
  const float sc = g.scale, widthLogical = static_cast<float>(pt.bw) / sc;
  const GraphicsState saved = gr.Save();
  gr.ResetTransform();
  gr.SetPixelOffsetMode(PixelOffsetModeNone);
  gr.SetInterpolationMode(InterpolationModeNearestNeighbor);
  gr.SetClip(Rect(pt.ox, pt.oy, pt.bw, pt.bh));
  // one strip [y0, y0 + h) of a picture, shifted and faded
  auto draw = [&](Bitmap* bmp, const pagetrans::Layer& l, int y0, int h) {
    if (!l.draw || l.alpha <= 0.002f || h <= 0) return;
    const int dx = static_cast<int>(std::lround(l.dx * sc)), dy = static_cast<int>(std::lround(l.dy * sc));
    ImageAttributes ia;
    if (l.alpha < 0.999f) {
      ColorMatrix cm = {1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, l.alpha, 0, 0, 0, 0, 0, 1};
      ia.SetColorMatrix(&cm, ColorMatrixFlagsDefault, ColorAdjustTypeBitmap);
    }
    gr.DrawImage(bmp, Rect(pt.ox + dx, pt.oy + y0 + dy, pt.bw, h), 0, y0, pt.bw, h, UnitPixel, &ia);
  };
  if (style == pagetrans::Style::Game) {  // rows: strips that lag by their position (the top lands first)
    const int strip = std::max(1, static_cast<int>(std::lround(kGameRowH * sc)));
    int row = 0;
    for (int y0 = 0; y0 < pt.bh; y0 += strip, ++row) {
      const int h = std::min(strip, pt.bh - y0);
      const pagetrans::Frame f = pagetrans::Eval(style, fwd, ms, row, widthLogical);
      draw(pt.oldBmp.get(), f.oldL, y0, h);
      draw(pt.newBmp.get(), f.newL, y0, h);
    }
  } else if (style == pagetrans::Style::Wipe) {
    const pagetrans::Frame f = pagetrans::Eval(style, fwd, ms);
    const float h = static_cast<float>(pt.bh) / sc;
    const float top = pagetrans::WipeEdgeX(f.wipe, widthLogical, h, 0) * sc, bottom = pagetrans::WipeEdgeX(f.wipe, widthLogical, h, h) * sc;
    const PointF poly[4] = {{static_cast<float>(pt.ox), static_cast<float>(pt.oy)}, {pt.ox + top, static_cast<float>(pt.oy)},
                            {pt.ox + bottom, static_cast<float>(pt.oy + pt.bh)}, {static_cast<float>(pt.ox), static_cast<float>(pt.oy + pt.bh)}};
    GraphicsPath path;
    path.AddPolygon(poly, 4);
    gr.SetClip(&path, CombineModeExclude);  // the old page only where the wipe has not got yet, the new one only behind it
    draw(pt.oldBmp.get(), f.oldL, 0, pt.bh);
    gr.SetClip(Rect(pt.ox, pt.oy, pt.bw, pt.bh));
    gr.SetClip(&path, CombineModeIntersect);
    draw(pt.newBmp.get(), f.newL, 0, pt.bh);
  } else {
    const pagetrans::Frame f = pagetrans::Eval(style, fwd, ms);
    draw(pt.oldBmp.get(), f.oldL, 0, pt.bh);
    draw(pt.newBmp.get(), f.newL, 0, pt.bh);
  }
  gr.Restore(saved);
}

// The interface proper: page title, panel, rail, the page, title bar, ticker, hints. Over whatever is already drawn.
void PaintUi(Graphics& gr) {
  g.widgets.clear();
  FxBegin();  // (the focus echo: which texts this frame draws)
  gr.SetSmoothingMode(SmoothingModeAntiAlias);
  gr.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
  gr.SetPixelOffsetMode(PixelOffsetModeHalf);
  gr.SetInterpolationMode(InterpolationModeHighQualityBilinear);
  gr.ScaleTransform(g.scale, g.scale);
  if (g.wizard) {
    PaintPageTitle(gr, L"Setup");
    PaintWizard(gr);
  } else {
    PaintPageTitle(gr, kPageTitles[static_cast<int>(g.page)]);
    if (g.overSlides) {  // over the photos the page needs a darker plate to stay readable
      SolidBrush plate{Color(pal.plate)};
      gr.FillRectangle(&plate, RectF(PanelLeft(), kPanelY, kPanelR - PanelLeft(), kPanelB - kPanelY));
    }
    st::Panel(gr, RectF(PanelLeft(), kPanelY, kPanelR - PanelLeft(), kPanelB - kPanelY));
    if (!NewHome()) PaintRail(gr);
    else DiscLogo(gr, RectF(kPanelR - 324, 58, 300, 54));
    if (PtRunning()) PtPaint(gr);
    else PaintPageBody(gr);
    if (g.viewer >= 0 && g.viewer < static_cast<int>(g.shots.size())) PaintViewer(gr);
    PaintDrop(gr);
  }
  PaintTitleBar(gr);
  PaintTicker(gr);
  PaintHints(gr);
  PaintToast(gr);
  PaintRename(gr);
  PaintPrompt(gr);
  // keep the focus on something that exists
  auto exists = [](int id) { return std::any_of(g.widgets.begin(), g.widgets.end(), [id](const Widget& w) { return w.id == id; }); };
  if (!exists(g.focus)) {
    g.dirty = true;  // draw the focus chosen here
    g.focus = -1;
    for (const Widget& w : g.widgets)
      if ((w.col < 0) == g.focusRail) {
        g.focus = w.id;
        break;
      }
  }
  if (!g.wizard && (IsSettingsPage(g.page) || g.page == Page::Controls || g.page == Page::Setup || (g.page == Page::Textures && !g.guide && !g.improveAsk))) FollowFocus();
}

void PaintAll(Graphics& gr) {
  gr.SetSmoothingMode(SmoothingModeAntiAlias);
  gr.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
  gr.SetPixelOffsetMode(PixelOffsetModeHalf);
  gr.SetInterpolationMode(InterpolationModeHighQualityBilinear);
  // background (grid, strips, rules): drawn once per window size
  if (!g.bg || static_cast<int>(g.bg->GetWidth()) != g.cw || static_cast<int>(g.bg->GetHeight()) != g.ch) {
    g.bg = std::make_unique<Bitmap>(std::max(1, g.cw), std::max(1, g.ch), PixelFormat32bppPARGB);
    Graphics bgr(g.bg.get());
    bgr.SetSmoothingMode(SmoothingModeAntiAlias);
    bgr.SetPixelOffsetMode(PixelOffsetModeHalf);
    bgr.ScaleTransform(g.scale, g.scale);
    PaintBackground(bgr);
  }
  gr.DrawImage(g.bg.get(), Rect(0, 0, g.cw, g.ch));
  PaintUi(gr);
}

// ------------------------------------------------------------------------------------------ slideshow ----
// The launcher's background (ADR 0016 addendum): the player's screenshots, one after another, each with a slow zoom and pan, the
// picture also following the mouse a little (parallax), crossfading every kHold seconds. Images are decoded and scaled on a
// thread of their own (a 4K PNG takes a moment); the window thread only draws two ready bitmaps. The interface is drawn once into
// `g.top` (darkening, grid, strips, interface: repainted when something changed), so a frame of the slideshow costs one bilinear photo
// sample and one blend of that layer (ComposeSlideshow, about 1 ms at 1280x720: 33 ms ticks for the drift alone, 15 ms while
// the parallax trails the pointer).
constexpr double kHold = 8.0, kFade = 1.2;
// A photo's zoom layer (see PrepareSlide).
struct Layer {
  std::vector<std::uint32_t> px;  // w x h premultiplied BGRA (+4 pixels of slack), drawn into through bmp
  std::unique_ptr<Bitmap> bmp;
  int w = 0, h = 0;
  double at = -100, cost = 0.01;  // when it was drawn, how long that took (seconds)
  int margin = 0;
  float zoom = 1.0f;              // the zoom the layer was rendered at (the per-frame copy scales by zoomNow / zoom)
};
// Request/result protocol: the window thread asks for one picture at a time by path, tagged with a request id; the worker always
// loads the newest request (an older one still queued is superseded) and returns its result with the same id. The window takes
// only the result of the request it is waiting for (askedId) and drops any other, so a late result of a superseded request is
// never taken for the wanted one; a request found neither queued, in flight nor answered is asked again.
struct Slides {
  std::mutex m;
  std::condition_variable cv;
  fs::path wantPath;                // (under m) the picture of the newest request
  unsigned wantId = 0;              // (under m) its id; 0: nothing queued
  unsigned busyId = 0;              // (under m) the request the worker is loading; 0: idle
  std::unique_ptr<Bitmap> ready;    // (under m) a result; null with done = it could not be read
  unsigned readyId = 0;
  bool done = false, stop = false;
  int winW = 1280, winH = 720;      // (under m) the window's size the next image is prepared for
  std::thread worker;
  // window thread only
  std::vector<fs::path> list;       // the screenshots (newest first) the indices below refer to
  unsigned lastId = 0, askedId = 0; // the last request id given out; the request whose result is awaited (0: none)
  int askedIdx = -1;
  std::unique_ptr<Bitmap> cur, prev, pending;
  fs::path curPath, pendingPath;
  Layer curL, prevL;
  int curIdx = -1, pendingIdx = -1, failures = 0;
  double curStart = 0, prevStart = 0, fadeStart = -100;
  unsigned curSeed = 0, prevSeed = 0, seedCounter = 0;
  bool dead = false;                // none of the screenshots could be read (reset when the list changes)
  float parX = 0, parY = 0;
  double lastFrame = 0;
  double frameCost = 0;             // a slideshow frame's time, composition and copy to the window (seconds, smoothed)
  bool fast = true;                 // frames are cheap enough for the 15 ms timer (hysteresis on frameCost)
  bool settled = true;              // the parallax has caught up with the pointer (the drift alone runs at the slower rate)
  UINT timerMs = 33;                // the interval kTimer currently runs at
} sl;

std::unique_ptr<Bitmap> LoadSlide(const fs::path& p, int winW, int winH) {
  Bitmap src(p.c_str());
  if (src.GetLastStatus() != Ok || src.GetWidth() < 16 || src.GetHeight() < 16) return nullptr;
  const float sw = static_cast<float>(src.GetWidth()), sh = static_cast<float>(src.GetHeight());
  // scaled once so the picture just covers the window with the zoom's headroom: the per-frame draw is then close to 1:1 (fast)
  const float k = std::min(1.0f, std::max(winW * 1.2f / sw, winH * 1.2f / sh));
  const int w = std::max(16, static_cast<int>(sw * k)), h = std::max(16, static_cast<int>(sh * k));
  auto b = std::make_unique<Bitmap>(w, h, PixelFormat32bppPARGB);  // premultiplied: the format the screen blends fastest
  Graphics tg(b.get());
  tg.SetInterpolationMode(InterpolationModeHighQualityBicubic);
  tg.SetPixelOffsetMode(PixelOffsetModeHalf);
  tg.DrawImage(&src, Rect(0, 0, w, h), 0, 0, static_cast<int>(sw), static_cast<int>(sh), UnitPixel);
  return b;
}

void SlideWorker() {
  std::unique_lock lk(sl.m);
  for (;;) {
    sl.cv.wait(lk, [] { return sl.stop || sl.wantId != 0; });
    if (sl.stop) return;
    const unsigned id = sl.wantId;
    const fs::path p = std::move(sl.wantPath);
    const int w = sl.winW, h = sl.winH;  // (copied under the lock: the window thread updates them)
    sl.wantId = 0;
    sl.wantPath.clear();
    sl.busyId = id;
    lk.unlock();
    auto bmp = p.empty() ? nullptr : LoadSlide(p, w, h);
    lk.lock();
    sl.busyId = 0;
    sl.ready = std::move(bmp);  // (a result not taken yet belongs to an older request: superseded)
    sl.readyId = id;
    sl.done = true;
  }
}

// Window thread: asks for picture idx of sl.list; supersedes any request still awaited.
void AskSlide(int idx) {
  if (++sl.lastId == 0) sl.lastId = 1;  // (0 means "none")
  sl.askedId = sl.lastId;
  sl.askedIdx = idx;
  std::lock_guard l(sl.m);
  sl.wantPath = idx >= 0 && idx < static_cast<int>(sl.list.size()) ? sl.list[idx] : fs::path();
  sl.wantId = sl.askedId;
  sl.cv.notify_one();
}

void StopSlides() {
  {
    std::lock_guard l(sl.m);
    sl.stop = true;
    sl.cv.notify_all();
  }
  if (sl.worker.joinable()) sl.worker.join();
  sl.cur.reset();
  sl.prev.reset();
  sl.pending.reset();
  sl.curL = Layer{};
  sl.prevL = Layer{};
  sl.ready.reset();
  g.top.reset();
  g.topPx.clear();
}

bool SlidesOn() { return !g.cfg.classicBackground && !g.perf && sl.cur != nullptr && !sl.dead; }
// Cinematic Background (Settings, default on): the slow looping camera drift, zoom and mouse parallax over the pictures. Off (or Performance
// Mode, which shows no slideshow at all): the first picture stays still.
bool Cinematic() { return g.cfg.cinematic != 0 && !g.perf; }  // (Reduce animations and effects: no slideshow motion)

// Window timer: follows the screenshot list, takes finished images, starts a crossfade when it is time. True when the look changed
// in a way the interface layer must be rebuilt for (the slideshow appeared or went away).
bool SlideStep(double now) {
  const bool wasOn = SlidesOn();
  if (g.cfg.classicBackground || g.perf || g.shots.empty()) {  // switched off (Reduce animations and effects too), or nothing to show: back to the classic look
    if (sl.cur || sl.pending || sl.askedId || !sl.list.empty() || sl.dead) {
      sl.cur.reset();
      sl.prev.reset();
      sl.pending.reset();
      sl.curL = Layer{};
      sl.prevL = Layer{};
      sl.curPath.clear();
      sl.pendingPath.clear();
      sl.curIdx = sl.pendingIdx = sl.askedIdx = -1;
      sl.askedId = 0;  // (a result still on its way is dropped)
      sl.list.clear();
      sl.failures = 0;
      sl.dead = false;
    }
    return wasOn != SlidesOn();
  }
  if (!sl.worker.joinable()) sl.worker = std::thread(SlideWorker);
  {
    std::lock_guard l(sl.m);
    sl.winW = std::max(640, g.cw);
    sl.winH = std::max(360, g.ch);
  }
  const int n = static_cast<int>(g.shots.size());
  if (sl.list != g.shots) {  // new or removed screenshots: indices re-found by path, the next request follows the new list
    sl.list = g.shots;
    sl.failures = 0;
    sl.dead = false;
    const auto find = [](const fs::path& p) {
      const auto it = std::find(sl.list.begin(), sl.list.end(), p);
      return p.empty() || it == sl.list.end() ? -1 : static_cast<int>(it - sl.list.begin());
    };
    sl.curIdx = sl.cur ? find(sl.curPath) : -1;
    sl.pendingIdx = sl.pending ? find(sl.pendingPath) : -1;
    if (sl.pending && sl.pendingIdx < 0) {  // the waiting picture was deleted
      sl.pending.reset();
      sl.pendingPath.clear();
    }
    if (!sl.pending) {
      if (!sl.cur) AskSlide(0);
      else if (n > 1) AskSlide((sl.curIdx + 1) % n);
      else sl.askedId = 0;
    }
  }
  if (sl.dead) return wasOn != SlidesOn();
  if (!sl.cur && !sl.pending && sl.askedId == 0) AskSlide(0);
  std::unique_ptr<Bitmap> got;
  bool have = false, lost = false;
  {
    std::lock_guard l(sl.m);
    if (sl.done) {
      sl.done = false;
      if (sl.askedId != 0 && sl.readyId == sl.askedId) {
        have = true;
        got = std::move(sl.ready);
      } else {
        sl.ready.reset();  // the result of a superseded request
      }
    }
    lost = !have && sl.askedId != 0 && sl.wantId != sl.askedId && sl.busyId != sl.askedId;
  }
  if (lost) AskSlide(sl.askedIdx);  // (not expected: the awaited request is neither queued, in flight nor answered)
  if (have) {
    const int gotIdx = sl.askedIdx;
    sl.askedId = 0;
    if (!got) {  // this one could not be read: the next one; when none can be, the classic look stays
      if (++sl.failures >= n) sl.dead = true;
      else AskSlide((gotIdx + 1) % n);
    } else {
      sl.failures = 0;
      if (!sl.cur) {  // the first one: fades in from the dark
        sl.cur = std::move(got);
        sl.curL = Layer{};
        sl.curIdx = gotIdx;
        sl.curPath = sl.list[gotIdx];
        sl.curStart = sl.fadeStart = now;
        sl.curSeed = sl.seedCounter++;
        if (n > 1) AskSlide((gotIdx + 1) % n);
      } else {
        sl.pending = std::move(got);
        sl.pendingIdx = gotIdx;
        sl.pendingPath = sl.list[gotIdx];
      }
    }
  }
  if (sl.cur && sl.pending && now - sl.curStart >= kHold && Cinematic()) {
    sl.prev = std::move(sl.cur);
    sl.prevL = std::move(sl.curL);
    sl.curL = Layer{};
    sl.prevStart = sl.curStart;
    sl.prevSeed = sl.curSeed;
    sl.cur = std::move(sl.pending);
    sl.curIdx = sl.pendingIdx;
    sl.curPath = std::move(sl.pendingPath);
    sl.pendingPath.clear();
    sl.curStart = sl.fadeStart = now;
    sl.curSeed = sl.seedCounter++;
    if (n > 1) AskSlide((sl.curIdx + 1) % n);
  }
  if (sl.prev && now - sl.fadeStart >= kFade) sl.prev.reset();
  return wasOn != SlidesOn();
}

// One photo's view this frame. GDI+ scales slowly (about 10 ms for a window-sized picture), so the slow zoom is rendered into a
// layer a little larger than the window about once a second; every frame the compositor (ComposeSlideshow) samples a
// window-sized part of that layer bilinearly at a sub-pixel offset (Ken Burns drift + parallax against the mouse), with the small
// zoom gained since the layer was rendered applied about the layer's centre, so neither the pan nor the zoom moves in
// whole-pixel or per-render steps (the residual zoom stays under 1 %). The overscan m bounds the largest offset:
// |drift| + |parallax| <= (kDriftX + kPar) * m = 0.9 m < m (x) and 0.8 m (y), so the window is always covered.
struct SlideView {
  const Layer* ly = nullptr;
  float srcX = 0, srcY = 0, srcW = 1, srcH = 1;  // the part of the layer the window shows (layer pixels)
};

SlideView PrepareSlide(Bitmap* img, Layer& ly, double age, unsigned seed, double now) {
  constexpr float kDriftX = 0.45f, kDriftY = 0.35f, kPar = 0.45f, kZoom = 0.08f;
  const int cw = g.cw, ch = g.ch;
  const int m = std::max(24, cw * 6 / 100), lw = cw + 2 * m, lh = ch + 2 * m;
  const float sw = static_cast<float>(img->GetWidth()), sh = static_cast<float>(img->GetHeight());
  const float s = std::max(static_cast<float>(lw) / sw, static_cast<float>(lh) / sh);  // the layer is covered by the photo at zoom 1
  const float u = Cinematic() ? static_cast<float>(std::clamp(age / (kHold + kFade), 0.0, 1.0)) : 0.5f;  // (still: the middle of the move)
  const float zoomNow = 1.0f + kZoom * u;  // 1.00 -> 1.08 over the photo's time on screen
  const bool wrong = !ly.bmp || ly.w != lw || ly.h != lh;
  if (wrong || now - ly.at >= std::max(1.0, ly.cost * 12)) {  // the zoom step
    LARGE_INTEGER t0, t1, fq;
    QueryPerformanceCounter(&t0);
    if (wrong) {  // (4 pixels of slack: the compositor reads whole qwords)
      ly.bmp.reset();
      ly.px.assign(static_cast<size_t>(lw) * static_cast<size_t>(lh) + 4, 0u);
      ly.w = lw;
      ly.h = lh;
      ly.bmp = std::make_unique<Bitmap>(lw, lh, lw * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(ly.px.data()));
    }
    const float srcVw = std::min(sw, static_cast<float>(lw) / (s * zoomNow)), vh = std::min(sh, static_cast<float>(lh) / (s * zoomNow));
    {
      Graphics lg(ly.bmp.get());
      lg.SetInterpolationMode(InterpolationModeHighQualityBilinear);  // (GDI+'s "Bilinear" is 2.5 times slower than this one)
      lg.SetPixelOffsetMode(PixelOffsetModeHalf);
      lg.SetCompositingMode(CompositingModeSourceCopy);
      lg.DrawImage(img, RectF(0.0f, 0.0f, static_cast<float>(lw), static_cast<float>(lh)), (sw - srcVw) * 0.5f, (sh - vh) * 0.5f, srcVw,
                   vh, UnitPixel);
    }
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&fq);
    ly.cost = static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(fq.QuadPart);
    ly.at = now;
    ly.margin = m;
    ly.zoom = zoomNow;
  }
  const float fm = static_cast<float>(m);
  const float dx = (seed & 1) ? 1.0f : -1.0f, dy = (seed & 2) ? 1.0f : -1.0f;
  const float ox = std::clamp(fm + dx * (u - 0.5f) * 2.0f * kDriftX * fm - sl.parX * kPar * fm, 0.0f, 2.0f * fm);
  const float oy = std::clamp(fm + dy * (u - 0.5f) * 2.0f * kDriftY * fm - sl.parY * kPar * fm, 0.0f, 2.0f * fm);
  // Residual zoom r >= 1 about the layer's centre (cx, cy): the window shows layer[ox, ox+cw] of the layer zoomed by r, i.e.
  // [cx + (ox - cx) / r, ... + cw / r] of the layer as rendered; equal to the next render's view, and inside [0.1 m, lw - 0.1 m].
  const float r = std::max(1.0f, zoomNow / ly.zoom);
  const float cx = static_cast<float>(lw) * 0.5f, cy = static_cast<float>(lh) * 0.5f;
  SlideView v;
  v.ly = &ly;
  v.srcW = static_cast<float>(cw) / r;
  v.srcH = static_cast<float>(ch) / r;
  v.srcX = std::clamp(cx + (ox - cx) / r, 0.0f, static_cast<float>(lw) - v.srcW);
  v.srcY = std::clamp(cy + (oy - cy) / r, 0.0f, static_cast<float>(lh) - v.srcH);
  return v;
}

void BuildTop() {
  const int tw = std::max(1, g.cw), th = std::max(1, g.ch);
  if (!g.top || static_cast<int>(g.top->GetWidth()) != tw || static_cast<int>(g.top->GetHeight()) != th) {
    g.top.reset();  // (reused: a focus zoom rebuilds the layer every tick; its pixels are read by the compositor)
    g.topPx.assign(static_cast<size_t>(tw) * static_cast<size_t>(th) + 4, 0u);
    g.top = std::make_unique<Bitmap>(tw, th, tw * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(g.topPx.data()));
  }
  Graphics tg(g.top.get());
  tg.Clear(Color(0, 0, 0, 0));
  tg.SetSmoothingMode(SmoothingModeAntiAlias);
  tg.SetPixelOffsetMode(PixelOffsetModeHalf);
  SolidBrush dark{Color(pal.wash)};  // darkening so the interface stays readable over any photo
  tg.FillRectangle(&dark, 0, 0, g.cw, g.ch);
  tg.ScaleTransform(g.scale, g.scale);
  PaintBackground(tg, 0.5f);  // the blueprint grid and the vignette of the game's backdrop, translucent, and the steel strips
  tg.ResetTransform();
  g.overSlides = true;
  PaintUi(tg);
  g.overSlides = false;
}

// The slideshow compositor: premultiplied BGRA, 16-bit SSE2 lanes, weights 0..256 (x * w + 128 >> 8 stays under 65536). A frame is
// one pass per row: each photo sampled bilinearly (a vertical blend of two layer rows, then a horizontal blend of neighbours with
// weights from a per-column table), the photos and the interface layer laid over the backdrop ink, then copied into the window's
// DIB. Far cheaper than GDI+ resampling and blending, so the sub-pixel motion costs little CPU.
namespace slc {
inline __m128i Over16(__m128i s16, __m128i d16) {  // s over d, 2 pixels in 16-bit lanes
  const __m128i half = _mm_set1_epi16(128), full = _mm_set1_epi16(256);
  const __m128i a = _mm_shufflehi_epi16(_mm_shufflelo_epi16(s16, 0xFF), 0xFF);
  const __m128i w = _mm_sub_epi16(full, _mm_add_epi16(a, _mm_srli_epi16(a, 7)));  // 256 * (255 - a) / 255
  return _mm_add_epi16(s16, _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(d16, w), half), 8));
}
inline __m128i Over4(__m128i s, __m128i d) {  // s over d, 4 pixels
  const __m128i z = _mm_setzero_si128();
  return _mm_packus_epi16(Over16(_mm_unpacklo_epi8(s, z), _mm_unpacklo_epi8(d, z)),
                          Over16(_mm_unpackhi_epi8(s, z), _mm_unpackhi_epi8(d, z)));
}
inline __m128i Scale4(__m128i s, __m128i w) {  // s * w / 256 (w in all 16-bit lanes)
  const __m128i z = _mm_setzero_si128(), half = _mm_set1_epi16(128);
  const __m128i lo = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(s, z), w), half), 8);
  const __m128i hi = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(s, z), w), half), 8);
  return _mm_packus_epi16(lo, hi);
}
inline __m128i Lerp4(__m128i a, __m128i b, __m128i wa, __m128i wb) {  // (a * wa + b * wb) / 256, wa + wb = 256
  const __m128i z = _mm_setzero_si128(), half = _mm_set1_epi16(128);
  const __m128i lo = _mm_srli_epi16(
      _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(a, z), wa), _mm_mullo_epi16(_mm_unpacklo_epi8(b, z), wb)), half), 8);
  const __m128i hi = _mm_srli_epi16(
      _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(a, z), wa), _mm_mullo_epi16(_mm_unpackhi_epi8(b, z), wb)), half), 8);
  return _mm_packus_epi16(lo, hi);
}

// A photo's sampling tables for the current frame: per window column the left source pixel and the weights of it and of its right
// neighbour.
struct Sampler {
  std::vector<int> x0;
  std::vector<__m128i> wx;
  int xa = 0, xb = 0;  // the layer columns a row needs: [xa, xb]
  void Setup(const SlideView& v, int cw) {
    x0.resize(static_cast<size_t>(cw));
    wx.resize(static_cast<size_t>(cw));
    const int lw = v.ly->w;
    const float step = v.srcW / static_cast<float>(cw);
    for (int x = 0; x < cw; ++x) {
      const float sx = v.srcX + (static_cast<float>(x) + 0.5f) * step - 0.5f;
      int i = static_cast<int>(std::floor(sx));
      int f = static_cast<int>(std::lround((sx - static_cast<float>(i)) * 256.0f));
      if (f >= 256) ++i, f = 0;
      if (i < 0) i = 0, f = 0;
      if (i > lw - 2) i = lw - 2, f = 256;
      const short a = static_cast<short>(256 - f), b = static_cast<short>(f);
      x0[static_cast<size_t>(x)] = i;
      wx[static_cast<size_t>(x)] = _mm_set_epi16(b, b, b, b, a, a, a, a);
    }
    xa = x0.front();
    xb = x0.back() + 1;
  }
  // Row y of the window into out[0, cw); tmp holds at least xb - xa + 5 pixels.
  void Row(const SlideView& v, int y, int ch, std::uint32_t* out, std::uint32_t* tmp, int cw) const {
    const Layer& ly = *v.ly;
    const float sy = v.srcY + (static_cast<float>(y) + 0.5f) * v.srcH / static_cast<float>(ch) - 0.5f;
    int j = static_cast<int>(std::floor(sy));
    int f = static_cast<int>(std::lround((sy - static_cast<float>(j)) * 256.0f));
    if (f >= 256) ++j, f = 0;
    if (j < 0) j = 0, f = 0;
    if (j > ly.h - 2) j = ly.h - 2, f = 256;
    const std::uint32_t* r0 = ly.px.data() + static_cast<size_t>(j) * static_cast<size_t>(ly.w);
    const std::uint32_t* r1 = r0 + ly.w;  // (the layer has 4 pixels of slack at its end)
    const __m128i wa = _mm_set1_epi16(static_cast<short>(256 - f)), wb = _mm_set1_epi16(static_cast<short>(f));
    for (int i = xa; i <= xb; i += 4)
      _mm_storeu_si128(reinterpret_cast<__m128i*>(tmp + (i - xa)),
                       Lerp4(_mm_loadu_si128(reinterpret_cast<const __m128i*>(r0 + i)),
                             _mm_loadu_si128(reinterpret_cast<const __m128i*>(r1 + i)), wa, wb));
    const __m128i z = _mm_setzero_si128(), half = _mm_set1_epi16(128);
    for (int x = 0; x < cw; ++x) {
      const std::uint32_t* q = tmp + (x0[static_cast<size_t>(x)] - xa);
      __m128i s = _mm_mullo_epi16(_mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(q)), z), wx[static_cast<size_t>(x)]);
      s = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(s, _mm_srli_si128(s, 8)), half), 8);
      out[x] = static_cast<std::uint32_t>(_mm_cvtsi128_si32(_mm_packus_epi16(s, s)));
    }
  }
};
struct Buffers {
  Sampler s[2];
  std::vector<std::uint32_t> tmp, row[2];
} buf;
}  // namespace slc

// A slideshow frame into dst (the window's top-down 32-bit DIB, cw x ch).
void ComposeSlideshow(std::uint32_t* dst, bool uiStale) {
  const double now = Clock();
  const double dt = std::clamp(now - sl.lastFrame, 0.0, 0.1);  // real elapsed time; a stall (drag, game, minimised) is no jump
  sl.lastFrame = now;
  float tx = 0, ty = 0;  // the mouse, -1..1 across the window
  if (Cinematic() && g.lastMouse.x >= 0 && g.cw > 0 && g.ch > 0) {
    tx = std::clamp(static_cast<float>(g.lastMouse.x) / static_cast<float>(g.cw) * 2 - 1, -1.0f, 1.0f);
    ty = std::clamp(static_cast<float>(g.lastMouse.y) / static_cast<float>(g.ch) * 2 - 1, -1.0f, 1.0f);
  }
  const float k = 1.0f - std::exp(-static_cast<float>(dt) * 3.0f);  // frame-rate independent damping: the picture trails the pointer
  sl.parX += (tx - sl.parX) * k;
  sl.parY += (ty - sl.parY) * k;
  // Settled: what is left of the trail is under a tenth of a pixel (WM_TIMER drops to the drift's slower rate).
  sl.settled = std::fabs(tx - sl.parX) < 0.002f && std::fabs(ty - sl.parY) < 0.002f;
  if (uiStale || !g.top || static_cast<int>(g.top->GetWidth()) != g.cw || static_cast<int>(g.top->GetHeight()) != g.ch) BuildTop();
  const int cw = g.cw, ch = g.ch;
  auto ease = [](double t) { t = std::clamp(t, 0.0, 1.0); return t * t * (3 - 2 * t); };
  SlideView views[2];
  int n = 0;
  if (sl.prev) views[n++] = PrepareSlide(sl.prev.get(), sl.prevL, now - sl.prevStart, sl.prevSeed, now);
  views[n++] = PrepareSlide(sl.cur.get(), sl.curL, now - sl.curStart, sl.curSeed, now);
  const int fade = static_cast<int>(std::lround(ease((now - sl.fadeStart) / kFade) * 256.0));  // the newest photo's opacity
  auto& b = slc::buf;
  const size_t rowLen = static_cast<size_t>(cw) + 4;
  size_t tmpLen = 0;
  for (int i = 0; i < n; ++i) {
    b.s[i].Setup(views[i], cw);
    tmpLen = std::max(tmpLen, static_cast<size_t>(b.s[i].xb - b.s[i].xa) + 8);
    if (b.row[i].size() < rowLen) b.row[i].resize(rowLen);
  }
  if (b.tmp.size() < tmpLen) b.tmp.resize(tmpLen);
  const __m128i ink = _mm_set1_epi32(static_cast<int>(pal.ink | 0xFF000000u)), fadeW = _mm_set1_epi16(static_cast<short>(fade));
  const std::uint32_t* top = g.topPx.data();  // (4 pixels of slack at its end)
  for (int y = 0; y < ch; ++y) {
    for (int i = 0; i < n; ++i) b.s[i].Row(views[i], y, ch, b.row[i].data(), b.tmp.data(), cw);
    const std::uint32_t* t = top + static_cast<size_t>(y) * static_cast<size_t>(cw);
    std::uint32_t* out = b.row[n - 1].data();  // (composed in place, then copied: the DIB's rows have no slack)
    for (int x = 0; x < cw; x += 4) {
      __m128i d = ink;
      if (n == 2) d = slc::Over4(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b.row[0].data() + x)), d);
      __m128i c = _mm_loadu_si128(reinterpret_cast<const __m128i*>(out + x));
      if (fade < 256) c = slc::Scale4(c, fadeW);
      d = slc::Over4(_mm_loadu_si128(reinterpret_cast<const __m128i*>(t + x)), slc::Over4(c, d));
      _mm_storeu_si128(reinterpret_cast<__m128i*>(out + x), d);
    }
    std::memcpy(dst + static_cast<size_t>(y) * static_cast<size_t>(cw), out, static_cast<size_t>(cw) * 4);
  }
}

void Render(HDC target, bool uiStale) {
  if (g.cw <= 0 || g.ch <= 0) return;
  if (!g.memDc || g.memW != g.cw || g.memH != g.ch) {  // a top-down 32-bit DIB: the slideshow is composed straight into its pixels
    if (g.memDc) DeleteDC(g.memDc);
    if (g.memBmp) DeleteObject(g.memBmp);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = g.cw;
    bi.bmiHeader.biHeight = -g.ch;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    g.memDc = CreateCompatibleDC(target);
    g.memBits = nullptr;
    g.memBmp = CreateDIBSection(target, &bi, DIB_RGB_COLORS, &g.memBits, nullptr, 0);
    if (!g.memBmp) {
      g.memBits = nullptr;
      g.memBmp = CreateCompatibleBitmap(target, g.cw, g.ch);
    }
    SelectObject(g.memDc, g.memBmp);
    g.memW = g.cw;
    g.memH = g.ch;
  }
  if (SlidesOn() && g.memBits) {
    const double t0 = Clock();
    GdiFlush();  // (GDI is done with the DIB before its pixels are written)
    ComposeSlideshow(static_cast<std::uint32_t*>(g.memBits), uiStale);
    BitBlt(target, 0, 0, g.cw, g.ch, g.memDc, 0, 0, SRCCOPY);
    sl.frameCost += (Clock() - t0 - sl.frameCost) * 0.1;  // the whole frame, smoothed: decides the timer rate (WM_TIMER)
    if (sl.frameCost < 0.006) sl.fast = true;
    else if (sl.frameCost > 0.010) sl.fast = false;
    return;
  }
  {
    Graphics gr(g.memDc);
    PaintAll(gr);
  }
  BitBlt(target, 0, 0, g.cw, g.ch, g.memDc, 0, 0, SRCCOPY);
}

// ------------------------------------------------------------------------------------------------------ input ----
enum class In { Up, Down, Left, Right, Accept, Back, PrevPage, NextPage, Start, Home, End, PrevTab, NextTab };  // PrevTab / NextTab: LB / RB, Q / E (ignored under a modal; else the page cycle)

const Widget* Find(int id) {
  for (const Widget& w : g.widgets)
    if (w.id == id) return &w;
  return nullptr;
}

// The next allowed choice of a memory setting (the choices above what this PC allows are skipped).
void ChangeMemory(const wchar_t* key, const int* choices, int n, bool (*ok)(int), int delta) {
  int i = 0;
  const int now = MemoryInt(key);
  for (int k = 0; k < n; ++k)
    if (choices[k] == now) i = k;
  for (int tries = 0; tries < n; ++tries) {
    i = (i + delta + n) % n;
    if (ok(choices[i])) break;
  }
  IniPut(L"memory", key, std::to_wstring(choices[i]).c_str(), g.ini.c_str());
}

// Writes the HD option: 1x only switches the replacements off (hd_scale and the pack on disk stay); 2x / 4x / 8x switch them on at that
// scale. Nothing is generated or moved here (a bigger scale is only made when the player presses Generate, ADR 0026).
void ApplyHdOption(int option) {
  option = hdopt::Clamp(option);
  if (option == 3 && Hd8Lock()) option = 2;
  IniPut(L"textures", L"replace", hdopt::Enabled(option) ? L"1" : L"0", g.ini.c_str());
  if (hdopt::Enabled(option)) IniPut(L"textures", L"hd_scale", std::to_wstring(hdopt::ScaleOf(option, HdScaleSetting())).c_str(), g.ini.c_str());
  g.armed = -1;
}

void ChangeOption(int id, int delta) {
  if (id == kTexMethod) {  // disc -> real time -> both ([textures] hd_method; the game reads it at its next start)
    const wchar_t* names[] = {L"disc", L"realtime", L"hybrid"};
    const int next = (g.hd.method + delta + 3) % 3;
    IniPut(L"textures", L"hd_method", names[next], g.ini.c_str());
    g.hd.method = next;
    g.armed = -1;
    return;
  }
  if (id == kTexUsage) {  // Hardware Usage: [textures] hd_gen_usage in launcher.ini (the next Generate uses it)
    g.cfg.hdGenUsage = (UsageIndex() + delta + hw::kGenUsageCount) % hw::kGenUsageCount;
    SaveConfig(g.paths, g.cfg);
    return;
  }
  if (id == kTexUpscaler) {  // the five targets in turn
    g.cfg.upscaleTarget = (g.cfg.upscaleTarget + delta + upscalers::kTargetCount) % upscalers::kTargetCount;
    SaveConfig(g.paths, g.cfg);
    hdEst.valid = false;
    return;
  }
  if (id == kTexUpAll || id == kTexUpUi || id == kTexUpWorld) {  // the slot's upscaler in the order its dropdown lists them
    const int slot = id == kTexUpUi ? 1 : id == kTexUpWorld ? 2 : 0;
    const std::vector<int> order = SlotOrder(slot);
    int at = 0;
    for (std::size_t k = 0; k < order.size(); ++k)
      if (SlotId(slot) == upscalers::kRegistry[order[k]].id) at = static_cast<int>(k);
    at = (at + delta + static_cast<int>(order.size())) % static_cast<int>(order.size());
    SlotId(slot) = upscalers::kRegistry[order[static_cast<std::size_t>(at)]].id;
    SaveConfig(g.paths, g.cfg);
    hdEst.valid = false;
    return;
  }
  if (id == kTexGpu) {  // Automatic <-> Fast (native Vulkan): [textures] esrgan_gpu in launcher.ini
    g.cfg.esrganGpu = g.cfg.esrganGpu == 1 ? 0 : 1;
    SaveConfig(g.paths, g.cfg);
    return;
  }
  if (id == kTexScale) {  // Original (1x / Off), 2x, 4x, 8x
    int i = HdOption();
    do i = (i + delta + hdopt::kCount) % hdopt::kCount;
    while (i == 3 && Hd8Lock());  // (greyed out: skipped)
    return ApplyHdOption(i);
  }
  if (id == kTexVram) return ChangeMemory(L"hd_vram_mb", hw::kVramChoicesMb, 4, VramChoiceOk, delta);
  if (id == kTexRam) return ChangeMemory(L"ram_cache_mb", hw::kRamChoicesMb, 4, RamChoiceOk, delta);
  if (id == kCtlPad || id == kCtlKeys || id == kCtlGlyphs) {
    int& v = id == kCtlPad ? g.ctl.padLayout : id == kCtlKeys ? g.ctl.keyLayout : g.ctl.glyphStyle;
    const int n = id == kCtlPad ? 3 : 2;
    v = (v + delta + n) % n;
    SaveControls();
    return;
  }
  const int row = id - kSetRow;
  if (row < 0 || row >= kRowCount) return;
  if (RowLocked(kRows[row].setting)) return Toast(L"Fixed by PlayStation 2 Native Edition - switch to Enhanced on Home to change it");
  if (kRows[row].setting == -3) {  // the performance preset: five bundles, Custom is only shown (from it the first / last bundle comes next)
    const int now = CurrentPreset();
    const int next = now == kPresetCustom ? (delta > 0 ? 0 : hw::kPresetCount - 1) : (now + delta + hw::kPresetCount) % hw::kPresetCount;
    ApplyPreset(static_cast<hw::Preset>(next));
    return;
  }
  if (kRows[row].setting == -6) return SetPerformance(!g.perf);
  if (kRows[row].setting == -8) {  // stepping, no wrap: 75% .. 150%
    SetUiScale(uiscale::kSteps[std::clamp(uiscale::IndexOf(g.cfg.uiScale) + delta, 0, uiscale::kStepCount - 1)]);
    return;
  }
  if (IsDeadzoneRow(kRows[row].setting)) {  // stepping, no wrap: 0% .. 40%
    SetDeadzone(RowValue(row, nullptr, nullptr) * deadzone::kStep + delta * deadzone::kStep);
    return;
  }
  if (IsRumbleRow(kRows[row].setting)) {  // stepping, no wrap: Off .. 100%
    SetRumble(RowValue(row, nullptr, nullptr) * rumble::kStep + delta * rumble::kStep);
    return;
  }
  if (IsCardRow(kRows[row].setting)) return SetStartupCard(!StartupCardOn());
  if (IsAudioRow(kRows[row].setting)) {  // stepping, no wrap: 0% .. 100%
    SetVolume(-10 - kRows[row].setting, *g.set.vol.Field(-10 - kRows[row].setting) + delta * audiogain::kStep);
    return;
  }
  int* field = nullptr;
  int count = 0;
  RowValue(row, &field, &count);
  *field = (*field + delta + count) % count;
  if (kRows[row].setting == 1 && *field == kExtreme && ExtremeLocked())  // (greyed out: skipped)
    *field = (*field + delta + count) % count;
  if (kRows[row].setting == -7) {
    WriteSpeedUnits();
  } else if (kRows[row].setting == -19) {
    ui::Save(g.set); IniDirty();
  } else if (kRows[row].setting < 0) {
    SaveConfig(g.paths, g.cfg);
    if (kRows[row].setting == -4 || kRows[row].setting == -5 || kRows[row].setting == -20) ApplyTheme();
    if (kRows[row].setting == -9) g.dirty = true;
    if (kRows[row].setting == -15) DiscArtToggled();
  } else {
    ui::Save(g.set); IniDirty();
  }
}

// The first-start prompt closes with the answer ([launcher] performance in launcher.ini); the focus goes back where it was.
void PromptChoose(bool on) {
  g.prompt = false;
  g.focus = g.promptFocus;
  SetPerformance(on);
}
void OpenPrompt() {
  g.promptKind = 0;
  g.prompt = true;
  g.promptFocus = g.focus;
  g.focusRail = false;
  g.focus = kPromptKeep;  // (Keep effects is the default)
  g.dirty = true;
}

// ---- updates and older versions (updater.h, versions.h) ----
// The prompts of kind 1 and 2 are stacked buttons; the safe answer (later / keep) has the focus when they open.
void OpenKindPrompt(int kind, int focus) {
  g.promptKind = kind;
  g.prompt = true;
  g.promptFocus = g.focus;
  g.focusRail = false;
  g.focus = focus;
  g.dirty = true;
}
void CloseKindPrompt() {
  g.prompt = false;
  g.promptKind = 0;
  g.focus = g.promptFocus;
  g.dirty = true;
}
// ---- feedback (feedback.h): everything is read here, on the click that opens the modal; nothing leaves the PC by itself ----
std::wstring RegString(HKEY root, const wchar_t* key, const wchar_t* value) {
  wchar_t buf[256] = {};
  DWORD n = sizeof buf - sizeof(wchar_t);
  if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, buf, &n) != ERROR_SUCCESS) return L"";
  return buf;
}
std::wstring EnvVar(const wchar_t* name) {
  wchar_t buf[256] = {};
  return GetEnvironmentVariableW(name, buf, 256) ? std::wstring(buf) : std::wstring();
}
feedback::Sys CollectSystem() {
  feedback::Sys s;
  s.launcher = kShownVersion;
  s.serial = L"SLUS-20362";
  s.profile = g.cfg.profile ? L"PlayStation 2 Native Edition" : L"Enhanced";
  using RtlFn = LONG(WINAPI*)(OSVERSIONINFOW*);
  if (HMODULE nt = GetModuleHandleW(L"ntdll.dll")) {
    if (auto fn = reinterpret_cast<RtlFn>(reinterpret_cast<void*>(GetProcAddress(nt, "RtlGetVersion")))) {
      OSVERSIONINFOW v{sizeof v};
      if (fn(&v) == 0)
        s.windows = std::to_wstring(v.dwMajorVersion) + L"." + std::to_wstring(v.dwMinorVersion) + L" build " + std::to_wstring(v.dwBuildNumber);
    }
  }
  s.cpu = RegString(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString");
  s.threads = hw::LogicalCpus();
  s.ramBytes = g.profile.ramBytes;
  s.vramBytes = g.vramBytes;
  IDXGIFactory1* factory = nullptr;
  if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) && factory) {
    IDXGIAdapter1* adapter = nullptr;
    if (SUCCEEDED(factory->EnumAdapters1(0, &adapter)) && adapter) {
      DXGI_ADAPTER_DESC1 d = {};
      if (SUCCEEDED(adapter->GetDesc1(&d))) s.gpu = d.Description;
      LARGE_INTEGER umd{};
      if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd)))
        s.driver = std::to_wstring(HIWORD(umd.HighPart)) + L"." + std::to_wstring(LOWORD(umd.HighPart)) + L"." +
                   std::to_wstring(HIWORD(umd.LowPart)) + L"." + std::to_wstring(LOWORD(umd.LowPart));
      adapter->Release();
    }
    factory->Release();
  }
  for (int i = 0; i < ui::SettingCount(); ++i) {
    s.settings.emplace_back(ui::Setting(i).label, ui::ValueText(g.set, i));
  }
  const int pack = TexturesInt(L"replace", 1) != 0 ? PackScale() : 0;
  s.settings.emplace_back(L"HD textures", pack ? std::to_wstring(pack) + L"x" : std::wstring(L"off"));
  s.settings.emplace_back(L"HD VRAM", VramText(MemoryInt(L"hd_vram_mb")));
  return s;
}
void ReadFeedbackLog() {
  g.fbLines.clear();
  g.fbMissing = true;
  const auto eachLine = [](const fs::path& file, const auto& use) {
    std::ifstream log(file, std::ios::binary);
    std::string raw;
    while (std::getline(log, raw)) {
      std::wstring w(raw.size(), L'\0');
      if (!raw.empty()) w.resize(static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, raw.data(), static_cast<int>(raw.size()), w.data(), static_cast<int>(w.size()))));
      if (!w.empty() && w.back() == L'\r') w.pop_back();
      use(std::move(w));
    }
    return log.eof();
  };
  feedback::ReportPicker picker;
  const fs::path current = GameLogPath(g.paths);
  if (!eachLine(current, [&](std::wstring w) { picker.Add(std::move(w)); })) return;
  std::vector<std::wstring> lines;
  eachLine(crashlog::PreviousLog(current), [&](std::wstring w) {
    if (feedback::FailureLine(w) && lines.size() < 5) lines.push_back(L"previous run: " + w);
  });
  for (std::wstring& l : picker.Lines()) lines.push_back(std::move(l));
  const std::vector<logpath::Root<wchar_t>> roots = {
      {g.paths.data.wstring(), L"<data>"}, {g.cfg.disc, L"<disc>"}, {g.paths.dir.wstring(), L"<exe>"}, {g.paths.game.parent_path().wstring(), L"<exe>"}};
  for (std::wstring& l : lines) g.fbLines.push_back(feedback::Sanitize(std::move(l), g.fbUser, g.fbPc, roots));
  g.fbMissing = g.fbLines.empty();
}void OpenFeedback() {
  g.fbSystem = g.fbLog = false;  // (opt-in: both boxes start unchecked)
  g.fbScroll = 0;
  g.fbUser = EnvVar(L"USERNAME");
  g.fbPc = EnvVar(L"COMPUTERNAME");
  g.fbSysText = feedback::SystemSummary(CollectSystem());
  ReadFeedbackLog();
  OpenKindPrompt(3, kFbSystem);
}
void CopyToClipboard(const std::wstring& text) {
  std::wstring crlf;
  for (const wchar_t c : text) {
    if (c == L'\n') crlf += L'\r';
    crlf += c;
  }
  if (!OpenClipboard(g.wnd)) return;
  EmptyClipboard();
  if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (crlf.size() + 1) * sizeof(wchar_t))) {
    if (void* p = GlobalLock(mem)) {
      memcpy(p, crlf.c_str(), (crlf.size() + 1) * sizeof(wchar_t));
      GlobalUnlock(mem);
      if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
    } else {
      GlobalFree(mem);
    }
  }
  CloseClipboard();
}
// "Copy Diagnostics" (diagnostics.h): collected on the click, composed by the pure code, nothing leaves the PC.
void CopyDiagnostics() {
  const feedback::Sys sys = CollectSystem();
  diagnostics::Diag d;
  d.launcher = sys.launcher;
  const std::wstring gameVersion = FileVersionOf(g.paths.game.c_str());  // the game's own: a mixed install shows
  d.game = (gameVersion.empty() ? std::wstring(L"unknown version") : gameVersion) + L" (" + sys.serial + L"), " +
           (fs::exists(g.paths.game) ? L"nfshp2.exe present" : L"nfshp2.exe missing");
  d.buildDate = std::wstring(L"" __DATE__);
  d.windows = sys.windows;
  d.cpu = sys.cpu;
  d.threads = sys.threads;
  d.ramBytes = sys.ramBytes;
  d.vramBytes = sys.vramBytes;
  d.gpu = sys.gpu;
  d.driver = sys.driver;
  d.settings = sys.settings;
  const wchar_t* methods[] = {L"disc", L"real time", L"hybrid"};
  d.settings.emplace_back(L"Texture mode", methods[std::clamp(g.hd.method, 0, 2)]);
  d.settings.emplace_back(L"HD scale", g.hd.generated ? std::to_wstring(g.hd.scale) + L"x" : std::wstring(L"not generated"));
  const wchar_t* looks[] = {L"game", L"simple", L"system"};
  const wchar_t* modes[] = {L"auto", L"light", L"dark"};
  d.settings.emplace_back(L"Launcher theme", std::wstring(looks[std::clamp(g.cfg.theme, 0, 2)]) + L" / " + modes[std::clamp(g.cfg.systemMode, 0, 2)]);
  d.settings.emplace_back(L"Language", i18n::LangName(i18n::Get()));
  {  // which kind of data folder, never where it is (its parents can hold personal names)
    std::error_code e1, e2;
    const std::wstring local = EnvVar(L"LOCALAPPDATA");
    d.dataRoot = fs::equivalent(g.paths.data, g.paths.dir, e1) ? L"portable (next to the program)"
                 : !local.empty() && fs::equivalent(g.paths.data, fs::path(local) / L"HotPursuit2PC", e2) ? L"%LOCALAPPDATA%\\HotPursuit2PC"
                                                                                                        : L"a folder of the player's choice";
  }
  {
    std::lock_guard l(g.stor.m);
    d.cacheMeasured = g.stor.have;
    d.shaderCacheFiles = g.stor.cacheTargets.files;
    d.shaderCacheBytes = g.stor.cacheTargets.bytes;
    d.hdFiles = g.stor.hdTargets.files;
    d.hdBytes = g.stor.hdTargets.bytes;
  }
  std::error_code ec;
  d.hdPackPresent = g.hd.generated || fs::exists(g.paths.data / L"cache" / hp2storage::kHdPrepared, ec);
  d.disc = g.cfg.disc.empty() && g.cfg.iso.empty() ? L"not set" : g.cfg.verified ? L"verified" : L"set, not verified";
  d.user = EnvVar(L"USERNAME");
  d.pc = EnvVar(L"COMPUTERNAME");
  g.fbUser = d.user;
  g.fbPc = d.pc;
  ReadFeedbackLog();  // (already sanitised more strictly: paths become <path>)
  d.logLines = g.fbLines;
  CopyToClipboard(diagnostics::Compose(d));
  Toast(T(L"Diagnostics copied to the clipboard."));
}
void FeedbackActivate(int id) {
  switch (id) {
    case kFbSystem: g.fbSystem = !g.fbSystem; g.fbScroll = 0; break;
    case kFbLog: g.fbLog = !g.fbLog; g.fbScroll = 0; break;
    case kFbClose: CloseKindPrompt(); break;
    case kFbCopy:
      CopyToClipboard(FeedbackPreviewText());
      Toast(L"Feedback summary copied to clipboard.");
      break;
    case kFbOpen: {
      const feedback::Link l = feedback::BuildUrl(L"Feedback / Bug report (HotPursuit2PC " + std::wstring(kShownVersion) + L")", g.fbSystem, g.fbSysText,
                                                  g.fbLog, g.fbLines, g.fbMissing);
      if (l.dropped) Toast(F(L"{0} older log line(s) left out of the link; Copy Summary has them all.", {std::to_wstring(l.dropped)}));
      OpenUrl(l.url.c_str());
      break;
    }
    default: break;
  }
  g.dirty = true;
}

void JoinUpdateWorker() {
  g.updCancel = true;
  if (g.updWorker.joinable()) g.updWorker.join();
}
// Looks for a newer release on a thread of its own (the only network use of the launcher; nothing about the player is sent).
void StartUpdateCheck(bool manual) {
  if (g.updBusy) return;
  if (g.updWorker.joinable()) g.updWorker.join();
  g.updBusy = true;
  g.updCancel = false;
  g.updManual = manual;
  const HWND wnd = g.wnd;
  std::error_code installedEc;
  const bool installed = fs::exists(g.paths.dir / L"installed.flag", installedEc);
  const int channel = g.cfg.updateChannel;
  g.updWorker = std::thread([wnd, installed, channel] {
    std::string json, err;
    std::vector<update::Release> list;
    const bool ok = update::FetchReleases(static_cast<update::Channel>(channel), json, err) && update::ParseReleaseList(json, list, err, installed);
    {
      std::lock_guard l(g.updM);
      g.updError = err;
      g.found = std::move(list);
      g.foundChannel = channel;
    }
    PostMessageW(wnd, kUpdateChecked, ok ? 1 : 0, 0);
  });
}
void OnUpdateChecked(bool ok) {
  g.updBusy = false;
  std::vector<update::Release> list;
  std::string err;
  int channel = 0;
  {
    std::lock_guard l(g.updM);
    list = g.found;
    channel = g.foundChannel;
    err = g.updError;
  }
  if (channel != g.cfg.updateChannel) return StartUpdateCheck(g.updManual);  // (switched while it ran)
  if (!ok) {
    if (g.updManual) Toast(F(L"The update check failed: {0}", {Widen(err)}));
    return;
  }
  update::Offer offer;
  if (!update::ChooseOffer(list, Narrow(kShownVersion), static_cast<update::Channel>(channel), g.updManual ? std::string() : Narrow(g.cfg.skippedUpdate),
                           offer) ||
      !update::Announce(offer, g.updManual)) {
    if (g.updManual) Toast(L"You have the latest version.");
    return;
  }
  if (g.prompt) return;  // another prompt is up: it is offered again at the next start
  {
    std::lock_guard l(g.updM);
    g.rel = offer.release;
  }
  g.relDowngrade = offer.downgrade;
  OpenKindPrompt(1, kUpdLater);
}
// "Install now": downloads the asset, checks its SHA-256 (a release that states none is refused) and only then hands it over.
void StartUpdateInstall() {
  if (g.updBusy) return;
  if (g.updWorker.joinable()) g.updWorker.join();
  g.updBusy = g.updInstalling = true;
  g.updCancel = false;
  update::Release r;
  {
    std::lock_guard l(g.updM);
    r = g.rel;
  }
  const fs::path file = g.paths.data / L"updates" / L"downloads" / Widen(r.name);
  const HWND wnd = g.wnd;
  Toast(L"Downloading the update...");
  g.updWorker = std::thread([wnd, r, file] {
    std::string err;
    int code = 0;  // 0 ready, 1 download failed, 2 SHA-256 mismatch, 3 no SHA-256 stated
    if (!update::Download(r.url, file, nullptr, g.updCancel, err)) code = 1;
    else if (r.sha256.empty()) code = 3;
    else if (!update::VerifySha256(file, r.sha256)) code = 2;
    {
      std::lock_guard l(g.updM);
      g.updError = err;
    }
    PostMessageW(wnd, kUpdateInstalled, static_cast<WPARAM>(code), 0);
  });
}
void ShowInFolder(const fs::path& file) {  // Explorer with the file selected
  const std::wstring arg = L"/select,\"" + file.wstring() + L"\"";
  ShellExecuteW(g.wnd, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
}
// The text of a problem in the player's language; one that names a file keeps the name behind the translated part.
std::wstring ProblemText(const std::wstring& problem) {
  const auto at = problem.find(L": ");
  if (at == std::wstring::npos) return T(problem.c_str());
  return T(problem.substr(0, at + 2).c_str()) + problem.substr(at + 2);
}
void OnUpdateInstalled(int code) {
  std::wstring name, err;
  std::string sha256;
  {
    std::lock_guard l(g.updM);
    name = Widen(g.rel.name);
    err = Widen(g.updError);
    sha256 = g.rel.sha256;
  }
  const fs::path file = g.paths.data / L"updates" / L"downloads" / name;
  // Not while the game runs: it holds the card that is copied here and the files the setup replaces, and the setup would close it
  // in the middle of a race. WM_TIMER comes back when it has ended.
  if (code == 0 && hp2::GameRunning(g.game)) {
    if (!g.updWaiting) Toast(L"The update is ready. It is installed when you close the game.");
    g.updWaiting = true;
    return;
  }
  if (g.updWaiting && code == 0 && !update::VerifySha256(file, sha256)) code = 2;  // (time has passed since the check)
  g.updBusy = g.updInstalling = g.updWaiting = false;
  if (code == 1) return Toast(F(L"The update download failed: {0}", {err}));
  if (code == 2) return Toast(L"The download does not match its SHA-256: it was not installed.");
  if (code == 3) return Toast(L"The release does not state a SHA-256: it was not installed.");
  {  // the card and the settings are copied aside before another build takes over; without that copy nothing is installed
    fs::path made;
    std::wstring problem;
    if (!switchbackup::Make(g.paths.data, made, problem))
      return Toast(F(L"Your saves could not be backed up, so nothing was installed: {0}", {ProblemText(problem)}));
    std::wstring tag;
    {
      std::lock_guard l(g.updM);
      tag = Widen(g.rel.tag);
    }
    g.cfg.backupFor = !tag.empty() && (tag[0] == L'v' || tag[0] == L'V') ? tag.substr(1) : tag;
    g.cfg.backupName = made.empty() ? std::wstring() : made.lexically_relative(g.paths.data / L"saves").wstring();
    SaveConfig(g.paths, g.cfg);
  }
  if (file.extension() == L".exe") {  // the installer (installer\hp2.iss): it closes this launcher itself
    ShellExecuteW(g.wnd, L"open", file.c_str(), nullptr, file.parent_path().c_str(), SW_SHOWNORMAL);
    return Toast(F(L"Update verified: the installer {0} is starting.", {name}));
  }
  // A portable copy: the player unzips it over the program. The zip is put there and shown there, never in the downloads folder (a
  // copy unzipped in that one starts with no saves). A message box, before Explorer covers this window: a toast would go unread.
  const fs::path zip = update::PlaceNextToProgram(file, g.paths.dir);
  MessageBoxW(g.wnd, F(L"Update verified. Close the launcher, then unzip {0} into {1} and replace the files there. Your saves and settings stay.", {name, L"\"" + g.paths.dir.wstring() + L"\""}).c_str(),
              T(L"Update available"), MB_OK | MB_ICONINFORMATION);
  ShowInFolder(zip);
}
// After an update (a different version than the last run): older versions next to this one are offered for archiving.
void OfferOlderVersions(bool manual) {
  g.older = versions::FindOlder(g.paths.dir, Narrow(kVersion));
  if (g.older.empty()) {
    if (manual) Toast(L"No older versions found.");
    return;
  }
  if (!g.prompt) OpenKindPrompt(2, kOldKeep);
}
// Another build than last time (also one installed by hand): the card and the settings are copied before this one changes anything of
// them, so this runs right after the settings are read.
void BackupAtVersionChange() {
  switchbackup::Marker marker{g.cfg.backupFor, g.cfg.backupName};
  g.backupProblem.clear();
  if (switchbackup::AtStart(g.paths.data, g.cfg.lastVersion, kShownVersion, marker, g.backupProblem) != switchbackup::Start::Failed) g.backupProblem.clear();
  if (marker.version == g.cfg.backupFor && marker.name == g.cfg.backupName) return;
  g.cfg.backupFor = marker.version;
  g.cfg.backupName = marker.name;
  SaveConfig(g.paths, g.cfg);
}
void CheckVersionChange() {
  if (g.cfg.lastVersion == kShownVersion) return;
  if (!g.backupProblem.empty()) {  // said on the Home page, and the launcher stays; the version counts as new until a copy was made
    g.autoStartAt = 0;
    g.problem = F(L"Your saves could not be backed up: {0}", {ProblemText(g.backupProblem)});
    return Toast(g.problem);
  }
  if (g.prompt) return;  // (the older versions are offered at the next start)
  g.cfg.backupFor.clear();
  g.cfg.backupName.clear();
  g.cfg.lastVersion = kShownVersion;
  SaveConfig(g.paths, g.cfg);
  OfferOlderVersions(false);
}
void UpdateAnswer(int id) {
  if (id == kUpdNow) StartUpdateInstall();
  if (id == kUpdSkip) {
    {
      std::lock_guard l(g.updM);
      g.cfg.skippedUpdate = Widen(g.rel.tag);
    }
    SaveConfig(g.paths, g.cfg);
  }
  CloseKindPrompt();
}
// Copies the older copy's card, settings and disc here; the old folder is only read.
void BringFromOlder() {
  const versions::Installed* found = BringSource();
  if (!found || (g.job.running && g.job.job != Job::CheckPackage)) return;
  const fs::path from = found->folder;
  CloseKindPrompt();
  std::string log;
  if (!userdata::BringData(from, g.paths.data, log)) return Toast(L"The older copy's data could not be copied. Nothing of it was changed.");
  g.cfg = LoadConfig(g.paths);
  g.cfg.lastVersion = kShownVersion;
  g.set = ui::Load();
  g.ctl = ctl::Load(g.ini);
  i18n::Set(g.set.language);
  IniDirty();
  ReadSpeedUnits();
  ApplyTheme();
  g.firstSettings = false;
  g.wizard = g.oobeOn = false;
  GoPage(Page::Home, false);
  RefreshLists();
  // Its disc: a copy inside the old folder is copied here; a disc elsewhere is used where it is.
  const fs::path theirs = from / L"disc";
  std::error_code ec;
  const fs::path set = g.cfg.disc;
  const bool inside = set.empty() || set.wstring().rfind(from.wstring() + L"\\", 0) == 0;
  if (inside && QuickCheck(theirs).state == DiscState::Ok && !fs::equivalent(theirs, g.paths.copiedDisc, ec)) {
    g.cfg.disc.clear();
    SaveConfig(g.paths, g.cfg);
    RefreshDisc();
    StartWizard(Step::Copy);
    StartCopy(g.job, theirs, g.paths.copiedDisc, g.wnd, kJobDone);
    return;
  }
  SaveConfig(g.paths, g.cfg);
  RefreshDisc();
  if (g.disc.state == DiscState::Ok && !g.job.running) CheckPackage();
  Toast(L"Your saves and settings are here now. The old folder was not changed.");
}

void OlderAnswer(int id) {
  if (id == kOldBring) return BringFromOlder();
  if (id == kOldMove) {
    std::wstring problem;
    const std::uint64_t bytes = versions::TotalBytes(g.older);
    const int n = versions::Archive(g.paths.dir, g.older, problem);
    g.older.clear();
    CloseKindPrompt();
    Toast(problem.empty() ? F(L"{0} older version(s) moved to _old_versions ({1}).", {std::to_wstring(n), FormatBytes(bytes)}) : problem);
    return;
  }
  CloseKindPrompt();
}
void CleanCaches() {
  if (g.armed != kSetupCaches) {
    g.armed = kSetupCaches;
    g.permWarn = false;
    return;
  }
  int failed = 0;
  hp2recycle::Status st = hp2recycle::Status::Ok;
  const std::uint64_t freed = cacheclean::Clean(g.paths.data, cacheclean::Scan(g.paths.data), &failed, &st, g.permWarn);
  if (st == hp2recycle::Status::NoRecycleBin) {  // nothing was deleted: warn, and delete for good only after one more press
    g.permWarn = true;
    return Toast(T(L"This drive has no Recycle Bin: the files would be deleted permanently. Press again to confirm."));
  }
  g.armed = -1;
  g.permWarn = false;
  RefreshCaches();
  Toast(failed ? F(L"Some cache files could not be removed ({0} freed).", {FormatBytes(freed)}) : F(L"{0} freed. The caches are made again when needed.", {FormatBytes(freed)}));
}

// What a dropdown row offers: its items (the text, whether each can be chosen and why not, which one suits this PC) and the current
// one; false when the widget is no dropdown. The same values ChangeOption steps through with Left / Right.
bool DropFill(int id, Drop& d) {
  d.labels.clear();
  d.notes.clear();
  d.recommended.clear();
  d.off.clear();
  int cur = 0;
  auto add = [&](std::wstring label, bool enabled = true, std::wstring note = L"", bool rec = false) {
    d.labels.push_back(std::move(label));
    d.notes.push_back(std::move(note));
    d.off.push_back(enabled ? 0 : 1);
    d.recommended.push_back(rec ? 1 : 0);
  };
  const int row = id - kSetRow;
  if (id == kTexMethod) {
    add(L"From Your Disc");
    add(L"Real Time");
    add(L"Both");
    cur = g.hd.method;
  } else if (id == kTexUsage) {
    for (int k = 0; k < hw::kGenUsageCount; ++k) add(kUsageNames[k], true, L"", k == static_cast<int>(hw::kDefaultGenUsage));
    cur = UsageIndex();
  } else if (id == kTexUpscaler) {  // the upscale target
    for (int k = 0; k < upscalers::kTargetCount; ++k) add(TargetLabel(upscalers::TargetFromIndex(k)), true, L"", k == 1);
    cur = g.cfg.upscaleTarget;
  } else if (id == kTexUpAll || id == kTexUpUi || id == kTexUpWorld) {  // the upscalers that suit the slot first, with state and tag as the note
    const int slot = id == kTexUpUi ? 1 : id == kTexUpWorld ? 2 : 0;
    const std::vector<int> order = SlotOrder(slot);
    for (std::size_t k = 0; k < order.size(); ++k) {
      const upscalers::Upscaler& u = upscalers::kRegistry[order[k]];
      add(UpscalerName(u.id), true, F(L"{0}  ·  {1}", {T(StateChip(UpscalerState(u.id))), T(SpecialtyTag(u, slot))}), std::string_view(u.id) == upscalers::kX4plus);
      if (SlotId(slot) == u.id) cur = static_cast<int>(k);
    }
  } else if (id == kTexGpu) {
    add(L"Automatic (recommended)");
    add(L"Fast (native Vulkan)");
    cur = g.cfg.esrganGpu == 1 ? 1 : 0;
  } else if (id == kTexScale) {
    add(L"Original (1x / Off)");
    for (int k = 1; k < hdopt::kCount; ++k) {
      const bool lock = k == 3 && Hd8Lock();
      add(std::to_wstring(hdopt::ScaleOf(k, 4)) + L"x", !lock, lock ? std::wstring(Hd8Lock()) : std::wstring());
    }
    cur = HdOption();
  } else if (id == kTexVram || id == kTexRam) {
    const bool vram = id == kTexVram;
    const int* choices = vram ? hw::kVramChoicesMb : hw::kRamChoicesMb;
    const int now = MemoryInt(vram ? L"hd_vram_mb" : L"ram_cache_mb");
    for (int k = 0; k < 4; ++k) {
      add(vram ? VramText(choices[k]) : RamText(choices[k]), vram ? VramChoiceOk(choices[k]) : RamChoiceOk(choices[k]), L"");
      if (choices[k] == now) cur = k;
    }
  } else if (id == kCtlPad) {
    for (const wchar_t* s : kPadLayouts) add(s);
    cur = g.ctl.padLayout;
  } else if (id == kCtlKeys) {
    for (const wchar_t* s : kKeyLayouts) add(s);
    cur = g.ctl.keyLayout;
  } else if (id == kCtlGlyphs) {
    for (const wchar_t* s : kGlyphStyles) add(s);
    cur = std::clamp(g.ctl.glyphStyle, 0, 1);
  } else if (row >= 0 && row < kRowCount) {
    const int setting = kRows[row].setting;
    int count = 0;
    cur = RowValue(row, nullptr, &count);
    if (setting == -3) {  // the five bundles; Custom is only shown (it is what the options in force match when no bundle does)
      for (int k = 0; k <= hw::kPresetCount; ++k) add(kPresetNames[k], k < hw::kPresetCount, L"", k == static_cast<int>(g.rec.preset));
    } else if (setting == 1) {
      for (int k = 0; k <= gpuscale::kScaleCount; ++k) {  // (the last: automatic)
        const bool lock = k == kExtreme && ExtremeLocked();
        add(QualityLabel(k, true), !lock, lock ? L"needs 6 GB video memory" : L"", k == g.recommended);
      }
    } else if (setting == -20) {
      add(L"New");
      add(L"Classic");
    } else if (setting == -21) {
      add(L"Off");
      add(L"On");
    } else if (setting == -2) {
      add(L"Screenshots");
      add(L"Classic");
    } else if (setting == -4) {
      for (int k = 0; k < ui::kThemeCount; ++k) add(ui::ThemeAt(static_cast<ui::ThemeKind>(k)).name);
    } else if (setting == -5) {
      add(L"Auto (follows Windows)");
      add(ThemeLight());
      add(L"Dark");
    } else if (setting == -6 || setting == -9 || setting == -15 || IsCardRow(setting)) {
      add(L"Off");
      add(L"On");
    } else if (IsDeadzoneRow(setting)) {
      for (int k = 0; k < count; ++k) add(std::to_wstring(k * deadzone::kStep) + L"%", true, L"", k * deadzone::kStep == 20);  // (20 %: the default)
    } else if (IsRumbleRow(setting)) {
      for (int k = 0; k < count; ++k) add(k == 0 ? std::wstring(L"Off") : std::to_wstring(k * rumble::kStep) + L"%", true, L"", k == count - 1);  // (100 %: the default)
    } else if (IsAudioRow(setting)) {
      for (int k = 0; k < count; ++k) add(std::to_wstring(k * audiogain::kStep) + L"%", true, L"", k == count - 1);
    } else if (setting == -8) {
      for (int k = 0; k < uiscale::kStepCount; ++k) add(std::to_wstring(uiscale::kSteps[k]) + L"%", true, L"", uiscale::kSteps[k] == uiscale::kDefault);
    } else if (setting == -18) {
      for (int k = 0; k < pagetrans::kStyleCount; ++k) add(kTransitionNames[k]);
    } else if (setting == -19) {  // Monitor: read again when the list opens (a monitor may have been plugged in meanwhile)
      ui::RefreshMonitors(g.set);
      for (int k = 0, n = ui::MonitorOptionCount(); k < n; ++k) add(ui::MonitorOptionLabel(k));
      cur = g.set.monitor;
    } else if (setting == -7) {  // speed units: Auto shows what this PC's region makes of it
      add(kSpeedNames[0], true, units::Label(units::Resolve(units::SpeedUnits::Auto)));
      add(kSpeedNames[1]);
      add(kSpeedNames[2]);
    } else if (setting < 0) {
      add(L"Show the launcher");
      add(L"Close the launcher");
    } else {
      for (int k = 0; k < count; ++k) add(ui::Setting(setting).names[k]);
    }
  } else {
    return false;
  }
  d.dd.Setup(static_cast<int>(d.labels.size()), 8);
  for (std::size_t k = 0; k < d.off.size(); ++k) d.dd.SetDisabled(static_cast<int>(k), d.off[k] != 0);
  d.dd.SetSelected(cur);
  return true;
}

// Item idx of the dropdown row `id` was chosen: the value is written, as ChangeOption writes it.
void DropApply(int id, int idx) {
  g.armed = -1;
  if (id == kTexMethod) {
    const wchar_t* names[] = {L"disc", L"realtime", L"hybrid"};
    idx = std::clamp(idx, 0, 2);
    IniPut(L"textures", L"hd_method", names[idx], g.ini.c_str());
    g.hd.method = idx;
    return;
  }
  if (id == kTexUsage) {
    g.cfg.hdGenUsage = std::clamp(idx, 0, hw::kGenUsageCount - 1);
    SaveConfig(g.paths, g.cfg);
    return;
  }
  if (id == kTexUpscaler) {
    g.cfg.upscaleTarget = std::clamp(idx, 0, upscalers::kTargetCount - 1);
    SaveConfig(g.paths, g.cfg);
    hdEst.valid = false;
    return;
  }
  if (id == kTexUpAll || id == kTexUpUi || id == kTexUpWorld) {
    const int slot = id == kTexUpUi ? 1 : id == kTexUpWorld ? 2 : 0;
    const std::vector<int> order = SlotOrder(slot);
    if (idx < 0 || idx >= static_cast<int>(order.size())) return;
    SlotId(slot) = upscalers::kRegistry[order[static_cast<std::size_t>(idx)]].id;
    SaveConfig(g.paths, g.cfg);
    hdEst.valid = false;
    return;
  }
  if (id == kTexGpu) {
    g.cfg.esrganGpu = idx == 1 ? 1 : 0;
    SaveConfig(g.paths, g.cfg);
    return;
  }
  if (id == kTexScale) return ApplyHdOption(idx);
  if (id == kTexVram || id == kTexRam) {
    const bool vram = id == kTexVram;
    const int* choices = vram ? hw::kVramChoicesMb : hw::kRamChoicesMb;
    IniPut(L"memory", vram ? L"hd_vram_mb" : L"ram_cache_mb", std::to_wstring(choices[std::clamp(idx, 0, 3)]).c_str(), g.ini.c_str());
    return;
  }
  if (id == kCtlPad || id == kCtlKeys || id == kCtlGlyphs) {
    (id == kCtlPad ? g.ctl.padLayout : id == kCtlKeys ? g.ctl.keyLayout : g.ctl.glyphStyle) = idx;
    SaveControls();
    return;
  }
  const int row = id - kSetRow;
  if (row < 0 || row >= kRowCount) return;
  const int setting = kRows[row].setting;
  if (setting == -3) {
    if (idx >= 0 && idx < hw::kPresetCount) ApplyPreset(static_cast<hw::Preset>(idx));
    return;
  }
  if (setting == -6) return SetPerformance(idx == 1);
  if (setting == -8) return SetUiScale(uiscale::kSteps[std::clamp(idx, 0, uiscale::kStepCount - 1)]);
  if (IsDeadzoneRow(setting)) return SetDeadzone(idx * deadzone::kStep);
  if (IsRumbleRow(setting)) return SetRumble(idx * rumble::kStep);
  if (IsCardRow(setting)) return SetStartupCard(idx == 1);
  if (IsAudioRow(setting)) return SetVolume(-10 - setting, idx * audiogain::kStep);
  if (RowLocked(setting)) return;
  int* field = nullptr;
  int count = 0;
  RowValue(row, &field, &count);
  if (!field) return;
  *field = std::clamp(idx, 0, count - 1);
  if (setting == -7) {
    WriteSpeedUnits();
  } else if (setting == -19) {
    ui::Save(g.set); IniDirty();
  } else if (setting < 0) {
    SaveConfig(g.paths, g.cfg);
    if (setting == -4 || setting == -5 || setting == -20) ApplyTheme();
    if (setting == -9) g.dirty = true;
    if (setting == -15) DiscArtToggled();
  } else {
    ui::Save(g.set); IniDirty();
  }
}

void OpenDrop(int id) {
  Drop& d = g.drop;
  if (!DropFill(id, d)) return;
  d.id = id;
  d.closing = false;
  d.list = RectF();
  d.dd.Open();
  g.armed = -1;
  g.dirty = true;
}

// What an event of the open list does.
void DropEventHandle(const ui::DropEvent& e) {
  Drop& d = g.drop;
  g.dirty = true;
  switch (e.kind) {
    case ui::DropEventKind::Committed:
      DropApply(d.id, e.index);
      PressFx(kDropItem + e.index);  // the item flashes before the list goes
      if (g.perf) {
        CloseDrop();
      } else {
        d.closing = true;
        d.closeAt = Clock() + kFlashTime + 0.05;
      }
      break;
    case ui::DropEventKind::Cancelled: CloseDrop(); break;
    case ui::DropEventKind::Blocked: {
      const std::wstring& note = d.notes[static_cast<std::size_t>(e.index)];
      Toast(note.empty() ? std::wstring(L"Not available on this PC") : F(L"Not available: {0}", {note}));
      break;
    }
    default: break;
  }
}

// A key or button while a list is open: Up / Down move, LB / RB (PgUp / PgDn) a page, Home / End the ends, A / Enter chooses, B / Esc cancels.
void DropKey(In in) {
  Drop& d = g.drop;
  if (d.closing) return;
  using DI = ui::DropInput;
  switch (in) {
    case In::Up: return DropEventHandle(d.dd.Input(DI::Up));
    case In::Down: return DropEventHandle(d.dd.Input(DI::Down));
    case In::PrevPage: return DropEventHandle(d.dd.Input(DI::PageUp));
    case In::NextPage: return DropEventHandle(d.dd.Input(DI::PageDown));
    case In::Home: return DropEventHandle(d.dd.Input(DI::Home));
    case In::End: return DropEventHandle(d.dd.Input(DI::End));
    case In::Accept: return DropEventHandle(d.dd.Input(DI::Accept));
    case In::Back: return DropEventHandle(d.dd.Input(DI::Cancel));
    default: return;  // (Left / Right / Start do nothing while a list is open)
  }
}

// The mouse over an open list: hovering highlights, a click on an item chooses it, a click on the row closes it, a click elsewhere closes it.
void DropMouse(float x, float y, bool click) {
  Drop& d = g.drop;
  if (d.closing) return;
  const bool inList = d.list.Contains(x, y);
  int row = -1;
  if (inList && y >= d.itemsTop && x < d.list.GetRight() - 4) {
    const int r = static_cast<int>((y - d.itemsTop) / d.rowH);
    if (r < d.dd.Visible()) row = r;
  }
  if (!click) {
    if (row >= 0 && d.dd.Hover(row).kind == ui::DropEventKind::Moved) g.dirty = true;
    return;
  }
  if (inList) {
    if (row >= 0) DropEventHandle(d.dd.ClickRow(row));
    return;
  }
  const Widget* w = Find(d.id);
  DropEventHandle(w && w->r.Contains(x, y) ? d.dd.ClickHeader() : d.dd.ClickOutside());
}

void JobDone(Job job);

// ---- Screenshots manager: the actions ----------------------------------------------------------------------------------------
// Copy to the clipboard as a DIB (opaque 32-bit, bottom-up), which every picture program takes.
bool CopyImageToClipboard(const fs::path& p) {
  Bitmap src(p.c_str());
  if (src.GetLastStatus() != Ok || !src.GetWidth() || !src.GetHeight()) return false;
  const UINT w = src.GetWidth(), h = src.GetHeight();
  if (static_cast<std::uint64_t>(w) * h > (96ull << 20)) return false;  // (a sane limit: 96 megapixels)
  BitmapData bd{};
  const Rect rc(0, 0, static_cast<INT>(w), static_cast<INT>(h));
  if (src.LockBits(&rc, ImageLockModeRead, PixelFormat32bppARGB, &bd) != Ok) return false;
  bool ok = false;
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + static_cast<SIZE_T>(w) * h * 4);
  if (mem) {
    if (BYTE* base = static_cast<BYTE*>(GlobalLock(mem))) {
      BITMAPINFOHEADER bi{};
      bi.biSize = sizeof(bi);
      bi.biWidth = static_cast<LONG>(w);
      bi.biHeight = static_cast<LONG>(h);  // (positive: bottom-up rows)
      bi.biPlanes = 1;
      bi.biBitCount = 32;
      bi.biCompression = BI_RGB;
      bi.biSizeImage = w * h * 4;
      std::memcpy(base, &bi, sizeof(bi));
      for (UINT y = 0; y < h; ++y) {
        const std::uint32_t* s = reinterpret_cast<const std::uint32_t*>(static_cast<const BYTE*>(bd.Scan0) + static_cast<std::ptrdiff_t>(bd.Stride) * y);
        std::uint32_t* d = reinterpret_cast<std::uint32_t*>(base + sizeof(bi)) + static_cast<std::size_t>(h - 1 - y) * w;
        for (UINT x = 0; x < w; ++x) d[x] = s[x] | 0xFF000000u;
      }
      GlobalUnlock(mem);
      if (OpenClipboard(g.wnd)) {
        EmptyClipboard();
        ok = SetClipboardData(CF_DIB, mem) != nullptr;  // (the clipboard owns the memory after this)
        CloseClipboard();
      }
    }
    if (!ok) GlobalFree(mem);
  }
  src.UnlockBits(&bd);
  return ok;
}

void ShotsSelectAll() {
  if (g.shots.empty()) return;
  if (g.sel.AllSelected()) g.sel.Clear();
  else g.sel.SelectAll();
  g.armed = -1;
}

void ShotsToggle() {  // the focused picture in or out of the selection (keyboard X / Insert, pad X)
  const int n = static_cast<int>(g.shots.size());
  const int i = g.focus >= kShot && g.focus < kShot + n ? g.focus - kShot : g.shotCur;
  if (i < 0 || i >= n) return;
  g.sel.Toggle(i);
  g.armed = -1;
}

void ShotsCopy() {
  const std::vector<int> t = ShotTargets();
  if (t.size() != 1) return Toast(T(L"Select a single screenshot for this."));
  Toast(std::wstring(CopyImageToClipboard(g.shots[static_cast<std::size_t>(t[0])]) ? T(L"Copied to the clipboard.") : T(L"Could not copy the picture.")));
}

void ShotsShow() {
  const std::vector<int> t = ShotTargets();
  if (!t.empty()) ShowInFolder(g.shots[static_cast<std::size_t>(t[0])]);
}

void ShotsDelete() {
  const std::vector<int> t = ShotTargets();
  if (t.empty()) return;
  const std::vector<std::wstring> sig = ShotSig(t);
  if (g.armed != kShotDelete || g.armSig != sig) {  // the first press names what goes where; the second does it
    g.armed = kShotDelete;
    g.armSig = sig;
    g.permWarn = false;
    return;
  }
  std::vector<fs::path> files;  // (explicit per-file action: only real images of the screenshots folder, never folders or links)
  for (int i : t) {
    const fs::path& p = g.shots[static_cast<std::size_t>(i)];
    if (hp2shots::IsShotOf(ShotsFolder(), p)) files.push_back(p);
  }
  if (files.size() != t.size()) {
    g.armed = -1;
    g.armSig.clear();
    return Toast(T(L"Only screenshots of this folder can be deleted here. Nothing was removed."));
  }
  const std::wstring what = ShotCount(static_cast<int>(files.size()));
  g.viewerBmp.reset();  // (the viewer holds its file open)
  g.viewerPath.clear();
  DropShotCaches(files);
  const hp2recycle::Result r = hp2recycle::Recycle(ShotsFolder(), files, g.permWarn);
  if (r.status == hp2recycle::Status::NoRecycleBin) {
    g.permWarn = true;  // nothing was deleted: the note now says PERMANENTLY, and one more press is needed
    return Toast(T(L"This drive has no Recycle Bin, so the screenshots would be deleted permanently. Nothing was removed."));
  }
  g.armed = -1;
  g.armSig.clear();
  g.permWarn = false;
  const int viewerWas = g.viewer;
  RefreshLists();
  if (viewerWas >= 0) g.viewer = g.shots.empty() ? -1 : std::min(viewerWas, static_cast<int>(g.shots.size()) - 1);
  if (g.viewer < 0) g.focus = g.shots.empty() ? kShotFolder : kShot + std::min(t.front(), static_cast<int>(g.shots.size()) - 1);
  if (r.status == hp2recycle::Status::Refused) return Toast(T(L"Only screenshots of this folder can be deleted here. Nothing was removed."));
  if (r.status == hp2recycle::Status::Failed) return Toast(F(L"Some screenshots could not be removed ({0} left).", {std::to_wstring(r.failed.size())}));
  Toast(r.permanent ? F(L"{0} deleted permanently.", {what}) : F(L"{0} sent to the Recycle Bin.", {what}));
}

void ShotsRenameStart() {
  const std::vector<int> t = ShotTargets();
  if (t.size() != 1) return Toast(T(L"Select a single screenshot for this."));
  const fs::path& p = g.shots[static_cast<std::size_t>(t[0])];
  if (!hp2shots::IsShotOf(ShotsFolder(), p)) return Toast(T(L"Could not rename it."));
  g.viewerBmp.reset();  // (the viewer holds its file open)
  g.viewerPath.clear();
  DropShotCaches({p});
  g.ren.active = true;
  g.ren.target = p;
  g.ren.text = p.stem().wstring();
  g.ren.error.clear();
  g.ren.since = Clock();
  g.armed = -1;
}

void ShotsRenameCommit() {
  fs::path np;
  DropShotCaches({g.ren.target});  // (a thumbnail decoded meanwhile is dropped again; the file is never held open anyway)
  const hp2shots::RenameResult r = hp2shots::Rename(g.ren.target, g.ren.text, &np);
  using R = hp2shots::RenameResult;
  switch (r) {
    case R::Ok: break;
    case R::Empty: g.ren.error = T(L"Type a name."); return;
    case R::BadChars: g.ren.error = T(L"A name cannot contain \\ / : * ? \" < > | or end with a dot or a space."); return;
    case R::Reserved: g.ren.error = T(L"That name is reserved by Windows."); return;
    case R::TooLong: g.ren.error = T(L"That name is too long."); return;
    case R::Exists: g.ren.error = T(L"A screenshot with that name already exists."); return;
    case R::Unchanged: g.ren.error = T(L"That is already its name."); return;
  }
  g.ren.active = false;
  const bool inViewer = g.viewer >= 0;
  RefreshLists();
  for (std::size_t i = 0; i < g.shots.size(); ++i)
    if (g.shots[i] == np) {
      g.shotCur = static_cast<int>(i);
      if (inViewer) g.viewer = static_cast<int>(i);
      else g.focus = kShot + static_cast<int>(i);
    }
  Toast(F(L"Renamed to {0}.", {np.filename().wstring()}));
}

// The page's keys beyond arrows and Enter: Delete, F2, Ctrl+C / Ctrl+E / Ctrl+A, X or Insert. True when the key was used.
bool ShotsKey(WPARAM w) {
  if (g.wizard || g.prompt || g.drop.id >= 0 || g.ren.active || g.shots.empty()) return false;
  const bool grid = g.page == Page::Screenshots && g.viewer < 0, view = g.viewer >= 0;
  if (!grid && !view) return false;
  const bool ctrl = GetKeyState(VK_CONTROL) < 0;
  switch (w) {
    case VK_DELETE: ShotsDelete(); return true;
    case VK_F2: ShotsRenameStart(); return true;
    case 'C':
      if (!ctrl) return false;
      ShotsCopy();
      return true;
    case 'E':
      if (!ctrl) return false;
      ShotsShow();
      return true;
    case 'A':
      if (!ctrl || !grid) return false;
      ShotsSelectAll();
      return true;
    case 'X': case VK_INSERT:
      if (!grid) return false;
      ShotsToggle();
      return true;
    default: return false;
  }
}

// Restoring moves the card aside: not while the game holds it (game_running.h).
bool RefuseRestoreWhileGameRuns() {
  if (!hp2::GameRunning(g.game)) return false;
  g.armed = -1;
  Toast(L"Close the game before restoring a backup.");
  return true;
}

// The row of kRows a control id stands for on the page shown, or -1. The rows' ids (kSetRow + row) reach into other pages' button ids
// (kSaveBackup .. kSaveDataFolder), so the range alone does not make an id a row.
int SettingRowOf(int id) {
  const int row = id - kSetRow;
  return row >= 0 && row < kRowCount && kRows[row].page == g.page ? row : -1;
}

void Activate(int id) {
  if (id == kHomeStraight) {
    g.cfg.straightToGame = g.cfg.straightToGame ? 0 : 1;
    SaveConfig(g.paths, g.cfg);
    g.dirty = true;
    return;
  }
  if (id >= kRail && id < kRail + static_cast<int>(Page::Count)) return GoPage(static_cast<Page>(id - kRail), false);
  if (id >= kSetGroup && id < kSetGroup + static_cast<int>(hp2groups::kCount)) return ToggleGroup(id - kSetGroup);
  if (const int row = SettingRowOf(id); row >= 0) {
    if (RowLocked(kRows[row].setting)) return Toast(L"Fixed by PlayStation 2 Native Edition - switch to Enhanced on Home to change it");
    return OpenDrop(id);
  }
  if (id >= kSaveRow && id < kSaveRow + 50) {
    if (RefuseRestoreWhileGameRuns()) return;
    if (g.armed != id) {
      g.armed = id;
      return;
    }
    g.armed = -1;
    std::wstring msg;
    RestoreSaves(g.paths, g.backups[static_cast<std::size_t>(id - kSaveRow)].path, msg);
    RefreshLists();
    return Toast(msg);
  }
  if (id >= kShot && id < kShot + 100000) {
    const int i = id - kShot;
    const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    const Widget* w = Find(id);
    const bool box = g.clickX >= 0 && w && g.clickX < w->r.X + 30 && g.clickY < w->r.Y + 30;  // the tick box in the corner
    if (ctrl || shift || box) {  // selecting: Ctrl toggles, Shift extends from the anchor, the tick box toggles
      g.sel.Click(i, ctrl || (box && !shift), shift);
      g.armed = -1;
      return;
    }
    g.viewer = i;
    return;
  }
  if (id >= kWizDrive && id < kWizDrive + 26) {
    const std::size_t i = static_cast<std::size_t>(id - kWizDrive);
    if (i < g.drives.size()) {
      g.discError.clear();
      StartCopy(g.job, g.drives[i].root, g.paths.copiedDisc, g.wnd, kJobDone);
      g.step = Step::Copy;
    }
    return;
  }
  if (id >= kOobeLang && id < kOobeLang + static_cast<int>(i18n::kLangCount)) return OobeSetLanguage(id - kOobeLang);
  if (id >= kOobeCard && id < kOobeCard + oobe::kProfileCount) {  // choosing a card applies it
    g.oobeCard = id - kOobeCard;
    return OobeApplyProfile();
  }
  if (id >= kOobeCtl && id < kOobeCtl + oobe::kControlsPresetCount) {  // choosing a controls card applies it
    OobeApplyControls(static_cast<oobe::ControlsPreset>(id - kOobeCtl));
    g.dirty = true;
    return;
  }
  if (id >= kCtlCell && id < kCtlCell + ctl::kActionCount * 4) {  // wait for a key / button for this binding
    const int a = (id - kCtlCell) / 4, c = (id - kCtlCell) % 4;
    g.capture.action = a;
    g.capture.slot = c % 2;
    g.capture.pad = c >= 2;
    g.capture.since = Clock();
    return;
  }
  switch (id) {
    case kPlay: return Play();
    case kCtlRestoreKeys:
      g.ctl.keyLayout = ctl::kKeyDefault;
      SaveControls();
      return Toast(L"Keyboard back to the default layout (your custom one is kept)");
    case kCtlMenuConfirm:
      g.ctl.modernMenuConfirm ^= 1;
      return SaveControls();
    case kCtlRestorePad:
      g.ctl.padLayout = ctl::kClassic;
      SaveControls();
      return Toast(L"Controller back to the Classic layout (your custom one is kept)");
    case kHomeSettings: return GoPage(Page::Display, false);
    case kHomeFolder: case kSetupFolder: return OpenFolder(g.paths.dir);
    case kHomeLog: case kAboutLog: return OpenFolder(g.paths.data);  // (the logs are in the data folder)
    case kHomeEnhanced: return SetProfile(profiles::Kind::Enhanced);
    case kHomePs2: return SetProfile(profiles::Kind::Ps2);
    case kHomeReport: case kAboutReport: return OpenUrl(kIssuesUrl);
    case kHomeFeedback: case kAboutFeedback: return OpenFeedback();
    case kAboutDiag: return CopyDiagnostics();
    case kFbSystem: case kFbLog: case kFbOpen: case kFbCopy: case kFbClose: return FeedbackActivate(id);
    case kSetReset: {  // only the rows of the page in front (reset_scope.h)
      const bool display = g.page == Page::Display;
      g.set = resetscope::Reset(g.set, display ? resetscope::Page::Display : resetscope::Page::Performance, g.rec, g.screenH);
      ui::Save(g.set);
      IniDirty();
      if (display) {
        g.speedUnits = 0;
        IniPut(L"game", L"speed_units", units::IniName(units::SpeedUnits::Auto), g.ini.c_str());
      }
      return Toast(L"This page's settings are back to their defaults");
    }
    case kSaveBackup: {
      std::wstring msg;
      BackupSaves(g.paths, msg);
      RefreshLists();
      return Toast(msg);
    }
    case kSaveFolder: return OpenFolder(SavesFolder(g.paths));
    case kSaveDataFolder: return OpenFolder(g.paths.data);
    case kSaveExport: {
      std::wstring msg;
      ExportSaves(g.paths, msg);
      RefreshLists();
      return Toast(msg);
    }
    case kSaveImport: {  // a .zip made by Export (or a backup the player has kept elsewhere)
      if (RefuseRestoreWhileGameRuns()) return;
      const fs::path zip = PickBackupZip();
      if (zip.empty()) return;
      std::wstring msg;
      RestoreSaves(g.paths, zip, msg);
      RefreshLists();
      return Toast(msg);
    }
    case kShotFolder: return OpenFolder(g.paths.data / L"screenshots");
    case kShotAll: return ShotsSelectAll();
    case kShotRename: return ShotsRenameStart();
    case kShotCopy: return ShotsCopy();
    case kShotShow: return ShotsShow();
    case kShotDelete: return ShotsDelete();
    case kSetupCheck: StartVerify(g.job, g.cfg.disc, g.wnd, kJobDone); return;
    case kSetupPrepare:
      g.pkg = Pkg::Stale;
      StartPrepare(g.job, g.paths, g.cfg.disc, g.wnd, kJobDone);
      return;
    case kSetupDisc:  // the Disc step: a drive, an .iso or a folder
      g.discError.clear();
      g.drivesAt = -10;
      return StartWizard(Step::Disc);
    case kSetupArt:
      g.brandManual = true;
      StartBranding(g.job, g.paths, g.cfg.disc, g.wnd, kJobDone, true);
      return;
    case kSetupIcon: {
      const int n = SetShortcutIcons(false);
      ApplyWindowIcon();
      return Toast(n ? L"The default icon was put back on your shortcuts" : L"No shortcut needed changes");
    }
    case kSetupShortcut:
      switch (MakeShortcut()) {
        case 1: return Toast(L"Shortcut \"Hot Pursuit 2 PC\" placed on the desktop");
        case 2: return Toast(L"Shortcut \"Hot Pursuit 2 PC\" placed on the desktop; the older \"Hot Pursuit 2 (PC)\" one was left as it is");
        case 3: return Toast(L"The desktop already has a \"Hot Pursuit 2 (PC)\" shortcut to this game: no duplicate was made");
        default: return Toast(L"The shortcut could not be made");
      }
    case kJobCancel: g.job.cancel = true; return;
    case kTexMethod: case kTexGpu: case kTexUsage: case kTexUpscaler: case kTexUpAll: case kTexUpUi: case kTexUpWorld: return OpenDrop(id);
    case kTexActAll: return UpscalerAction(0);
    case kTexActUi: return UpscalerAction(1);
    case kTexActWorld: return UpscalerAction(2);
    case kTexImpAll: return UpscalerImportDownloads(0);
    case kTexImpUi: return UpscalerImportDownloads(1);
    case kTexImpWorld: return UpscalerImportDownloads(2);
    case kTexGhAll: return UpscalerOpenGithub(0);
    case kTexGhUi: return UpscalerOpenGithub(1);
    case kTexGhWorld: return UpscalerOpenGithub(2);
    case kTexMvAll: return UpscalerMigrate(0);
    case kTexMvUi: return UpscalerMigrate(1);
    case kTexMvWorld: return UpscalerMigrate(2);
    case kTexAddModel: return AddUpscaleModel();
    case kTexImportPth: return ImportPth();
    case kTexOmdb: return OpenNomosPage();
    case kPromptOn: case kPromptKeep: return PromptChoose(id == kPromptOn);
    case kUpdNow: case kUpdLater: case kUpdSkip: return UpdateAnswer(id);
    case kOldMove: case kOldKeep: case kOldBring: return OlderAnswer(id);
    case kSetupCaches: return CleanCaches();
    case kStorFolder: return OpenFolder(g.paths.data);
    case kStorRefresh: return StartMeasure();
    case kStorCache:
    case kStorBrand:
    case kStorHd: return StorageDelete(id);
    case kSetupUpdate: return StartUpdateCheck(true);
    case kSetupChannel:  // and a check at once: on Stable with a nightly installed it offers the way back
      g.cfg.updateChannel = g.cfg.updateChannel == 1 ? 0 : 1;
      SaveConfig(g.paths, g.cfg);
      g.dirty = true;
      return StartUpdateCheck(true);
    case kSetupOlder: return OfferOlderVersions(true);
    case kTexFolder: return ChooseEsrganFolder();
    case kTexImport: return ImportEsrgan();
    case kTexPackImport: return ImportTexturePack();
    case kTexGithub: return OpenEsrganGithub();
    case kTexImprove: return Improve();
    case kImproveYes: return DownloadUpscaler();
    case kImproveNo:
      g.improveAsk = false;
      g.focus = -1;
      return;
    case kTexRecycle: return ToggleRecycleImport();
    case kTexGuide:
      g.guide = true;
      g.focusRail = false;
      g.focus = kGuideClose;
      return;
    case kGuideClose:
      g.guide = g.improveAsk = false;
      g.focus = kTexGuide;
      return;
    case kTexOpen: {
      std::error_code ec;
      fs::create_directories(g.paths.textures, ec);
      return OpenFolder(g.paths.textures);
    }
    case kTexGenerate:
      if (g.hd.method == 1 || g.cfg.disc.empty() || HdOriginal()) return;
      return StartGenerate(HdRetryOffered());
    case kTexQuarantine:  // the full Generate (no per-file filter); the notice is cleared once the job started
      if (g.hd.method == 1 || g.cfg.disc.empty() || HdOriginal() || g.job.running) return;
      StartGenerate();
      if (g.job.running) {
        userdata::AtomicWrite(userdata::Root() / quarantinefile::kFileName, "", 0);
        hdRetry.valid = false;
      }
      return;
    case kTexRetry:  // only the textures the quality record marks as weak (no --force)
      if (g.hd.method == 1 || g.cfg.disc.empty() || g.esrgan.empty() || hdRetry.retryable == 0 || g.job.running || HdOriginal()) return;
      return StartGenerate(true);
    case kTexClear: {  // the one deleting button: asks first, then removes only what Generate can make again
      if (g.armed != id) {
        g.armed = id;
        g.permWarn = false;
        return;
      }
      std::wstring message;
      hp2recycle::Status st = hp2recycle::Status::Ok;
      ClearHdTextures(g.paths, message, {}, &st, g.permWarn);
      if (st == hp2recycle::Status::NoRecycleBin) {  // nothing was deleted: warn, and delete for good only after one more press
        g.permWarn = true;
        return Toast(T(L"This drive has no Recycle Bin: the files would be deleted permanently. Press again to confirm."));
      }
      g.armed = -1;
      g.permWarn = false;
      RefreshTextures();
      g.texResult = message;
      g.texBad = false;
      return Toast(message);
    }
    case kAboutProject: return OpenUrl(kRepoUrl);
    case kAboutGuide: return OpenUrl(kGuideUrl);
    case kWizStart:
      g.step = Step::Disc;
      g.drivesAt = -10;
      return;
    case kWizFolder: return ChooseFolder();
    case kWizIso: return ChooseIso();
    case kWizBack:
      g.wizard = false;
      g.discError.clear();
      return GoPage(Page::Setup, false);
    case kWizRetry: StartPrepare(g.job, g.paths, g.cfg.disc, g.wnd, kJobDone); return;
    case kWizPlay:
      g.wizard = false;
      GoPage(Page::Home, false);
      return Play();
    case kWizLauncher:
      g.wizard = false;
      return GoPage(Page::Home, false);
    case kOobe120:
      g.oobe120 = !g.oobe120;
      return OobeApplyProfile();
    case kOobeBack: return OobeBack();
    case kOobeSkip: return OobeSkip();
    case kOobeNext: return OobeNext();
    case kOobeLookYes: return SetPerformance(true);
    case kOobeLookNo: return SetPerformance(false);
    case kOobeSumLang: return OobeGo(oobe::kLanguage);
    case kOobeSumProfile: return OobeGo(oobe::kProfile);
    case kOobeSumLook: return OobeGo(oobe::kLook);
    case kOobeSumCtl: return OobeGo(oobe::kControls);
    case kOobeGlyphXbox: SetCtlStyle(glyphstyle::Style::Xbox); return;
    case kOobeGlyphPs: SetCtlStyle(glyphstyle::Style::PlayStation); return;
    case kOobeStartCard:
      SetStartupCard(!StartupCardOn());
      g.dirty = true;
      return;
    case kOobeHd:
      g.oobeHd = !g.oobeHd;
      g.dirty = true;
      return;
    case kOobePlay:
      g.genAfterGame = g.oobeHd;
      OobeFinish();
      return Play();
    case kOobeLauncher:
      OobeFinish();
      if (g.oobeHd) StartSetupHd();
      return;
    case kHomeSetupAgain:  // Home: run the first-run setup again (the disc steps are skipped when the disc is fine)
      oobe::Restart(g.cfg.oobe);
      SaveConfig(g.paths, g.cfg);
      RefreshDisc();
      return StartOobe(oobe::kLanguage);
    default: return;
  }
}

void Move(int dRow, int dCol) {
  const Widget* cur = Find(g.focus);
  if (!cur) return;
  const bool rail = cur->col < 0;
  const Widget* best = nullptr;
  float bestScore = 1e9f;
  for (const Widget& w : g.widgets) {
    if ((w.col < 0) != rail || w.id == cur->id) continue;
    if (dRow && (w.row - cur->row) * dRow <= 0) continue;
    if (dCol && (w.row != cur->row || (w.col - cur->col) * dCol <= 0)) continue;
    const float score = dRow ? std::abs(static_cast<float>(w.row - cur->row)) * 1000 + std::abs(w.r.X - cur->r.X)
                             : std::abs(static_cast<float>(w.col - cur->col));
    if (score < bestScore) {
      bestScore = score;
      best = &w;
    }
  }
  if (!best) return;
  g.focus = best->id;
  if (rail) GoPage(static_cast<Page>(best->id - kRail), true);
  if (g.page == Page::Screenshots && best->id >= kShot) {  // keep the focused thumbnail on screen (thumbnail rows start at widget row 2)
    const int r = best->row - 2;
    if (r < g.shotScroll) g.shotScroll = r;
    if (r >= g.shotScroll + kShotRows) g.shotScroll = r - kShotRows + 1;
    StartThumbs();
  }
}

// The Controls step's tabs: one to the left / right (LB / RB, Q / E, the arrows); the tab is applied like a click and takes the focus.
void CtlTabMove(int delta) {
  const int cur = static_cast<int>(OobeCtlSel()), next = glyphstyle::TabStep(cur, delta);
  g.dirty = true;
  if (next == cur) return;
  OobeApplyControls(static_cast<oobe::ControlsPreset>(next));
  g.focus = kOobeCtl + next;
}

void Input(In in) {
  g.dirty = true;
  CancelAutoStart();
  if (in == In::PrevTab || in == In::NextTab) {  // tabs: ignored (not queued) under a modal (ADR 0037 A); otherwise the page cycle
    if (g.wizard && g.oobeOn && IsOobeScreen(g.step) && !g.prompt && g.drop.id < 0) {  // the OOBE's steps: LB / Q back, RB / E next
      if (g.step == Step::Controls) return CtlTabMove(in == In::NextTab ? 1 : -1);  // (on Controls they switch the tabs; Back / Next are buttons)
      if (in == In::PrevTab) OobeBack();
      else OobeNext();
      return;
    }
    if (g.wizard || g.prompt || g.ren.active || g.viewer >= 0 || g.drop.id >= 0 || g.capture.action >= 0) return;
    in = in == In::NextTab ? In::NextPage : In::PrevPage;
  }
  if (g.ren.active) {  // the rename box: typing goes through WM_CHAR; B / Esc cancels (a pad cannot type)
    if (in == In::Back) g.ren.active = false;
    return;
  }
  if (g.prompt && g.promptKind == 3) {  // feedback modal: boxes and buttons, Page keys / wheel scroll the preview, Esc / B closes
    const Widget* cur = Find(g.focus);
    switch (in) {
      case In::Up: Move(-1, 0); break;
      case In::Down: Move(1, 0); break;
      case In::Left: Move(0, -1); break;
      case In::Right: Move(0, 1); break;
      case In::PrevPage: g.fbScroll = std::max(0, g.fbScroll - 6); break;
      case In::NextPage: g.fbScroll += 6; break;  // (clamped when drawn)
      case In::Home: g.fbScroll = 0; break;
      case In::End: g.fbScroll = 1 << 20; break;
      case In::Accept:
        if (cur) {
          PressFx(cur->id);
          FeedbackActivate(cur->id);
        }
        break;
      case In::Back: CloseKindPrompt(); break;
      default: break;
    }
    return;
  }
  if (g.prompt && g.promptKind != 0) {  // update / older-versions prompt: stacked buttons, Esc / B is the safe answer (later / keep)
    const Widget* cur = Find(g.focus);
    switch (in) {
      case In::Left: case In::Up: Move(-1, 0); break;
      case In::Right: case In::Down: Move(1, 0); break;
      case In::Accept:
        if (cur) {
          PressFx(cur->id);
          Activate(cur->id);
        }
        break;
      case In::Back: Activate(g.promptKind == 1 ? kUpdLater : kOldKeep); break;
      default: break;
    }
    return;
  }
  if (g.prompt) {  // the first-start prompt takes every input: two buttons side by side, Esc / B keeps the effects
    const Widget* cur = Find(g.focus);
    switch (in) {
      case In::Left: case In::Up: Move(0, -1); break;
      case In::Right: case In::Down: Move(0, 1); break;
      case In::Accept:
        if (cur) {
          PressFx(cur->id);
          PromptChoose(cur->id == kPromptOn);
        }
        break;
      case In::Back: PromptChoose(false); break;
      default: break;
    }
    return;
  }
  if (g.viewer >= 0) {
    const int n = static_cast<int>(g.shots.size());
    g.armed = -1;
    if (in == In::Left) g.viewer = (g.viewer + n - 1) % n;
    else if (in == In::Right) g.viewer = (g.viewer + 1) % n;
    else if (in == In::Back || in == In::Accept) {
      g.focus = kShot + g.viewer;
      g.shotCur = g.viewer;
      g.shotScroll = std::clamp(g.shotScroll, std::max(0, g.viewer / kShotCols - kShotRows + 1), g.viewer / kShotCols);  // (the grid shows it)
      StartThumbs();
      g.viewer = -1;
    }
    return;
  }
  if (g.drop.id >= 0) return DropKey(in);  // an open list takes the keys and buttons
  if (g.improveAsk && in == In::Back) {  // the question closes first: nothing was downloaded
    g.improveAsk = false;
    g.focus = -1;
    return;
  }
  if (g.guide && in == In::Back) {  // the guide closes first; the focus returns to its button
    g.guide = g.improveAsk = false;
    g.focus = kTexGuide;
    return;
  }
  if (in != In::Accept) g.armed = -1;
  if (!g.wizard && (in == In::PrevPage || in == In::NextPage)) {
    const int n = static_cast<int>(Page::Count);
    return GoPage(static_cast<Page>((static_cast<int>(g.page) + (in == In::NextPage ? 1 : n - 1)) % n), g.focusRail);
  }
  if (!g.wizard && in == In::Start) {
    GoPage(Page::Home, false);
    return Play();
  }
  const Widget* cur = Find(g.focus);
  switch (in) {
    case In::Up: return Move(-1, 0);
    case In::Down: return Move(1, 0);
    case In::Left:
    case In::Right: {
      const int d = in == In::Left ? -1 : 1;
      if (g.wizard && g.step == Step::Controls && cur && cur->id >= kOobeCtl && cur->id < kOobeCtl + oobe::kControlsPresetCount)
        return CtlTabMove(d);  // (an arrow on a tab switches it)
      if (cur && cur->option) return ChangeOption(cur->id, d);
      if (cur && cur->col < 0) {
        if (d > 0) {
          g.focusRail = false;
          g.focus = -1;
        }
        return;
      }
      const int before = g.focus;
      Move(0, d);
      if (g.focus == before && d < 0 && !g.wizard) GoPage(g.page, true);
      return;
    }
    case In::Accept:
      if (cur) {
        if (cur->col < 0) {
          g.focusRail = false;
          g.focus = -1;
          return;
        }
        PressFx(cur->id);
        if (cur->option) return OpenDrop(cur->id);
        return Activate(cur->id);
      }
      return;
    case In::Back:
      if (g.wizard) {
        if (g.oobeOn) return OobeBack();  // (the steps with a Back button; Language and the running disc steps stay)
        if (g.step == Step::Disc && g.disc.state == DiscState::Ok) return Activate(kWizBack);
        if (g.step == Step::Disc) g.step = Step::Welcome;
        return;
      }
      if (!g.focusRail && !NewHome()) GoPage(g.page, true);
      else if (g.cfg.layout == 0 && g.page != Page::Home) GoPage(Page::Home, false);  // (New: back from the menu goes home)
      return;
    default: return;
  }
}

void ClickAt(float x, float y, bool click) {
  if (click) CancelAutoStart();
  if (g.ren.active) return;  // (the rename box takes everything)
  if (g.drop.id >= 0) return DropMouse(x, y, click);  // an open list: hover, choose, or close it
  for (const Widget& w : g.widgets) {
    if (!w.r.Contains(x, y)) continue;
    if (w.clip.Width > 0 && !w.clip.Contains(x, y)) continue;  // (scrolled out of its page's viewport)
    vw.mouseFocus = true;
    if (!click) {
      if (g.focus != w.id) {
        g.focus = w.id;
        g.focusRail = w.col < 0;
        g.dirty = true;
      }
      return;
    }
    g.focus = w.id;
    g.focusRail = w.col < 0;
    PressFx(w.id);
    g.clickX = x;
    g.clickY = y;
    if (w.option) OpenDrop(w.id);
    else Activate(w.id);
    g.clickX = g.clickY = -1;
    g.dirty = true;
    return;
  }
}

// XInput, polled with the timer (the first controller).
void PollController() {
  using GetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
  static GetStateFn get = [] {
    HMODULE m = LoadLibraryW(L"xinput1_4.dll");
    if (!m) m = LoadLibraryW(L"xinput9_1_0.dll");
    return m ? reinterpret_cast<GetStateFn>(GetProcAddress(m, "XInputGetState")) : nullptr;
  }();
  static WORD prev = 0;
  static double nextProbe = 0;
  static const WORD kDirBit[4] = {XINPUT_GAMEPAD_DPAD_UP, XINPUT_GAMEPAD_DPAD_DOWN, XINPUT_GAMEPAD_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_RIGHT};
  static navrep::Repeater dirRep[4];  // D-pad / stick up, down, left, right: the same repeat as the F1 menu (nav_repeat.h)
  static navrep::Repeater tabRep[2] = {navrep::Repeater(navrep::kTab), navrep::Repeater(navrep::kTab)};  // LB, RB: one step per press
  static int slot = -1;  // the first connected controller of slots 0-3; looked for about once a second while there is none
  XINPUT_STATE st{};
  bool connected = get && slot >= 0 && get(static_cast<DWORD>(slot), &st) == ERROR_SUCCESS;
  if (!connected) {
    slot = -1;
    if (get && Clock() >= nextProbe) {
      nextProbe = Clock() + 1.0;
      slot = glyphs::ProbePadSlot();
      connected = slot >= 0 && get(static_cast<DWORD>(slot), &st) == ERROR_SUCCESS;
    }
  }
  if (connected != g.controller) {
    g.controller = connected;
    g.dirty = true;
  }
  if (!connected || GetForegroundWindow() != g.wnd) {
    if (g.oobePadMask) {
      g.oobePadMask = 0;
      g.dirty = true;
    }
    prev = 0;
    for (auto& r : dirRep) r.Reset();
    for (auto& r : tabRep) r.Reset();
    return;
  }
  bool anyPress = false;  // any input of the controller, also the ones the launcher has no use for (triggers, sticks, Back)
  {  // waiting for a controller input for a binding: the first new press is it (6 seconds, then it gives up)
    static ctl::PadState before;
    const ctl::PadState now{st.Gamepad.wButtons, st.Gamepad.bLeftTrigger, st.Gamepad.bRightTrigger, st.Gamepad.sThumbLX,
                            st.Gamepad.sThumbLY, st.Gamepad.sThumbRX, st.Gamepad.sThumbRY};
    anyPress = ctl::NewlyPressed(now, before) != ctl::kNone;
    if (g.wizard && g.step == Step::Controls) {  // the first-run test: which inputs are held now lights their labels (no write, no file)
      std::uint32_t mask = 0;
      for (int s = 1; s < ctl::kSourceCount; ++s)
        if (ctl::Pressed(now, s)) mask |= 1u << s;
      if (mask != g.oobePadMask) {
        g.oobePadMask = mask;
        g.dirty = true;
      }
    } else if (g.oobePadMask) {
      g.oobePadMask = 0;
    }
    if (g.capture.action >= 0 && g.capture.pad) {
      const int s = ctl::NewlyPressed(now, before);
      before = now;
      if (s != ctl::kNone) {
        Assign(true, g.capture.action, g.capture.slot, s);
        g.capture.action = -1;
        prev = 0xFFFF;  // the press that was just taken does not also move the focus (the repeaters learn it as held)
        for (int i = 0; i < 4; ++i) dirRep[i].Step(Clock() * 1000.0, (st.Gamepad.wButtons & kDirBit[i]) != 0);
        tabRep[0].Step(Clock() * 1000.0, (st.Gamepad.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0);
        tabRep[1].Step(Clock() * 1000.0, (st.Gamepad.wButtons & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0);
      } else if (Clock() - g.capture.since > 6) {
        g.capture.action = -1;
      }
      g.dirty = true;
      return;
    }
    before = now;
  }
  WORD b = st.Gamepad.wButtons;
  const SHORT lx = st.Gamepad.sThumbLX, ly = st.Gamepad.sThumbLY;
  if (ly > 16000) b |= XINPUT_GAMEPAD_DPAD_UP;
  if (ly < -16000) b |= XINPUT_GAMEPAD_DPAD_DOWN;
  if (lx < -16000) b |= XINPUT_GAMEPAD_DPAD_LEFT;
  if (lx > 16000) b |= XINPUT_GAMEPAD_DPAD_RIGHT;
  const double nowMs = Clock() * 1000.0;
  const WORD fire = static_cast<WORD>(b & ~prev);  // edges: A, B, Start, X, Y
  bool stepDir[4];
  for (int i = 0; i < 4; ++i) stepDir[i] = dirRep[i].Step(nowMs, (b & kDirBit[i]) != 0) != 0;
  const bool stepLB = tabRep[0].Step(nowMs, (b & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0) != 0;
  const bool stepRB = tabRep[1].Step(nowMs, (b & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0) != 0;
  prev = b;
  if (g.autoStartAt > 0 && anyPress) return CancelAutoStart();  // (the press only stops the countdown: A would start the game)
  if (stepDir[0]) Input(In::Up);
  if (stepDir[1]) Input(In::Down);
  if (stepDir[2]) Input(In::Left);
  if (stepDir[3]) Input(In::Right);
  if (fire & XINPUT_GAMEPAD_A) Input(In::Accept);
  if ((fire & XINPUT_GAMEPAD_B) && !(g.wizard && g.step == Step::Controls)) Input(In::Back);  // (on the Controls step B is a button to test; LB / RB go back)
  if (stepLB) Input(In::PrevTab);
  if (stepRB) Input(In::NextTab);
  if (fire & XINPUT_GAMEPAD_START) Input(In::Start);
  if ((fire & XINPUT_GAMEPAD_X) && ShotsKey('X')) g.dirty = true;                // select / unselect the focused screenshot
  if ((fire & XINPUT_GAMEPAD_Y) && !g.wizard && g.page == Page::Screenshots && g.viewer < 0 && !g.ren.active && !g.prompt && g.drop.id < 0) {
    ShotsSelectAll();  // Y: select all / none
    g.dirty = true;
  }
}

// ------------------------------------------------------------------------------------------------------- jobs ----
// Disc artwork (branding.h): once per session, in the background, after the disc is known to be good (the job itself skips the work when
// nothing changed). False: not wanted now (off, no verified disc, another job running, already done this session).
bool StartBrandingQuiet() {
  if (g.brandingTried || !g.cfg.useDiscArt || g.cfg.disc.empty() || g.cfg.verified == 0 || g.job.running) return false;
  g.brandingTried = true;
  g.brandManual = false;
  return StartBranding(g.job, g.paths, g.cfg.disc, g.wnd, kJobDone);
}

// Our own shortcuts (Desktop, Start Menu) get the disc-art icon (hp2.ico) or the exe's own icon back; returns how many were rewritten.
int SetShortcutIcons(bool disc) {
  wchar_t self[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, self, MAX_PATH);
  const std::vector<fs::path> dirs = shortcuts::DefaultFolders();
  const bool notify = !(_wgetenv(L"HP2_SHORTCUT_DIRS") && *_wgetenv(L"HP2_SHORTCUT_DIRS"));
  return disc ? shortcuts::Apply(dirs, self, (branding::Folder(g.paths.data) / branding::IconFile()).wstring(), notify)
              : shortcuts::Restore(dirs, self, notify);
}

void DiscArtToggled() {
  g.dirty = true;
  g.brandingTried = false;
  if (g.cfg.useDiscArt) {
    if (branding::IconAvailable(branding::Folder(g.paths.data))) SetShortcutIcons(true);  // (an extraction in the past: the icon is there already)
    StartBrandingQuiet();
  } else {
    SetShortcutIcons(false);  // off: the shortcuts get the exe's own icon back
  }
  ApplyWindowIcon();
  StartDiscArt();
}

void CancelAutoStart() {
  if (g.autoStartAt == 0) return;
  g.autoStartAt = 0;
  Toast(L"Staying in the launcher.");
}

void JobDone(Job job) {
  IniDirty();
  const std::wstring error = g.job.Error();
  g.dirty = true;
  RefreshDisc();
  switch (job) {
    case Job::CheckPackage:
      g.pkg = g.job.result == 0 ? Pkg::Ok : g.job.result == 5 ? Pkg::Missing : Pkg::Stale;
      if (g.playAfter) {
        g.playAfter = false;
        Play();
      } else {
        StartBrandingQuiet();
        if (g.autoStartAt < 0) {  // (only a prepared game with nothing to ask goes on by itself)
          g.autoStartAt = g.pkg == Pkg::Ok && !g.prompt ? Clock() + 2.0 : 0;
          if (g.autoStartAt > 0) Toast(L"Starting the game... press any key to stay here.");
        }
      }
      return;
    case Job::Copy:
      if (!error.empty()) {
        g.discError = error;
        g.step = Step::Disc;
        return;
      }
      g.cfg.disc = g.paths.copiedDisc.wstring();
      g.cfg.verified = 0;
      SaveConfig(g.paths, g.cfg);
      if (const DiscCheck c = QuickCheck(g.cfg.disc); c.state != DiscState::Ok) {
        g.discError = c.detail;
        g.step = Step::Disc;
        return;
      }
      StartVerify(g.job, g.cfg.disc, g.wnd, kJobDone);
      g.step = Step::Check;
      return;
    case Job::Verify:
      if (!error.empty()) {
        g.cfg.verified = 0;
        SaveConfig(g.paths, g.cfg);
        if (g.wizard) {
          g.discError = error;
          g.step = Step::Disc;
        } else {
          Toast(error);
        }
        return;
      }
      g.cfg.verified = static_cast<std::int64_t>(std::time(nullptr));
      SaveConfig(g.paths, g.cfg);
      g.brandingTried = false;  // (a disc just verified: the artwork is looked at again)
      if (g.wizard) {
        g.step = Step::Prepare;
        StartPrepare(g.job, g.paths, g.cfg.disc, g.wnd, kJobDone);
      } else {
        Toast(L"All files match the original disc");
      }
      if (!g.wizard) StartBrandingQuiet();
      return;
    case Job::HdGenerate:
      RefreshTextures();
      g.texBad = false;
      if (g.playAfterHd) {  // Play was confirmed while it ran: it stopped, the game starts (the generate resumes later)
        g.playAfterHd = false;
        g.texResult = L"Stopped to play. The HD textures already made are kept; Generate HD Textures continues where it stopped.";
        if (g.pkg == Pkg::Ok && !g.game) Launch();
        return;
      }
      if (error.empty()) g.texResult = F(L"Done: {0}", {g.job.Status()});
      else if (g.job.cancel) g.texResult = L"Cancelled. The textures already made are kept; Generate HD Textures continues where it stopped.";
      else g.texResult = error, g.texBad = true;
      return Toast(g.texResult);
    case Job::Branding: {
      const bool manual = g.brandManual;
      g.brandManual = false;
      if (error.empty() && g.cfg.useDiscArt && branding::IconAvailable(branding::Folder(g.paths.data)) &&
          (manual || g.job.result == static_cast<int>(branding::Result::Done)))
        SetShortcutIcons(true);  // (a fresh extraction or Refresh Artwork; a quiet up-to-date pass leaves a restored icon alone)
      ApplyWindowIcon();
      StartDiscArt();  // (the Home page picks the files up)
      if (g.genAfterBrand) {  // the HD textures were due when this started
        g.genAfterBrand = false;
        RefreshTextures();
        diskneed::HdAsk a = HdAskNow();
        a.inSetup = false;  // (asked for, or due outside the setup)
        if (diskneed::DecideHd(a) == diskneed::Hd::Make) StartGenerate();
      }
      if (g.playAfter && !g.job.running) {  // Play was pressed while the artwork was read
        g.playAfter = false;
        Play();
      }
      StartMeasure();
      if (manual) Toast(!error.empty() ? error : g.job.result == static_cast<int>(branding::Result::UpToDate) ? std::wstring(L"The artwork is already up to date") : std::wstring(L"The artwork of your disc is ready"));
      return;
    }
    case Job::EsrganImport:
      RefreshTextures();  // (g.esrgan: the imported build is used from now on)
      g.texBad = !error.empty();
      g.texResult = error.empty() ? g.job.Status() : error;
      return Toast(g.texResult);
    case Job::ModelImport:
      RefreshTextures();  // (g.nomos: the Nomos upscaler becomes usable)
      g.texBad = !error.empty();
      g.texResult = error.empty() ? g.job.Status() : error;
      if (error.empty() && g.nomos && !upscalers::Usable(UpscalerState(upscalers::kX4plus))) g.texResult += T(L" Real-ESRGAN x4plus is also needed to use it.");
      Toast(g.texResult);
      OfferRuntimeCleanup();  // (the temporary Python tools, if a .pth conversion made them: also after a failure or a cancel)
      return;
    case Job::UpscalerInstall:
      RefreshTextures();  // (g.esrgan / g.nomos: the installed upscaler is used from now on)
      hdEst.valid = false;
      g.texBad = !error.empty();
      g.texResult = error.empty() ? g.job.Status() : error;
      if (const bool chain = g.improving; g.improving = false, chain && error.empty() && !g.game) return ImproveGenerate();
      return Toast(g.texResult);
    case Job::TexturePackImport: {
      RefreshTextures();
      g.texBad = !error.empty();
      g.texResult = error.empty() ? g.job.Status() : error;
      if (error.empty() && !g.paths.texup.empty() && StartTextureCache(g.job, g.paths, g.wnd, kJobDone)) {
        g.packImport = true;
        g.focus = kJobCancel;
      }
      return Toast(g.texResult);
    }
    case Job::TextureCache:
      RefreshTextures();
      g.prepBad = false;
      if (error.empty()) g.prepResult = F(L"Done: {0}", {g.job.Status()});
      else if (g.job.cancel) g.prepResult = L"Cancelled. Nothing was changed: the game uses the textures as before.";
      else g.prepResult = error, g.prepBad = true;
      if (const bool imported = g.packImport; g.packImport = false, imported) {  // (the end of a texture pack import: said on this page)
        g.texBad = !error.empty() && !g.job.cancel;
        g.texResult = error.empty() ? std::wstring(T(L"Texture pack imported and prepared."))
                      : g.job.cancel ? std::wstring(T(L"The textures are imported. Preparing them was cancelled: the game reads the files as they are."))
                                     : error;
        if (HdOriginal()) g.texResult += L" " + std::wstring(T(L"HD Scale is set to Original: choose 2x, 4x or 8x to see them."));
        return Toast(g.texResult);
      }
      return Toast(g.prepResult);
    case Job::Prepare:
      if (!error.empty()) {
        g.pkg = Pkg::Stale;
        g.playAfter = false;
        if (!g.wizard) {
          if (g.job.cancel) Toast(error);
          else g.problem = error;
        }
        return;
      }
      g.pkg = Pkg::Ok;
      g.problem.clear();
      g.hd = ReadHdState(g.paths);
      hdEst.valid = false;
      if (g.wizard && g.firstSettings) {  // a new installation: the picture quality this screen can show
        ApplyRecommended();  // (saves the settings)
        g.firstSettings = false;
      }
      {
        // After the disc is prepared the HD textures are made by themselves (ADR 0026), never inside the setup (diskneed::DecideHd);
        // the job can be stopped, and Play asks once before stopping it.
        RefreshTextures();
        const diskneed::Hd hd = diskneed::DecideHd(HdAskNow());
        const bool artwork = !g.playAfter && StartBrandingQuiet();
        if (hd == diskneed::Hd::Make) {
          if (artwork) g.genAfterBrand = true;  // (a few seconds: the textures follow it)
          else StartGenerate();
        } else if (hd == diskneed::Hd::NoSpace) {
          g.texResult = HdNoSpaceText(diskneed::HdBytes(HdScaleSetting()));
          g.texBad = true;
        }
        if (g.wizard) {
          if (g.oobeOn) OobeGo(oobe::NextStep(oobe::kDisc, true));  // the quick profile, effects and summary follow
          else g.step = Step::Ready;
        } else if (g.playAfter) {
          g.playAfter = false;
          Play();
        } else {
          Toast(hd == diskneed::Hd::NoSpace ? g.texResult : std::wstring(L"The game is prepared"));
        }
      }
      return;
    default: return;
  }
}

void GameEnded() {
  DWORD code = 0;
  GetExitCodeProcess(g.game, &code);
  CloseHandle(g.game);
  g.game = nullptr;
  const double played = Clock() - g.gameStarted;
  g.cfg.playedSeconds += static_cast<std::int64_t>(played);
  g.cfg.lastPlayed = static_cast<std::int64_t>(std::time(nullptr));
  ++g.cfg.sessions;
  SaveConfig(g.paths, g.cfg);
  // (a second copy wrote no log: the one there belongs to the copy that is running)
  const std::wstring reason = code == instance::kExitDataInUse ? std::wstring(i18n::T(instance::kDataInUseText)) : GameEndProblem(g.paths);
  g.problem = reason.empty() ? L"" : F(L"The game stopped: {0}", {reason});
  g.set = ui::Load();  // changed in the game with F1
  RefreshLists();
  RefreshTextures();
  if (g.genAfterGame) StartSetupHd();  // (asked for on the setup's last screen before Play Now)
  // Real time / both: the textures the game made while playing (textures\replace\auto) join the prepared cache, quietly.
  if (g.hd.method != 0 && g.pkg == Pkg::Ok && !g.job.running && !g.paths.texup.empty() && g.texCache.sources > 0 && !g.texCache.upToDate &&
      g.cfg.afterGame != 1)
    StartTextureCache(g.job, g.paths, g.wnd, kJobDone);
  if (launchflow::CloseAfterGame(g.cfg.afterGame == 1, !g.problem.empty(), g.prompt, g.updInstalling)) {
    DestroyWindow(g.wnd);
    return;
  }
  const int asked = g.focus;
  GoPage(Page::Home, false);
  if (g.prompt) {  // (a question that opened while the game ran keeps its focus)
    g.focus = asked;
    g.promptFocus = -1;
  }
  ShowWindow(g.wnd, SW_SHOW);
  SetForegroundWindow(g.wnd);
  g.dirty = true;
}

// ----------------------------------------------------------------------------------------------------- window ----
void Resize(int cw, int ch) {
  g.cw = cw;
  g.ch = ch;
  g.scale = std::min(cw / kW, ch / kH);
  g.dirty = true;
}

// Input arrived while the timer idles: run it fast at once (WM_TIMER settles it again when nothing moves).
void WakeTimer() {
  if (g.wnd && sl.timerMs > 16) {
    SetTimer(g.wnd, kTimer, 8, nullptr);
    sl.timerMs = 8;
  }
}

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  static WPARAM stopKey = 0;  // the key that stopped the countdown: held down, its repeats do nothing either
  if (m == WM_KEYUP) stopKey = 0;
  if (m == WM_KEYDOWN && stopKey == w && (l & (1 << 30)) != 0) return 0;
  if (g.autoStartAt != 0 && launchflow::IsPress(m)) {
    const bool only = launchflow::OnlyStops(m, g.autoStartAt);
    CancelAutoStart();
    if (only) {
      stopKey = w;
      WakeTimer();
      return 0;
    }
  }
  switch (m) {
    case WM_NCCALCSIZE:
      if (w) return 0;  // the whole window is client area: the launcher draws its own title bar
      break;
    case WM_NCHITTEST: {
      POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
      ScreenToClient(h, &p);
      const float x = p.x / g.scale, y = p.y / g.scale;
      if (y < kTitleH && x < kW - 92) return HTCAPTION;
      return HTCLIENT;
    }
    case WM_SIZE: Resize(LOWORD(l), HIWORD(l)); return 0;
    case WM_DROPFILES: HandleDrop(reinterpret_cast<HDROP>(w)); return 0;
    case WM_DPICHANGED: {
      const RECT* r = reinterpret_cast<const RECT*>(l);
      SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
      return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(h, &ps);
      const bool uiStale = g.dirty;
      g.dirty = false;  // before drawing: the drawing may ask for another frame (a focus it chose)
      Render(dc, uiStale);
      EndPaint(h, &ps);
      return 0;
    }
    case WM_TIMER: {
      PollController();
      if (g.autoStartAt > 0) {
        if (g.prompt || (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0) CancelAutoStart();
        else if (Clock() >= g.autoStartAt) {
          g.autoStartAt = 0;
          Play();
        }
      }
      if (g.updWaiting && !hp2::GameRunning(g.game)) OnUpdateInstalled(0);
      if (g.wizard && g.step == Step::Disc && Clock() - g.drivesAt > 2.0) {  // the disc appears when it is inserted/mounted
        auto drives = FindDiscDrives();
        g.drivesAt = Clock();
        if (drives.size() != g.drives.size()) g.dirty = true;
        g.drives = std::move(drives);
      }
      if ((g.job.running && g.job.job != Job::CheckPackage) || Clock() - g.toastAt < 3.6) g.dirty = true;
      if (g.drop.closing && Clock() >= g.drop.closeAt) {  // the chosen item has flashed: the list goes
        CloseDrop();
        g.dirty = true;
      }
      static double lastTick = 0;  // the time step of the easing: motion speed does not depend on the timer's rate
      const float dt = anim::Dt(Clock(), lastTick);
      lastTick = Clock();
      const bool scrolling = !anim::Settled(vw.target, vw.scroll);
      if (scrolling) {  // smooth wheel scrolling: ease towards the wanted offset (exponential, 1 - exp(-speed * dt); about 35 % per 15 ms)
        vw.scroll = g.perf ? vw.target : anim::SmoothSnap(vw.scroll, vw.target, 28.0f, dt, 0.5f);
        g.dirty = true;
      }
      if (g.wizard && g.step == Step::Controls && g.ctlSlide.Moving(Clock() * 1000.0 - 40.0)) g.dirty = true;  // (the tabs' slide: frames until it lands)
      if (pt.running) {  // a page transition: a frame per tick; the tick that finds it over still draws the settled page
        g.dirty = true;
        if (!pt.eng.Active(Clock() * 1000.0) && pt.freezeMs < 0) pt.running = false;
      }
      if (SlideStep(Clock())) g.dirty = true;  // (the slideshow appeared or went away: the interface layer changes)
      const bool visible = !IsIconic(h) && IsWindowVisible(h);
      const bool zooming = visible && FxBusy();  // a focus echo or press flash is running: one interface frame per tick until it settles
      if (zooming) g.dirty = true;
      const bool animate = SlidesOn() && visible && !g.game && (Cinematic() || Clock() - sl.fadeStart < kFade + 0.3);
      // anim::TimerMs: ~8 ms (the system rounds to its 15.6 ms tick) while something moves (a focus zoom, scrolling, an open list, a
      // job, a toast); the slow Ken Burns drift alone runs at 33 ms; settled it idles at 100 ms (16 ms with a controller and the
      // window focused, so presses answer at once); hidden at 250 ms. Re-armed only when the rate changes; input wakes it (WakeTimer).
      const bool motion = zooming || scrolling || g.drop.id >= 0 || (g.job.running && g.job.job != Job::CheckPackage) || Clock() - g.toastAt < 3.6 || g.dirty;
      const UINT want = anim::TimerMs(visible, GetForegroundWindow() == h, motion, animate, g.controller);
      if (want != sl.timerMs) {
        SetTimer(h, kTimer, want, nullptr);
        sl.timerMs = want;
      }
      if (animate) InvalidateRect(h, nullptr, FALSE);  // a frame of the slideshow
      else if (g.dirty) InvalidateRect(h, nullptr, FALSE);
      return 0;
    }
    case WM_MOUSEMOVE: {
      WakeTimer();
      POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
      const float x = p.x / g.scale, y = p.y / g.scale;
      const int ht = y < kTitleH ? (x >= kW - 46 ? 2 : x >= kW - 92 ? 1 : 0) : 0;
      if (ht != g.hoverTitle) {
        g.hoverTitle = ht;
        g.dirty = true;
      }
      if (p.x != g.lastMouse.x || p.y != g.lastMouse.y) {
        g.lastMouse = p;
        if (g.viewer < 0) ClickAt(x, y, false);
      }
      TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
      TrackMouseEvent(&t);
      return 0;
    }
    case WM_ACTIVATEAPP:  // back from the game or another window: hp2native.ini may have changed meanwhile
      if (w) {
        IniDirty();
        g.dirty = true;
      }
      break;
    case WM_MOUSELEAVE:
      g.hoverTitle = 0;
      g.dirty = true;
      return 0;
    case WM_LBUTTONDOWN: {
      WakeTimer();
      const float x = GET_X_LPARAM(l) / g.scale, y = GET_Y_LPARAM(l) / g.scale;
      if (y < kTitleH && x >= kW - 92) {
        if (x >= kW - 46) PostMessageW(h, WM_CLOSE, 0, 0);
        else ShowWindow(h, SW_MINIMIZE);
        return 0;
      }
      if (g.viewer >= 0) {
        Input(In::Back);
        return 0;
      }
      ClickAt(x, y, true);
      return 0;
    }
    case WM_MOUSEWHEEL:
      WakeTimer();
      if (g.prompt && g.promptKind == 3) {  // the feedback preview scrolls three rows a notch
        g.fbScroll = std::max(0, g.fbScroll + (GET_WHEEL_DELTA_WPARAM(w) < 0 ? 3 : -3));
        g.dirty = true;
        return 0;
      }
      if (g.drop.id >= 0 && !g.drop.closing) {  // an open list scrolls two rows a notch
        for (int i = 0; i < 2; ++i) g.drop.dd.Input(GET_WHEEL_DELTA_WPARAM(w) < 0 ? ui::DropInput::WheelDown : ui::DropInput::WheelUp);
        g.dirty = true;
        return 0;
      }
      if (!g.wizard && !g.prompt && (IsSettingsPage(g.page) || g.page == Page::Controls || g.page == Page::Setup || (g.page == Page::Textures && !g.guide && !g.improveAsk))) {  // smooth scrolling (the timer eases to the target)
        vw.target = std::clamp(vw.target - static_cast<float>(GET_WHEEL_DELTA_WPARAM(w)) / 120.0f * 54.0f, 0.0f, vw.maxScroll);
        return 0;
      }
      if (!g.wizard && g.page == Page::Screenshots && g.viewer < 0 && !g.ren.active) {
        const int rows = (static_cast<int>(g.shots.size()) + kShotCols - 1) / kShotCols;
        g.shotScroll = std::clamp(g.shotScroll + (GET_WHEEL_DELTA_WPARAM(w) < 0 ? 1 : -1), 0, std::max(0, rows - kShotRows));
        g.dirty = true;
        StartThumbs();
      }
      return 0;
    case WM_CHAR:  // text for the rename box
      if (g.ren.active && w >= 32 && w != 127 && g.ren.text.size() < 130) {
        g.ren.text.push_back(static_cast<wchar_t>(w));
        g.ren.error.clear();
        g.dirty = true;
      }
      return 0;
    case WM_KEYDOWN:
      WakeTimer();
      if (g.ren.active) {  // the rename box: Enter renames, Esc cancels, Backspace / Delete erase
        if (w == VK_ESCAPE) {
          g.ren.active = false;
        } else if (w == VK_RETURN) {
          ShotsRenameCommit();  // (a refused name leaves its reason in g.ren.error)
        } else if (w == VK_BACK || w == VK_DELETE) {
          if (w == VK_DELETE) g.ren.text.clear();
          else if (!g.ren.text.empty()) g.ren.text.pop_back();
          g.ren.error.clear();
        }
        g.dirty = true;
        return 0;
      }
      if (ShotsKey(w)) {
        g.dirty = true;
        return 0;
      }
      if (g.capture.action >= 0 && g.capture.pad && w == VK_ESCAPE) {  // Esc also cancels waiting for a controller input
        g.capture.action = -1;
        g.dirty = true;
        return 0;
      }
      if (g.capture.action >= 0 && !g.capture.pad) {  // waiting for a key for a binding: Esc cancels, Delete clears
        if (w != VK_ESCAPE) Assign(false, g.capture.action, g.capture.slot, w == VK_DELETE ? 0 : static_cast<int>(w & 0xFF));
        g.capture.action = -1;
        g.dirty = true;
        return 0;
      }
      if (w == VK_SHIFT || w == VK_CONTROL) break;
      if (g.wizard && g.step == Step::Controls && g.oobeKey != static_cast<unsigned>(w)) {  // the first-run test: the last key pressed lights its label
        g.oobeKey = static_cast<unsigned>(w);
        g.dirty = true;
      }
      switch (w) {
        case VK_UP: Input(In::Up); break;
        case VK_DOWN: Input(In::Down); break;
        case VK_LEFT: Input(In::Left); break;
        case VK_RIGHT: Input(In::Right); break;
        case VK_RETURN: case VK_SPACE: Input(In::Accept); break;
        case VK_ESCAPE: case VK_BACK: Input(In::Back); break;
        case VK_HOME: Input(In::Home); break;
        case VK_END: Input(In::End); break;
        case VK_PRIOR: Input(In::PrevPage); break;
        case VK_NEXT: case VK_TAB: Input(In::NextPage); break;
        case 'Q': case 'E':  // previous / next tab: no modifier (Ctrl+E stays the Screenshots shortcut), one step per press
          if (!(l & (1 << 30)) && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_SHIFT) >= 0 && GetKeyState(VK_MENU) >= 0)
            Input(w == 'Q' ? In::PrevTab : In::NextTab);
          break;
        default: break;
      }
      return 0;
    case kJobDone: JobDone(static_cast<Job>(w)); return 0;
    case kGameEnded: GameEnded(); return 0;
    case kThumbsReady:
      g.dirty = true;
      if (!g.thumbs.busy && g.thumbs.again.exchange(false)) StartThumbs();  // the grid moved while a pass ran
      if (!discArt.busy && discArt.again.exchange(false)) StartDiscArt();
      return 0;
    case kStorageMeasured: g.dirty = true; return 0;
    case kStorageDeleted: StorageDeleteDone(); return 0;
    case kPthProbed: PthProbeDone(); return 0;
    case kUpdateChecked: OnUpdateChecked(w != 0); return 0;
    case kUpdateInstalled: OnUpdateInstalled(static_cast<int>(w)); return 0;
    case WM_CLOSE:
      g.updCancel = true;
      if (g.job.running && g.job.job != Job::CheckPackage) g.job.cancel = true;
      DestroyWindow(h);
      return 0;
    case WM_DESTROY: JoinPthProbe(); PostQuitMessage(0); return 0;
    default: break;
  }
  return DefWindowProcW(h, m, w, l);
}

HICON MakeIcon(int size) {  // orange chevrons on a steel tile, drawn (no image files in the repository)
  Bitmap b(size, size, PixelFormat32bppARGB);
  Graphics gr(&b);
  gr.SetSmoothingMode(SmoothingModeAntiAlias);
  const float s = static_cast<float>(size) / 32.0f;
  gr.ScaleTransform(s, s);
  LinearGradientBrush bg(PointF(0, 0), PointF(32, 32), Color(st::col::steelHi), Color(st::col::ink));
  GraphicsPath p;
  p.AddArc(0.0f, 0.0f, 10.0f, 10.0f, 180, 90);
  p.AddArc(22.0f, 0.0f, 10.0f, 10.0f, 270, 90);
  p.AddArc(22.0f, 22.0f, 10.0f, 10.0f, 0, 90);
  p.AddArc(0.0f, 22.0f, 10.0f, 10.0f, 90, 90);
  gr.FillPath(&bg, &p);
  Chevrons(gr, 4.6f, 6.0f, 20, st::col::orange, 2, 0.30f);  // big bold emblem filling the tile
  Pen ring(Color(255, 0xFF, 0x9A, 0x2A), 2.4f);              // thick amber border: the silhouette reads on any taskbar colour
  gr.DrawPath(&ring, &p);
  HICON icon = nullptr;
  b.GetHICON(&icon);
  return icon;
}

// The window / taskbar icon: the disc-art icon (hp2.ico) when it exists and is wanted, else the drawn one.
void ApplyWindowIcon() {
  static HICON curBig = nullptr, curSmall = nullptr;
  HICON nb = nullptr, ns = nullptr;
  const fs::path ico = branding::Folder(g.paths.data) / branding::IconFile();
  if (g.cfg.useDiscArt && branding::IconAvailable(branding::Folder(g.paths.data))) {
    nb = static_cast<HICON>(LoadImageW(nullptr, ico.c_str(), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_LOADFROMFILE));
    ns = static_cast<HICON>(LoadImageW(nullptr, ico.c_str(), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_LOADFROMFILE));
  }
  if (!nb || !ns) {  // missing / unreadable: the drawn icon
    if (nb) DestroyIcon(nb);
    if (ns) DestroyIcon(ns);
    nb = appid::Load(GetSystemMetrics(SM_CXICON));  // the embedded icon, then the drawn one
    ns = appid::Load(GetSystemMetrics(SM_CXSMICON));
    if (!nb) nb = MakeIcon(32);
    if (!ns) ns = MakeIcon(16);
  }
  if (g.wnd) {
    SendMessageW(g.wnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(nb));
    SendMessageW(g.wnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(ns));
  }
  if (curBig) DestroyIcon(curBig);
  if (curSmall) DestroyIcon(curSmall);
  curBig = nb;
  curSmall = ns;
}

bool EncoderClsid(const wchar_t* mime, CLSID* out) {
  UINT n = 0, bytes = 0;
  GetImageEncodersSize(&n, &bytes);
  if (!bytes) return false;
  std::vector<std::uint8_t> buf(bytes);
  auto* codecs = reinterpret_cast<ImageCodecInfo*>(buf.data());
  GetImageEncoders(n, bytes, codecs);
  for (UINT i = 0; i < n; ++i)
    if (wcscmp(codecs[i].MimeType, mime) == 0) {
      *out = codecs[i].Clsid;
      return true;
    }
  return false;
}

// The Settings widgets just painted: the Picture rows and the four group headers are there; the rows of the other groups only when
// `allOpen` (a closed group's rows take no hit-test and no focus); nothing overlaps; the collapsed page needs no scrolling.
int CountOverlaps(const wchar_t* theme) {
  int failures = 0;
  for (std::size_t i = 0; i < g.widgets.size(); ++i)
    for (std::size_t j = i + 1; j < g.widgets.size(); ++j) {
      const RectF& a = g.widgets[i].r;
      const RectF& b = g.widgets[j].r;
      if (g.widgets[i].col < 0 || g.widgets[j].col < 0) continue;  // (the page rail)
      if (a.X + 0.5f < b.GetRight() && b.X + 0.5f < a.GetRight() && a.Y + 0.5f < b.GetBottom() && b.Y + 0.5f < a.GetBottom()) {
        fwprintf(stderr, L"theme %ls: controls %d and %d overlap\n", theme, g.widgets[i].id, g.widgets[j].id);
        ++failures;
      }
    }
  return failures;
}

// Setup / Textures with their group closed or open: the header is always there, the hidden controls only when the group is open
// (a closed group's controls take no hit-test and no focus); nothing overlaps; Setup stays inside the panel.
int CheckPageGroup(Page page, bool open, const wchar_t* theme) {
  int failures = 0;
  const bool setup = page == Page::Setup;
  const int header = kSetGroup + (setup ? static_cast<int>(hp2groups::kVersions) : static_cast<int>(hp2groups::kAdvanced));
  const int hidden[] = {setup ? kSetupUpdate : kTexFolder, setup ? kSetupOlder : kTexClear, setup ? kSetupFolder : kTexOpen};
  if (!Find(header)) {
    fwprintf(stderr, L"theme %ls: %ls group header is missing\n", theme, setup ? L"Versions" : L"Advanced");
    ++failures;
  }
  for (int i = 0; i < 3; ++i) {
    const bool want = open || (setup && i == 2);  // (Setup's Open Game Folder stays visible; every Advanced control hides)
    if ((Find(hidden[i]) != nullptr) != want) {
      fwprintf(stderr, L"theme %ls: control %d %ls\n", theme, hidden[i], want ? L"is missing" : L"is there although its group is closed");
      ++failures;
    }
  }
  if (setup) {  // (the Storage group: its header always, its buttons only open)
    if (!Find(kSetGroup + static_cast<int>(hp2groups::kStorage))) {
      fwprintf(stderr, L"theme %ls: Storage group header is missing\n", theme);
      ++failures;
    }
    if ((Find(kStorRefresh) != nullptr) != open) {
      fwprintf(stderr, L"theme %ls: Storage controls %ls\n", theme, open ? L"are missing" : L"are there although the group is closed");
      ++failures;
    }
  }
  if (setup && !open && vw.s <= 1.0f)  // (closed at Interface Scale 100 or less: everything fits the panel, no scrolling)
    for (const Widget& w : g.widgets)
      if (w.col >= 0 && (w.r.X < kPanelX || w.r.GetRight() > kPanelR || w.r.Y < kPanelY || w.r.GetBottom() > kPanelB)) {
        fwprintf(stderr, L"theme %ls: setup control %d sticks out of the panel\n", theme, w.id);
        ++failures;
      }
  return failures + CountOverlaps(theme);
}

// A settings page (Display, Performance, Audio, Launcher) or the Controls page: exactly the rows of kRows that belong to it are there,
// nothing overlaps, and at Interface Scale 100 nothing needs scrolling (Controls scrolls by design).
int CheckSettingsPage(Page page, const wchar_t* theme) {
  int failures = 0;
  for (int r = 0; r < kRowCount; ++r) {
    const bool want = kRows[r].page == page;
    if ((Find(kSetRow + r) != nullptr) != want) {
      fwprintf(stderr, L"theme %ls: settings row %d %ls on page %d\n", theme, r, want ? L"is missing" : L"is there although it belongs to another page", static_cast<int>(page));
      ++failures;
    }
  }
  failures += CountOverlaps(theme);
  if (page != Page::Controls && vw.s <= 1.0f && vw.maxScroll > 0.0f) {
    fwprintf(stderr, L"theme %ls: the settings page %d scrolls (%.0f)\n", theme, static_cast<int>(page), vw.maxScroll);
    ++failures;
  }
  return failures;
}

// Home, Settings (closed, a dropdown open below its row, one open above its row, the Picture Quality list with the resolutions) and the
// first-start prompt, in every theme and in Normal and Reduce animations and effects: pictures plus checks that nothing sticks out of the page.
int DrawThemeShots(const fs::path* outDir, const CLSID& png) {
  struct Variant { const wchar_t* name; int theme, mode; };
  const Variant variants[] = {{L"game", 0, 0}, {L"simple", 1, 0}, {L"system-dark", 2, 2}, {L"system-light", 2, 1}};
  enum { kHome, kSettings, kDropBelow, kDropAbove, kResolution, kPrompt, kSpeed, kHomePs2Shot, kSettingsPs2, kSavesShot, kSettingsOpen, kSettingsOpenEnd, kSetupShot, kSetupOpenShot, kTexShot, kTexOpenShot, kPerfShot, kAudioShot, kControlsShot, kOobeLangShot, kOobeProfileShot, kOobeLookShot, kOobeControlsShot, kOobeControlsTestShot, kOobeSummaryShot, kShotCount };
  const wchar_t* shotNames[kShotCount] = {L"home", L"display", L"dropdown", L"dropdown-low", L"resolution", L"prompt", L"speed-units", L"home-ps2", L"performance-ps2", L"saves", L"launcher", L"launcher-end", L"setup", L"setup-expanded", L"textures", L"textures-expanded", L"performance", L"audio", L"controls", L"oobe-language", L"oobe-profile", L"oobe-look", L"oobe-controls", L"oobe-controls-test", L"oobe-summary"};
  auto rowOf = [](int setting) {
    for (int r = 0; r < kRowCount; ++r)
      if (kRows[r].setting == setting) return r;
    return 0;
  };
  int failures = 0;
  const int theme0 = g.cfg.theme, mode0 = g.cfg.systemMode, perf0 = g.cfg.performance, profile0 = g.cfg.profile;
  const ui::Settings set0 = g.set;
  const int speed0 = g.speedUnits;
  const unsigned groups0 = g.cfg.groupsOpen;
  g.vramBytes = 8ull << 30;
  g.freeDisk = 100ull << 30;
  g.hd = HdState{};
  g.job.running = false;
  g.controller = false;
  g.wizard = false;
  const DiscState disc0 = g.disc.state;
  const double refresh0 = g.refreshHz;
  for (const Variant& v : variants) {
    for (int perf = 0; perf < 2; ++perf) {
      g.cfg.theme = v.theme;
      g.cfg.systemMode = v.mode;
      g.cfg.performance = perf;
      ApplyTheme();
      for (int shot = 0; shot < kShotCount; ++shot) {
        CloseDrop();
        g.prompt = false;
        g.viewer = -1;
        g.guide = g.improveAsk = false;
        const bool ps2 = shot == kHomePs2Shot || shot == kSettingsPs2;
        const bool oobeShot = shot >= kOobeLangShot;  // the first-run flow: a valid disc, a 120 Hz display (the extra box is drawn)
        g.wizard = g.oobeOn = oobeShot;
        g.step = shot == kOobeLangShot ? Step::Language : shot == kOobeProfileShot ? Step::Profile : shot == kOobeLookShot ? Step::Look
                 : shot == kOobeControlsShot || shot == kOobeControlsTestShot ? Step::Controls : Step::Summary;
        g.controller = shot == kOobeControlsTestShot;  // (a controller found, RT + A held and Modern chosen / none found)
        g.oobeCtlChosen = shot == kOobeControlsTestShot;
        g.oobeCtl = static_cast<int>(oobe::ControlsPreset::Modern);
        g.oobePadMask = shot == kOobeControlsTestShot ? (1u << ctl::kRT) | (1u << ctl::kA) : 0u;
        g.oobeKey = shot == kOobeControlsShot ? static_cast<unsigned>('Z') : 0u;
        g.disc.state = oobeShot ? DiscState::Ok : disc0;
        g.refreshHz = oobeShot ? 120.0 : refresh0;
        g.oobeCard = 0;
        g.cfg.profile = ps2 ? 1 : 0;  // (the pictures of the profile that is not the player's: values and the lock, nothing is saved)
        g.set = ps2 ? profiles::Ps2(profiles::Values{set0, 1, 1}).set : set0;
        const bool texShot = shot == kTexShot || shot == kTexOpenShot;
        // the settings shots: the setting they focus decides the page (Display, Performance, Audio, Launcher; Controls has its own)
        const int focusSetting = shot == kDropBelow ? 5 : shot == kDropAbove ? 10 : shot == kResolution ? 1 : shot == kSpeed ? -7 : shot == kSettingsPs2 ? 1 : shot == kSettingsOpen ? 15
                                 : shot == kSettingsOpenEnd ? -15 : shot == kPerfShot ? -3 : shot == kAudioShot ? -10 : shot == kControlsShot ? -14 : 6;
        g.page = shot == kHome || shot == kHomePs2Shot ? Page::Home : shot == kSavesShot ? Page::Saves : shot == kSetupShot || shot == kSetupOpenShot ? Page::Setup : texShot ? Page::Textures : shot == kControlsShot ? Page::Controls : kRows[rowOf(focusSetting)].page;
        g.hd = HdState{};
        g.texCache = texcache::Status{};
        if (texShot) {  // a generated 4x pack, so Clear is offered
          g.hd.extracted = g.hd.generated = true;
          g.hd.scale = 4;
          g.hd.count = 3274;
          g.texCache.exists = g.texCache.valid = g.texCache.upToDate = true;
          g.texCache.bytes = 2400ull << 20;
        }
        g.cfg.groupsOpen = shot == kDropAbove || shot == kSettingsOpen || shot == kSettingsOpenEnd || shot == kSetupOpenShot || shot == kTexOpenShot ? hp2groups::AllOpen() : hp2groups::DefaultMask();  // (the list above a row needs its group open)
        vw.scroll = vw.target = 0;
        g.focusRail = false;
        g.focus = shot == kHome            ? kPlay
                  : shot == kHomePs2Shot   ? kHomePs2
                  : shot == kSavesShot                  ? kSaveExport
                  : shot == kSpeed                      ? kSetRow + rowOf(focusSetting)
                  : shot == kSettingsPs2                ? kSetRow + rowOf(focusSetting)
                  : shot == kSettingsOpenEnd            ? kSetRow + rowOf(focusSetting)
                  : shot == kSetupShot || shot == kSetupOpenShot ? kSetupCheck
                  : texShot                             ? kTexGenerate
                  : shot == kOobeLangShot               ? kOobeLang
                  : shot == kOobeProfileShot            ? kOobeCard
                  : shot == kOobeLookShot               ? kOobeLookNo
                  : shot == kOobeControlsShot || shot == kOobeControlsTestShot ? kOobeCtl
                  : shot == kOobeSummaryShot            ? kOobePlay
                  : kSetRow + rowOf(focusSetting);
        for (int pass = 0; pass < 2; ++pass) {
          if (pass == 1 && ((shot >= kDropBelow && shot <= kResolution) || shot == kSpeed)) OpenDrop(g.focus);
          if (pass == 1 && shot == kPrompt) OpenPrompt();
          if (pass == 1 && (shot == kSettingsOpenEnd || texShot)) vw.scroll = vw.target = vw.maxScroll;  // (the end of the page, after the first pass measured it)
          Bitmap b(g.cw, g.ch, PixelFormat32bppARGB);
          Graphics gr(&b);
          PaintAll(gr);
          if (pass == 1 && outDir) {
            const std::wstring name = std::wstring(L"theme-") + v.name + (perf ? L"-perf-" : L"-normal-") + shotNames[shot] + L".png";
            b.Save((*outDir / name).c_str(), &png);
          }
        }
        if (g.widgets.empty()) {
          fwprintf(stderr, L"theme %ls %ls %ls: no controls\n", v.name, perf ? L"perf" : L"normal", shotNames[shot]);
          ++failures;
        }
        if (shot == kSettings || shot == kSettingsOpen || shot == kPerfShot || shot == kAudioShot || shot == kControlsShot) failures += CheckSettingsPage(g.page, v.name);
        if (shot == kSetupShot || shot == kSetupOpenShot) failures += CheckPageGroup(Page::Setup, shot == kSetupOpenShot, v.name);
        if (texShot) failures += CheckPageGroup(Page::Textures, shot == kTexOpenShot, v.name);
        if (g.drop.id >= 0) {  // the list stays inside the page (below the title strip, above the ticker) and inside the window
          const RectF& l = g.drop.list;
          if (l.X < kPanelX || l.GetRight() > kPanelR || l.Y < kPanelY || l.GetBottom() > kTickerY) {
            fwprintf(stderr, L"theme %ls %ls %ls: the list sticks out (%.0f,%.0f %.0fx%.0f)\n", v.name, perf ? L"perf" : L"normal", shotNames[shot], l.X, l.Y, l.Width, l.Height);
            ++failures;
          }
          const Widget* w = Find(g.drop.id);
          if (w && l.Y < w->r.GetBottom() && l.GetBottom() > w->r.Y) {  // (it must not cover its own row)
            fwprintf(stderr, L"theme %ls %ls %ls: the list covers its row\n", v.name, perf ? L"perf" : L"normal", shotNames[shot]);
            ++failures;
          }
        }
      }
    }
  }
  CloseDrop();
  g.prompt = false;
  g.wizard = g.oobeOn = false;
  g.controller = false;
  g.oobeCtlChosen = false;
  g.oobePadMask = 0;
  g.oobeKey = 0;
  g.disc.state = disc0;
  g.refreshHz = refresh0;
  g.cfg.theme = theme0;
  g.cfg.systemMode = mode0;
  g.cfg.performance = perf0;
  g.cfg.profile = profile0;
  g.set = set0;
  g.speedUnits = speed0;
  g.cfg.groupsOpen = groups0;
  ApplyTheme();
  return failures;
}

// The Home page with the disc artwork, on SYNTHETIC pictures (two generated PNGs in a folder of the test's own: no disc data anywhere):
// without screenshots (dimmed hero + logo) and with them (logo only), in the Game and the System theme; a corrupt hero must only draw nothing.
int DrawArtShots(const fs::path* outDir, const CLSID& png) {
  CLSID enc{};
  if (!EncoderClsid(L"image/png", &enc)) return 1;
  int failures = 0;
  const fs::path dir = g.paths.data / L"art-test" / L"branding";
  std::error_code ec;
  fs::create_directories(dir, ec);
  {
    Bitmap hero(512, 448, PixelFormat32bppARGB);  // a washed-out sky, a hill and a road
    Graphics hg(&hero);
    hg.SetSmoothingMode(SmoothingModeAntiAlias);
    LinearGradientBrush sky(PointF(0, 0), PointF(0, 448), Color(255, 214, 226, 230), Color(255, 150, 170, 150));
    hg.FillRectangle(&sky, 0, 0, 512, 448);
    SolidBrush hill(Color(255, 112, 132, 108));
    hg.FillEllipse(&hill, -80, 250, 700, 400);
    SolidBrush road(Color(255, 190, 190, 184));
    const PointF rp[4] = {{220, 448}, {290, 448}, {270, 300}, {250, 300}};
    hg.FillPolygon(&road, rp, 4);
    Bitmap logo(296, 80, PixelFormat32bppARGB);  // transparent, chrome-looking letters
    Graphics lg(&logo);
    lg.SetSmoothingMode(SmoothingModeAntiAlias);
    lg.SetTextRenderingHint(TextRenderingHintAntiAlias);
    LinearGradientBrush chrome(PointF(0, 8), PointF(0, 72), Color(255, 250, 252, 255), Color(255, 120, 132, 148));
    FontFamily ff(L"Arial");
    Font font(&ff, 40, FontStyleBoldItalic, UnitPixel);
    lg.DrawString(L"HOT PURSUIT 2", -1, &font, PointF(4, 12), &chrome);
    hero.Save((dir / branding::HeroFile()).c_str(), &enc);
    logo.Save((dir / branding::LogoFile()).c_str(), &enc);
    if (FILE* f = _wfopen((dir / branding::ManifestFile()).c_str(), L"wb")) {
      fputs("# synthetic test artwork\n", f);
      fclose(f);
    }
  }
  const auto load = [&] {
    StartDiscArt();
    if (discArt.worker.joinable()) discArt.worker.join();
  };
  discArt.dir = dir;
  g.cfg.useDiscArt = 1;
  load();
  if (!discArt.hero || !discArt.logo) {
    fwprintf(stderr, L"disc artwork: the synthetic pictures were not loaded\n");
    ++failures;
  }
  struct Variant { const wchar_t* name; int theme, mode; };
  const Variant variants[] = {{L"game", 0, 0}, {L"system-dark", 2, 2}};
  const int theme0 = g.cfg.theme, mode0 = g.cfg.systemMode, perf0 = g.cfg.performance;
  const std::vector<fs::path> shots0 = g.shots;
  g.wizard = false;
  g.page = Page::Home;
  g.job.running = false;
  g.cfg.performance = 0;
  for (const Variant& v : variants)
    for (int withShots = 0; withShots < 2; ++withShots) {
      g.cfg.theme = v.theme;
      g.cfg.systemMode = v.mode;
      ApplyTheme();
      g.shots = withShots ? std::vector<fs::path>{fs::path(L"synthetic.png")} : std::vector<fs::path>{};
      g.focusRail = false;
      g.focus = kPlay;
      for (int pass = 0; pass < 2; ++pass) {
        Bitmap b(g.cw, g.ch, PixelFormat32bppARGB);
        Graphics gr(&b);
        PaintAll(gr);
        if (pass == 1 && outDir) b.Save((*outDir / (std::wstring(L"art-home-") + v.name + (withShots ? L"-with-screenshots.png" : L"-no-screenshots.png"))).c_str(), &png);
      }
      if (g.widgets.empty()) {
        fwprintf(stderr, L"disc artwork home %ls: no controls\n", v.name);
        ++failures;
      }
    }
  {  // a corrupt hero and a missing logo: nothing is drawn for them, nothing breaks
    if (FILE* f = _wfopen((dir / branding::HeroFile()).c_str(), L"wb")) {
      fputs("not a png", f);
      fclose(f);
    }
    fs::remove(dir / branding::LogoFile(), ec);
    load();  // (Available() is now false: the held pictures are dropped)
    g.shots.clear();
    Bitmap b(g.cw, g.ch, PixelFormat32bppARGB);
    Graphics gr(&b);
    PaintAll(gr);
    if (discArt.hero || discArt.logo) {
      fwprintf(stderr, L"disc artwork: a missing logo should drop the set\n");
      ++failures;
    }
    if (FILE* f = _wfopen((dir / branding::LogoFile()).c_str(), L"wb")) {  // present but not a picture
      fputs("garbage", f);
      fclose(f);
    }
    load();
    PaintAll(gr);
    if (discArt.hero || discArt.logo) {
      fwprintf(stderr, L"disc artwork: corrupt files were taken as pictures\n");
      ++failures;
    }
  }
  discArt.dir.clear();
  {
    std::lock_guard l(discArt.m);
    discArt.hero.reset();
    discArt.logo.reset();
  }
  fs::remove_all(g.paths.data / L"art-test", ec);
  g.shots = shots0;
  g.cfg.theme = theme0;
  g.cfg.systemMode = mode0;
  g.cfg.performance = perf0;
  ApplyTheme();
  return failures;
}

// --screenshot: one mid-transition picture per style (Home -> Settings, held at 50 % of the style's time) as launcher-transition-<style>.png.
int DrawTransitionShots(const fs::path* outDir, const CLSID& png) {
  if (!outDir) return 0;
  const bool disabled0 = pt.disabled;
  const int style0 = g.cfg.pageTransition, perf0 = g.cfg.performance;
  const Page page0 = g.page;
  g.wizard = false;
  g.oobeOn = false;
  g.prompt = false;
  g.viewer = -1;
  g.guide = g.improveAsk = false;
  g.cfg.performance = 0;
  ApplyTheme();
  pt.disabled = false;
  for (int i = 0; i < pagetrans::kStyleCount - 1; ++i) {  // (Off has nothing to show)
    g.cfg.pageTransition = i;
    g.page = Page::Home;
    g.focusRail = true;
    g.focus = kRail;
    PtBegin(Page::Home, Page::Display);
    g.page = Page::Display;
    pt.freezeMs = pagetrans::TotalMs(static_cast<pagetrans::Style>(i)) * 0.5;
    Bitmap b(g.cw, g.ch, PixelFormat32bppARGB);
    Graphics gr(&b);
    PaintAll(gr);
    const char* id = pagetrans::Id(static_cast<pagetrans::Style>(i));
    b.Save((*outDir / (L"launcher-transition-" + std::wstring(id, id + std::strlen(id)) + L".png")).c_str(), &png);
    pt.freezeMs = -1;
    pt.eng.Cancel();
    pt.running = false;
  }
  pt.disabled = disabled0;
  g.cfg.pageTransition = style0;
  g.cfg.performance = perf0;
  ApplyTheme();
  g.page = page0;
  return 0;
}

// The clip audit's hardware: every string that depends on the PC (the "Recommended:" lines above all) is drawn for PCs made up here, never
// for the one that runs the test, so a machine without Direct3D 11 (a CI runner) and a player's PC are checked alike.
struct AuditPc {
  const wchar_t* name;  // for the failure message
  const wchar_t* card;  // "" : no name short enough to show
  int screenW, screenH, featureLevel;
  unsigned cores;
  int ramGiB, vramMb;
};
constexpr const wchar_t* kAuditCard = L"AMD Radeon RX 7900 XTX";  // as long as a shown name gets (gpuadapter::ShortName: 18)
const AuditPc kAuditBase = {L"baseline", kAuditCard, 1920, 1080, 110, 8, 16, 8192};
const AuditPc kAuditPcs[] = {
    {L"no Direct3D 11", L"", 1920, 1080, 101, 8, 16, 8192},        {L"no Direct3D 11, named card", kAuditCard, 1920, 1080, 101, 8, 16, 8192},
    {L"integrated graphics", L"", 1920, 1080, 110, 8, 16, 128},     {L"integrated graphics, named card", kAuditCard, 1920, 1080, 110, 8, 16, 512},
    {L"1.5 GB card", L"", 2560, 1440, 110, 8, 16, 1536},            {L"1.5 GB card, named", kAuditCard, 2560, 1440, 110, 8, 16, 1536},
    {L"3 GB card", L"", 3840, 2160, 110, 8, 16, 3072},              {L"3 GB card, named", kAuditCard, 3840, 2160, 110, 8, 16, 3072},
    {L"one core", kAuditCard, 1920, 1080, 110, 1, 16, 8192},        {L"two cores", kAuditCard, 1920, 1080, 110, 2, 16, 8192},
    {L"four cores", kAuditCard, 2560, 1440, 110, 4, 16, 8192},      {L"six cores", kAuditCard, 3840, 2160, 110, 6, 16, 8192},
    {L"2 GB of memory", kAuditCard, 1920, 1080, 110, 8, 2, 8192},   {L"4 GB of memory", kAuditCard, 1920, 1080, 110, 8, 4, 8192},
    {L"6 GB of memory", kAuditCard, 2560, 1440, 110, 8, 6, 8192},   {L"720p screen", kAuditCard, 1280, 720, 110, 8, 16, 8192},
    {L"1440p screen", kAuditCard, 2560, 1440, 110, 8, 16, 8192},    {L"4K screen", kAuditCard, 3840, 2160, 110, 8, 16, 8192},
    {L"8K screen", kAuditCard, 7680, 4320, 110, 64, 128, 24576},
};
void UseAuditPc(const AuditPc& pc) {
  g.screenW = pc.screenW;
  g.screenH = pc.screenH;
  g.gpuName = pc.card;
  g.vramBytes = static_cast<std::uint64_t>(pc.vramMb) << 20;
  g.vramShared = 8ull << 30;
  g.profile = hw::HwProfile{};
  g.profile.vramDedicated = g.vramBytes;
  g.profile.integrated = g.vramBytes < hw::kGiB;
  g.profile.featureLevel = pc.featureLevel;
  g.profile.physicalCores = pc.cores;
  g.profile.ramBytes = static_cast<std::uint64_t>(pc.ramGiB) << 30;
  g.logicalCpus = 64;  // (two digits: the widest "Uses {0} CPU threads" of a desktop PC)
  UpdateRecommendation();
}

// --selftest / --screenshot: every screen drawn off-screen at the logical size (scale 1) or 1.5.
// `only` (the clip audit's hardware pass): just these screens, without the theme, art, transition and overlay pictures.
int DrawScreens(const fs::path* outDir, const std::vector<std::wstring>* only = nullptr) {
  if (_wgetenv(L"HP2_LAUNCHER_ENGLISH")) i18n::Set(0);  // (pictures for the docs, whatever language this PC is set to)
  else if (const wchar_t* lg = _wgetenv(L"HP2_LAUNCHER_LANG"); lg && *lg) i18n::Set(_wtoi(lg));  // 0 EN, 1 ES, 2 PT-BR, 3 FR, 4 DE, 5 IT (layout checks)
  if (const wchar_t* tu = _wgetenv(L"HP2_LAUNCHER_TEXUSAGE"); tu && *tu) g.cfg.hdGenUsage = std::clamp(_wtoi(tu), 0, hw::kGenUsageCount - 1);  // 0 Maximum .. 5 Background (the HD Textures page's Hardware Usage; layout checks)
  struct Screen { const wchar_t* name; bool wizard; Step step; Page page; int tex = 0; int vramGiB = 8; int pad = -1; int lowEnd = 0; int oobe = 0; };  // oobe: 1 the first-run flow (a valid disc), 2 the same on a 120 Hz display  // lowEnd: 1 a two-core PC with 4 GB and an integrated GPU, 2 a PC whose GPU gives Direct3D 10.1  // pad: 1 / 0 draws the legend of a controller / the keyboard (-1: HP2_LAUNCHER_PAD or the keyboard)  // tex: 1 ready, 2 running with Real-ESRGAN
  const Screen screens[] = {
      {L"home-classic", false, Step::Welcome, Page::Home}, {L"home-problem", false, Step::Welcome, Page::Home}, {L"home-classic-problem", false, Step::Welcome, Page::Home}, {L"home-problem-backup", false, Step::Welcome, Page::Home}, {L"home-classic-problem-backup", false, Step::Welcome, Page::Home}, {L"home-prepare", false, Step::Welcome, Page::Home},
      {L"home", false, Step::Welcome, Page::Home},          {L"display", false, Step::Welcome, Page::Display}, {L"performance", false, Step::Welcome, Page::Performance}, {L"audio", false, Step::Welcome, Page::Audio}, {L"launcher", false, Step::Welcome, Page::Launcher}, {L"controls", false, Step::Welcome, Page::Controls},
      {L"saves", false, Step::Welcome, Page::Saves},        {L"screenshots", false, Step::Welcome, Page::Screenshots},
      {L"screenshots-selected", false, Step::Welcome, Page::Screenshots}, {L"screenshots-delete-armed", false, Step::Welcome, Page::Screenshots},
      {L"screenshots-viewer", false, Step::Welcome, Page::Screenshots}, {L"screenshots-rename", false, Step::Welcome, Page::Screenshots},
      {L"setup", false, Step::Welcome, Page::Setup}, {L"setup-storage", false, Step::Welcome, Page::Setup}, {L"about", false, Step::Welcome, Page::About},
      {L"performance-lowvram", false, Step::Welcome, Page::Performance, 0, 4},
      {L"performance-lowend", false, Step::Welcome, Page::Performance, 0, 8, -1, 1},
      {L"performance-oldgpu", false, Step::Welcome, Page::Performance, 0, 8, -1, 2},
      {L"textures", false, Step::Welcome, Page::Textures},  // (nothing generated yet)
      {L"textures-disc", false, Step::Welcome, Page::Textures, 1},         // from your disc, generated and prepared
      {L"textures-generating", false, Step::Welcome, Page::Textures, 2},   // Generate HD Textures running (with Real-ESRGAN)
      {L"textures-realtime", false, Step::Welcome, Page::Textures, 3},     // real time method
      {L"textures-both", false, Step::Welcome, Page::Textures, 4},         // both, generated at 4x while the setting says 8x
      {L"textures-clear-armed", false, Step::Welcome, Page::Textures, 5},  // the Clear button waiting for its second press
      {L"textures-guide", false, Step::Welcome, Page::Textures, 6},        // the Real-ESRGAN guide open
      {L"textures-memory", false, Step::Welcome, Page::Textures, 1, 8},  // (the Video Memory row focused)
      {L"textures-memory-lowvram", false, Step::Welcome, Page::Textures, 1, 2},  // (8x and 4 GB greyed out)
      {L"textures-retry", false, Step::Welcome, Page::Textures, 12},       // made with the built-in filter, Real-ESRGAN added since
      {L"textures-improve-ask", false, Step::Welcome, Page::Textures, 13},  // the question before the download (from Improve textures)
      {L"textures-improve-ask-slot", false, Step::Welcome, Page::Textures, 14},  // (from the upscaler card's Download button)
      {L"textures-improve-downloading", false, Step::Welcome, Page::Textures, 15},
      {L"textures-improve-failed", false, Step::Welcome, Page::Textures, 16},  // a failed download, the button still there
      {L"textures-oldpack", false, Step::Welcome, Page::Textures, 17},     // a pack with Real-ESRGAN from before the 4x logos: the button and why
      // the upscaler manager (ADR 0037), Advanced group open: 7 Custom (UI + World), 8 All, 9 UI only, 10 World only, 11 Off; the last with the tool present
      {L"textures-upscaler-custom", false, Step::Welcome, Page::Textures, 7},  {L"textures-upscaler-all", false, Step::Welcome, Page::Textures, 8},
      {L"textures-upscaler-ui", false, Step::Welcome, Page::Textures, 9},      {L"textures-upscaler-world", false, Step::Welcome, Page::Textures, 10},
      {L"textures-upscaler-off", false, Step::Welcome, Page::Textures, 11},
#ifdef HP2_NIGHTLY
      {L"textures-import", false, Step::Welcome, Page::Textures, 1},  // (the developer-tool button, focused so that it is in view)
#endif
      {L"wizard-welcome", true, Step::Welcome, Page::Home}, {L"wizard-disc", true, Step::Disc, Page::Home},
      {L"wizard-copy", true, Step::Copy, Page::Home},       {L"wizard-prepare", true, Step::Prepare, Page::Home},
      {L"wizard-ready", true, Step::Ready, Page::Home},
      {L"home-pad", false, Step::Welcome, Page::Home, 0, 8, 1}, {L"controls-pad", false, Step::Welcome, Page::Controls, 0, 8, 1},
      {L"wizard-welcome-pad", true, Step::Welcome, Page::Home, 0, 8, 1},
      {L"home-nodisc", false, Step::Welcome, Page::Home}, {L"setup-nodisc", false, Step::Welcome, Page::Setup},
      {L"prompt-older-saves", false, Step::Welcome, Page::Home},
      {L"setup-versions", false, Step::Welcome, Page::Setup}, {L"setup-versions-nightly", false, Step::Welcome, Page::Setup},
      {L"prompt-update", false, Step::Welcome, Page::Home}, {L"prompt-stable", false, Step::Welcome, Page::Home},
      {L"home-oldgpu", false, Step::Welcome, Page::Home, 0, 8, -1, 2},
      // the first-run experience (OOBE part 2): language, quick profile (normal / 120 Hz display / a weak PC), effects, summary, the disc screens' Back / Skip
      {L"oobe-language", true, Step::Language, Page::Home, 0, 8, -1, 0, 1}, {L"oobe-profile", true, Step::Profile, Page::Home, 0, 8, -1, 0, 1},
      {L"oobe-profile-120", true, Step::Profile, Page::Home, 0, 8, -1, 0, 2}, {L"oobe-profile-lowend", true, Step::Profile, Page::Home, 0, 8, -1, 1, 1},
      {L"oobe-look", true, Step::Look, Page::Home, 0, 8, -1, 0, 1},       {L"oobe-summary", true, Step::Summary, Page::Home, 0, 8, -1, 0, 1},
      {L"oobe-summary-hd", true, Step::Summary, Page::Home, 0, 8, -1, 0, 1}, {L"oobe-summary-nospace", true, Step::Summary, Page::Home, 0, 8, -1, 0, 1},
      // the Controls step (part 3): no controller found, a controller found, a controller with RT + A held (Modern chosen), a key held (keyboard)
      {L"oobe-controls", true, Step::Controls, Page::Home, 0, 8, 0, 0, 1}, {L"oobe-controls-pad", true, Step::Controls, Page::Home, 0, 8, 1, 0, 1},
      {L"oobe-controls-test", true, Step::Controls, Page::Home, 0, 8, 1, 0, 1}, {L"oobe-controls-keytest", true, Step::Controls, Page::Home, 0, 8, 0, 0, 1}, {L"oobe-controls-ps", true, Step::Controls, Page::Home, 0, 8, 1, 0, 1},
      {L"oobe-summary-pad", true, Step::Summary, Page::Home, 0, 8, 1, 0, 1}, {L"oobe-disc", true, Step::Disc, Page::Home, 0, 8, -1, 0, 1},
      {L"oobe-copy", true, Step::Copy, Page::Home, 0, 8, -1, 0, 1},        {L"oobe-prepare", true, Step::Prepare, Page::Home, 0, 8, -1, 0, 1},
  };
  const char* padEnv = std::getenv("HP2_LAUNCHER_PAD");
  const bool defaultPad = padEnv && std::atoi(padEnv) != 0;
  CLSID png{};
  if (outDir && !EncoderClsid(L"image/png", &png)) return 1;
  int failures = 0;
  const Pkg pkg0 = g.pkg;
  const DiscState foundDisc = g.disc.state;
  g.disc.state = DiscState::Ok;  // (the pictures show a chosen disc; the "-nodisc" ones none)
  fx.still = true;  // (the pictures show no echo or flash, not a random moment of them)
  for (const Screen& s : screens) {
    if (only && std::find(only->begin(), only->end(), s.name) == only->end()) continue;
    g.pkg = pkg0;
    const int layout0 = g.cfg.layout;
    const std::wstring problem0 = g.problem;
    {
      const std::wstring nm = s.name;
      if (nm.rfind(L"home-classic", 0) == 0) g.cfg.layout = 1;
      if (nm.find(L"-problem") != std::wstring::npos) g.problem = i18n::F(L"The game stopped: {0}", {L"the graphics driver stopped responding"});
      if (nm.find(L"-problem-backup") != std::wstring::npos)
        g.problem = i18n::F(L"Your saves could not be backed up: {0}",
                            {ProblemText(L"A copy does not match its original: BASLUS-20362HP2\\BASLUS-20362HP2")});
      if (nm == L"home-prepare") g.pkg = Pkg::Stale;
    }
    ApplyTheme();
    fx.still = true;
    g.controller = s.pad >= 0 ? s.pad != 0 : defaultPad;
    g.wizard = s.wizard;
    g.step = s.step;
    g.page = s.page;
    g.oobeOn = s.oobe != 0;
    g.refreshHz = s.oobe == 2 ? 120.0 : 60.0;
    g.oobeCard = 0;
    g.oobe120 = s.oobe == 2;  // (the 120 Hz picture shows the box ticked)
    {  // the Controls step's test pictures: Modern chosen with RT + A held / the Z key held
      const std::wstring nm = s.name;
      g.oobeCtlChosen = nm == L"oobe-controls-test";
      g.oobeCtl = static_cast<int>(oobe::ControlsPreset::Modern);
      g.oobePadMask = nm == L"oobe-controls-test" ? (1u << ctl::kRT) | (1u << ctl::kA) : nm == L"oobe-controls-ps" ? (1u << ctl::kA) | (1u << ctl::kLB) : 0u;
      g.ctl.glyphStyle = nm == L"oobe-controls-ps" ? 1 : 0;  // (PlayStation labels: Cross, Circle, Square, Triangle; Options / Create)
      ctl::SetGlyphStyle(g.ctl.glyphStyle);
      g.ctlSlide.Reset();  // (every picture shows its tab settled, not mid-slide)
      g.oobeKey = nm == L"oobe-controls-keytest" ? static_cast<unsigned>('Z') : 0u;
    }
    const DiscState disc0 = g.disc.state;
    if (s.oobe) g.disc.state = DiscState::Ok;  // (the first-run flow runs with a disc: the summary lists it)
    const std::wstring cfgDisc0 = g.cfg.disc;
    const fs::path texup0 = g.paths.texup;
    const std::uint64_t hdFree0 = g.hdFree;
    const std::wstring screenName = s.name;
    if (screenName == L"prompt-older-saves") {  // the older-versions question, with the offer to bring the saves
      g.older.assign(1, versions::Installed{L"HotPursuit2PC-v0.4.2-win64", "0.4.2", 3ull << 30, true});
      g.prompt = true;
      g.promptKind = 2;
    }
    if (screenName == L"home-nodisc" || screenName == L"setup-nodisc") g.disc.state = DiscState::Missing;
    const std::wstring detail0 = g.disc.detail;
    const int channel0 = g.cfg.updateChannel;
    if (screenName == L"setup-versions-nightly") g.cfg.updateChannel = 1;
    if (screenName == L"prompt-update" || screenName == L"prompt-stable") {
      g.rel.tag = "v0.6.2-nightly.10";
      g.relDowngrade = screenName == L"prompt-stable";
      g.prompt = true;
      g.promptKind = 1;
    }
    if (screenName == L"setup-nodisc")  // (a long refusal of the disc: the clip audit checks it is shown whole)
      g.disc.detail = i18n::F(L"{0} is not as on the North American disc (SLUS-20362): another release, or an incomplete or damaged copy.", {L"NFSHP2/IRX243/LGDEV.IRX"});
    if (screenName == L"oobe-summary-hd" || screenName == L"oobe-summary-nospace") {  // the HD textures question / no room for them
      g.cfg.disc = L"D:\\disc";
      g.paths.texup = L"hp2-texup.exe";
      g.hdFree = screenName == L"oobe-summary-hd" ? 100 * diskneed::kGB : 1 * diskneed::kGB;
      g.oobeHd = true;
    }
    g.focusRail = false;
    g.focus = -1;
    g.viewer = -1;
    g.job.running = s.step == Step::Copy || s.step == Step::Prepare;  // a job in progress, for the picture
    g.job.job = s.step == Step::Copy ? Job::Copy : Job::Prepare;
    g.job.fraction = 0.42;
    g.job.total = DiscBytes();
    g.job.bytes = static_cast<std::uint64_t>(static_cast<double>(DiscBytes()) * 0.42);
    g.job.started = Clock() - 20;
    g.job.SetStatus(s.step == Step::Copy ? L"" : L"Compiling the game's code for your processor");
    if (IsSettingsPage(s.page)) g.focus = kSetRow + FirstRowOf(s.page);
    if (std::wstring(s.name).rfind(L"textures-memory", 0) == 0) g.focus = kTexVram;
#ifdef HP2_NIGHTLY
    if (std::wstring(s.name) == L"textures-import") g.focus = kTexPackImport;
#endif
    g.freeDisk = 100ull << 30;  // (the 8x HD scale's disk gate open, whatever this PC has)
    g.vramBytes = static_cast<std::uint64_t>(s.vramGiB) << 30;  // (both states of the 16x choice)
    const hw::HwProfile savedProfile = g.profile;
    const hw::Recommendation savedRec = g.rec;
    const int savedRecommended = g.recommended;
    const unsigned savedGroups = g.cfg.groupsOpen;
    if (std::wstring(s.name) == L"setup-storage") g.cfg.groupsOpen |= 1u << hp2groups::kStorage;  // (the Storage group of Setup open)
    if (screenName.rfind(L"setup-versions", 0) == 0) g.cfg.groupsOpen |= 1u << hp2groups::kVersions;
    const int savedTarget = g.cfg.upscaleTarget;
    const std::string savedUp[3] = {g.cfg.upscalerAll, g.cfg.upscalerUi, g.cfg.upscalerWorld};
    if (s.tex == 12 || s.tex == 17) g.cfg.upscaleTarget = 1;  // (All: the offer needs a run that uses the tool)
    if (s.tex >= 7 && s.tex <= 11) {  // the upscaler manager: the Advanced group open, the target of the screen, the two slots on different upscalers
      g.cfg.groupsOpen |= 1u << hp2groups::kAdvanced;
      g.cfg.upscaleTarget = s.tex == 7 ? 4 : s.tex == 8 ? 1 : s.tex == 9 ? 2 : s.tex == 10 ? 3 : 0;
      g.cfg.upscalerAll = upscalers::kX4plus;
      g.cfg.upscalerUi = upscalers::kX4plus;
      g.cfg.upscalerWorld = upscalers::kNomos;
    }
    if (s.lowEnd) {  // the recommendation for another PC
      g.profile = hw::HwProfile{};
      g.profile.vramDedicated = s.lowEnd == 1 ? 128ull << 20 : 1ull << 30;
      g.profile.integrated = s.lowEnd == 1;
      g.profile.featureLevel = s.lowEnd == 1 ? 110 : 101;
      g.profile.physicalCores = s.lowEnd == 1 ? 2 : 8;
      g.profile.ramBytes = s.lowEnd == 1 ? (4ull << 30) - (200ull << 20) : 16ull << 30;
      UpdateRecommendation();
    }
    const int savedRes = g.set.resolution;
    if (s.vramGiB < 6 && s.page == Page::Performance) {  // a small card with 16x already in the ini: shown as is, the quality row focused
      g.set.resolution = kExtreme;
      for (int r = 0; r < kRowCount; ++r)
        if (kRows[r].setting == 1) g.focus = kSetRow + r;
    }
    // the HD Textures page's states (no files are read): 1 generated and prepared from the disc, 2 generating, 3 real time,
    // 4 both (generated at 4x), 5 the Clear button asked for its confirmation
    g.hd = HdState{};
    g.hd.method = s.tex == 3 ? 1 : s.tex == 4 ? 2 : 0;
    g.hd.extracted = s.tex == 1 || s.tex == 4 || s.tex == 5 || s.tex == 12 || s.tex == 17;
    g.hd.generated = g.hd.extracted;
    g.hd.scale = g.hd.generated ? 4 : 0;
    g.hd.count = g.hd.generated ? 3274 : 0;
    g.esrgan = s.tex == 2 || s.tex == 12 || s.tex == 17 ? fs::path(L"realesrgan-ncnn-vulkan.exe") : fs::path();
    hdRetry = {};
    if (s.tex == 17) {  // (no record is read: five logos of another class than today's)
      hdRetry.valid = hdRetry.hasRecord = true;
      hdRetry.total = 3274;
      hdRetry.oldLogos = 5;
    }
    if (s.tex == 12) {  // (no record is read: the counts of a pack made before the upscaler was added)
      hdRetry.valid = hdRetry.hasRecord = true;
      hdRetry.retryable = hdRetry.builtinMade = 2870;
      hdRetry.total = 3274;
    }
    g.texResult.clear();
    g.prepResult.clear();
    g.armed = s.tex == 5 ? kTexClear : -1;
    g.guide = s.tex == 6;
    g.improveAsk = s.tex == 13 || s.tex == 14;
    g.improveChain = s.tex == 13;
    if (g.improveAsk) g.focus = kImproveNo;
    if (s.tex == 15) g.focus = kJobCancel;
    if (s.tex == 16) {
      g.paths.texup = L"hp2-texup.exe";  // (the button is live: it offers the retry)
      g.cfg.disc = L"D:\\disc";
      g.texResult = F(L"Download failed: {0}. Check your internet connection and try again.", {L"12007"});
      g.texBad = true;
    }
    if (s.tex == 17) {  // (the button is live, as with a chosen disc)
      g.paths.texup = L"hp2-texup.exe";
      g.cfg.disc = L"D:\\disc";
    }
    g.texCache = texcache::Status{};
    if (g.hd.generated) {
      g.pkg = Pkg::Ok;
      g.texCache.exists = g.texCache.valid = g.texCache.upToDate = true;
      g.texCache.sources = g.texCache.entries = g.texCache.current = 3274;
      g.texCache.bytes = 2400ull << 20;
      g.texCache.byScale[2] = g.texCache.entries;  // (a 4x pack)
    }
    if (s.tex == 15) {
      g.job.running = true;
      g.job.job = Job::UpscalerInstall;
      g.job.fraction = 0.3;
      g.job.total = 45474481;
      g.job.bytes = 20000000;
      g.job.SetStatus(F(L"Downloading {0}...", {L"Real-ESRGAN x4plus"}));
    }
    if (s.tex == 2) {
      g.job.running = true;
      g.job.job = Job::HdGenerate;
      g.job.fraction = 0.4;
      g.job.SetStatus(F(L"Making HD textures: {0} of {1}", {L"1310", L"3274"}));
    }
    {  // the Screenshots page's states (they show something only when the data folder has screenshots)
      const std::wstring nm = s.name;
      g.ren.active = false;
      g.sel.Resize(static_cast<int>(g.shots.size()));
      g.sel.Clear();
      if (nm.rfind(L"screenshots-", 0) == 0 && g.shots.size() > 3) {
        g.sel.Click(1, false, false);
        g.sel.Click(3, false, true);
        g.sel.Click(7 < static_cast<int>(g.shots.size()) ? 7 : 0, true, false);
        g.shotCur = 1;
        if (nm == L"screenshots-delete-armed") {
          g.armed = kShotDelete;
          g.armSig = ShotSig(ShotTargets());
        } else if (nm == L"screenshots-viewer") {
          g.viewer = 2;
        } else if (nm == L"screenshots-rename") {
          g.ren.active = true;
          g.ren.target = g.shots[1];
          g.ren.text = L"My best chase";
          g.ren.error = T(L"A screenshot with that name already exists.");
        }
      }
    }
    for (int pass = 0; pass < 2; ++pass) {  // the second pass draws the focus chosen by the first
      Bitmap b(g.cw, g.ch, PixelFormat32bppARGB);
      Graphics gr(&b);
      PaintAll(gr);
#ifdef HP2_NIGHTLY
      if (pass == 0 && std::wstring(s.name) == L"textures-import")  // (below the fold: scrolled into view)
        if (const Widget* w = Find(kTexPackImport)) vw.scroll = vw.target = std::clamp(vw.scroll + w->r.Y - (vw.vp.Y + 40), 0.0f, vw.maxScroll);
#endif
      if (pass == 1 && outDir) b.Save((*outDir / (std::wstring(L"launcher-") + s.name + L".png")).c_str(), &png);
    }
    if (screenName == L"saves")  // the Memory Card page's buttons must act as themselves, not open a settings list
      for (int id = kSaveBackup; id <= kSaveDataFolder; ++id)
        if (SettingRowOf(id) >= 0) {
          fwprintf(stderr, L"saves page: button %d is taken as a settings row\n", id);
          ++failures;
        }
    hdRetry = {};
    g.texBad = false;
    g.job.total = 0;
    g.guide = g.improveAsk = false;
    g.oobeOn = false;
    g.oobe120 = false;
    g.oobeCtlChosen = false;
    g.oobePadMask = 0;
    g.oobeKey = 0;
    g.cfg.updateChannel = channel0;
    if (screenName == L"prompt-update" || screenName == L"prompt-stable") {
      g.rel = {};
      g.relDowngrade = false;
      g.prompt = false;
      g.promptKind = 0;
    }
    if (screenName == L"prompt-older-saves") {
      g.older.clear();
      g.prompt = false;
      g.promptKind = 0;
    }
    g.disc.state = disc0;
    g.disc.detail = detail0;
    g.cfg.disc = cfgDisc0;
    g.paths.texup = texup0;
    g.hdFree = hdFree0;
    g.oobeHd = false;
    g.set.resolution = savedRes;
    g.profile = savedProfile;
    g.rec = savedRec;
    g.recommended = savedRecommended;
    g.cfg.groupsOpen = savedGroups;
    g.cfg.upscaleTarget = savedTarget;
    g.cfg.upscalerAll = savedUp[0];
    g.cfg.upscalerUi = savedUp[1];
    g.cfg.upscalerWorld = savedUp[2];
    g.cfg.layout = layout0;
    g.problem = problem0;
    if (g.widgets.empty()) {
      fwprintf(stderr, L"screen %ls has no controls\n", s.name);
      ++failures;
    }
  }
  if (only) {
    g.job.running = false;
    g.controller = false;
    g.disc.state = foundDisc;
    return failures ? 1 : 0;
  }
  failures += DrawThemeShots(outDir, png);
  failures += DrawArtShots(outDir, png);
  failures += DrawTransitionShots(outDir, png);
  for (int r = 0; r < kRowCount; ++r)  // every row's setting index still names its ini key (the settings list grows over time)
    if (kRows[r].setting >= 0 && std::wstring(ui::Setting(kRows[r].setting).key) != kRows[r].key) {
      fwprintf(stderr, L"settings row %d expects key %ls, found %ls\n", r, kRows[r].key, ui::Setting(kRows[r].setting).key);
      ++failures;
    }
  g.job.running = false;
  g.controller = false;
  for (int pad = 0; pad < 2; ++pad) {  // the in-game settings overlay, with the keyboard legend and with the controller legend
    ui::SetLegendDevice(pad);
    ui::Toggle();
    std::vector<std::uint32_t> px;
    if (!ui::Render(g.set, 1280, 720, px)) {
      fwprintf(stderr, L"the settings overlay did not draw\n");
      ++failures;
    } else if (outDir) {
      Bitmap b(1280, 720, 1280 * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(px.data()));
      b.Save((*outDir / (pad ? L"overlay-pad.png" : L"overlay-keyboard.png")).c_str(), &png);
    }
    ui::Toggle();
  }
  ui::SetLegendDevice(-1);
  g.disc.state = foundDisc;
  if (outDir)
    if (FILE* f = _wfopen((*outDir / L"launcher-fonts.txt").c_str(), L"w, ccs=UTF-8")) {  // which fonts this PC provided
      fwprintf(f, L"%ls\n", hp2style::FamilyNames().c_str());
      fclose(f);
    }
  return failures ? 1 : 0;
}

void ReleaseGdiplusObjects() {  // the launcher's own pictures, before the process ends
  if (g.thumbs.worker.joinable()) g.thumbs.worker.join();
  if (g.stor.worker.joinable()) g.stor.worker.join();
  if (g.stor.delWorker.joinable()) g.stor.delWorker.join();
  StopSlides();
  if (discArt.worker.joinable()) discArt.worker.join();
  {
    std::lock_guard l(discArt.m);
    discArt.hero.reset();
    discArt.logo.reset();
  }
  g.bg.reset();
  g.viewerBmp.reset();
  {
    std::lock_guard l(g.thumbs.m);
    g.thumbs.ready.clear();
    g.thumbs.hero.reset();
  }
}

// --hdgen-test <disc folder> <textures folder> [--scale N] [--force] [--esrgan <folder>] [--cancel-after-ms N | --cancel-at-progress N]: Generate HD Textures
// job (the same StartHdGenerate the button runs, its ticker and Cancel) without a window; prints the outcome, exit 0 done,
// 1 failed, 3 cancelled. Manual test hook.
// --texcache-test <textures folder> [--cancel-after-ms N | --cancel-at-progress N]: the same for Prepare Textures (ADR 0024).
int TexpackTest(int argc, wchar_t** argv, bool cache) {
  const Paths paths = FindPaths();
  fs::path esrgan;
  long long afterMs = -1, atProgress = -1;
  unsigned scale = 2;  // (the test hook's default: quick)
  bool force = false;
  for (int i = cache ? 3 : 4; i < argc; ++i) {
    const std::wstring a = argv[i];
    if (a == L"--esrgan" && i + 1 < argc) {
      Config c;
      c.esrganFolder = argv[++i];
      esrgan = FindRealesrgan(Paths{}, c);
      if (esrgan.empty()) { std::wprintf(L"Real-ESRGAN not found in that folder\n"); return 2; }
    } else if (a == L"--cancel-after-ms" && i + 1 < argc) afterMs = _wtoi64(argv[++i]);
    else if (a == L"--cancel-at-progress" && i + 1 < argc) atProgress = _wtoi64(argv[++i]);
    else if (a == L"--scale" && i + 1 < argc) scale = static_cast<unsigned>(_wtoi(argv[++i]));
    else if (a == L"--force") force = true;
  }
  Progress pr;
  if (cache ? !StartTextureCache(pr, paths, nullptr, 0, argv[2]) : !StartHdGenerate(pr, paths, argv[2], esrgan, scale, force, nullptr, 0, argv[3])) return 2;
  const double t0 = Clock();
  bool cancelled = false;
  while (pr.running) {
    if (!cancelled && ((afterMs >= 0 && (Clock() - t0) * 1000 >= afterMs) || (atProgress >= 0 && static_cast<long long>(pr.bytes.load()) >= atProgress))) {
      std::wprintf(L"cancel at progress %llu of %llu, %.1f s\n", pr.bytes.load(), pr.total.load(), Clock() - t0);
      pr.cancel = true;
      cancelled = true;
    }
    Sleep(20);
  }
  JoinWorker();
  const std::wstring err = pr.Error();
  std::wprintf(L"state: %ls | status: %ls | error: %ls | progress %llu of %llu\n", pr.cancel ? L"cancelled" : err.empty() ? L"done" : L"failed",
               pr.Status().c_str(), err.c_str(), pr.bytes.load(), pr.total.load());
  return pr.cancel ? 3 : err.empty() ? 0 : 1;
}

// --iso-test <image> <folder>: the "Select an .iso file" copy without a window (validates, then extracts to <folder>).
int IsoTest(wchar_t** argv) {
  Progress pr;
  if (!StartCopyIso(pr, argv[2], argv[3], nullptr, 0)) return 2;
  while (pr.running) Sleep(20);
  JoinWorker();
  const std::wstring err = pr.Error();
  std::wprintf(L"state: %ls | error: %ls | progress %llu of %llu\n", err.empty() ? L"done" : L"failed", err.c_str(), pr.bytes.load(), pr.total.load());
  return err.empty() ? 0 : 1;
}

// --prepare-test <disc folder>: Prepare without a window, into the program's own folders (HP2_LAUNCHER_DIR redirects the data root).
int PrepareTest(wchar_t** argv) {
  Progress pr;
  const Paths p = FindPaths();
  if (!StartPrepare(pr, p, argv[2], nullptr, 0)) return 2;
  while (pr.running) Sleep(20);
  JoinWorker();
  const std::wstring err = pr.Error();
  std::error_code ec;
  std::wprintf(L"state: %ls | error: %ls | letters: %ls\n", err.empty() ? L"done" : L"failed", err.c_str(), fs::exists(p.data / L"cache" / L"letters.bin", ec) ? L"yes" : L"no");
  return err.empty() ? 0 : 1;
}

// --branding-test <disc folder> [--force]: the disc artwork job without a window, into <data root>randing (HP2_LAUNCHER_DIR redirects the root).
int BrandingTest(int argc, wchar_t** argv) {
  Progress pr;
  const bool force = argc >= 4 && std::wstring(argv[3]) == L"--force";
  if (!StartBranding(pr, FindPaths(), argv[2], nullptr, 0, force)) return 2;
  while (pr.running) Sleep(20);
  JoinWorker();
  const std::wstring err = pr.Error();
  std::wprintf(L"state: %ls | result %d | error: %ls\n", err.empty() ? L"done" : L"failed", pr.result, err.c_str());
  return err.empty() ? 0 : 1;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
  appid::SetProcessId(appid::kLauncher);  // taskbar grouping / pinned shortcut match (installer/hp2.iss)
  // The player's data root (userdata.h): HP2_LAUNCHER_DIR (tests, pictures) makes its folder the root unless HP2_DATA_DIR says another.
  if (const wchar_t* d = _wgetenv(L"HP2_LAUNCHER_DIR"); d && *d && !(_wgetenv(L"HP2_DATA_DIR") && *_wgetenv(L"HP2_DATA_DIR"))) _wputenv_s(L"HP2_DATA_DIR", d);
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  const bool selftest = argc >= 2 && std::wstring(argv[1]) == L"--selftest";
  const bool screenshot = argc >= 3 && std::wstring(argv[1]) == L"--screenshot";
  pt.disabled = selftest || screenshot;  // (page transitions off: every picture and clip check shows the settled page)
  if ((selftest || screenshot) && !(_wgetenv(L"HP2_SHORTCUT_DIRS") && *_wgetenv(L"HP2_SHORTCUT_DIRS")))
    _wputenv_s(L"HP2_SHORTCUT_DIRS", (userdata::Root() / L"no-shortcuts").c_str());  // (a test run never touches the real Desktop / Start Menu)
  if (argc >= 4 && std::wstring(argv[1]) == L"--hdgen-test") return TexpackTest(argc, argv, false);
  if (argc >= 3 && std::wstring(argv[1]) == L"--hdclear-test") {
    std::wstring message;
    const bool ok = ClearHdTextures(FindPaths(), message, argv[2]);
    std::wprintf(L"%ls\n", message.c_str());
    return ok ? 0 : 1;
  }
  if (argc >= 3 && std::wstring(argv[1]) == L"--texcache-test") return TexpackTest(argc, argv, true);
  if (argc >= 4 && std::wstring(argv[1]) == L"--iso-test") return IsoTest(argv);
  if (argc >= 3 && std::wstring(argv[1]) == L"--prepare-test") return PrepareTest(argv);
  if (argc >= 3 && std::wstring(argv[1]) == L"--branding-test") return BrandingTest(argc, argv);
  HANDLE single = nullptr;
  if (!selftest && !screenshot) {  // one launcher at a time: a second start brings the first to the front
    single = CreateMutexW(nullptr, TRUE, kWindowClass);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
      if (HWND other = FindWindowW(kWindowClass, nullptr)) {
        ShowWindow(other, SW_SHOW);
        SetForegroundWindow(other);
      }
      return 0;
    }
  }
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  hp2style::Startup();
  hp2style::launcherFonts = true;  // Segoe UI Variable body / rows, Bahnschrift headers + Play; nothing below 16 px (F1)
  hp2style::minTextSize = 16.0f;

  g.paths = FindPaths();
  {  // an installed build copies the old folder's saves into the data root once (the game does the same; whoever starts first)
    std::string migration;
    userdata::MigrateFirstRun(migration);
  }
  g.cfg = LoadConfig(g.paths);
  if (!selftest && !screenshot) BackupAtVersionChange();
  g.env = ui::ReadEnv();  // light / dark and the accent as Windows says now (System UI, Auto)
  ApplyTheme();
  {
    std::error_code ec;
    g.firstSettings = !fs::exists(userdata::IniPath(), ec);
  }
  g.set = ui::Load();
  {
    g.ini = userdata::IniPath().wstring();  // the file the game and its F1 menu use (in the data root)
    g.ctl = ctl::Load(g.ini);
    ReadSpeedUnits();
    EnforceProfile();  // PlayStation 2 Native Edition: what the in-game menu changed is put back
  }

  WNDCLASSEXW wc{sizeof wc};
  wc.lpfnWndProc = WndProc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = appid::Load(GetSystemMetrics(SM_CXICON));  // embedded resource; the drawn icon is the fallback
  wc.hIconSm = appid::Load(GetSystemMetrics(SM_CXSMICON));
  if (!wc.hIcon) wc.hIcon = MakeIcon(32);
  if (!wc.hIconSm) wc.hIconSm = MakeIcon(16);
  wc.lpszClassName = kWindowClass;
  RegisterClassExW(&wc);
  // Logical 1280x720 at the monitor's scale, kept inside the work area.
  const UINT dpi = GetDpiForSystem();
  float scale = static_cast<float>(dpi) / 96.0f;
  RECT work{};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  scale = std::min({scale, (work.right - work.left) * 0.92f / kW, (work.bottom - work.top) * 0.92f / kH});
  const int ww = static_cast<int>(kW * scale), wh = static_cast<int>(kH * scale);
  g.wnd = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, L"Hot Pursuit 2 - HotPursuit2PC", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                          work.left + ((work.right - work.left) - ww) / 2, work.top + ((work.bottom - work.top) - wh) / 2, ww, wh,
                          nullptr, nullptr, inst, nullptr);
  if (!g.wnd) return 1;
  ApplyWindowIcon();
  if (!selftest) StartDiscArt();  // (--screenshot draws with the data root's artwork when it has some; the self-test never does)
  if (!selftest && !screenshot) {  // drops from Explorer; allowed through UIPI when elevated (best effort)
    ChangeWindowMessageFilterEx(g.wnd, WM_DROPFILES, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(g.wnd, 0x0049 /* WM_COPYGLOBALDATA */, MSGFLT_ALLOW, nullptr);
    DragAcceptFiles(g.wnd, TRUE);
  }
  const MARGINS margins{0, 0, 0, 1};  // the system's shadow around a window without a frame
  DwmExtendFrameIntoClientArea(g.wnd, &margins);
  const int round = 2;                // DWMWCP_ROUND (Windows 11)
  DwmSetWindowAttribute(g.wnd, 33, &round, sizeof round);
  const BOOL darkMode = TRUE;
  DwmSetWindowAttribute(g.wnd, 20, &darkMode, sizeof darkMode);  // DWMWA_USE_IMMERSIVE_DARK_MODE
  SetWindowPos(g.wnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
  RECT rc{};
  GetClientRect(g.wnd, &rc);
  Resize(rc.right, rc.bottom);
  ReadScreen();
  ReadVideoMemory();

  if (selftest || screenshot) {
    const float shotScale = screenshot && argc >= 4 ? std::clamp(static_cast<float>(_wtof(argv[3])), 1.0f, 3.0f) : 1.5f;
    g.cw = static_cast<int>(kW * (screenshot ? shotScale : 1.0f));
    g.ch = static_cast<int>(kH * (screenshot ? shotScale : 1.0f));
    g.scale = screenshot ? shotScale : 1.0f;
    RefreshLists();
    if (g.thumbs.worker.joinable()) g.thumbs.worker.join();
    if (discArt.worker.joinable()) discArt.worker.join();
    StartMeasure();  // (the Setup page's Storage group drawn with its numbers)
    if (g.stor.worker.joinable()) g.stor.worker.join();
    g.drives = FindDiscDrives();
    g.pkg = Pkg::Ok;
    RefreshDisc();
    const fs::path out = screenshot ? fs::path(argv[2]) : fs::path();
    int r = 0;
    if (selftest && argc >= 3 && std::wstring(argv[2]) == L"--clip-audit") {  // every screen, theme and mode, in every language at every Interface Scale
      // (optional argv[3]: one language index, so ctest can run the six in parallel); fails on any text that would be cut ("..." or overflow)
      const int only = argc >= 4 ? _wtoi(argv[3]) : -1;
      std::set<std::wstring> seen;
      // Hermetic: a long remembered image path (never saved; the audit does not write the config) so the wizard's "Last image" label is covered
      g.cfg.iso = L"D:\\Very Long Folder Name For Game Backups\\Console Disc Images\\Racing Games Collection\\Original Retail Dumps\\Need for Speed - Hot Pursuit 2 (USA).iso";
      g.drives = {{L"E:\\", L"NFSHP2_DISC_BACKUP", true}, {L"F:\\", L"", false}};  // (not this PC's drives)
      // The screens whose text depends on the PC: "performance" has the preset row focused, "performance-lowvram" the quality row.
      const std::vector<std::wstring> hardwareScreens = {L"home", L"home-classic", L"home-problem", L"performance",  L"performance-lowvram", L"textures-generating", L"textures-memory",
                                                         L"oobe-profile", L"oobe-summary", L"setup"};
      for (int lang = 0; lang < i18n::kLangCount; ++lang) {
        if (only >= 0 && lang != only) continue;
        for (int step = 0; step < uiscale::kStepCount; ++step) {
          if (uiscale::kSteps[step] != 75 && uiscale::kSteps[step] != 100 && uiscale::kSteps[step] != 125 && uiscale::kSteps[step] != 150) continue;
          i18n::Set(lang);
          g.cfg.uiScale = uiscale::kSteps[step];
          const auto audit = [&](const AuditPc& pc, const std::vector<std::wstring>* screens) {
            UseAuditPc(pc);
            hp2style::ClipAuditEnable(true);
            DrawScreens(nullptr, screens);  // (its own layout checks are the plain self-test's; here only the clip hits count)
            for (const std::wstring& h : hp2style::ClipAuditHits())
              if (seen.insert(h).second) {
                fwprintf(stderr, L"clipped (lang %d, scale %d%%, %ls): %ls\n", lang, uiscale::kSteps[step], pc.name, h.c_str());
                r = 1;
              }
            hp2style::ClipAuditEnable(false);
          };
          audit(kAuditBase, nullptr);
          for (const AuditPc& pc : kAuditPcs) audit(pc, &hardwareScreens);
        }
      }
    } else {
      r = DrawScreens(screenshot ? &out : nullptr);
    }
    DestroyWindow(g.wnd);
    ReleaseGdiplusObjects();
    return r;
  }

  // Where to start: setup when there is no usable disc yet, else the home screen.
  if (QuickCheck(g.cfg.disc).state != DiscState::Ok) {
    if (QuickCheck(g.paths.copiedDisc).state == DiscState::Ok) {
      g.cfg.disc = g.paths.copiedDisc.wstring();
      SaveConfig(g.paths, g.cfg);
    }
  }
  RefreshDisc();
  // The first-run experience: an existing install (a prepared disc, or the old first-start question answered) is migrated silently;
  // otherwise it starts with the language (Windows' / the installer's / the saved one), or continues where it was left.
  if (oobe::MigrateExisting(g.cfg.oobe, g.disc.state == DiscState::Ok, g.cfg.performance)) SaveConfig(g.paths, g.cfg);
  const bool oobeDue = oobe::NeedsOobe(g.cfg.oobe, g.disc.state == DiscState::Ok, g.cfg.performance);
  if (oobeDue) {
    const int lang = oobe::ResolveLanguage(IniInt(L"graphics", L"language", -1), g.cfg.oobe.languageSeed, i18n::Detect());
    g.set.language = std::clamp(lang, 0, i18n::kLangCount - 1);
    i18n::Set(g.set.language);
  }
  if (argc >= 3 && std::wstring(argv[1]) == L"--setup-from") {
    StartWizard(Step::Copy);
    g.oobeOn = oobeDue;
    StartCopy(g.job, argv[2], g.paths.copiedDisc, g.wnd, kJobDone);
  } else if (oobeDue) {
    StartOobe(oobe::ResumeTarget(g.cfg.oobe, g.disc.state == DiscState::Ok));
    if (g.disc.state == DiscState::Ok) CheckPackage();
  } else if (g.disc.state == DiscState::Ok) {
    GoPage(Page::Home, false);
    RefreshLists();
    if (g.cfg.straightToGame && argc < 2 && (GetAsyncKeyState(VK_SHIFT) & 0x8000) == 0) g.autoStartAt = -1;  // (waits for the check)
    CheckPackage();
  } else {
    StartWizard(Step::Welcome);
  }
  if (g.cfg.performance < 0 && !g.oobeOn) OpenPrompt();  // the first start: Reduce animations and effects is asked once (the OOBE asks it itself)
  CheckVersionChange();                     // a different version than the last run: older ones are offered for archiving
  const wchar_t* noCheck = _wgetenv(L"HP2_NO_UPDATE_CHECK");
  if (g.cfg.checkUpdates && !g.wizard && !(noCheck && *noCheck == L'1')) StartUpdateCheck(false);
  ShowWindow(g.wnd, show);
  UpdateWindow(g.wnd);
  SetTimer(g.wnd, kTimer, 33, nullptr);

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0)) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  g.job.cancel = true;
  JoinWorker();
  JoinUpdateWorker();
  ReleaseGdiplusObjects();
  if (single) CloseHandle(single);
  CoUninitialize();
  return 0;
}
