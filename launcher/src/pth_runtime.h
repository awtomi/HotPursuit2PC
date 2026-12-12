// Portable .pth conversion runtime (ADR 0039 addendum). The .pth import (tools/convert-pth-to-ncnn.ps1) needs Python + torch + spandrel + pnnx.
// Instead of asking the player to install them, the launcher can, AFTER an explicit confirmation, download a pinned portable toolchain into
// <data root>\tmp\pth-runtime\ (never the system temp), use it only for the conversion and then offer to delete that folder.
//
// Pinned manifest: every file has an https url, a size and a SHA-256. A component with an empty hash (or url) is "unpinned": while any
// component is unpinned the whole feature reports NotPinned and the Download path is hidden (the same rule as upscalers::Downloadable).
// The shipped manifest is fully pinned; no hash is ever invented: see docs/research/pth-portable-runtime.md for how the lockfile is updated.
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

// Windows amd64, CPython 3.12. Every entry is pinned from the PyPI JSON "urls" entry (digests.sha256) of the exact file. The Python embed
// SHA-256 was computed locally from the download (its MD5 matched python.org's fe8ef205f2e9c3ba44d0cf9954e1abd3).
inline constexpr Component kManifest[] = {
    {"Python 3.12.10 (embeddable)", "https://www.python.org/ftp/python/3.12.10/python-3.12.10-embed-amd64.zip", 11133606,
     "4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3", Kind::PythonEmbed},
    {"pip 26.3.1 (wheel)", "https://files.pythonhosted.org/packages/81/58/267b69da183283de67d6f1567dca30b7725f556a5a96451a096e426097e4/pip-26.3.1-py3-none-any.whl",
     1951159, "5a08f47025d7d2502ca1434017098ba9ad26ab253cbfde8065aa4accc0d22afb", Kind::PipWheel},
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
    // Dependency closure (requires_dist, no extras). mpmath is held at 1.3.0 because sympy 1.14.0 requires mpmath<1.4.
    {"numpy 2.5.5", "https://files.pythonhosted.org/packages/d1/71/b1ce51834c21020d189332979d38ba7350eb6cd7ca8c8ec424a663b0ca6f/numpy-2.5.5-cp312-cp312-win_amd64.whl",
     12580189, "919eb420662b0b4ba34889df503f3d5329775b0c1d5f7e5f5af4fba8315b1e30", Kind::Wheel},
    {"safetensors 0.8.0", "https://files.pythonhosted.org/packages/1b/6d/3fba214c1e5e0f69991677ec3bc17023f0421776975e1de0c682dca475e2/safetensors-0.8.0-cp310-abi3-win_amd64.whl",
     355540, "096ec1a98435df7beb08853bb5aa9081a84f23d0adc67ed1a0a10550f608373f", Kind::Wheel},
    {"Pillow 13.0.0", "https://files.pythonhosted.org/packages/ff/cd/73a79ecdc822076002eb24b5e1e4a530b0bb5310fcb6d239abbec877110b/pillow-13.0.0-cp312-cp312-win_amd64.whl",
     7272166, "ff3fe9eb621fbb9db4c4be33ab946f6bac5f98ab50ca8d3260503653656c961b", Kind::Wheel},
    {"typing_extensions 4.16.0", "https://files.pythonhosted.org/packages/49/d3/b8441a820a491ddfc024b0b0cf0393375b75ea13866d9c66727e54c2fc80/typing_extensions-4.16.0-py3-none-any.whl",
     45571, "481caa481374e813c1b176ada14e97f1f67a4539ce9cfeb3f350d78d6370c2e8", Kind::Wheel},
    {"sympy 1.14.0", "https://files.pythonhosted.org/packages/a2/09/77d55d46fd61b4a135c444fc97158ef34a095e5681d0a6c10b75bf356191/sympy-1.14.0-py3-none-any.whl",
     6299353, "e091cc3e99d2141a0ba2847328f5479b05d94a6635cb96148ccb3f34671bd8f5", Kind::Wheel},
    {"mpmath 1.3.0", "https://files.pythonhosted.org/packages/43/e3/7d92a15f894aa0c9c4b49b8ee9ac9850d6e63b03c9c32c0367a13ae62209/mpmath-1.3.0-py3-none-any.whl",
     536198, "a0b2b9fe80bbcd81a6647ff13108738cfb482d481d826cc0e02f5b35e5c88d2c", Kind::Wheel},
    {"networkx 3.7", "https://files.pythonhosted.org/packages/7e/cd/fe58041e9011f307c490e3e17dd48cc516448f7c698a3f2d9d9d65d7e6a8/networkx-3.7-py3-none-any.whl",
     2142205, "e3fd2c13a7814cee3746340d8d7f8598a67f16a58bf47fb7f8793fab6efca1b0", Kind::Wheel},
    {"jinja2 3.1.6", "https://files.pythonhosted.org/packages/62/a1/3d680cbfd5f4b8f15abc1d571870c5fc3e594bb582bc3b64ea099db13e56/jinja2-3.1.6-py3-none-any.whl",
     134899, "85ece4451f492d0c13c5dd7c13a64681a86afae63a5f347908daf103ce6d2f67", Kind::Wheel},
    {"MarkupSafe 3.0.4", "https://files.pythonhosted.org/packages/3f/bf/62495e180b7000aaf30000fff849e933f74264638057176cf46852500adc/markupsafe-3.0.4-cp312-cp312-win_amd64.whl",
     14303, "11935df9bf455ed0c04eb87bcd720f02b1fe5e02128a9430f23aed6f93336fc7", Kind::Wheel},
    {"fsspec 2026.9.0", "https://files.pythonhosted.org/packages/6c/c0/a98505f18594f1bce828bb159cec0fcf9860562f1a2c85913409fc8f3d9e/fsspec-2026.9.0-py3-none-any.whl",
     221738, "8dd6e646e99ea382bd85f97a45e6b526a442d79423a7dc673f1e2756d05fcb5f", Kind::Wheel},
    {"filelock 4.5.1", "https://files.pythonhosted.org/packages/44/5d/bbfbb4081910aea682908901ccceb34158e6bc97f575c75e9841b4037946/filelock-4.5.1-py3-none-any.whl",
     249241, "45cc800b5371a30a688357e39462584ea36dfacc1409aa6e9fc384de395922aa", Kind::Wheel},
    {"setuptools 84.2.1", "https://files.pythonhosted.org/packages/ef/55/6dc6d6bb953bdfc52519a0059592c52b6e3b8ad51cf8256dffceb55b0610/setuptools-84.2.1-py3-none-any.whl",
     876263, "ca140b45d5325a9478f880e351484f62fef15f336462e449ca0c03c873d589c2", Kind::Wheel},
};

// What the confirmation dialog says (approximate totals).
inline constexpr unsigned kApproxDownloadMb = 195;  // manifest total is about 191 MB
inline constexpr unsigned kApproxDiskMb = 800;     // wheels kept in dl + installed copy (estimate)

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

// ---- capability probe: a python / pnnx only counts when it can really convert (a PATH "python" may be the Store stub or lack torch) ----
enum class Probe { Missing, Stub, Lacks, Ok };  // Lacks: runs but `import torch, spandrel` failed / timed out
bool IsWindowsAppsStub(const fs::path& python);  // ...\WindowsApps\python*.exe: never run
// Maps a finished probe process to Ok / Lacks (exit 0 and the last output token is "ok").
Probe ClassifyProbe(bool started, bool timedOut, unsigned long exitCode, std::wstring_view tail);
struct ProbeRun {
  bool started = false, timedOut = false;
  unsigned long exitCode = 0;
  std::wstring tail;
};
using ProbeRunner = std::function<ProbeRun(const std::wstring& commandLine, unsigned timeoutMs)>;
constexpr unsigned kProbeTimeoutMs = 20000;
// Missing: empty / no file. Stub: Store alias (not run). Else runs `<python> -I -c "import torch, spandrel, sys; print('ok')"` through `run`.
// Only Ok / Stub are cached (per lower-cased path, process lifetime): a Lacks result is re-checked after the player installs the packages.
Probe ProbePython(const fs::path& python, const ProbeRunner& run);
Probe ProbePnnx(const fs::path& pnnx);  // Missing or Ok (the exe exists)
ProbeRunner DefaultProbeRunner(const fs::path& dataRoot);  // hidden process, own job object, log under <data>\tmp

enum class Plan {
  UseExisting,  // configured / PATH tools passed the probe
  UseRuntime,   // the portable runtime is ready: convert directly
  OfferRuntime, // no usable tools: ask for the portable runtime
  ErrorPython,  // a configured python_path failed the probe
  ErrorPnnx,    // a configured pnnx_path is missing
};
struct PlanInput {
  bool pythonConfigured = false, pnnxConfigured = false;  // python_path / pnnx_path set by the player (they always win)
  bool runtimeReady = false;
  Probe python = Probe::Missing, pnnx = Probe::Missing;   // of the configured path, else of the PATH candidate
};
struct Decision {
  Plan plan = Plan::OfferRuntime;
  bool foundUnusable = false;  // OfferRuntime only: a Python / pnnx exists on this PC but cannot be used (worded in the dialog)
};
Decision DecidePlan(const PlanInput& in);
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
