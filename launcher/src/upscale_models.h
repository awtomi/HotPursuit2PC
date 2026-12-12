// Extra upscale models (docs/research/upscale-models-integration.md sections 2 and 4): a CLOSED allowlist of ncnn model pairs
// (<name>.param + <name>.bin) identified by size and SHA-256, and the import that installs a verified pair into
// <data root>\upscale-models\ (outside tools\realesrgan, which the Real-ESRGAN import replaces as a whole).
// No UI and no i18n here: Result carries a status and a detail for the caller to word.
// Licence rule: only permissive / CC-BY entries may ever be listed. Non-commercial models (UltraSharp, ClearReality: CC BY-NC-SA)
// are never listed, so they are refused as "unknown model"; there is deliberately no override.
#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace hp2models {
namespace fs = std::filesystem;

struct FileSpec {
  const char* name;           // plain file name inside the models folder (<data>/upscale-models)
  std::uint64_t size;         // bytes
  const char* sha256;         // lower-case hex (64 chars); "" = not pinned yet
};
struct Known {
  const char* id;             // the name hp2-texup gets as --model (equals the file basename)
  const char* display;        // "Nomos8kSC 4x"
  const char* license;        // "CC BY 4.0 (Helaman)"
  FileSpec param, bin;
};

// Pinned from the converted ncnn pair that hp2-texup runs (upscale-models/ncnn-run/models). A Known entry with an empty hash is never
// installable (refused as NotPinned).
inline constexpr Known kKnownModels[] = {
    {"4xNomos8kSC-x4", "Nomos8kSC 4x", "CC BY 4.0 (Helaman)",
     {"4xNomos8kSC-x4.param", 102765, "3203034dfbcb3f1b26b7766598f2c78b809bea4e27c150f93dff66d841c29974"},
     {"4xNomos8kSC-x4.bin", 33424520, "a6a3eab6a7854104caca349596171d06ad49585c49a19cf0e5f10d73e98ea5f9"}},
};

// A CLOSED list of the PyTorch weights the launcher will convert locally: identified by SHA-256 and size of the source file, so only the
// known (CC BY) Nomos8kSC weights are ever fed to the user's python/pnnx. `id` names the Known entry the conversion produces.
struct KnownPth {
  const char* id;             // equals Known::id
  const char* sha256;         // lower-case hex of the .pth
  std::uint64_t size;         // bytes
};
inline constexpr KnownPth kKnownPth[] = {
    {"4xNomos8kSC-x4", "07a7ccd6443d012d528999cd77e40c7d265aaf1f656c499b37936e49603a0b1d", 67010245},
};

inline bool IsPinned(const Known& k) {
  return k.param.sha256 && k.bin.sha256 && *k.param.sha256 && *k.bin.sha256 && k.param.size && k.bin.size;
}

inline fs::path ModelsDir(const fs::path& dataRoot) { return dataRoot / L"upscale-models"; }

// The .param of an installed allowlisted model `id` (both files present, non-empty, the size of the allowlist when pinned);
// empty path: not installed. Cheap (no hashing): the hash was checked when it was installed.
fs::path FindUpscaleModel(const fs::path& dataRoot, std::string_view id, std::span<const Known> allow = kKnownModels);
// Same for a table entry.
bool IsInstalled(const fs::path& dataRoot, const Known& k, std::span<const KnownPth> allowPth = kKnownPth);

enum class Status {
  Ok,
  Cancelled,
  OpenFailed,    // the source cannot be read
  Corrupt,       // not a zip / damaged zip (detail: entry)
  Unsupported,   // zip feature not read (detail: entry)
  Unsafe,        // unsafe entry name or a link
  TooBig,        // zip caps
  Unknown,       // no allowlisted model in the source (an unknown or non-allowed model)
  NotPinned,     // the model is in the table but its hashes are not pinned yet: refused
  Mismatch,      // a file has the right name but not the pinned size / SHA-256 (truncated, other conversion): detail = file name
  WriteFailed,   // the destination could not be written; nothing is left half-installed
};

struct Options {
  fs::path source;                    // a folder or a .zip
  fs::path dataRoot;                  // <data root>; staging and destination live inside it
  std::span<const Known> allow = kKnownModels;  // injectable (tests)
  std::atomic<bool>* cancel = nullptr;
  std::function<void(double, const std::wstring&)> progress;  // worker thread; may be empty
};

struct Result {
  Status status = Status::Ok;
  std::wstring detail;
  std::string id;           // the installed model (Status::Ok)
};

Result InstallModel(const Options& o);

// ---- direct .pth import (tools/convert-pth-to-ncnn.ps1; the allowlist kKnownPth is declared above) ----
// The entry whose SHA-256 (case-insensitive) and size match; null: an unknown .pth (refused).
const KnownPth* MatchPth(std::string_view sha256, std::uint64_t size, std::span<const KnownPth> allow = kKnownPth);

// A produced pair is plausible: .bin over 1 MB, .param's first line is the ncnn magic 7767517. (Size/hash of a locally converted pair
// may differ from the pinned one: pnnx / torch versions, fp16 vs fp32.)
bool PlausiblePair(const fs::path& param, const fs::path& bin);

// Provenance note <models dir>\<id>.converted.ini ([converted] source_pth_sha256=..., converted=1) written next to a locally converted
// pair whose bytes differ from the pinned ones. True when the note exists, says converted=1 and names an allowlisted .pth.
bool IsConvertedLocally(const fs::path& modelsDir, std::string_view id, std::span<const KnownPth> allow = kKnownPth);

// Windows command-line quoting of one argument (CommandLineToArgvW rules): spaces, quotes and trailing backslashes are safe.
std::wstring QuoteArg(const std::wstring& a);
// "<host>" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "<script>" -Pth ... -OutDir ... [-Python ...] [-Pnnx ...]
std::wstring BuildConvertCommand(const fs::path& host, const fs::path& script, const fs::path& pth, const fs::path& outDir, const fs::path& python,
                                 const fs::path& pnnx);

// The converter's exit codes (documented in tools/convert-pth-to-ncnn.ps1).
enum class ConvertExit { Ok, OkDiffers, WrongPth, BadArgs, PthUnreadable, NoPython, NoTorch, NoPnnx, TraceFailed, PnnxFailed, Unknown };
ConvertExit MapConvertExit(int code);
inline bool ConvertProduced(ConvertExit e) { return e == ConvertExit::Ok || e == ConvertExit::OkDiffers; }

// python.exe / pnnx.exe looked up on PATH only (never the current folder); empty: not found. Called when the player clicks, not at start-up.
fs::path FindOnPath(const std::wstring& exeName);

struct RunResult {
  bool started = false;
  bool timedOut = false;
  bool cancelled = false;
  unsigned long exitCode = 0;
  std::wstring tail;          // the last part of the process output (for messages)
};
// Runs `commandLine` hidden (own job object: the whole tree dies on timeout / cancel), output captured to `logFile`.
RunResult RunHidden(const std::wstring& commandLine, const fs::path& logFile, unsigned timeoutMs, std::atomic<bool>* cancel);

enum class PthStatus {
  Ok,            // installed from a converted pair (note written)
  OkPinned,      // the converted pair equals the pinned one: a normal install
  Cancelled,
  ReadFailed,    // the .pth cannot be read
  UnknownPth,    // not in kKnownPth
  NoPython,      // python not configured / not on PATH
  NoPnnx,
  NoScript,      // tools\convert-pth-to-ncnn.ps1 missing
  LaunchFailed,
  TimedOut,
  ConvertFailed, // the script failed (detail: exit code + tail)
  BadOutput,     // files missing / implausible
  WriteFailed,
};
struct PthOptions {
  fs::path pth;
  fs::path dataRoot;                  // staging: <data>\tmp, destination: <data>\upscale-models
  fs::path script;                    // convert-pth-to-ncnn.ps1
  fs::path host;                      // powershell.exe (injectable: tests use a fake .cmd)
  fs::path python, pnnx;              // configured paths; empty: PATH
  std::span<const KnownPth> allowPth = kKnownPth;
  std::span<const Known> allow = kKnownModels;
  unsigned timeoutMs = 15 * 60 * 1000;
  std::atomic<bool>* cancel = nullptr;
  std::function<void(double, const std::wstring&)> progress;
};
struct PthResult {
  PthStatus status = PthStatus::Ok;
  std::wstring detail;
  std::string id;
  ConvertExit exit = ConvertExit::Unknown;
};
PthResult ConvertPth(const PthOptions& o);
// The staged->installed step alone (pure file work): `staging` holds <id>.param/.bin; installs into <dataRoot>\upscale-models.
PthResult InstallConverted(const fs::path& staging, const fs::path& dataRoot, const KnownPth& src, std::span<const Known> allow = kKnownModels);

}  // namespace hp2models
