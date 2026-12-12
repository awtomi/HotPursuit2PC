// Upscaler install flow (ADR 0037 section B7): probe the install state of a registry entry, and install one (download or import) into
// <data root>\tools\<id>\ with progress, SHA-256 verification, staging and a swap that never leaves a half install:
//   0.00-0.70 download (only when no local source; https, one automatic retry on a network error)
//   0.70-0.75 zip SHA-256        0.75-0.92 extract (own zip reader, zip-slip / bomb guards)
//   0.92-0.97 every pinned file's size + SHA-256, or the tool's ValidateInstall
//   0.97-1.00 swap: the old tools\<id> goes to tools\_to_delete\<id>-<stamp>, the staged one is renamed in, install.ini is written last.
// No UI and no i18n here: Result carries a status and a detail for the caller to word. The download itself is injected (DownloadFn), so the
// whole flow is tested against a local fake file source; the launcher binds update::Download. Nothing about the player is sent.
#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>

#include "upscaler_registry.h"

namespace hp2upscalers {
namespace fs = std::filesystem;
using namespace upscalers;

// <data>\tools and <data>\tools\<id>
fs::path ToolsRoot(const fs::path& dataRoot);
fs::path InstallDir(const fs::path& dataRoot, std::string_view id);
fs::path InstallIni(const fs::path& dataRoot, std::string_view id);
bool WriteInstallIni(const fs::path& dir, const Upscaler& u, std::string_view zipSha256);
bool ReadInstallVersion(const fs::path& dir, std::string& version);  // false: no install.ini

// Where the legacy installs live (readable, never moved by the probe).
struct Places {
  fs::path dataRoot;
  fs::path launcherDir;   // <launcher folder>: tools\realesrgan
  fs::path esrganFolder;  // the folder the user chose for the tool (may be empty)
};
// The Real-ESRGAN tool exe the launcher would run: new install > the user's folder > <launcher>\tools\realesrgan; empty: none.
fs::path FindToolExe(const Places& pl);
// The folder that holds the Nomos .param/.bin to pass as --models-dir: new install > <data>\upscale-models; empty: none.
fs::path FindModelsDir(const Places& pl);
// Size-only probe (no hashing). `table` is injectable (tests).
InstallState Probe(const Places& pl, const Upscaler& u, std::span<const Upscaler> table = kRegistry);

enum class Status {
  Ok,
  Cancelled,
  UnknownId,         // not in the registry, or the built-in entry
  NotDownloadable,   // no local source and the entry has no pinned url + zip hash
  NetworkFailed,     // detail: the error text
  OpenFailed,        // the local source cannot be read
  Corrupt,
  Unsupported,
  Unsafe,
  TooBig,
  Mismatch,          // the zip hash, or a pinned file's size / hash (detail: what)
  NotPinned,         // a file the entry lists has no hash pinned
  Incomplete,        // the package does not hold what the entry needs (detail: the missing item)
  WriteFailed,       // the previous install is unchanged
};

// Streams `url` to `dest` (writing dest + ".part", renaming when complete). false + `error` on failure; must honour `cancel`.
using DownloadFn = std::function<bool(const std::string& url, const fs::path& dest, const std::atomic<bool>& cancel,
                                      const std::function<void(std::uint64_t done, std::uint64_t total)>& progress, std::string& error)>;

struct Options {
  fs::path dataRoot;
  std::string id;
  fs::path localSource;                         // a .zip or an already extracted folder; empty: download
  std::span<const Upscaler> table = kRegistry;  // injectable (tests)
  DownloadFn download;                          // required when localSource is empty
  std::atomic<bool>* cancel = nullptr;
  std::function<void(double fraction, const std::wstring& what)> progress;  // worker thread; may be empty
  std::function<void(std::uint64_t done, std::uint64_t total)> bytes;       // download bytes; may be empty
  bool testFailSwap = false;   // tests only: fail the rename of the staged install after the old one was moved aside
  bool testFailIni = false;    // tests only: fail writing install.ini after the swap
};
struct Result {
  Status status = Status::Ok;
  std::wstring detail;
  fs::path installDir;
  fs::path previous;      // where the previous install went (empty: there was none)
  fs::path rejected;      // a download that failed its hash, moved to _to_delete
  bool retried = false;   // the download was retried once
};
Result Install(const Options& o);

// The legacy copy of `u` the probe reports as Legacy: the Real-ESRGAN tool folder (the user's chosen one, else <launcher>\tools\realesrgan) or
// the folder with the pinned model files (<data>\upscale-models). Empty: none.
fs::path LegacySource(const Places& pl, const Upscaler& u);
// "Move to tools folder": COPIES the legacy install into <data>\tools\<id>\ through Install (staging, verification, install.ini last, which also gets a
// `migrated_from=` line). The original is never moved, changed or deleted; the new install then wins over it. o.id / dataRoot / table / cancel /
// progress are used; Status::Incomplete (detail "legacy") when there is no legacy copy.
Result MigrateLegacy(const Places& pl, const Options& o);

}  // namespace hp2upscalers
