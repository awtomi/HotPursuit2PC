// Local branding artwork: the title logo and one hero background are read from the player's OWN disc at run time, upscaled x4
// (alpha-aware Lanczos3, lanczos.h) and kept as PNGs in <data root>\branding\ on this PC only. Nothing from the disc is ever
// committed, packaged or uploaded (package-release.ps1 refuses a release that contains it). The UI falls back to its drawn art
// when the files are absent or [launcher] use_disc_art is 0.
#pragma once

#include <filesystem>
#include <string>

#include "tasks.h"

namespace branding {
namespace fs = std::filesystem;

inline constexpr int kScale = 4;
inline constexpr int kToolVersion = 1;  // bump when the sources, the filter or the output change: the files are made again

enum class Result { Done, UpToDate, NoDisc, MissingArt, Cancelled, WriteFailed };
struct Outcome {
  Result result = Result::NoDisc;
  std::wstring detail;  // what went wrong, for the log / the screen (empty on success)
};

// File names inside the branding folder.
inline const wchar_t* LogoFile() { return L"title-logo.png"; }
inline const wchar_t* HeroFile() { return L"hero.png"; }
inline const wchar_t* ManifestFile() { return L"manifest.txt"; }
inline fs::path Folder(const fs::path& dataRoot) { return dataRoot / L"branding"; }

// Reads the logo and the hero from the disc at `discRoot` (a folder holding NFSHP2\ZDIR.BIN and ZZDATA.BIN; an ISO the launcher
// extracted is such a folder), writes title-logo.png, hero.png and manifest.txt into `outDir` (each through a temp file and a
// rename; the manifest last). Idempotent: when manifest.txt matches this disc's records and tool version and both PNGs exist,
// nothing is read or written (UpToDate) unless `force`. Reports progress through `pr` (fraction, status; honours pr.cancel).
Outcome Extract(const fs::path& discRoot, const fs::path& outDir, launcher::Progress& pr, bool force = false);

// True when `outDir` holds both PNGs and a manifest (no disc needed): what the UI checks before it uses the artwork.
bool Available(const fs::path& outDir);

}  // namespace branding
