// The launcher's work behind the screens (ADR 0016): where things are, the user's disc (find, copy, check), preparing
// the game (hp2recomp package), starting it, the memory card's backups and the screenshots. No drawing here.
#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "hd_eta.h"
#include "oobe_profile.h"
#include "profile.h"
#include "pth_runtime.h"
#include "recycle.h"
#include "upscaler_install.h"
#include "upscaler_registry.h"

namespace launcher {
namespace fs = std::filesystem;

// ---- places ----
struct Paths {
  fs::path data;       // the player's data root (userdata.h): launcher.ini, hp2native.ini, saves, screenshots, textures, logs; the executable's folder when portable
  fs::path dir;        // the launcher's own folder (the program files; the game's files are next to it)
  fs::path game;       // nfshp2.exe
  fs::path recomp;     // hp2recomp.exe (empty: not found)
  fs::path package;    // hp2code.dll
  fs::path texup;      // hp2-texup.exe (empty: not found)
  fs::path textures;   // <data root>\textures (HP2_TEX_DIR when set): dump\ is written by the game, replace\ by hp2-texup
  fs::path copiedDisc; // <data root>\disc: where a disc copied by the launcher goes
};
Paths FindPaths();

// ---- launcher.ini (next to the launcher) ----
struct Config {
  std::wstring disc;            // folder with the contents of the user's disc
  std::wstring iso;             // the last disc image (.iso) the user chose (read directly, never mounted; may be empty)
  std::int64_t verified = 0;    // time the whole disc was checked against the manifest (0 never)
  int afterGame = 0;            // 0 show the launcher again, 1 close it
  int classicBackground = 0;    // 0 slideshow of the screenshots behind the launcher (default), 1 the plain blueprint grid
  int layout = 0;               // [launcher] layout: 0 new (the first screen with every page, default), 1 classic (the menu at the left)
  int straightToGame = 0;       // [launcher] straight_to_game: 1 the game starts when the launcher opens (Shift or any press stays)
  int theme = 0;               // [launcher] theme: 0 game (Game UI Inspired, default), 1 simple (Simple Game UI), 2 system (System UI)
  int systemMode = 0;           // [launcher] system_mode: 0 auto (what Windows says, read at launcher start), 1 light, 2 dark
  int profile = 0;              // [launcher] profile: 0 enhanced (the player's own settings), 1 ps2 (PlayStation 2 Native Edition)
  int performance = -1;         // [launcher] performance: 1 on, 0 off, -1 unset (the first-start prompt has not been answered)
  int uiScale = 100;            // [launcher] ui_scale: Interface Scale in percent (75, 90, 100, 110, 125, 150; ui_scale.h)
  int cinematic = 1;            // [launcher] cinematic: 1 slow looping camera movement over the background pictures, 0 still
  int pageTransition = 1;       // [launcher] page_transition: pagetrans::Style index (0 game, 1 slide (default), 2 fade, 3 wipe, 4 off); forced off by Reduce animations and effects
  int useDiscArt = 1;          // [launcher] use_disc_art: 1 use the artwork read from the player's own disc (branding.h), 0 only the drawn art
  unsigned groupsOpen = 1;    // [launcher] group.<id> = open|closed: the Settings groups' state as a bit mask (bit 0 Picture, always set; settings_groups.h)
  std::int64_t playedSeconds = 0;
  std::int64_t lastPlayed = 0;  // time() of the last session's end
  int sessions = 0;
  int hdGenUsage = 2;           // Hardware Usage of the HD generation ([textures] hd_gen_usage): hw::GenUsage index, 2 = balanced (default)
  int hdUpscaler = 0;           // [textures] hd_upscaler (legacy key, ADR 0036): hdup::Method index DERIVED from the settings below and still written for one release (0 standard, 1 balanced, 2 nomos, 3 lanczos)
  int upscaleTarget = 1;        // [textures] upscale_target (ADR 0037): upscalers::Target index, 0 off, 1 all (default), 2 ui, 3 world, 4 custom
  std::string upscalerAll = "realesrgan-x4plus", upscalerUi = "realesrgan-x4plus", upscalerWorld = "realesrgan-x4plus";  // [textures] upscaler_all / upscaler_ui / upscaler_world: registry ids
  bool recycleImport = false;  // [textures] recycle_import: after importing the upscaler, send the downloaded archive to the Recycle Bin (default off)
  int esrganGpu = 0;           // Real-ESRGAN GPU path ([textures] esrgan_gpu): 0 safe (Direct3D 12 layer), 1 fast (native Vulkan)
  std::wstring esrganFolder;    // folder with realesrgan-ncnn-vulkan.exe chosen by the user (the HD texture step; may be empty)
  std::wstring pythonPath, pnnxPath;  // [textures] python_path / pnnx_path: the player's python.exe / pnnx.exe for the .pth import (empty: PATH, looked up on use)
  int checkUpdates = 1;         // [updates] check: 1 on (default), 0 off: the launcher looks for a newer release at start (GitHub, nothing about the player is sent)
  std::wstring skippedUpdate;   // [updates] skipped_tag: the release tag the player chose "Skip and don't remind me again" for
  std::wstring lastVersion;     // [updates] last_version: the version that last ran (a change triggers the older-versions prompt)
  int updateChannel = 0;        // [updates] channel: 0 stable (default, never a pre-release), 1 nightly (update::Channel)
  std::wstring backupFor;       // [updates] backup_for: the version a backup was already made for (switch_backup.h Marker)
  std::wstring backupName;      // [updates] backup_name: that backup's folder under saves\\; it counts only while it holds the card as it is
  oobe::OobeState oobe;         // [oobe] version / step / completed (+ language_seed or installed.flag's language=, read only; oobe_profile.h)
};
// The upscaler settings of launcher.ini ([textures] upscale_target, upscaler_all, upscaler_ui, upscaler_world; absent upscale_target = migrated from the old hd_upscaler word, which is never deleted).
upscalers::Setting LoadUpscalerSetting(const Paths& p);
Config LoadConfig(const Paths& p);
void SaveConfig(const Paths& p, const Config& c);
// What hp2-texup gets for the Hardware Usage in launcher.ini ("--usage high --threads 12", always explicit). An unknown value is
// Balanced and `problem` (when given) holds the error text for the log.
std::wstring HdGenUsageArgs(const Paths& p, unsigned logicalCpus, std::wstring* problem = nullptr);

// ---- the disc ----
enum class DiscState { Ok, Missing, NotDisc, OtherRegion, WrongVersion };
struct DiscCheck {
  DiscState state = DiscState::Missing;
  std::wstring detail;  // what is wrong, for the screen
};
// Quick check: the three items, and SLUS_203.62's size and SHA-256 (about 3 MB read).
DiscCheck QuickCheck(const fs::path& folder);
// Drives (DVD drives, mounted .iso images, USB sticks) whose root holds the game.
struct DiscDrive {
  std::wstring root;   // "E:\"
  std::wstring label;  // volume label
  bool optical = false;
};
std::vector<DiscDrive> FindDiscDrives();
bool IsOpticalDrive(const fs::path& folder);
std::uint64_t DiscBytes();  // total size of the manifest's files

// ---- background work, one at a time ----
enum class Job { None, Copy, Verify, Prepare, CheckPackage, Backup, Restore, HdGenerate, TextureCache, EsrganImport, Branding, ModelImport, UpscalerInstall, TexturePackImport };
struct Progress {
  std::atomic<Job> job{Job::None};
  std::atomic<bool> running{false}, cancel{false};
  std::atomic<double> fraction{0};   // 0..1
  std::atomic<std::uint64_t> bytes{0}, total{0};
  std::atomic<double> started{0};    // seconds (Clock())
  mutable std::mutex m;
  std::wstring status;               // what is happening now
  std::wstring error;                // empty: success (valid once running is false)
  int result = 0;                    // job-specific (CheckPackage: 0 ok, 5 missing, 6 out of date)

  std::wstring Status() const { std::lock_guard l(m); return status; }
  std::wstring Error() const { std::lock_guard l(m); return error; }
  void SetStatus(std::wstring s) { std::lock_guard l(m); status = std::move(s); }

  // HD generation's ETA (hd_eta.h), guarded by `m`: hp2-texup's plan / work lines in, seconds left out (-1: unknown).
  hdeta::Tracker eta;
  void EtaReset(const hdeta::Priors& p) { std::lock_guard l(m); eta.Reset(p); }
  bool EtaFeed(const std::string& line, double now) { std::lock_guard l(m); return eta.Feed(line, now); }
  double EtaLeft(double now) const { std::lock_guard l(m); return eta.Remaining(now); }
};
double Clock();
// Each starts a thread and returns at once (false when another job runs). `done` is posted to the window afterwards.
bool StartCopy(Progress& pr, const fs::path& from, const fs::path& to, void* window, unsigned done);
// Reads a disc image (.iso) directly (iso_disc.h): checks it is the supported disc, then extracts its files to `to`, as
// StartCopy does for a drive (Job::Copy; the same completion steps follow). No mounting, nothing written to the image.
bool StartCopyIso(Progress& pr, const fs::path& iso, const fs::path& to, void* window, unsigned done);
bool StartVerify(Progress& pr, const fs::path& folder, void* window, unsigned done);
bool StartPrepare(Progress& pr, const Paths& p, const fs::path& disc, void* window, unsigned done);
bool StartCheckPackage(Progress& pr, const Paths& p, const fs::path& disc, void* window, unsigned done);
// The local branding artwork (branding.h): the title logo and a background read from the disc, upscaled, into <data root>\branding.
// Job::Branding; idempotent (an up-to-date manifest skips the work) unless `force`. `result`: branding::Result as an int.
bool StartBranding(Progress& pr, const Paths& p, const fs::path& disc, void* window, unsigned done, bool force = false);
// The HD texture pack (ADR 0018): hp2-texup over textures\dump -> textures\replace, made on this PC.
// realesrgan-ncnn-vulkan.exe (with its models folder) in <launcher folder>\tools\realesrgan or in cfg.esrganFolder; empty: none.
fs::path FindRealesrgan(const Paths& p, const Config& c);
int CountTextures(const fs::path& folder);  // .png files in a folder
// Installs the Real-ESRGAN ncnn-vulkan zip the player downloaded (esrgan_import.h) into <launcher folder>\tools\realesrgan, the folder
// FindRealesrgan looks in. Job::EsrganImport; Cancel works until the swap. On success the Status() holds the message (what the
// previous install became); on failure the error. `result` is the hp2esrgan::Status.
// `zip` is a .zip (own reader) or a .rar (Windows tar.exe). `recycleArchive`: send that one file to the Recycle Bin after a successful import.
bool StartEsrganImport(Progress& pr, const Paths& p, const fs::path& zip, void* window, unsigned done, bool recycleArchive = false);
// Developer tool (texpack_import.h): a texture pack .zip into <textures>\replace\best. `gameRunning` is asked before the start and before
// the swap. Job::TexturePackImport; Cancel works until the swap. The caller prepares the textures afterwards (StartTextureCache).
bool StartTexturePackImport(Progress& pr, const Paths& p, const fs::path& zip, std::function<bool()> gameRunning, void* window, unsigned done);
// Extra upscale models (upscale_models.h): the .param of the installed allowlisted model `id` under <data>\upscale-models\; empty: not installed.
fs::path FindUpscaleModel(const Paths& p, std::string_view id);
// "Add upscale model...": installs the allowlisted ncnn pair found in `source` (a folder or a .zip) into <data>\upscale-models\ after verifying
// its size and SHA-256 (nothing unknown is ever installed). Job::ModelImport; Cancel works until the files are renamed into place. On
// success Status() holds the message; on failure the error. `result` is the hp2models::Status.
bool StartModelImport(Progress& pr, const Paths& p, const fs::path& source, void* window, unsigned done);
// Direct .pth import: an allowlisted .pth (SHA-256) is converted with the player's python (torch + spandrel) and pnnx by tools\convert-pth-to-ncnn.ps1
// (hidden, 15 min cap, staging under <data>\tmp) and the pair installed into <data>\upscale-models with a provenance note. Job::ModelImport.
// Tools: python_path / pnnx_path win, then the portable runtime in <data>\tmp\pth-runtime (hp2pth, when ready), then PATH. `setupPortable` (only after the
// player's explicit Yes) first downloads + verifies + installs that runtime with `download`; the temp folder is left for the caller to offer deleting.
bool StartPthConvert(Progress& pr, const Paths& p, const Config& cfg, const fs::path& pth, void* window, unsigned done, bool setupPortable = false,
                     const hp2pth::DownloadFn& download = hp2pth::DownloadFn());
// The HD upscaling method (hd_upscaler.h). `HdUpscalerSetting`: the choice in launcher.ini; `NomosInstalled`: the Nomos model is installed;
// `HdMethodChanged`: textures\replace\disc\generated.ini was made with another effective method than the one the next Generate would use
// (an old file without the keys is Standard). `texturesFolder` empty: the default folder.
int HdUpscalerSetting(const Paths& p);
bool NomosInstalled(const Paths& p);
// ADR 0037: where the upscalers live (data root, launcher folder, the user's Real-ESRGAN folder), the state of one registry entry, the pair a run really uses.
hp2upscalers::Places UpscalerPlaces(const Paths& p, const Config& c);
upscalers::InstallState ProbeUpscaler(const Paths& p, const Config& c, std::string_view id);
upscalers::Pair EffectiveUpscalers(const Paths& p, const Config& c, bool haveTool);
// Install an upscaler (Job::UpscalerInstall): `localSource` a .zip or folder (an import), empty = download the registry's pinned url (only when upscalers::Downloadable).
// `download` streams a url to a file (the launcher passes update::Download; tests a fake). Cancel works until the swap. On success Status() holds the
// message; on failure the error. `result` is hp2upscalers::Status.
bool StartUpscalerInstall(Progress& pr, const Paths& p, std::string_view id, const fs::path& localSource, void* window, unsigned done,
                          const hp2upscalers::DownloadFn& download, bool migrate = false, const fs::path& esrganFolder = {});
bool HdMethodChanged(const Paths& p, bool haveTool, const fs::path& texturesFolder = {});
// Generate HD Textures (ADR 0026): one job, one progress bar, three steps of hp2-texup: `--extract` the textures of the disc
// (textures\disc, 1x), make the HD ones (textures\replace\disc; Real-ESRGAN with `esrgan` for photographic textures, else the
// built-in Lanczos filter) and `--prebuild` the prepared cache. Runs in a Job object, so Cancel (and closing the launcher) ends
// it and the upscaler. Resumable: finished textures are kept; `force` (the scale changed) makes them again. After Cancel
// hp2-texup's own leftovers (*.png.part, .texup-work*, the cache's .part) are removed.
// `upgrade` (the scale went up): textures below `scale` are made again, the old ones moved to _to_delete\<k>x (hp2-texup --upgrade).
// `retryLow` (needs `esrgan`): only the textures <replace>\.quality marks as weak are made again (--retry-low-quality), no --force.
bool StartHdGenerate(Progress& pr, const Paths& p, const fs::path& disc, const fs::path& esrgan, unsigned scale, bool force, void* window,
                     unsigned done, const fs::path& texturesFolder = {}, bool fastGpu = false, bool upgrade = false, bool retryLow = false);
// What the textures folder holds, from textures\replace\disc\generated.ini (written when a generate finished) and
// hp2native.ini ([textures] hd_method: disc 0, realtime 1, hybrid 2).
struct HdState {
  int method = 0;
  int scale = 0;          // of the generated textures (0: none)
  int count = 0;
  bool generated = false;
  bool extracted = false;  // textures\disc\manifest.ini: the disc was read
  std::string upscaler, models;  // generated.ini "upscaler=" / "models=" (empty: made by Standard)
  std::string uiToken, worldToken;  // generated.ini "upscaler.ui=" / "upscaler.world=" (ADR 0037; empty when absent)
};
HdState ReadHdState(const Paths& p, const fs::path& texturesFolder = {});
// Clear HD Textures: removes the files the launcher can make again from the disc (textures\disc, textures\replace\disc,
// textures\replace\auto, the prepared cache). The owner's explicit exception to the project's "never delete" rule, for this
// one action and only for those regenerable files; the player's own files, screenshots, saves, hp2native.ini and the disc are
// never touched. The UI asks for confirmation first. `message` says what was done.
// The files go to the Recycle Bin (recycle.h); `status` NoRecycleBin = nothing removed, ask the player before allowPermanent.
bool ClearHdTextures(const Paths& p, std::wstring& message, const fs::path& texturesFolder = {}, hp2recycle::Status* status = nullptr,
                     bool allowPermanent = false);
void CleanTexturePackTemp(const fs::path& replace);
// Prepare Textures (ADR 0024): `hp2-texup --prebuild` makes the prepared texture cache from textures\replace (status from
// texcache::Check). Cancel leaves an earlier cache as it was. `texturesFolder` defaults to p.textures (tests pass their own).
bool StartTextureCache(Progress& pr, const Paths& p, void* window, unsigned done, const fs::path& texturesFolder = {});
void JoinWorker();  // at exit

// ---- the game ----
// Starts the game; the process handle is returned (nullptr: error in `error`).
void* StartGame(const Paths& p, const fs::path& disc, std::wstring& error);
// After the game ended: "" when it closed normally, otherwise the reason from its log.
std::wstring GameEndProblem(const Paths& p);
// The log of the game the launcher starts: <data>\<game exe stem>.log, or the older native.log (game_paths.h).
fs::path GameLogPath(const Paths& p);

// ---- the memory card ----
struct SaveEntry {
  std::wstring name;
  std::uint64_t bytes = 0;
  std::int64_t time = 0;  // last change (time_t)
  fs::path path;          // a backup: its folder (holding mc0) or its .zip
};
fs::path SavesFolder(const Paths& p);                // <data root>\saves
std::vector<SaveEntry> ListSaves(const Paths& p);    // what is on the card (saves\mc0)
std::vector<SaveEntry> ListBackups(const Paths& p);  // saves\backups\<name> folders and saves\exports\*.zip, newest first
bool BackupSaves(const Paths& p, std::wstring& message);   // a copy of the card as a folder in saves\backups (a manual backup)
bool ExportSaves(const Paths& p, std::wstring& message);   // the same as a dated .zip in saves\exports
// Restores a backup (folder or .zip). The card's current contents are first kept as an automatic backup of their own (the oldest
// automatic ones beyond ten go); nothing else is deleted.
bool RestoreSaves(const Paths& p, const fs::path& source, std::wstring& message);

// ---- profiles (profile.h): Enhanced and PlayStation 2 Native Edition ----
// The values in force now (hp2native.ini), the stored values of a profile (launcher.ini [profile_enhanced] / [profile_ps2]).
profiles::Values ReadLiveValues();
bool ReadStoredProfile(const Paths& p, profiles::Kind kind, profiles::Values& out);  // false: never stored
void StoreProfile(const Paths& p, profiles::Kind kind, const profiles::Values& v);
// Writes `v` into hp2native.ini: a copy is edited and replaces the file only when its bytes differ (the file is not touched otherwise).
bool WriteLiveValues(const profiles::Values& v);

// ---- screenshots (F12 in the game) ----
std::vector<fs::path> ListScreenshots(const Paths& p);  // newest first

// ---- helpers ----
std::wstring FormatBytes(std::uint64_t bytes);
std::wstring FormatAgo(std::int64_t time);       // "2 days ago"
std::wstring FormatDuration(std::int64_t seconds);  // "3 h 12 min"
void OpenFolder(const fs::path& folder);
void OpenUrl(const wchar_t* url);

}  // namespace launcher
