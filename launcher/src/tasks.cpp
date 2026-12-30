// The launcher's work behind the screens (ADR 0016). See tasks.h.
#include "tasks.h"
#include "shots.h"

#include "branding.h"
#include "esrgan_import.h"
#include "hd_gen_usage.h"
#include "game_paths.h"
#include "hd_progress.h"
#include "hd_upscaler.h"
#include "logo_state.h"
#include "hwinfo.h"
#include "i18n.h"
#include "tex_cache.h"
#include "texpack_import.h"
#include "upscale_models.h"
#include "upscaler_install.h"
#include "ui_scale.h"
#include "settings_groups.h"
#include "storage.h"
#include "iso_disc.h"
#include "disc_files.h"
#include "disk_need.h"
#include "page_transition.h"
#include "overlay.h"
#include "overlay_ini.h"
#include "userdata.h"

#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <ctime>
#include <fstream>
#include <functional>
#include <system_error>

namespace launcher {
namespace {

// The files of the supported disc (NTSC-U SLUS-20362), from converter/data/slus20362_rom_manifest.tsv (generated at build).
struct ManifestEntry {
  const wchar_t* path;  // relative, with '/'
  std::uint64_t size;
  const char* sha256;
};
const ManifestEntry kManifest[] = {
#include "disc_manifest.inc"
};

std::thread g_worker;

std::wstring Widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<std::size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}
std::string Narrow(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(static_cast<std::size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}
std::wstring Ini(const Paths& p) { return (p.data / L"launcher.ini").wstring(); }
std::wstring ReadIni(const Paths& p, const wchar_t* section, const wchar_t* key) {
  std::wstring buffer(4096, L'\0');
  const DWORD n = GetPrivateProfileStringW(section, key, L"", buffer.data(), static_cast<DWORD>(buffer.size()), Ini(p).c_str());
  buffer.resize(n);
  return buffer;
}
std::int64_t ReadIniInt(const Paths& p, const wchar_t* section, const wchar_t* key) {
  const std::wstring v = ReadIni(p, section, key);
  return v.empty() ? 0 : _wtoi64(v.c_str());
}
void WriteIni(const Paths& p, const wchar_t* section, const wchar_t* key, const std::wstring& value) {
  WritePrivateProfileStringW(section, key, value.c_str(), Ini(p).c_str());
}

// SHA-256 with the Windows crypto API (bcrypt.dll).
class Hasher {
 public:
  Hasher() {
    if (BCryptOpenAlgorithmProvider(&alg_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) BCryptCreateHash(alg_, &hash_, nullptr, 0, nullptr, 0, 0);
  }
  ~Hasher() {
    if (hash_) BCryptDestroyHash(hash_);
    if (alg_) BCryptCloseAlgorithmProvider(alg_, 0);
  }
  Hasher(const Hasher&) = delete;
  Hasher& operator=(const Hasher&) = delete;
  void Update(const void* data, std::size_t n) {
    if (hash_) BCryptHashData(hash_, static_cast<PUCHAR>(const_cast<void*>(data)), static_cast<ULONG>(n), 0);
  }
  std::string Hex() {
    unsigned char d[32] = {};
    if (hash_) BCryptFinishHash(hash_, d, 32, 0);
    std::string s;
    char b[3];
    for (unsigned char c : d) {
      snprintf(b, sizeof b, "%02x", c);
      s += b;
    }
    return s;
  }

 private:
  BCRYPT_ALG_HANDLE alg_ = nullptr;
  BCRYPT_HASH_HANDLE hash_ = nullptr;
};

// Hashes a file; `onBytes` is called after every block (false: cancelled).
template <class F>
bool HashFile(const fs::path& file, std::string& hex, F onBytes) {
  HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  Hasher hasher;
  std::vector<unsigned char> buffer(1 << 20);
  DWORD got = 0;
  bool ok = true;
  while (ReadFile(h, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr) && got) {
    hasher.Update(buffer.data(), got);
    if (!onBytes(got)) {
      ok = false;
      break;
    }
  }
  CloseHandle(h);
  hex = hasher.Hex();
  return ok;
}

const ManifestEntry& Executable() {
  for (const ManifestEntry& e : kManifest)
    if (std::wstring(e.path) == L"SLUS_203.62") return e;
  return kManifest[0];
}

void Finish(Progress& pr, std::wstring error, void* window, unsigned done, int result = 0) {
  {
    std::lock_guard l(pr.m);
    pr.error = std::move(error);
    pr.result = result;
  }
  pr.running = false;
  PostMessageW(static_cast<HWND>(window), done, static_cast<WPARAM>(pr.job.load()), 0);
}

bool Begin(Progress& pr, Job job) {
  if (pr.running) return false;
  if (g_worker.joinable()) g_worker.join();
  pr.job = job;
  pr.running = true;
  pr.cancel = false;
  pr.fraction = 0;
  pr.bytes = 0;
  pr.total = 0;
  pr.started = Clock();
  {
    std::lock_guard l(pr.m);
    pr.status.clear();
    pr.error.clear();
    pr.result = 0;
  }
  return true;
}

std::int64_t ToTimeT(fs::file_time_type t) {
  const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(t);
  return std::chrono::duration_cast<std::chrono::seconds>(sys.time_since_epoch()).count();
}

std::wstring Stamp() {
  const std::time_t now = std::time(nullptr);
  std::tm t = {};
  localtime_s(&t, &now);
  wchar_t s[32];
  wcsftime(s, 32, L"%Y-%m-%d %H-%M-%S", &t);
  return s;
}

}  // namespace

double Clock() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

Paths FindPaths() {
  Paths p;
  std::wstring buffer(32768, L'\0');
  buffer.resize(GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size())));
  p.dir = fs::path(buffer).parent_path();
  if (const wchar_t* d = _wgetenv(L"HP2_LAUNCHER_DIR")) p.dir = d;  // tests: a folder of their own (wWinMain makes it the data root too)
  p.data = userdata::Root();
  // A game folder holds everything; a build tree has the pieces in their own folders (development).
  auto first = [](std::initializer_list<fs::path> candidates) {
    for (const fs::path& c : candidates)
      if (fs::exists(c)) return c;
    return fs::path();
  };
  const fs::path exeDir = fs::path(buffer).parent_path();
  // nfshp2.exe is the game's name; HotPursuit2Native.exe (up to v0.5.10) is still found for one release.
  p.game = first({p.dir / L"nfshp2.exe", exeDir / L"nfshp2.exe", exeDir.parent_path() / L"native" / L"nfshp2.exe",
                  p.dir / L"HotPursuit2Native.exe", exeDir / L"HotPursuit2Native.exe", exeDir.parent_path() / L"native" / L"HotPursuit2Native.exe"});
  if (p.game.empty()) p.game = p.dir / L"nfshp2.exe";
  p.recomp = first({p.dir / L"hp2recomp.exe", exeDir / L"hp2recomp.exe", exeDir.parent_path() / L"recomp" / L"hp2recomp.exe",
                    p.dir.parent_path() / L".cache" / L"build" / L"release" / L"recomp" / L"hp2recomp.exe"});
  p.package = p.game.parent_path() / L"hp2code.dll";
  p.texup = first({p.dir / L"hp2-texup.exe", p.game.parent_path() / L"hp2-texup.exe", exeDir / L"hp2-texup.exe",
                   exeDir.parent_path() / L"native" / L"hp2-texup.exe"});
  p.textures = userdata::Textures();  // as the game reads it (HP2_TEX_DIR wins)
  p.copiedDisc = p.data / L"disc";
  return p;
}

namespace {
hw::GenUsage UsageKind(const Paths& p, std::wstring* problem);
}
std::wstring HdGenUsageArgs(const Paths& p, unsigned logicalCpus, std::wstring* problem) { return hw::UsageArgs(UsageKind(p, problem), logicalCpus); }

namespace {
std::string LowerAscii(const std::wstring& w) {
  std::string s;
  for (const wchar_t c : w) s.push_back(c < 128 ? static_cast<char>(std::towlower(c)) : '?');
  return s;
}
}  // namespace

upscalers::Setting LoadUpscalerSetting(const Paths& p) {
  const std::string t = LowerAscii(ReadIni(p, L"textures", L"upscale_target"));
  if (t.empty()) return upscalers::Migrate(LowerAscii(ReadIni(p, L"textures", L"hd_upscaler")));  // (the old key is read, never deleted)
  upscalers::Setting s;
  upscalers::Target tg = upscalers::Target::All;
  if (upscalers::TryParseTarget(t, tg)) s.target = tg;
  s.all = upscalers::Known(LowerAscii(ReadIni(p, L"textures", L"upscaler_all")));
  s.ui = upscalers::Known(LowerAscii(ReadIni(p, L"textures", L"upscaler_ui")));
  s.world = upscalers::Known(LowerAscii(ReadIni(p, L"textures", L"upscaler_world")));
  return s;
}

namespace {
upscalers::Setting SettingOf(const Config& c) {
  upscalers::Setting s;
  s.target = upscalers::TargetFromIndex(c.upscaleTarget);
  s.all = upscalers::Known(c.upscalerAll);
  s.ui = upscalers::Known(c.upscalerUi);
  s.world = upscalers::Known(c.upscalerWorld);
  return s;
}
}  // namespace

Config LoadConfig(const Paths& p) {
  Config c;
  c.disc = ReadIni(p, L"disc", L"folder");
  c.iso = ReadIni(p, L"disc", L"iso");
  c.verified = ReadIniInt(p, L"disc", L"verified");
  c.afterGame = static_cast<int>(std::clamp<std::int64_t>(ReadIniInt(p, L"launcher", L"after_game"), 0, 1));
  c.classicBackground = static_cast<int>(std::clamp<std::int64_t>(ReadIniInt(p, L"launcher", L"classic_background"), 0, 1));
  c.layout = ReadIni(p, L"launcher", L"layout") == L"classic" ? 1 : 0;
  c.straightToGame = ReadIni(p, L"launcher", L"straight_to_game") == L"1" ? 1 : 0;
  c.uiScale = ReadIni(p, L"launcher", L"ui_scale").empty() ? uiscale::kDefault : uiscale::Clamp(ReadIniInt(p, L"launcher", L"ui_scale"));
  c.cinematic = ReadIni(p, L"launcher", L"cinematic") == L"0" ? 0 : 1;
  c.useDiscArt = ReadIni(p, L"launcher", L"use_disc_art") == L"0" ? 0 : 1;
  {
    const std::wstring pt = ReadIni(p, L"launcher", L"page_transition");  // (ASCII ids; anything else is the default)
    std::string ascii;
    for (wchar_t ch : pt) ascii += ch < 128 ? static_cast<char>(ch) : '?';
    c.pageTransition = static_cast<int>(pagetrans::Parse(ascii.c_str()));
  }
  c.groupsOpen = hp2groups::DefaultMask();
  for (int g = 1; g < hp2groups::kCount; ++g)
    if (hp2groups::ParseOpen(ReadIni(p, L"launcher", (std::wstring(L"group.") + hp2groups::Id(g)).c_str()), hp2groups::DefaultOpen(g))) c.groupsOpen |= 1u << g;
  {
    const std::wstring t = ReadIni(p, L"launcher", L"theme"), m = ReadIni(p, L"launcher", L"system_mode"), perf = ReadIni(p, L"launcher", L"performance");
    c.theme = t == L"simple" ? 1 : t == L"system" ? 2 : 0;
    c.systemMode = m == L"light" ? 1 : m == L"dark" ? 2 : 0;
    c.performance = perf == L"on" ? 1 : perf == L"off" ? 0 : -1;
    c.profile = ReadIni(p, L"launcher", L"profile") == L"ps2" ? 1 : 0;
  }
  c.playedSeconds = ReadIniInt(p, L"stats", L"played_seconds");
  c.lastPlayed = ReadIniInt(p, L"stats", L"last_played");
  c.sessions = static_cast<int>(ReadIniInt(p, L"stats", L"sessions"));
  c.esrganFolder = ReadIni(p, L"textures", L"esrgan_folder");
  c.pythonPath = ReadIni(p, L"textures", L"python_path");
  c.pnnxPath = ReadIni(p, L"textures", L"pnnx_path");
  c.esrganGpu = ReadIni(p, L"textures", L"esrgan_gpu") == L"fast" ? 1 : 0;
  c.recycleImport = ReadIni(p, L"textures", L"recycle_import") == L"on";
  c.hdGenUsage = static_cast<int>(hw::ParseGenUsage(ReadIni(p, L"textures", L"hd_gen_usage").c_str()));
  {
    const upscalers::Setting us = LoadUpscalerSetting(p);
    c.upscaleTarget = static_cast<int>(us.target);
    c.upscalerAll = us.all;
    c.upscalerUi = us.ui;
    c.upscalerWorld = us.world;
    c.hdUpscaler = static_cast<int>(hdup::Parse(upscalers::LegacyKey(us)));  // derived: the legacy key's index
  }
  c.checkUpdates = ReadIni(p, L"updates", L"check") == L"off" ? 0 : 1;
  c.skippedUpdate = ReadIni(p, L"updates", L"skipped_tag");
  c.lastVersion = ReadIni(p, L"updates", L"last_version");
  c.updateChannel = ReadIni(p, L"updates", L"channel") == L"nightly" ? 1 : 0;
  c.backupFor = ReadIni(p, L"updates", L"backup_for");
  c.backupName = ReadIni(p, L"updates", L"backup_name");
  c.oobe.version = static_cast<int>(std::clamp<std::int64_t>(ReadIniInt(p, L"oobe", L"version"), 0, 1000));
  c.oobe.step = static_cast<int>(std::clamp<std::int64_t>(ReadIniInt(p, L"oobe", L"step"), 0, 1000));
  c.oobe.completed = static_cast<int>(std::clamp<std::int64_t>(ReadIniInt(p, L"oobe", L"completed"), 0, 1000));
  {
    const std::wstring seed = ReadIni(p, L"oobe", L"language_seed");  // an Inno language code or an index
    c.oobe.languageSeed = oobe::LanguageFromInnoCode(LowerAscii(seed));
    if (c.oobe.languageSeed < 0 && !p.dir.empty()) {  // the installer's installed.flag: "installed" then "language=<code>"
      std::ifstream f(p.dir / L"installed.flag", std::ios::binary);
      std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
      c.oobe.languageSeed = oobe::ParseLanguageSeed(text);
    }
  }
  return c;
}

void SaveConfig(const Paths& p, const Config& c) {
  WriteIni(p, L"disc", L"folder", c.disc);
  WriteIni(p, L"disc", L"iso", c.iso);
  WriteIni(p, L"disc", L"verified", std::to_wstring(c.verified));
  if (!c.disc.empty()) {  // the game run without the launcher finds the disc here (hp2native.ini [game] disc; game_paths.h)
    const std::wstring shared = (p.data / L"hp2native.ini").wstring();
    wchar_t now[4096] = {};
    GetPrivateProfileStringW(L"game", L"disc", L"", now, 4096, shared.c_str());
    if (c.disc != now) WritePrivateProfileStringW(L"game", L"disc", c.disc.c_str(), shared.c_str());
  }
  WriteIni(p, L"launcher", L"after_game", std::to_wstring(c.afterGame));
  WriteIni(p, L"launcher", L"classic_background", std::to_wstring(c.classicBackground));
  WriteIni(p, L"launcher", L"layout", c.layout == 1 ? L"classic" : L"new");
  WriteIni(p, L"launcher", L"straight_to_game", c.straightToGame ? L"1" : L"0");
  WriteIni(p, L"launcher", L"ui_scale", std::to_wstring(uiscale::Clamp(c.uiScale)));
  WriteIni(p, L"launcher", L"cinematic", c.cinematic ? L"1" : L"0");
  WriteIni(p, L"launcher", L"use_disc_art", c.useDiscArt ? L"1" : L"0");
  {
    const char* id = pagetrans::Id(pagetrans::FromInt(c.pageTransition));
    std::wstring wide;
    for (const char* s = id; *s; ++s) wide += static_cast<wchar_t>(*s);
    WriteIni(p, L"launcher", L"page_transition", wide);
  }
  for (int g = 1; g < hp2groups::kCount; ++g)
    WriteIni(p, L"launcher", (std::wstring(L"group.") + hp2groups::Id(g)).c_str(), hp2groups::OpenText(hp2groups::IsOpen(c.groupsOpen, g)));
  WriteIni(p, L"launcher", L"theme", c.theme == 1 ? L"simple" : c.theme == 2 ? L"system" : L"game");
  WriteIni(p, L"launcher", L"system_mode", c.systemMode == 1 ? L"light" : c.systemMode == 2 ? L"dark" : L"auto");
  WriteIni(p, L"launcher", L"performance", c.performance == 1 ? L"on" : c.performance == 0 ? L"off" : L"unset");
  // launcher-only: the game's own [overlay] reduce_motion in hp2native.ini is no longer written from here (ADR 0037 addendum)
  WriteIni(p, L"launcher", L"profile", c.profile == 1 ? L"ps2" : L"enhanced");
  WriteIni(p, L"oobe", L"version", std::to_wstring(c.oobe.version));
  WriteIni(p, L"oobe", L"step", std::to_wstring(c.oobe.step));
  WriteIni(p, L"oobe", L"completed", std::to_wstring(c.oobe.completed));
  WriteIni(p, L"stats", L"played_seconds", std::to_wstring(c.playedSeconds));
  WriteIni(p, L"stats", L"last_played", std::to_wstring(c.lastPlayed));
  WriteIni(p, L"stats", L"sessions", std::to_wstring(c.sessions));
  WriteIni(p, L"textures", L"esrgan_folder", c.esrganFolder);
  WriteIni(p, L"textures", L"python_path", c.pythonPath);
  WriteIni(p, L"textures", L"pnnx_path", c.pnnxPath);
  WriteIni(p, L"textures", L"esrgan_gpu", c.esrganGpu == 1 ? L"fast" : L"safe");
  WriteIni(p, L"textures", L"recycle_import", c.recycleImport ? L"on" : L"off");
  WriteIni(p, L"textures", L"hd_gen_usage", hw::GenUsageKey(static_cast<hw::GenUsage>(std::clamp(c.hdGenUsage, 0, hw::kGenUsageCount - 1))));
  {
    const upscalers::Setting us = SettingOf(c);
    WriteIni(p, L"textures", L"upscale_target", Widen(upscalers::TargetKey(us.target)));
    WriteIni(p, L"textures", L"upscaler_all", Widen(us.all));
    WriteIni(p, L"textures", L"upscaler_ui", Widen(us.ui));
    WriteIni(p, L"textures", L"upscaler_world", Widen(us.world));
    WriteIni(p, L"textures", L"hd_upscaler", Widen(upscalers::LegacyKey(us)));  // (kept for one release so an older launcher still runs)
  }
  WriteIni(p, L"updates", L"check", c.checkUpdates ? L"on" : L"off");
  WriteIni(p, L"updates", L"skipped_tag", c.skippedUpdate);
  WriteIni(p, L"updates", L"last_version", c.lastVersion);
  WriteIni(p, L"updates", L"channel", c.updateChannel == 1 ? L"nightly" : L"stable");
  WriteIni(p, L"updates", L"backup_for", c.backupFor);
  WriteIni(p, L"updates", L"backup_name", c.backupName);
}

DiscCheck QuickCheck(const fs::path& folder) {
  DiscCheck r;
  std::error_code ec;
  if (folder.empty() || !fs::is_directory(folder, ec)) {
    r.detail = L"The folder was not found.";
    return r;
  }
  const fs::path exe = folder / L"SLUS_203.62";
  if (!fs::exists(folder / L"SYSTEM.CNF", ec)) {
    r.state = DiscState::NotDisc;
    r.detail = L"This folder does not hold the contents of a PlayStation 2 disc (SYSTEM.CNF is missing).";
    return r;
  }
  if (!fs::exists(exe, ec)) {
    std::ifstream cnf(folder / L"SYSTEM.CNF");
    std::string line, code;
    while (std::getline(cnf, line))
      if (const auto at = line.find("cdrom0:\\"); at != std::string::npos) code = line.substr(at + 8, 11);
    r.state = code.empty() ? DiscState::NotDisc : DiscState::OtherRegion;
    r.detail = code.empty() ? L"SLUS_203.62 is missing: this is not the North American Hot Pursuit 2 disc."
                            : i18n::F(L"This disc is {0}. Only the North American release (SLUS-20362) is supported.", {Widen(code)});
    return r;
  }
  if (!fs::exists(folder / L"NFSHP2", ec)) {
    r.state = DiscState::NotDisc;
    r.detail = L"The NFSHP2 folder is missing: the copy of the disc is incomplete.";
    return r;
  }
  const ManifestEntry& e = Executable();
  std::string hex;
  if (fs::file_size(exe, ec) != e.size || !HashFile(exe, hex, [](DWORD) { return true; }) || hex != e.sha256) {
    r.state = DiscState::WrongVersion;
    r.detail = L"SLUS_203.62 is not the supported version. Only the North American release (SLUS-20362, version 1.00) is supported.";
    return r;
  }
  const ManifestEntry* bad = FirstBadDiscFile(
      std::begin(kManifest), std::end(kManifest),
      [&](const ManifestEntry& m) -> std::optional<std::uint64_t> {
        std::error_code e2;
        const std::uint64_t size = fs::file_size(folder / m.path, e2);
        if (e2) return std::nullopt;
        return size;
      },
      [&](const ManifestEntry& m) {
        std::string h;
        if (!HashFile(folder / m.path, h, [](DWORD) { return true; })) h.clear();
        return h;
      });
  if (bad != std::end(kManifest)) {
    r.state = DiscState::WrongVersion;
    r.detail = i18n::F(L"{0} is not as on the North American disc (SLUS-20362): another release, or an incomplete or damaged copy.", {bad->path});
    return r;
  }
  r.state = DiscState::Ok;
  return r;
}

std::vector<DiscDrive> FindDiscDrives() {
  std::vector<DiscDrive> out;
  const DWORD mask = GetLogicalDrives();
  for (int i = 2; i < 26; ++i) {  // C: onwards (A: and B: would wake floppy drives)
    if (!(mask & (1u << i))) continue;
    const std::wstring root = std::wstring(1, static_cast<wchar_t>(L'A' + i)) + L":\\";
    const UINT type = GetDriveTypeW(root.c_str());
    if (type != DRIVE_CDROM && type != DRIVE_REMOVABLE) continue;  // fixed disks: the user chooses a folder
    const UINT oldMode = SetErrorMode(SEM_FAILCRITICALERRORS);  // an empty drive must not show a system dialog
    wchar_t label[MAX_PATH + 1] = {};
    const bool ready = GetVolumeInformationW(root.c_str(), label, MAX_PATH, nullptr, nullptr, nullptr, nullptr, 0) != 0;
    std::error_code ec;
    const bool game = ready && fs::exists(fs::path(root) / L"SYSTEM.CNF", ec) && fs::exists(fs::path(root) / L"NFSHP2", ec);
    SetErrorMode(oldMode);
    if (game) out.push_back({root, label, type == DRIVE_CDROM});
  }
  return out;
}

bool IsOpticalDrive(const fs::path& folder) {
  const std::wstring root = folder.root_path().wstring();
  return !root.empty() && GetDriveTypeW(root.c_str()) == DRIVE_CDROM;
}

std::uint64_t DiscBytes() {
  std::uint64_t n = 0;
  for (const ManifestEntry& e : kManifest) n += e.size;
  return n;
}

bool StartCopy(Progress& pr, const fs::path& from, const fs::path& to, void* window, unsigned done) {
  if (!Begin(pr, Job::Copy)) return false;
  g_worker = std::thread([&pr, from, to, window, done] {
    // Everything on the disc (the manifest's files and anything else at its root, e.g. the manual's PDF on some discs).
    std::vector<std::pair<fs::path, std::uint64_t>> files;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(from, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
      const std::wstring name = it->path().filename().wstring();
      if (it->is_directory(ec) && (name == L"System Volume Information" || name == L"$RECYCLE.BIN")) {
        it.disable_recursion_pending();
        continue;
      }
      if (it->is_regular_file(ec)) files.emplace_back(it->path(), it->file_size(ec));
    }
    if (files.empty()) return Finish(pr, i18n::F(L"Nothing could be read from {0}.", {from.wstring()}), window, done);
    std::uint64_t total = 0;
    for (const auto& f : files) total += f.second;
    pr.total = total;
    // What an earlier, stopped run already copied whole is kept: the disc's files are told by the manifest's SHA-256.
    std::vector<char> have(files.size(), 0);
    std::uint64_t need = 0;
    for (std::size_t i = 0; i < files.size(); ++i) {
      const auto& [file, size] = files[i];
      const fs::path rel = fs::relative(file, from, ec), target = to / rel;
      std::error_code e2;
      if (fs::file_size(target, e2) == size && !e2) {
        pr.SetStatus(i18n::F(L"Checking {0}", {rel.wstring()}));
        const std::wstring name = rel.generic_wstring();
        const auto m = std::find_if(std::begin(kManifest), std::end(kManifest), [&](const ManifestEntry& x) { return _wcsicmp(x.path, name.c_str()) == 0; });
        std::string hex;
        have[i] = m != std::end(kManifest) ? m->size == size && HashFile(target, hex, [&](DWORD) { return !pr.cancel.load(); }) && hex == m->sha256
                                           : diskneed::SameBytes(file, target);
      }
      if (pr.cancel) return Finish(pr, L"Copy cancelled.", window, done);
      if (!have[i]) need += size;
    }
    if (!diskneed::Fits(diskneed::FreeAt(to), need))
      return Finish(pr, i18n::F(L"Not enough free space in the game folder: {0} are needed.", {FormatBytes(need)}), window, done);
    std::uint64_t base = 0;
    for (std::size_t i = 0; i < files.size(); ++i) {
      const auto& [file, size] = files[i];
      if (have[i]) {
        base += size;
        continue;
      }
      const fs::path target = to / fs::relative(file, from, ec);
      fs::create_directories(target.parent_path(), ec);
      pr.SetStatus(i18n::F(L"Copying {0}", {fs::relative(file, from, ec).wstring()}));
      struct Ctx { Progress* pr; std::uint64_t base, total; } ctx{&pr, base, total};
      auto routine = [](LARGE_INTEGER, LARGE_INTEGER done, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE, HANDLE,
                        LPVOID data) -> DWORD {
        auto* c = static_cast<Ctx*>(data);
        c->pr->bytes = c->base + static_cast<std::uint64_t>(done.QuadPart);
        c->pr->fraction = c->total ? static_cast<double>(c->pr->bytes) / static_cast<double>(c->total) : 0;
        return c->pr->cancel ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
      };
      SetFileAttributesW(target.c_str(), FILE_ATTRIBUTE_NORMAL);  // a copy left by an earlier, interrupted run
      if (!CopyFileExW(file.c_str(), target.c_str(), routine, &ctx, nullptr, 0)) {
        const DWORD e = GetLastError();
        if (pr.cancel || e == ERROR_REQUEST_ABORTED) return Finish(pr, L"Copy cancelled.", window, done);
        return Finish(pr, i18n::F(L"Copying {0} failed (Windows error {1}). Is the disc clean, and is there enough free space?",
                                  {file.filename().wstring(), std::to_wstring(e)}), window, done);
      }
      SetFileAttributesW(target.c_str(), FILE_ATTRIBUTE_NORMAL);  // files from a DVD are read-only
      base += size;
    }
    pr.fraction = 1;
    Finish(pr, L"", window, done);
  });
  return true;
}

std::wstring IsoErrorText(IsoError e, const IsoImage& img, const fs::path& iso, const std::string& failed) {
  switch (e) {
    case IsoError::Unreadable:
      return failed.empty() ? i18n::F(L"The image {0} could not be opened or read.", {iso.filename().wstring()})
                            : i18n::F(L"Reading {0} from the image failed. The image is damaged or incomplete.", {Widen(failed)});
    case IsoError::NotIso:
      return L"This file is not a disc image (no ISO 9660 volume found). Choose the .iso of your Hot Pursuit 2 disc.";
    case IsoError::Corrupt:
      return L"The image is damaged or incomplete (its file table points outside the file). Dump the disc again.";
    case IsoError::NoSystemCnf: return L"This image is not a PlayStation 2 disc (SYSTEM.CNF is missing).";
    case IsoError::OtherRegion:
      return i18n::F(L"This disc is {0}. Only the North American release (SLUS-20362) is supported.", {Widen(img.bootCode)});
    case IsoError::NoExecutable: return L"The image does not hold the game's program (SLUS_203.62): it is damaged or incomplete.";
    case IsoError::WriteFailed:
      return i18n::F(L"Writing {0} failed. Is there enough free space in the game folder?", {Widen(failed)});
    case IsoError::NoSpace: return i18n::F(L"Not enough free space in the game folder: {0} are needed.", {FormatBytes(DiscBytes())});
    case IsoError::Cancelled: return L"Copy cancelled.";
    default: return {};
  }
}

bool StartCopyIso(Progress& pr, const fs::path& iso, const fs::path& to, void* window, unsigned done) {
  if (!Begin(pr, Job::Copy)) return false;
  g_worker = std::thread([&pr, iso, to, window, done] {
    pr.SetStatus(L"Reading the disc image");
    IsoImage img;
    IsoError err = IsoError::None;
    std::string failed;
    if (!img.OpenDisc(iso, "SLUS_203.62", err)) return Finish(pr, IsoErrorText(err, img, iso, failed), window, done);
    {  // the game's program must be the supported version, as QuickCheck requires of a folder
      const ManifestEntry& m = Executable();
      std::vector<unsigned char> exe;
      const IsoEntry* e = img.Find("SLUS_203.62");
      if (!e || !img.ReadAll(*e, exe)) return Finish(pr, IsoErrorText(IsoError::Unreadable, img, iso, "SLUS_203.62"), window, done);
      Hasher h;
      h.Update(exe.data(), exe.size());
      if (exe.size() != m.size || h.Hex() != m.sha256)
        return Finish(pr, L"SLUS_203.62 is not the supported version. Only the North American release (SLUS-20362, version 1.00) is supported.", window, done);
    }
    {  // and the rest of the disc as the game will check it: nothing is copied that would not start
      const ManifestEntry* bad = FirstBadDiscFile(
          std::begin(kManifest), std::end(kManifest),
          [&](const ManifestEntry& m) -> std::optional<std::uint64_t> {
            const IsoEntry* e = img.Find(Narrow(m.path));
            if (!e || e->dir) return std::nullopt;
            return e->size;
          },
          [&](const ManifestEntry& m) {
            std::vector<unsigned char> data;
            const IsoEntry* e = img.Find(Narrow(m.path));
            if (!e || !img.ReadAll(*e, data)) return std::string();
            Hasher h;
            h.Update(data.data(), data.size());
            return h.Hex();
          });
      if (bad != std::end(kManifest))
        return Finish(pr, i18n::F(L"{0} is not as on the North American disc (SLUS-20362): another release, or an incomplete or damaged copy.", {bad->path}), window, done);
    }
    pr.total = img.TotalBytes();
    pr.SetStatus(i18n::F(L"Copying {0}", {iso.filename().wstring()}));
    err = img.Extract(to, [&](std::uint64_t d, std::uint64_t t) {
      pr.bytes = d;
      pr.fraction = t ? static_cast<double>(d) / static_cast<double>(t) : 0;
      return !pr.cancel.load();
    }, failed);
    if (err != IsoError::None) return Finish(pr, IsoErrorText(err, img, iso, failed), window, done);
    pr.fraction = 1;
    Finish(pr, L"", window, done);
  });
  return true;
}

bool StartVerify(Progress& pr, const fs::path& folder, void* window, unsigned done) {
  if (!Begin(pr, Job::Verify)) return false;
  g_worker = std::thread([&pr, folder, window, done] {
    pr.total = DiscBytes();
    std::uint64_t base = 0;
    for (const ManifestEntry& e : kManifest) {
      fs::path file = folder;
      for (const wchar_t* s = e.path; *s;) {  // '/'-separated
        const wchar_t* t = s;
        while (*t && *t != L'/') ++t;
        file /= std::wstring(s, t);
        s = *t ? t + 1 : t;
      }
      pr.SetStatus(i18n::F(L"Checking {0}", {e.path}));
      std::error_code ec;
      if (!fs::exists(file, ec)) return Finish(pr, i18n::F(L"{0} is missing from the disc folder.", {e.path}), window, done);
      if (fs::file_size(file, ec) != e.size)
        return Finish(pr, i18n::F(L"{0} has the wrong size: the copy is incomplete or damaged.", {e.path}), window, done);
      std::string hex;
      const bool read = HashFile(file, hex, [&](DWORD n) {
        pr.bytes += n;
        pr.fraction = static_cast<double>(pr.bytes) / static_cast<double>(pr.total);
        return !pr.cancel.load();
      });
      if (pr.cancel) return Finish(pr, L"Check cancelled.", window, done);
      if (!read) return Finish(pr, i18n::F(L"{0} could not be read.", {e.path}), window, done);
      if (hex != e.sha256)
        return Finish(pr, i18n::F(L"{0} differs from the original disc: copy the disc again.", {e.path}), window, done);
      base += e.size;
      pr.bytes = base;
    }
    pr.fraction = 1;
    Finish(pr, L"", window, done);
  });
  return true;
}

namespace {
int RunTexup(Progress& pr, const Paths& p, const std::wstring& args, const wchar_t* logName, const std::function<void(const std::string&)>& line,
             DWORD& startError);
}  // namespace

bool StartPrepare(Progress& pr, const Paths& p, const fs::path& disc, void* window, unsigned done) {
  if (!Begin(pr, Job::Prepare)) return false;
  g_worker = std::thread([&pr, p, disc, window, done] {
    if (p.recomp.empty())
      return Finish(pr, L"hp2recomp.exe was not found next to the launcher. Install the game again (docs/GETTING-STARTED.md).",
                    window, done);
    pr.SetStatus(L"Reading the game's program");
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE readEnd = nullptr, writeEnd = nullptr;
    CreatePipe(&readEnd, &writeEnd, &sa, 0);
    SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = writeEnd;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + p.recomp.wstring() + L"\" package \"" + (disc / L"SLUS_203.62").wstring() + L"\" \"" +
                       p.package.wstring() + L"\"";
    const BOOL started = CreateProcessW(p.recomp.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr, p.dir.c_str(), &si, &pi);
    CloseHandle(writeEnd);
    if (!started) {
      CloseHandle(readEnd);
      return Finish(pr, i18n::F(L"hp2recomp.exe could not be started (Windows error {0}).", {std::to_wstring(GetLastError())}), window, done);
    }
    // Phases, from its messages: translating (about 10% of the time), compiling (about 90%), linking.
    std::error_code logEc;
    fs::create_directories(p.data, logEc);
    std::FILE* log = _wfopen((p.data / L"prepare.log").c_str(), L"wb");
    std::string pending, last;
    std::atomic<double> phaseStart{0.0}, phaseEnd{0.08}, phaseBegan{Clock()}, expected{4.0};  // also read by the ticker
    char buffer[4096];
    DWORD got = 0;
    auto line = [&](const std::string& l) {
      if (log) fprintf(log, "%s\n", l.c_str());
      if (!l.empty()) last = l;
      if (l.rfind("Translated ", 0) == 0) {
        phaseStart = 0.08, phaseEnd = 0.97, phaseBegan = Clock();
        expected = 26.0 * 16.0 / std::max(1u, std::thread::hardware_concurrency());
        pr.SetStatus(L"Compiling the game's code for your processor");
      } else if (l.rfind("Compiled ", 0) == 0) {
        phaseStart = 0.97, phaseEnd = 1.0, phaseBegan = Clock(), expected = 1.0;
        pr.SetStatus(L"Linking");
      } else if (l.rfind("game patch", 0) == 0 || l.rfind("Relocated", 0) == 0) {
        pr.SetStatus(L"Translating the game's program");
      }
    };
    // The pipe is read on this thread; the bar moves on between messages (an estimate that never reaches the next phase).
    std::thread ticker([&] {
      while (WaitForSingleObject(pi.hProcess, 100) == WAIT_TIMEOUT) {
        const double t = (Clock() - phaseBegan) / expected;
        pr.fraction = phaseStart + (phaseEnd - phaseStart) * (1.0 - 1.0 / (1.0 + t * 1.2));
        if (pr.cancel) TerminateProcess(pi.hProcess, 1);
      }
    });
    while (ReadFile(readEnd, buffer, sizeof buffer, &got, nullptr) && got) {
      pending.append(buffer, got);
      for (std::size_t nl; (nl = pending.find('\n')) != std::string::npos;) {
        std::string l = pending.substr(0, nl);
        if (!l.empty() && l.back() == '\r') l.pop_back();
        line(l);
        pending.erase(0, nl + 1);
      }
    }
    if (!pending.empty()) line(pending);
    ticker.join();
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(readEnd);
    if (log) fclose(log);
    if (pr.cancel) return Finish(pr, L"Cancelled.", window, done);
    if (code != 0) return Finish(pr, i18n::F(L"Preparing the game failed: {0} (details in prepare.log)", {Widen(last)}), window, done);
    // The wide italic's outlines (ADR 0054), some 15 s once: without them here the first game makes them itself, so a failure is no error.
    if (!p.texup.empty()) {
      pr.SetStatus(L"Drawing the game's letters");
      DWORD startError = 0;
      RunTexup(pr, p, L"--letters \"" + disc.wstring() + L"\" \"" + (p.data / L"cache" / L"letters.bin").wstring() + L"\"", L"letters.log", [](const std::string&) {}, startError);
      if (pr.cancel) return Finish(pr, L"Cancelled.", window, done);
    }
    pr.fraction = 1;
    Finish(pr, L"", window, done);
  });
  return true;
}

bool StartCheckPackage(Progress& pr, const Paths& p, const fs::path& disc, void* window, unsigned done) {
  if (!Begin(pr, Job::CheckPackage)) return false;
  g_worker = std::thread([&pr, p, disc, window, done] {
    std::error_code ec;
    if (!fs::exists(p.package, ec)) return Finish(pr, L"", window, done, 5);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + p.game.wstring() + L"\" --check-package --rom \"" + disc.wstring() + L"\"";
    if (!CreateProcessW(p.game.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, p.game.parent_path().c_str(), &si, &pi))
      return Finish(pr, L"nfshp2.exe could not be started.", window, done, 5);
    WaitForSingleObject(pi.hProcess, 60000);
    DWORD code = 6;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    Finish(pr, L"", window, done, code == 0 ? 0 : code == 5 ? 5 : 6);
  });
  return true;
}

bool StartBranding(Progress& pr, const Paths& p, const fs::path& disc, void* window, unsigned done, bool force) {
  if (!Begin(pr, Job::Branding)) return false;
  g_worker = std::thread([&pr, p, disc, window, done, force] {
    const branding::Outcome o = branding::Extract(disc, branding::Folder(p.data), pr, force);
    const bool bad = o.result != branding::Result::Done && o.result != branding::Result::UpToDate;
    Finish(pr, bad ? (o.result == branding::Result::Cancelled ? std::wstring(L"Cancelled.") : o.detail) : std::wstring(), window, done, static_cast<int>(o.result));
  });
  return true;
}

fs::path FindRealesrgan(const Paths& p, const Config& c) {
  std::error_code ec;
  for (const fs::path& dir : {hp2upscalers::InstallDir(p.data, upscalers::kX4plus), p.dir / L"tools" / L"realesrgan", fs::path(c.esrganFolder)}) {
    if (dir.empty()) continue;
    const fs::path exe = dir / L"realesrgan-ncnn-vulkan.exe";
    if (fs::is_regular_file(exe, ec) && fs::is_directory(dir / L"models", ec)) return exe;
  }
  return {};
}

bool StartTexturePackImport(Progress& pr, const Paths& p, const fs::path& zip, std::function<bool()> gameRunning, void* window, unsigned done) {
  if (!Begin(pr, Job::TexturePackImport)) return false;
  g_worker = std::thread([&pr, p, zip, gameRunning, window, done] {
    hp2texpack::Options o;
    o.zip = zip;
    o.textures = p.textures;
    o.cancel = &pr.cancel;
    o.gameRunning = gameRunning;
    o.progress = [&pr](double f, const std::wstring& what) {
      pr.fraction = f;
      pr.SetStatus(i18n::F(L"Importing: {0}", {what}));
    };
    pr.SetStatus(i18n::T(L"Checking the texture pack"));
    const hp2texpack::Result r = hp2texpack::Import(o);
    using S = hp2texpack::Status;
    std::wstring err;
    switch (r.status) {
      case S::Ok: break;
      case S::Cancelled: err = i18n::T(L"Import cancelled. Nothing was changed."); break;
      case S::GameRunning: err = i18n::T(L"Close the game before importing textures."); break;
      case S::OpenFailed: err = i18n::T(L"The zip could not be read."); break;
      case S::Corrupt:
      case S::Unsupported: err = i18n::F(L"The texture pack zip is damaged or of a kind the launcher does not read ({0}). Nothing was changed.", {r.detail}); break;
      case S::Unsafe:
      case S::BadName: err = i18n::F(L"Not a texture pack: {0} is not a texture name of the game. Nothing was changed.", {r.detail}); break;
      case S::BadImage: err = i18n::F(L"Not a texture pack: {0} is not a PNG of the size its name says. Nothing was changed.", {r.detail}); break;
      case S::TooBig: err = i18n::F(L"The zip is larger than expected ({0}). Nothing was installed.", {r.detail}); break;
      case S::NoSpace: err = i18n::F(L"Not enough free space to import the textures: about {0} GB are needed.", {std::to_wstring((r.need + diskneed::kGB - 1) / diskneed::kGB)}); break;
      case S::Empty: err = i18n::T(L"The zip holds no textures. Nothing was changed."); break;
      case S::WriteFailed: err = i18n::F(L"The textures could not be written ({0}). Nothing was changed.", {r.detail}); break;
    }
    if (r.status == S::Ok) {
      pr.fraction = 1;
      pr.SetStatus(i18n::F(L"{0} textures imported", {std::to_wstring(r.files)}));
    }
    Finish(pr, err, window, done);
  });
  return true;
}

bool StartEsrganImport(Progress& pr, const Paths& p, const fs::path& zip, void* window, unsigned done, bool recycleArchive) {
  if (!Begin(pr, Job::EsrganImport)) return false;
  g_worker = std::thread([&pr, p, zip, window, done, recycleArchive] {
    hp2esrgan::Options o;
    o.zip = zip;
    o.recycleArchive = recycleArchive;
    o.installDir = p.dir / L"tools" / L"realesrgan";
    o.root = p.dir;
    o.cancel = &pr.cancel;
    o.progress = [&pr](double f, const std::wstring& what) {
      pr.fraction = f;
      pr.SetStatus(what);
    };
    const hp2esrgan::Result r = hp2esrgan::Import(o);
    using S = hp2esrgan::Status;
    const std::wstring d = i18n::T(r.detail.c_str());  // (a file name stays; "install folder" and the like are worded)
    std::wstring err;
    switch (r.status) {
      case S::Ok: break;
      case S::Cancelled: err = i18n::T(L"Import cancelled. Nothing was changed."); break;
      case S::OpenFailed: err = i18n::T(L"The zip could not be read."); break;
      case S::Corrupt: err = i18n::F(L"The zip is damaged or incomplete ({0}). Download it again.", {d}); break;
      case S::Unsupported:
        err = r.viaTar ? i18n::F(L"This .rar could not be read by Windows ({0}). Download the .zip build instead.", {d})
                       : i18n::F(L"This zip uses a feature the launcher does not read ({0}). Use the official .zip.", {d});
        break;
      case S::Unsafe: err = i18n::F(L"The zip contains an unsafe file name ({0}). Nothing was installed.", {d}); break;
      case S::TooBig: err = i18n::F(L"The zip is larger than expected ({0}). Nothing was installed.", {d}); break;
      case S::Incomplete: err = i18n::F(L"This is not the Real-ESRGAN ncnn-vulkan Windows build: {0} is missing.", {d}); break;
      case S::WriteFailed: err = i18n::F(L"The upscaler could not be installed ({0}). Your previous one is unchanged.", {d}); break;
    }
    if (r.status == S::Ok) {
      std::wstring msg = i18n::F(recycleArchive && r.archiveRecycled ? L"Upscaler imported ({0} files). The downloaded file went to the Recycle Bin."
                                                                     : L"Upscaler imported ({0} files). You can delete the downloaded zip.",
                                 {std::to_wstring(r.files)});
      if (recycleArchive && !r.archiveRecycled) msg += L" " + std::wstring(i18n::T(L"The downloaded file could not be sent to the Recycle Bin: it was left where it is."));
      if (r.quickRunWarning) msg += L" " + std::wstring(i18n::T(L"Warning: the upscaler did not start for a quick check. It may need a Vulkan graphics driver."));
      if (r.previousRecycled) msg += L" " + std::wstring(i18n::T(L"The previous upscaler went to the Recycle Bin."));
      else if (!r.backup.empty()) msg += L" " + i18n::F(L"The previous upscaler was kept as {0}.", {r.backup.filename().wstring()});
      pr.SetStatus(msg);
    }
    Finish(pr, err, window, done, static_cast<int>(r.status));
  });
  return true;
}

fs::path FindUpscaleModel(const Paths& p, std::string_view id) { return hp2models::FindUpscaleModel(p.data, id); }

bool StartModelImport(Progress& pr, const Paths& p, const fs::path& source, void* window, unsigned done) {
  if (!Begin(pr, Job::ModelImport)) return false;
  g_worker = std::thread([&pr, p, source, window, done] {
    hp2models::Options o;
    o.source = source;
    o.dataRoot = p.data;
    o.cancel = &pr.cancel;
    o.progress = [&pr](double f, const std::wstring& what) {
      pr.fraction = f;
      pr.SetStatus(what);
    };
    const hp2models::Result r = hp2models::InstallModel(o);
    using S = hp2models::Status;
    const std::wstring d = i18n::T(r.detail.c_str());  // (a file name stays; "install folder" and the like are worded)
    std::wstring err;
    switch (r.status) {
      case S::Ok: break;
      case S::Cancelled: err = i18n::T(L"Import cancelled. Nothing was changed."); break;
      case S::OpenFailed: err = i18n::T(L"That folder or zip could not be read."); break;
      case S::Corrupt: err = i18n::F(L"The zip is damaged or incomplete ({0}). Download it again.", {d}); break;
      case S::Unsupported: err = i18n::F(L"This zip uses a feature the launcher does not read ({0}). Use the official .zip.", {d}); break;
      case S::Unsafe: err = i18n::F(L"The zip contains an unsafe file name ({0}). Nothing was installed.", {d}); break;
      case S::TooBig: err = i18n::F(L"The zip is larger than expected ({0}). Nothing was installed.", {d}); break;
      case S::Unknown: err = i18n::T(L"No supported upscale model was found there. Only the models listed by the launcher can be added."); break;
      case S::NotPinned: err = i18n::F(L"{0} cannot be verified yet, so it was not installed.", {d}); break;
      case S::Mismatch: err = i18n::F(L"{0} is not the expected file (damaged, incomplete or another version). Nothing was installed.", {d}); break;
      case S::WriteFailed: err = i18n::F(L"The model could not be installed ({0}). Nothing was changed.", {d}); break;
    }
    if (r.status == S::Ok) pr.SetStatus(i18n::T(L"Upscale model installed."));
    Finish(pr, err, window, done, static_cast<int>(r.status));
  });
  return true;
}

bool StartPthConvert(Progress& pr, const Paths& p, const Config& cfg, const fs::path& pth, void* window, unsigned done, bool setupPortable,
                     const hp2pth::DownloadFn& download) {
  if (!Begin(pr, Job::ModelImport)) return false;
  g_worker = std::thread([&pr, p, pth, window, done, py = fs::path(cfg.pythonPath), pn = fs::path(cfg.pnnxPath), setupPortable, download] {
    if (setupPortable && !hp2pth::RuntimeReady(p.data)) {  // the temporary Python tools (the player said Yes): download, verify, install
      hp2pth::Options po;
      po.dataRoot = p.data;
      po.download = download;
      po.cancel = &pr.cancel;
      po.progress = [&pr](double f, const std::wstring& what, const std::wstring& item) {
        pr.fraction = f * 0.7;  // (the conversion has the rest of the bar)
        pr.SetStatus(what == L"Downloading" ? i18n::F(L"Downloading {0}...", {item}) : what == L"Verifying" ? std::wstring(i18n::T(L"Verifying...")) : std::wstring(i18n::T(L"Setting up the temporary Python tools...")));
      };
      po.bytes = [&pr](std::uint64_t d, std::uint64_t t) {
        pr.bytes = d;
        pr.total = t;
      };
      const hp2pth::Result pr2 = hp2pth::Prepare(po);
      using PS = hp2pth::Status;
      const std::wstring pd = pr2.detail;
      std::wstring perr;
      switch (pr2.status) {
        case PS::Ok: break;
        case PS::Cancelled: perr = i18n::T(L"Import cancelled. Nothing was changed."); break;
        case PS::NotPinned: perr = i18n::T(L"The temporary Python tools are not pinned yet in this version, so they cannot be downloaded."); break;
        case PS::NetworkFailed: perr = i18n::F(L"Download failed: {0}. Try again.", {pd}); break;
        case PS::Mismatch: perr = i18n::F(L"{0} is not the expected file (damaged, incomplete or another version). Nothing was installed.", {pd}); break;
        case PS::WriteFailed: perr = i18n::F(L"The model could not be installed ({0}). Nothing was changed.", {pd}); break;
        case PS::ExtractFailed: case PS::PipFailed: case PS::LaunchFailed: perr = i18n::F(L"The temporary Python tools could not be set up ({0}).", {pd}); break;
      }
      if (!perr.empty()) {
        Finish(pr, perr, window, done, static_cast<int>(pr2.status));
        return;
      }
    }
    const hp2pth::Tools tools = hp2pth::ResolveTools(p.data, py, pn);  // configured paths win, then the portable runtime, else PATH
    hp2models::PthOptions o;
    o.pth = pth;
    o.dataRoot = p.data;
    o.script = p.dir / L"tools" / L"convert-pth-to-ncnn.ps1";
    o.python = tools.python;
    o.pnnx = tools.pnnx;
    o.cancel = &pr.cancel;
    o.progress = [&pr](double f, const std::wstring& what) {
      pr.fraction = f;
      pr.SetStatus(i18n::T(what == L"Converting" ? L"Converting the model (this can take several minutes)..." : what.c_str()));
    };
    const hp2models::PthResult r = hp2models::ConvertPth(o);
    using S = hp2models::PthStatus;
    using E = hp2models::ConvertExit;
    const std::wstring d = i18n::T(r.detail.c_str());  // (a file name stays; "install folder" and the like are worded)
    std::wstring err;
    switch (r.status) {
      case S::Ok: case S::OkPinned: break;
      case S::Cancelled: err = i18n::T(L"Import cancelled. Nothing was changed."); break;
      case S::ReadFailed: err = i18n::T(L"That .pth file could not be read."); break;
      case S::UnknownPth: err = i18n::T(L"This .pth is not one of the models the launcher can convert. Only the listed models can be added."); break;
      case S::NoPython: case S::NoPnnx:
        err = i18n::F(L"Needs Python with torch+spandrel and pnnx ({0} not found); see docs/research/upscale-models-integration.md. Set python_path / pnnx_path in launcher.ini or add them to PATH.",
                      {r.status == S::NoPython ? L"python" : L"pnnx"});
        break;
      case S::NoScript: err = i18n::F(L"The converter script is missing ({0}). Reinstall the launcher.", {d}); break;
      case S::LaunchFailed: err = i18n::F(L"The converter could not be started ({0}).", {d}); break;
      case S::TimedOut: err = i18n::T(L"The conversion took longer than 15 minutes and was stopped. Nothing was installed."); break;
      case S::ConvertFailed:
        if (r.exit == E::NoTorch) err = i18n::T(L"This Python has no torch and spandrel. Install them yourself; see docs/research/upscale-models-integration.md.");
        else if (r.exit == E::NoPython) err = i18n::T(L"Python was not found. Install Python 3 yourself; see docs/research/upscale-models-integration.md.");
        else if (r.exit == E::NoPnnx) err = i18n::T(L"pnnx was not found. Get it yourself; see docs/research/upscale-models-integration.md.");
        else err = i18n::F(L"The conversion failed ({0}). Nothing was installed.", {d});
        break;
      case S::BadOutput: err = i18n::F(L"The converter produced an unusable file ({0}). Nothing was installed.", {d}); break;
      case S::WriteFailed: err = i18n::F(L"The model could not be installed ({0}). Nothing was changed.", {d}); break;
    }
    if (r.status == S::Ok) pr.SetStatus(i18n::T(L"Upscale model converted locally and installed."));
    else if (r.status == S::OkPinned) pr.SetStatus(i18n::T(L"Upscale model installed."));
    Finish(pr, err, window, done, static_cast<int>(r.status));
  });
  return true;
}

bool StartUpscalerInstall(Progress& pr, const Paths& p, std::string_view id, const fs::path& localSource, void* window, unsigned done,
                          const hp2upscalers::DownloadFn& download, bool migrate, const fs::path& esrganFolder) {
  if (!Begin(pr, Job::UpscalerInstall)) return false;
  g_worker = std::thread([&pr, p, id = std::string(id), localSource, window, done, download, migrate, esrganFolder] {
    hp2upscalers::Options o;
    o.dataRoot = p.data;
    o.id = id;
    o.localSource = localSource;
    o.download = download;
    o.cancel = &pr.cancel;
    const upscalers::Upscaler* u = upscalers::Find(id);
    const std::wstring name = u ? Widen(u->display) : Widen(id);
    o.progress = [&pr, name](double f, const std::wstring& what) {
      pr.fraction = f;
      if (what == L"Downloading") pr.SetStatus(i18n::F(L"Downloading {0}...", {name}));
      else if (what == L"Verifying") pr.SetStatus(i18n::T(L"Verifying..."));
      else pr.SetStatus(i18n::T(L"Installing..."));
    };
    o.bytes = [&pr](std::uint64_t d, std::uint64_t t) {
      pr.bytes = d;
      pr.total = t;
    };
    const hp2upscalers::Result r = migrate ? hp2upscalers::MigrateLegacy(hp2upscalers::Places{p.data, p.dir, esrganFolder}, o) : hp2upscalers::Install(o);
    using S = hp2upscalers::Status;
    const std::wstring d = i18n::T(r.detail.c_str());  // (a file name stays; "install folder" and the like are worded)
    std::wstring err;
    switch (r.status) {
      case S::Ok: break;
      case S::Cancelled: err = localSource.empty() && !migrate ? i18n::T(L"Download cancelled. Nothing was changed.") : i18n::T(L"Import cancelled. Nothing was changed."); break;
      case S::NotDownloadable: err = i18n::T(L"This upscaler can only be imported."); break;
      case S::NetworkFailed: err = i18n::F(L"Download failed: {0}. Check your internet connection and try again.", {d}); break;
      case S::UnknownId: err = i18n::T(L"No supported upscale model was found there. Only the models listed by the launcher can be added."); break;
      case S::OpenFailed: err = i18n::T(L"That folder or zip could not be read."); break;
      case S::Corrupt: err = i18n::F(L"The zip is damaged or incomplete ({0}). Download it again.", {d}); break;
      case S::Unsupported: err = i18n::F(L"This zip uses a feature the launcher does not read ({0}). Use the official .zip.", {d}); break;
      case S::Unsafe: err = i18n::F(L"The zip contains an unsafe file name ({0}). Nothing was installed.", {d}); break;
      case S::TooBig: err = i18n::F(L"The zip is larger than expected ({0}). Nothing was installed.", {d}); break;
      case S::NotPinned: err = i18n::F(L"{0} cannot be verified yet, so it was not installed.", {d}); break;
      case S::Mismatch:
        if (localSource.empty() && !migrate && r.detail == L"zip") {
          err = i18n::T(L"The download is not the official file (SHA-256 differs). Nothing was installed. Try again.");
          break;
        }
        err = i18n::F(L"{0} is not the expected file (damaged, incomplete or another version). Nothing was installed.", {d}); break;
      case S::Incomplete: err = i18n::F(L"This is not the Real-ESRGAN ncnn-vulkan Windows build: {0} is missing.", {d}); break;
      case S::WriteFailed: err = i18n::F(L"The model could not be installed ({0}). Nothing was changed.", {d}); break;
    }
    if (r.status == S::Ok) pr.SetStatus(i18n::F(L"{0} installed.", {name}));
    Finish(pr, err, window, done, static_cast<int>(r.status));
  });
  return true;
}

int CountTextures(const fs::path& folder) {
  int n = 0;
  std::error_code ec;
  for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
    if (it->path().extension() == L".png") ++n;
  return n;
}

void CleanTexturePackTemp(const fs::path& replace) {
  // hp2-texup's own temporary files only. The killed upscaler may still hold a file for a moment: try again a few times.
  for (int attempt = 0; attempt < 50; ++attempt) {
    std::error_code ec;
    std::vector<fs::path> mine;
    for (fs::directory_iterator it(replace, ec), end; !ec && it != end; it.increment(ec)) {
      const std::wstring n = it->path().filename().wstring();
      if (it->is_directory(ec) && n.rfind(L".texup-work", 0) == 0) mine.push_back(it->path());
      else if (n.size() > 9 && n.compare(n.size() - 9, 9, L".png.part") == 0) mine.push_back(it->path());
    }
    bool left = false;
    for (const fs::path& f : mine) {
      fs::remove_all(f, ec);
      if (ec || fs::exists(f, ec)) left = true;
    }
    if (!left) return;
    Sleep(100);
  }
}

namespace {
// The Hardware Usage preset of this PC ([textures] hd_gen_usage): CPU threads and process priority for hp2-texup (its Real-ESRGAN
// batch sizes come from the video memory it finds itself).
// A missing key is Balanced (a fresh install); an unknown value is Balanced too but is reported: `problem` gets the text for the log.
hw::GenUsage UsageKind(const Paths& p, std::wstring* problem = nullptr) {
  const std::wstring raw = ReadIni(p, L"textures", L"hd_gen_usage");
  hw::GenUsage k = hw::kDefaultGenUsage;
  if (!raw.empty() && !hw::TryParseGenUsage(raw.c_str(), k) && problem)
    *problem = L"ERROR unknown hd_gen_usage \"" + raw + L"\" in launcher.ini [textures]: using balanced";
  return k;
}
// The presets are shares of the LOGICAL processors (16 logical: 14/12/9/7/4/2 threads).
hw::GenPreset UsagePreset(const Paths& p) { return hw::GenPresetFor(UsageKind(p), hw::LogicalCpus(), 0); }
// What hp2-texup gets on its command line: the key and the effective thread count, always explicit.
std::wstring UsageCommandLine(const Paths& p) { return HdGenUsageArgs(p, hw::LogicalCpus()); }

// Runs hp2-texup with `args` in a job object (Cancel, or closing the launcher, ends it and whatever it starts), at the priority
// of the Hardware Usage preset, its output into <game folder>\<logName> (without the "progress" lines) and line by line to `line`.
// Returns its exit code; -1 when it could not be started (`startError` then holds the Windows error).
int RunTexup(Progress& pr, const Paths& p, const std::wstring& args, const wchar_t* logName, const std::function<void(const std::string&)>& line,
             DWORD& startError) {
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  HANDLE readEnd = nullptr, writeEnd = nullptr;
  CreatePipe(&readEnd, &writeEnd, &sa, 0);
  SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
  STARTUPINFOW si{};
  si.cb = sizeof si;
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = si.hStdError = writeEnd;
  si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
  PROCESS_INFORMATION pi{};
  std::wstring cmd = L"\"" + p.texup.wstring() + L"\" " + args;
  // A job object around hp2-texup (and so the upscaler it starts): ending it (Cancel, closing the launcher) ends them all.
  HANDLE job = CreateJobObjectW(nullptr, nullptr);
  if (job) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof limit);
  }
  const BOOL started = CreateProcessW(p.texup.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                      CREATE_NO_WINDOW | CREATE_SUSPENDED | UsagePreset(p).priorityClass, nullptr, p.dir.c_str(), &si, &pi);
  CloseHandle(writeEnd);
  if (!started) {
    startError = GetLastError();
    CloseHandle(readEnd);
    if (job) CloseHandle(job);
    return -1;
  }
  if (job) AssignProcessToJobObject(job, pi.hProcess);  // (before it runs: whatever it starts is in the job too)
  ResumeThread(pi.hThread);
  std::thread ticker([&] {
    while (WaitForSingleObject(pi.hProcess, 100) == WAIT_TIMEOUT)
      if (pr.cancel) {
        if (job) TerminateJobObject(job, 1);
        else TerminateProcess(pi.hProcess, 1);
      }
  });
  std::error_code logEc;
  fs::create_directories(p.data, logEc);
  std::FILE* log = _wfopen((p.data / logName).c_str(), L"wb");
  // The log is flushed after every line: a run that is cancelled or killed (hours of generation) still leaves what it said. What the
  // launcher asked for goes first, an unknown hardware usage in launcher.ini is an error line there.
  const auto toLog = [&](const std::string& l) {
    if (!log) return;
    std::fprintf(log, "%s\n", l.c_str());
    std::fflush(log);
  };
  {
    std::wstring problem;
    const hw::GenUsage k = UsageKind(p, &problem);
    if (!problem.empty()) toLog("launcher: " + Narrow(problem));
    toLog("launcher: hardware usage " + Narrow(hw::GenUsageKey(k)) + ", " + std::to_string(hw::LogicalCpus()) + " logical processors; args: " + Narrow(args));
  }
  std::string pending, lastWork;
  const auto each = [&](const std::string& l) {
    if (l.rfind(std::string(hdprogress::kWorkPrefix), 0) == 0) lastWork = l;  // (throttled "work" lines: only the last one is logged)
    else if (l.rfind("progress ", 0) != 0) toLog(l);
    line(l);
  };
  char buffer[4096];
  DWORD got = 0;
  while (ReadFile(readEnd, buffer, sizeof buffer, &got, nullptr) && got) {
    pending.append(buffer, got);
    for (std::size_t nl; (nl = pending.find('\n')) != std::string::npos;) {
      std::string l = pending.substr(0, nl);
      if (!l.empty() && l.back() == '\r') l.pop_back();
      each(l);
      pending.erase(0, nl + 1);
    }
  }
  if (!pending.empty()) each(pending);
  if (!lastWork.empty()) toLog(lastWork);
  ticker.join();
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hProcess);
  CloseHandle(pi.hThread);
  CloseHandle(readEnd);
  if (job) CloseHandle(job);
  if (log) fclose(log);
  return static_cast<int>(code);
}
}  // namespace

namespace {
std::string IniValue(const fs::path& file, const char* key) {  // "key=value" of a small ini-like file ("" when absent)
  std::FILE* f = _wfopen(file.c_str(), L"rb");
  if (!f) return {};
  char line[512];
  const std::size_t n = std::strlen(key);
  std::string out;
  while (std::fgets(line, sizeof line, f))
    if (std::strncmp(line, key, n) == 0 && line[n] == '=') {
      out = line + n + 1;
      while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
      break;
    }
  std::fclose(f);
  return out;
}
}  // namespace

HdState ReadHdState(const Paths& p, const fs::path& texturesFolder) {
  HdState s;
  const fs::path root = texturesFolder.empty() ? p.textures : texturesFolder;
  wchar_t m[32] = {};
  GetPrivateProfileStringW(L"textures", L"hd_method", L"disc", m, 32, (p.data / L"hp2native.ini").c_str());
  const std::wstring method = m;
  s.method = method == L"realtime" ? 1 : method == L"hybrid" ? 2 : 0;
  const fs::path gen = root / L"replace" / L"disc" / L"generated.ini";
  if (const std::string sc = IniValue(gen, "scale"); !sc.empty()) s.scale = std::atoi(sc.c_str());
  if (const std::string ct = IniValue(gen, "count"); !ct.empty()) s.count = std::atoi(ct.c_str());
  s.upscaler = IniValue(gen, "upscaler");
  s.models = IniValue(gen, "models");
  s.uiToken = IniValue(gen, "upscaler.ui");
  s.worldToken = IniValue(gen, "upscaler.world");
  s.generated = s.scale > 0 && s.count > 0;
  std::error_code ec;
  s.extracted = fs::is_regular_file(root / L"disc" / L"manifest.ini", ec);
  return s;
}

int HdUpscalerSetting(const Paths& p) { return static_cast<int>(hdup::Parse(upscalers::LegacyKey(LoadUpscalerSetting(p)))); }

namespace {
hp2upscalers::Places PlacesOf(const Paths& p, const fs::path& esrganFolder) { return {p.data, p.dir, esrganFolder}; }
hp2upscalers::Places PlacesOf(const Paths& p) { return PlacesOf(p, fs::path(ReadIni(p, L"textures", L"esrgan_folder"))); }
}  // namespace

bool NomosInstalled(const Paths& p) { return !hp2upscalers::FindModelsDir(PlacesOf(p)).empty(); }

hp2upscalers::Places UpscalerPlaces(const Paths& p, const Config& c) { return PlacesOf(p, fs::path(c.esrganFolder)); }

upscalers::InstallState ProbeUpscaler(const Paths& p, const Config& c, std::string_view id) {
  const upscalers::Upscaler* u = upscalers::Find(id);
  return u ? hp2upscalers::Probe(UpscalerPlaces(p, c), *u) : upscalers::InstallState::NotInstalled;
}

upscalers::Pair EffectiveUpscalers(const Paths& p, const Config& c, bool haveTool) {
  const upscalers::Setting s = SettingOf(c);
  return upscalers::Demote(upscalers::EffectivePair(s.target, s.all, s.ui, s.world), haveTool, !hp2upscalers::FindModelsDir(UpscalerPlaces(p, c)).empty());
}

namespace {
// Which slots of the generated textures were made with another upscaler than the next Generate would use (bit 0 UI, bit 1 World).
unsigned UpscalerChangedMask(const Paths& p, bool haveTool, const fs::path& texturesFolder) {
  const fs::path root = texturesFolder.empty() ? p.textures : texturesFolder;
  const fs::path gen = root / L"replace" / L"disc" / L"generated.ini";
  std::error_code ec;
  if (!fs::is_regular_file(gen, ec)) return 0;
  const upscalers::Setting s = LoadUpscalerSetting(p);
  const upscalers::Pair eff = upscalers::Demote(upscalers::EffectivePair(s.target, s.all, s.ui, s.world), haveTool, NomosInstalled(p));
  return upscalers::ChangedMask(eff, upscalers::RecordedTokens(IniValue(gen, "upscaler"), IniValue(gen, "upscaler.ui"), IniValue(gen, "upscaler.world")));
}
}  // namespace

bool HdMethodChanged(const Paths& p, bool haveTool, const fs::path& texturesFolder) { return UpscalerChangedMask(p, haveTool, texturesFolder) != 0; }

bool StartHdGenerate(Progress& pr, const Paths& p, const fs::path& disc, const fs::path& esrgan, unsigned scale, bool force, void* window,
                     unsigned done, const fs::path& texturesFolder, bool fastGpu, bool upgrade, bool retryLow) {
  if (!Begin(pr, Job::HdGenerate)) return false;
  g_worker = std::thread([&pr, p, disc, esrgan, scale, force, window, done, texturesFolder, fastGpu, upgrade, retryLow] {
    const fs::path root = texturesFolder.empty() ? p.textures : texturesFolder;
    const fs::path originals = root / L"disc", replace = root / L"replace" / L"disc";
    if (p.texup.empty())
      return Finish(pr, L"hp2-texup.exe was not found next to the launcher. Install the game again (docs/GETTING-STARTED.md).", window, done);
    const unsigned sc = scale == 2 || scale == 8 ? scale : 4;
    const double startedAt = Clock();
    // One progress bar over three steps of hp2-texup: reading the disc (5 %), making the textures (80 %), preparing them (15 %).
    double from = 0, span = 0.05;
    std::string last;
    int made = 0, kept = 0, failed = 0, upscaled = 0, retried = 0, fellBack = 0, gpuRuns = 0, gpuRecovered = 0, gpuUnrecovered = 0;
    bool esrganSummary = false;
    bool madeSummary = false, prepSummary = false;
    unsigned prepared = 0;
    double mb = 0;
    int step = 0;
    std::wstring hardware;  // "14 threads, GPU: ..., -j 4:4:6, video memory 14336 MB": what hp2-texup reports it uses (telemetry line)
    auto line = [&](const std::string& l) {
      unsigned long long d = 0, t = 0;
      unsigned thr = 0, vram = 0;
      int jl = 0, jp = 0, js = 0, gpuIndex = 0, consumed = 0;
      if (pr.EtaFeed(l, Clock())) {
        // (hp2-texup's plan / work lines feed the ETA only: never the error message)
      } else if (std::sscanf(l.c_str(), "progress %llu %llu", &d, &t) == 2) {
        pr.bytes = d;
        pr.total = t;
        pr.fraction = from + (t ? span * static_cast<double>(d) / static_cast<double>(t) : 0.0);
        if (step == 1 && t) {
          std::wstring s = retryLow ? i18n::F(L"Retrying low-quality textures: {0} of {1}", {std::to_wstring(d), std::to_wstring(t)})
                                    : i18n::F(L"Making HD textures: {0} of {1}", {std::to_wstring(d), std::to_wstring(t)});
          if (!hardware.empty()) s += L" - " + hardware;
          pr.SetStatus(s);
        }
      } else if (std::sscanf(l.c_str(), "hp2-texup: telemetry threads=%u j=%d:%d:%d vram=%u gpu=%d name=%n", &thr, &jl, &jp, &js, &vram, &gpuIndex, &consumed) == 6 &&
                 consumed > 0) {
        hardware = i18n::F(L"Using {0}, GPU: {1}, -j {2}, video memory {3}",
                           {i18n::Plural(thr, L"1 thread", L"{0} threads", {std::to_wstring(thr)}), Widen(l.substr(static_cast<std::size_t>(consumed))),
                            std::to_wstring(jl) + L":" + std::to_wstring(jp) + L":" + std::to_wstring(js), FormatBytes(static_cast<std::uint64_t>(vram) << 20)});
      } else if (l.rfind("summary: ", 0) == 0) {
        // (the consolidated summary of hp2-texup: for the log only)
      } else if (std::sscanf(l.c_str(), "hp2-texup: %d textures upscaled with Real-ESRGAN, %d retried, %d fell back to Lanczos", &upscaled, &retried, &fellBack) == 3) {
        esrganSummary = true;
      } else if (std::sscanf(l.c_str(), "hp2-texup: gpu-failures: %d run(s) lost the GPU, %d texture(s) recovered by retries, %d could not be upscaled", &gpuRuns, &gpuRecovered, &gpuUnrecovered) == 3) {
        // (device lost, texup_health.h: shown with the final status)
      } else if (std::sscanf(l.c_str(), "hp2-texup: %d made, %d kept (already there), %d failed", &made, &kept, &failed) == 3) {
        madeSummary = true;
      } else if (l.rfind("prebuild: ", 0) == 0 && l.find(" prepared (") != std::string::npos) {
        unsigned bc = 0, raw = 0, reused = 0;
        prepSummary = std::sscanf(l.c_str(), "prebuild: %u prepared (%u BC7, %u RGBA8, %u reused)", &prepared, &bc, &raw, &reused) == 4;
        if (const auto at = l.find("; "); at != std::string::npos) std::sscanf(l.c_str() + at, "; %lf MB from", &mb);
      } else if (!l.empty()) {
        last = l;
      }
    };
    const auto cancelled = [&] {
      CleanTexturePackTemp(originals);  // (killed mid-write: half-written .part files and the work folder)
      CleanTexturePackTemp(replace);
      std::error_code ec;
      for (int attempt = 0; attempt < 20; ++attempt) {
        const fs::path part = texcache::CachePath(root).wstring() + L".part";
        if (!fs::exists(part, ec) || fs::remove(part, ec)) break;  // (hp2-texup's own unfinished cache file)
        Sleep(100);
      }
      return Finish(pr, L"Cancelled.", window, done);
    };
    DWORD startError = 0;
    const auto startFailed = [&] {
      return Finish(pr, i18n::F(L"hp2-texup.exe could not be started (Windows error {0}).", {std::to_wstring(startError)}), window, done);
    };
    // 1. the textures of the disc, at 1x (resumable; skipped when this disc was already read)
    pr.SetStatus(L"Reading your disc");
    step = 0;
    int code = RunTexup(pr, p, L"--extract \"" + disc.wstring() + L"\" \"" + originals.wstring() + L"\" --progress --threads " + std::to_wstring(UsagePreset(p).threads), L"extract.log", line, startError);
    if (code == -1) return startFailed();
    if (pr.cancel) return cancelled();
    if (code != 0) return Finish(pr, i18n::F(L"Reading the textures of the disc failed: {0} (details in extract.log)", {Widen(last)}), window, done);
    // 2. the HD textures: Real-ESRGAN for photographic textures when installed, else the built-in filter
    step = 1;
    from = 0.05;
    span = 0.80;
    pr.fraction = from;
    pr.SetStatus(L"Making HD textures");
    pr.EtaReset(hdeta::MakePriors(static_cast<int>(UsageKind(p)), sc));
    std::wstring args = L"\"" + originals.wstring() + L"\" \"" + replace.wstring() + L"\" --progress --scale " + std::to_wstring(sc) + (force ? L" --force " : L" ") + UsageCommandLine(p) + L" ";
    // The upscaling method ([textures] hd_upscaler, hd_upscaler.h): Standard adds nothing to the arguments of before.
    const upscalers::Setting upSet = LoadUpscalerSetting(p);
    const upscalers::Pair eff = upscalers::Demote(upscalers::EffectivePair(upSet.target, upSet.all, upSet.ui, upSet.world), !esrgan.empty(), NomosInstalled(p));
    args += hdup::Filter(upscalers::UsesTool(eff) ? hdup::Method::Standard : hdup::Method::Lanczos, !esrgan.empty(), L"\"" + esrgan.wstring() + L"\"", fastGpu);
    {  // the folder that holds the Nomos pair (the new tools\nomos8ksc, else the legacy upscale-models)
      fs::path mdir = hp2upscalers::FindModelsDir(PlacesOf(p));
      if (mdir.empty()) mdir = hp2models::ModelsDir(p.data);
      args += upscalers::PairArgs(eff, L"\"" + mdir.wstring() + L"\"");
    }
    const unsigned changedMask = UpscalerChangedMask(p, !esrgan.empty(), texturesFolder);
    // Only the method changed (same scale): redo just the textures whose model differs (--upgrade --retry-model-change).
    const bool modelChange = !force && changedMask != 0 &&
                             IniValue(replace / L"generated.ini", "scale") == std::to_string(sc);
    if ((upgrade || modelChange) && !force) args += L" --upgrade";
    if (modelChange) args += hdup::kRetryModelChange;
    // (never with a retry: it moves the old files first, and the other category would then be left without one)
    if (modelChange && !retryLow && changedMask == 1) args += L" --only-category ui";  // (only one slot changed: only that category is made again)
    // (--only-category world switches the logo pass off: old logos would be left, and Improve textures would stay)
    else if (modelChange && !retryLow && changedMask == 2 && (eff.ui == upscalers::kBuiltin || !texup::CountOldLogos(originals, replace)))
      args += L" --only-category world";
    if (retryLow && !esrgan.empty()) args += L" --retry-low-quality";
    code = RunTexup(pr, p, args, L"texup.log", line, startError);
    if (code == -1) return startFailed();
    if (pr.cancel) return cancelled();
    if (!madeSummary) return Finish(pr, i18n::F(L"Making the textures failed: {0} (details in texup.log)", {Widen(last)}), window, done);
    if (code != 0)
      return Finish(pr, i18n::F(L"Some textures failed: {0} (details in texup.log)",
                                {i18n::F(L"{0} made, {1} kept, {2} failed", {std::to_wstring(made), std::to_wstring(kept), std::to_wstring(failed)})}), window, done);
    // 3. the prepared cache (ADR 0024), so that the game loads the textures at once
    step = 2;
    from = 0.85;
    span = 0.15;
    pr.fraction = from;
    pr.SetStatus(L"Preparing");
    code = RunTexup(pr, p, L"--prebuild \"" + root.wstring() + L"\" --progress --threads " + std::to_wstring(UsagePreset(p).threads) + (upscalers::ProfileArg(eff).empty() ? std::wstring() : L" --profile " + Widen(upscalers::ProfileArg(eff))), L"prebuild.log", line, startError);
    if (code == -1) return startFailed();
    if (pr.cancel) return cancelled();
    if (!prepSummary) return Finish(pr, i18n::F(L"Preparing the textures failed: {0} (details in prebuild.log)", {Widen(last)}), window, done);
    // what this folder holds now: the next start of the launcher shows it
    {
      std::FILE* f = _wfopen((replace / L"generated.ini").c_str(), L"wb");
      if (f) {
        const std::string ext = IniValue(originals / L"manifest.ini", "disc");
        std::fprintf(f, "[generated]\nscale=%u\ncount=%d\ndisc=%s\nextractor=1\n%s", sc, CountTextures(replace), ext.c_str(), upscalers::IniLines(upSet.target, eff).c_str());
        std::fclose(f);
      }
    }
    std::wstring done_ = i18n::F(L"{0} textures prepared ({1}) in {2} s", {std::to_wstring(prepared), FormatBytes(static_cast<std::uint64_t>(mb * 1048576.0)),
                                                 std::to_wstring(static_cast<int>(Clock() - startedAt + 0.5))});
    if (esrganSummary)
      done_ += L"  ·  " + i18n::F(L"{0} upscaled with Real-ESRGAN, {1} retried, {2} fell back to Lanczos",
                                  {std::to_wstring(upscaled), std::to_wstring(retried), std::to_wstring(fellBack)});
    if (gpuUnrecovered > 0)  // (the graphics card lost its device and some textures stayed with the built-in filter: say so)
      done_ += L"  ·  " + i18n::F(L"{0} textures could not be upscaled by the GPU; they use the built-in filter instead (details in texup.log)", {std::to_wstring(gpuUnrecovered)});
    else if (gpuRuns > 0)
      done_ += L"  ·  " + i18n::F(L"{0} textures were redone after a graphics driver error", {std::to_wstring(gpuRecovered)});
    pr.SetStatus(done_);
    pr.fraction = 1;
    Finish(pr, L"", window, done);
  });
  return true;
}

// Clear HD Textures (ADR 0026): the owner's explicit exception to "never delete" - only what the launcher can make again from
// the disc is removed: the 1x originals it extracted (textures\disc), its generated replacements (textures\replace\disc), the
// real-time method's results (textures\replace\auto) and the prepared cache. Files are matched by kind (*.png, *.png.part,
// generated.ini, manifest.ini, .texup-work*), never whole folders blindly: anything else in them, the player's own files in
// textures\replace and textures\archive, screenshots, saves and hp2native.ini are not touched.
bool ClearHdTextures(const Paths& p, std::wstring& message, const fs::path& texturesFolder, hp2recycle::Status* status, bool allowPermanent) {
  const fs::path root = texturesFolder.empty() ? p.textures : texturesFolder;
  // The guard root of the Recycle Bin helper: the data root (the textures folder normally lives in it), else the textures root.
  const fs::path guard = hp2storage::IsInsideRoot(p.data, root) ? p.data : root;
  std::error_code ec;
  const auto ours = [](const fs::path& f) {
    std::wstring n = f.filename().wstring();
    std::transform(n.begin(), n.end(), n.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    const auto ends = [&](const wchar_t* s) { const std::size_t k = std::wcslen(s); return n.size() >= k && n.compare(n.size() - k, k, s) == 0; };
    return ends(L".png") || ends(L".png.part") || n == L"generated.ini" || n == L"manifest.ini";
  };
  std::vector<fs::path> batch, dirs;  // (batch: files and .texup-work folders for the Recycle Bin; dirs: the folders, removed if left empty)
  std::vector<std::uint64_t> sizes;
  for (const auto& d : hp2storage::kHdGeneratedDirs) {
    const fs::path dir = hp2storage::HdGeneratedPath(root, d);
    if (!fs::is_directory(dir, ec)) continue;
    dirs.push_back(dir);
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
      if (it->is_directory(ec)) {
        if (it->path().filename().wstring().rfind(L".texup-work", 0) == 0) batch.push_back(it->path()), sizes.push_back(0);  // (hp2-texup's own work folder)
      } else if (it->is_regular_file(ec) && ours(it->path())) {
        batch.push_back(it->path());
        sizes.push_back(fs::file_size(it->path(), ec));
      }
    }
  }
  const fs::path prepared = texcache::CachePath(root);
  for (const fs::path& f : {prepared, fs::path(prepared.wstring() + L".part")}) {
    if (!fs::is_regular_file(f, ec)) continue;
    batch.push_back(f);
    sizes.push_back(fs::file_size(f, ec));
  }
  const hp2recycle::Result r = hp2recycle::Recycle(guard, batch, allowPermanent);
  if (status) *status = r.status;
  if (r.status == hp2recycle::Status::NoRecycleBin) {
    message = i18n::T(L"This drive has no Recycle Bin, so the files would be deleted permanently. Nothing was removed.");
    return false;
  }
  if (r.status == hp2recycle::Status::Refused) {
    message = i18n::T(L"Some files are outside the data folder and were not touched. Nothing was removed.");
    return false;
  }
  std::uint64_t bytes = 0;
  std::size_t files = 0;
  for (std::size_t i = 0; i < batch.size(); ++i)
    if (std::find(r.failed.begin(), r.failed.end(), batch[i]) == r.failed.end() && !fs::is_directory(batch[i], ec)) bytes += sizes[i], ++files;
  for (const fs::path& dir : dirs) fs::remove(dir, ec);  // (only when empty: fails quietly otherwise)
  const bool ok = r.status == hp2recycle::Status::Ok;
  message = ok ? i18n::F(L"{0} generated files removed ({1} freed). Generate HD Textures makes them again from your disc.", {std::to_wstring(files), FormatBytes(bytes)})
               : i18n::F(L"Some generated files could not be removed ({0} removed).", {std::to_wstring(files)});
  return ok;
}

bool StartTextureCache(Progress& pr, const Paths& p, void* window, unsigned done, const fs::path& texturesFolder) {
  if (!Begin(pr, Job::TextureCache)) return false;
  g_worker = std::thread([&pr, p, window, done, texturesFolder] {
    if (p.texup.empty())
      return Finish(pr, L"hp2-texup.exe was not found next to the launcher. Install the game again (docs/GETTING-STARTED.md).", window, done);
    pr.SetStatus(L"Starting");
    const fs::path root = texturesFolder.empty() ? p.textures : texturesFolder;
    std::string last;
    unsigned prepared = 0, reused = 0;
    double mb = 0, seconds = 0;
    bool summary = false;
    auto line = [&](const std::string& l) {
      unsigned long long d = 0, t = 0;
      if (std::sscanf(l.c_str(), "progress %llu %llu", &d, &t) == 2) {
        pr.bytes = d;
        pr.total = t;
        pr.fraction = t ? static_cast<double>(d) / static_cast<double>(t) : 0;
        if (t) pr.SetStatus(i18n::F(L"Preparing textures: {0} of {1}", {std::to_wstring(d), std::to_wstring(t)}));
      } else if (l.rfind("prebuild: ", 0) == 0 && l.find(" prepared (") != std::string::npos) {
        unsigned bc = 0, raw = 0;
        summary = std::sscanf(l.c_str(), "prebuild: %u prepared (%u BC7, %u RGBA8, %u reused)", &prepared, &bc, &raw, &reused) == 4;
        if (const auto at = l.find("; "); at != std::string::npos) std::sscanf(l.c_str() + at, "; %lf MB from", &mb);
        if (const auto at = l.find(" PNG in "); at != std::string::npos) std::sscanf(l.c_str() + at, " PNG in %lf s", &seconds);
      } else if (!l.empty()) {
        last = l;
      }
    };
    DWORD startError = 0;
    std::wstring profile;  // the pair the generated textures were made with (generated.ini), so the cache header records it (ADR 0037)
    {
      const fs::path gen = root / L"replace" / L"disc" / L"generated.ini";
      const std::string hex = IniValue(gen, "profile");
      if (!hex.empty()) {
        const auto idOf = [](const std::string& token) { return token.substr(0, token.find('@')); };
        profile = L" --profile " + Widen(hex + ":" + std::to_string(upscalers::IndexOf(idOf(IniValue(gen, "upscaler.ui")))) + ":" +
                                         std::to_string(upscalers::IndexOf(idOf(IniValue(gen, "upscaler.world")))));
      }
    }
    const int code = RunTexup(pr, p, L"--prebuild \"" + root.wstring() + L"\" --progress" + profile, L"prebuild.log", line, startError);
    if (code == -1)
      return Finish(pr, i18n::F(L"hp2-texup.exe could not be started (Windows error {0}).", {std::to_wstring(startError)}), window, done);
    // Cancelled: hp2-texup was ended before renaming its "<cache>.part" (removed here, its own unfinished file); the earlier
    // cache, if any, is untouched.
    if (pr.cancel) {
      for (int attempt = 0; attempt < 20; ++attempt) {
        std::error_code ec;
        const fs::path part = texcache::CachePath(root).wstring() + L".part";
        if (!fs::exists(part, ec) || fs::remove(part, ec)) break;
        Sleep(100);
      }
      return Finish(pr, L"Cancelled.", window, done);
    }
    if (!summary) return Finish(pr, i18n::F(L"Preparing the textures failed: {0} (details in prebuild.log)", {Widen(last)}), window, done);
    const std::wstring text = i18n::F(L"{0} textures prepared ({1}) in {2} s",
                                      {std::to_wstring(prepared), FormatBytes(static_cast<std::uint64_t>(mb * 1048576.0)),
                                       std::to_wstring(static_cast<int>(seconds + 0.5))});
    pr.SetStatus(text);
    if (code != 0) return Finish(pr, i18n::F(L"Some textures could not be prepared: {0} (details in prebuild.log)", {text}), window, done);
    pr.fraction = 1;
    Finish(pr, L"", window, done);
  });
  return true;
}

void JoinWorker() {
  if (g_worker.joinable()) g_worker.join();
}

void* StartGame(const Paths& p, const fs::path& disc, std::wstring& error) {
  _wputenv_s(L"HP2_DATA_DIR", p.data.c_str());  // the game uses the launcher's data root (also when the two executables are in different folders)
  STARTUPINFOW si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  std::wstring cmd = L"\"" + p.game.wstring() + L"\" --rom \"" + disc.wstring() + L"\"";
  if (!CreateProcessW(p.game.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, p.game.parent_path().c_str(), &si, &pi)) {
    error = i18n::F(L"nfshp2.exe could not be started (Windows error {0}).", {std::to_wstring(GetLastError())});
    return nullptr;
  }
  CloseHandle(pi.hThread);
  AllowSetForegroundWindow(pi.dwProcessId);
  return pi.hProcess;
}

fs::path GameLogPath(const Paths& p) {
  return gamepaths::LogToRead(p.data, p.game.stem().wstring(), [](const fs::path& f) {
    std::error_code ec;
    return fs::exists(f, ec);
  });
}

std::wstring GameEndProblem(const Paths& p) {
  std::ifstream log(GameLogPath(p));
  std::string l, stopped, error, crash;
  while (std::getline(log, l)) {
    if (!l.empty() && l.back() == '\r') l.pop_back();
    if (l.rfind("Stopped: ", 0) == 0) stopped = l.substr(9);
    if (l.rfind("error: ", 0) == 0) error = l.substr(7);
    if (l.rfind("crash: ", 0) == 0) crash = l.substr(0, l.find("; "));  // what and where; the log has the rest
  }
  if (!error.empty()) return Widen(error);
  if (!crash.empty()) return Widen(crash);
  if (stopped.empty()) return L"The game ended without a message (it may have crashed).";
  if (stopped == "the window was closed") return L"";
  return Widen(stopped);
}

fs::path SavesFolder(const Paths& p) { return p.data / L"saves"; }

std::vector<SaveEntry> ListSaves(const Paths& p) {
  std::vector<SaveEntry> out;
  std::error_code ec;
  for (const auto& d : fs::directory_iterator(SavesFolder(p) / L"mc0", ec)) {
    SaveEntry s{d.path().filename().wstring()};
    s.time = ToTimeT(d.last_write_time(ec));
    if (d.is_directory(ec)) {
      for (const auto& f : fs::recursive_directory_iterator(d.path(), ec))
        if (f.is_regular_file(ec)) {
          s.bytes += f.file_size(ec);
          s.time = std::max(s.time, ToTimeT(f.last_write_time(ec)));
        }
    } else {
      s.bytes = d.file_size(ec);
    }
    out.push_back(s);
  }
  return out;
}

std::vector<SaveEntry> ListBackups(const Paths& p) {
  std::vector<SaveEntry> out;
  std::error_code ec;
  for (const auto& d : fs::directory_iterator(SavesFolder(p) / L"backups", ec)) {  // folders: manual and automatic backups
    if (!d.is_directory(ec) || d.path().extension() == L".part") continue;  // (.part: a copy that was cut short)
    SaveEntry s{d.path().filename().wstring()};
    s.path = d.path();
    s.time = ToTimeT(d.last_write_time(ec));
    for (const auto& f : fs::recursive_directory_iterator(d.path(), ec))
      if (f.is_regular_file(ec)) s.bytes += f.file_size(ec);
    out.push_back(s);
  }
  for (const auto& d : fs::directory_iterator(SavesFolder(p) / L"exports", ec)) {  // exported .zip files
    std::wstring ext = d.path().extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
    if (!d.is_regular_file(ec) || ext != L".zip") continue;
    SaveEntry s{d.path().filename().wstring()};
    s.path = d.path();
    s.time = ToTimeT(d.last_write_time(ec));
    s.bytes = d.file_size(ec);
    out.push_back(s);
  }
  std::sort(out.begin(), out.end(), [](const SaveEntry& a, const SaveEntry& b) { return a.time != b.time ? a.time > b.time : a.name > b.name; });
  return out;
}

bool BackupSaves(const Paths& p, std::wstring& message) {
  const fs::path saves = SavesFolder(p);
  if (ListSaves(p).empty()) {
    message = L"The memory card is empty: nothing to back up.";
    return false;
  }
  const std::wstring name = userdata::Stamp();
  if (!userdata::CopyTreeVerified(saves / L"mc0", saves / L"backups" / name / L"mc0", message)) return false;
  message = i18n::F(L"Backup saved: {0}", {name});
  return true;
}

bool ExportSaves(const Paths& p, std::wstring& message) {
  fs::path zip;
  if (!userdata::ExportCard(SavesFolder(p), zip, message)) return false;
  message = i18n::F(L"Backup exported: {0}", {zip.filename().wstring()});
  return true;
}

bool RestoreSaves(const Paths& p, const fs::path& source, std::wstring& message) {
  std::wstring kept;
  if (!userdata::RestoreCard(SavesFolder(p), source, kept, message)) return false;
  message = i18n::F(L"Restored the backup of {0}", {source.filename().wstring()});
  if (!kept.empty()) message += i18n::F(L" (the card as it was is kept: {0})", {kept});
  return true;
}

std::vector<fs::path> ListScreenshots(const Paths& p) {
  std::vector<fs::path> out;
  for (const hp2shots::Item& i : hp2shots::List(p.data / L"screenshots")) out.push_back(i.path);  // (newest first)
  return out;
}

std::wstring FormatBytes(std::uint64_t bytes) {
  wchar_t s[32];
  if (bytes >= (1ull << 30)) swprintf(s, 32, L"%.1f GB", static_cast<double>(bytes) / (1ull << 30));
  else if (bytes >= (1ull << 20)) swprintf(s, 32, L"%.1f MB", static_cast<double>(bytes) / (1ull << 20));
  else if (bytes >= 1024) swprintf(s, 32, L"%llu KB", static_cast<unsigned long long>(bytes / 1024));
  else swprintf(s, 32, L"%llu bytes", static_cast<unsigned long long>(bytes));
  return s;
}

std::wstring FormatAgo(std::int64_t time) {
  const std::int64_t d = std::time(nullptr) - time;
  if (d < 90) return i18n::T(L"just now");
  if (d < 3600) return i18n::F(L"{0} min ago", {std::to_wstring(d / 60)});
  if (d < 86400) return i18n::F(L"{0} h ago", {std::to_wstring(d / 3600)});
  if (d < 86400 * 2) return i18n::T(L"yesterday");
  if (d < 86400 * 45) return i18n::F(L"{0} days ago", {std::to_wstring(d / 86400)});
  if (d < 86400 * 75) return i18n::T(L"a month ago");
  return i18n::F(L"{0} months ago", {std::to_wstring(d / (86400 * 30))});
}

std::wstring FormatDuration(std::int64_t seconds) {
  if (seconds < 60) return i18n::T(L"less than a minute");
  const std::int64_t h = seconds / 3600, m = (seconds % 3600) / 60;
  return h ? i18n::F(L"{0} h {1} min", {std::to_wstring(h), std::to_wstring(m)}) : i18n::F(L"{0} min", {std::to_wstring(m)});
}

// ---- profiles ----
namespace {
const wchar_t* ProfileSection(profiles::Kind k) { return k == profiles::Kind::Ps2 ? L"profile_ps2" : L"profile_enhanced"; }
}  // namespace

profiles::Values ReadLiveValues() {
  profiles::Values v;
  v.set = ui::Load();
  const std::wstring ini = userdata::IniPath().wstring();
  v.hdTextures = GetPrivateProfileIntW(L"textures", L"replace", 1, ini.c_str()) != 0 ? 1 : 0;
  v.textSharp = GetPrivateProfileIntW(L"graphics", L"text_sharp", 1, ini.c_str()) != 0 ? 1 : 0;
  return v;
}

bool ReadStoredProfile(const Paths& p, profiles::Kind kind, profiles::Values& out) {
  const wchar_t* sec = ProfileSection(kind);
  if (ReadIniInt(p, sec, L"stored") != 1) return false;
  out = profiles::Values{};
  for (int i = 0; i < ui::SettingCount(); ++i) {
    const ui::SettingInfo& s = ui::Setting(i);
    if (!profiles::Controlled(s.field)) continue;
    const std::wstring v = ReadIni(p, sec, s.key);
    if (s.field == &ui::Settings::resolution) out.set.resolution = ui::LoadResolution(sec, Ini(p), out.set.resolution);  // (auto_scale.h)
    else if (!v.empty()) out.set.*s.field = std::clamp(_wtoi(v.c_str()), 0, s.count - 1);
  }
  const std::wstring hd = ReadIni(p, sec, L"hd_textures"), ts = ReadIni(p, sec, L"text_sharp");
  if (!hd.empty()) out.hdTextures = _wtoi(hd.c_str()) != 0 ? 1 : 0;
  if (!ts.empty()) out.textSharp = _wtoi(ts.c_str()) != 0 ? 1 : 0;
  return true;
}

void StoreProfile(const Paths& p, profiles::Kind kind, const profiles::Values& v) {
  const wchar_t* sec = ProfileSection(kind);
  for (int i = 0; i < ui::SettingCount(); ++i) {
    const ui::SettingInfo& s = ui::Setting(i);
    if (s.field == &ui::Settings::resolution) ui::SaveResolution(v.set, sec, Ini(p));
    else if (profiles::Controlled(s.field)) WriteIni(p, sec, s.key, std::to_wstring(v.set.*s.field));
  }
  WriteIni(p, sec, L"hd_textures", std::to_wstring(v.hdTextures));
  WriteIni(p, sec, L"text_sharp", std::to_wstring(v.textSharp));
  WriteIni(p, sec, L"stored", L"1");
}

bool WriteLiveValues(const profiles::Values& v) {
  const fs::path ini = userdata::IniPath();
  fs::path temp = ini;
  temp += L".new";
  std::error_code ec;
  fs::create_directories(ini.parent_path(), ec);
  if (fs::exists(ini, ec)) fs::copy_file(ini, temp, fs::copy_options::overwrite_existing, ec);
  else fs::remove(temp, ec);
  if (ec) return false;
  for (int i = 0; i < ui::SettingCount(); ++i) {
    const ui::SettingInfo& s = ui::Setting(i);
    if (s.field != &ui::Settings::resolution) WritePrivateProfileStringW(L"graphics", s.key, std::to_wstring(v.set.*s.field).c_str(), temp.c_str());
  }
  ui::SaveResolution(v.set, L"graphics", temp.wstring());
  WritePrivateProfileStringW(L"textures", L"replace", v.hdTextures ? L"1" : L"0", temp.c_str());
  WritePrivateProfileStringW(L"graphics", L"text_sharp", v.textSharp ? L"1" : L"0", temp.c_str());
  return userdata::ReplaceIfChanged(ini, temp);
}

void OpenFolder(const fs::path& folder) {
  std::error_code ec;
  fs::create_directories(folder, ec);
  ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void OpenUrl(const wchar_t* url) { ShellExecuteW(nullptr, L"open", url, nullptr, nullptr, SW_SHOWNORMAL); }

}  // namespace launcher
