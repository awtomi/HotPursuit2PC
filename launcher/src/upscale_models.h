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

// TODO(hashes): the SHA-256 and sizes of the converted 4xNomos8kSC ncnn pair are NOT pinned: they must be computed from the release
// asset `4xNomos8kSC-ncnn.zip` once it is published (brief 5). Until then a Known entry with an empty hash is never installable (every
// import of it is refused as NotPinned). Do NOT invent values here.
inline constexpr Known kKnownModels[] = {
    {"4xNomos8kSC-x4", "Nomos8kSC 4x", "CC BY 4.0 (Helaman)", {"4xNomos8kSC-x4.param", 0, ""}, {"4xNomos8kSC-x4.bin", 0, ""}},
};

inline bool IsPinned(const Known& k) {
  return k.param.sha256 && k.bin.sha256 && *k.param.sha256 && *k.bin.sha256 && k.param.size && k.bin.size;
}

inline fs::path ModelsDir(const fs::path& dataRoot) { return dataRoot / L"upscale-models"; }

// The .param of an installed allowlisted model `id` (both files present, non-empty, the size of the allowlist when pinned);
// empty path: not installed. Cheap (no hashing): the hash was checked when it was installed.
fs::path FindUpscaleModel(const fs::path& dataRoot, std::string_view id, std::span<const Known> allow = kKnownModels);
// Same for a table entry.
bool IsInstalled(const fs::path& dataRoot, const Known& k);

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

}  // namespace hp2models
