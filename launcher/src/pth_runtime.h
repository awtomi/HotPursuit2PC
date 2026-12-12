// Portable .pth conversion runtime (ADR 0039 addendum). The .pth import (tools/convert-pth-to-ncnn.ps1) needs Python + torch + spandrel + pnnx.
// Instead of asking the player to install them, the launcher can, AFTER an explicit confirmation, download a pinned portable toolchain into
// <data root>\tmp\pth-runtime\ (never the system temp), use it only for the conversion and then offer to delete that folder.
//
// Pinned manifest: every file has an https url, a size and a SHA-256. A component with an empty hash (or url) is "unpinned": while any
// component is unpinned the whole feature reports NotPinned and the Download path is hidden (the same rule as upscalers::Downloadable).
// No hash is ever invented: see docs/research/pth-portable-runtime.md for how the lockfile is completed.
// No UI and no i18n here: statuses carry a detail for the caller to word. The download is injected (tests never touch the network).
#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hp2pth {
namespace fs = std::filesystem;

enum class Kind { PythonEmbed, PipWheel, Wheel };

struct Component {
  const char* name;     // display name
  const char* url;      // https url; "" = not resolved yet
  std::uint64_t size;   // bytes; 0 = unknown
  const char* sha256;   // lower-case hex (64 chars); "" = unpinned
  Kind kind;
};

// Windows amd64, CPython 3.12. Verified pins only; the rest stays empty on purpose (STILL UNPINNED).
inline constexpr Component kManifest[] = {
    {"Python 3.12.10 (embeddable)", "https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip", 11133606,
     "" /* python.org publishes MD5 fe8ef205f2e9c3ba44d0cf9954e1abd3 only: SHA-256 not known */, Kind::PythonEmbed},
    {"pip (wheel)", "", 0, "", Kind::PipWheel},
    {"torch 2.15.0", "https://files.pythonhosted.org/packages/74/0b/a57c0b58a64b7a197dc40fc464bb96c0de867f95a2b1cbb3ec9e54414fde/torch-2.15.0-cp312-cp312-win_amd64.whl",
     126738207, "f2bd0a3709a7493a6ef2ac5a654111242a854439f7558f910b6b653b56f7504d", Kind::Wheel},
    {"torchvision 0.29.2", "https://files.pythonhosted.org/packages/cf/9a/a728c3af061bff5e0c8a8389b6dfe99646f8290a2f6a5f8fb624a0c15b92/torchvision-0.29.2-py3-none-win_amd64.whl",
     1379121, "5812c312d4401c3587a045fa4c6228d982ebc4faa9b472275d11afe5852e24f9", Kind::Wheel},
    {"pnnx 20261020", "https://files.pythonhosted.org/packages/e8/51/1b30523f85f9482f55f3f4f11ad8f4a37db7c8773d66625cceb2973c5c60/pnnx-20261020-py3-none-win_amd64.whl",
     18662314, "cde5381cdebbef5d3e0e796e824ed02e2e1dfd075731921a3b3653514c518309", Kind::Wheel},
    {"spandrel 0.4.2", "https://files.pythonhosted.org/packages/74/31/411ea965835534c43d4b98d451968354876e0e867ea1fd42669e4cca0732/spandrel-0.4.2-py3-none-any.whl",
     320811, "6c93e3ecbeb0e548fd2df45a605472b34c1614287c56b51bb33cdef7ae5235b5", Kind::Wheel},
    {"einops 0.8.2", "https://files.pythonhosted.org/packages/2a/09/f8d8f8f31e4483c10a906437b4ce31bdf3d6d417b73fe33f1a8b59e34228/einops-0.8.2-py3-none-any.whl",
     65638, "54058201ac7087911181bfec4af6091bb59380360f069276601256a76af08193", Kind::Wheel},
    // ---- STILL UNPINNED (no wheel / hash yet) ----
    {"numpy", "", 0, "", Kind::Wheel},
    {"safetensors", "", 0, "", Kind::Wheel},
    {"Pillow", "", 0, "", Kind::Wheel},
    {"typing_extensions", "", 0, "", Kind::Wheel},
    {"sympy", "", 0, "", Kind::Wheel},
    {"mpmath", "", 0, "", Kind::Wheel},
    {"networkx", "", 0, "", Kind::Wheel},
    {"jinja2", "", 0, "", Kind::Wheel},
    {"MarkupSafe", "", 0, "", Kind::Wheel},
    {"fsspec", "", 0, "", Kind::Wheel},
    {"filelock", "", 0, "", Kind::Wheel},
    {"setuptools", "", 0, "", Kind::Wheel},
};

// What the confirmation dialog says (approximate totals).
inline constexpr unsigned kApproxDownloadMb = 170;
inline constexpr unsigned kApproxDiskMb = 450;

// ---- manifest logic (pure) ----
bool IsHex64(std::string_view s);  // 64 lower-case hex digits
// https url, a size and a 64-hex hash.
bool Pinned(const Component& c);
bool AllPinned(std::span<const Component> m);
std::vector<std::string> UnpinnedNames(std::span<const Component> m);
std::string HostOf(std::string_view url);       // "files.pythonhosted.org"; "" for a non-https url
bool AllowedHost(std::string_view host);        // python.org, pypi.org / files.pythonhosted.org, bootstrap.pypa.io, github
std::string FileNameOf(const Component& c);     // the last url segment (the on-disk name); "" when no url
// Every https url of the manifest is on an allowed host and has a usable file name (unpinned entries without a url are skipped).
bool ManifestSane(std::span<const Component> m);
std::uint64_t KnownBytes(std::span<const Component> m);

enum class Availability { Ready, NotPinned };  // Ready: the Download path may be offered
Availability Evaluate(std::span<const Component> m);

// ---- entry gate (dialog-state logic) ----
enum class Gate {
  UseExisting,   // a portable runtime is already installed: convert directly
  NotPinned,     // "runtime not pinned yet": no download is offered
  AskConfirm,    // show the confirmation dialog; nothing is downloaded before an explicit Yes
};
Gate EntryGate(std::span<const Component> m, bool runtimeReady);

enum class CleanupMode { Ask, Always, Never };
CleanupMode ParseCleanupMode(std::string_view s);  // "always" / "never" / anything else: Ask
enum class CleanupAction { None, Ask, DeleteNow };
// After a conversion that succeeded, failed or was cancelled: what to do with the temporary folder.
CleanupAction PlanCleanup(bool folderExists, CleanupMode mode);

// ---- paths ----
fs::path RuntimeDir(const fs::path& dataRoot);       // <data>\tmp\pth-runtime
fs::path DownloadDir(const fs::path& dataRoot);      // ...\dl
fs::path PythonDir(const fs::path& dataRoot);        // ...\python
fs::path PythonExe(const fs::path& dataRoot);        // ...\python\python.exe
fs::path ReadyMarker(const fs::path& dataRoot);      // ...\ready.ini (written last)
fs::path FindPnnx(const fs::path& dataRoot);         // pnnx.exe inside the portable python; empty: none
bool RuntimeReady(const fs::path& dataRoot);         // marker + python.exe + pnnx.exe
// The python/pnnx to run: the player's configured paths win, then the portable runtime (when ready), else empty (-> PATH).
struct Tools {
  fs::path python, pnnx;
  bool portable = false;
};
Tools ResolveTools(const fs::path& dataRoot, const fs::path& configuredPython, const fs::path& configuredPnnx);
// The python312._pth the installer writes: the pip wheel (relative path) + site-packages enabled.
std::string PthFileText(std::string_view pipWheelFile);

// ---- hashing / verification ----
std::string Sha256Hex(std::span<const std::uint8_t> data);  // lower-case hex of in-memory data ("" on failure)
enum class Verify { Ok, NotPinned, Missing, SizeMismatch, HashMismatch };
Verify VerifyBytes(std::span<const std::uint8_t> data, const Component& c);
Verify VerifyFile(const fs::path& file, const Component& c);

// ---- guarded deletion of the temporary folder ----
// True only for exactly <data>\tmp\pth-runtime: lexically and really inside the data root, and the folder itself is no link / junction.
bool IsRuntimeDir(const fs::path& dataRoot, const fs::path& dir);
enum class Removal { Removed, NotThere, Refused, Failed };
// Removes the runtime folder (std::filesystem::remove_all) only when IsRuntimeDir holds and nothing inside is a symlink / junction;
// otherwise Refused and nothing is touched.
Removal RemoveRuntime(const fs::path& dataRoot, const fs::path& dir);
std::uint64_t FolderBytes(const fs::path& dir);  // for the "free N MB" wording; 0 when missing

// ---- download + verify, install ----
using DownloadFn = std::function<bool(const std::string& url, const fs::path& dest, const std::atomic<bool>& cancel,
                                      const std::function<void(std::uint64_t done, std::uint64_t total)>& progress, std::string& error)>;
enum class Status { Ok, Cancelled, NotPinned, NetworkFailed, Mismatch, WriteFailed, ExtractFailed, PipFailed, LaunchFailed };
struct Options {
  fs::path dataRoot;
  std::span<const Component> manifest = kManifest;  // injectable (tests)
  DownloadFn download;                               // required
  std::atomic<bool>* cancel = nullptr;
  std::function<void(double fraction, const std::wstring& what, const std::wstring& item)> progress;  // what: Downloading / Verifying / Installing
  std::function<void(std::uint64_t, std::uint64_t)> bytes;
  unsigned pipTimeoutMs = 20 * 60 * 1000;
};
struct Result {
  Status status = Status::Ok;
  std::wstring detail;  // the component (Mismatch / NetworkFailed) or a tail of output
};
// Downloads every missing component into <runtime>\dl, verifying size + SHA-256 of each. A file that fails verification is the only thing
// deleted (the partial file inside the runtime folder); an already verified file is reused (no second download).
Result Fetch(const Options& o);
// Fetch, then: extract the embeddable Python, write python312._pth, `python -m pip install --no-index --no-deps <wheels>`, write the marker.
// No network after the downloads.
Result Prepare(const Options& o);

}  // namespace hp2pth
