// Safe cleanup of the launcher's regenerable caches, with sizes. Only two places are ever touched, both inside the player's data root:
//   <root>\cache\shaders\   compiled shader bytecode (*.bin, *.tmp, *.part): the game compiles them again at the next start
//   <root>\updates\downloads\   the installer or zip the launcher downloaded (*-setup.exe, *-win64.zip, *.part), nothing else in it
// Everything else (saves, screenshots, textures, hp2native.ini, launcher.ini, logs) is never listed and never removed. Like Clear HD
// Textures this is an explicit exception to "never delete", for regenerable files only; the UI asks for confirmation first.
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "recycle.h"

namespace cacheclean {
namespace fs = std::filesystem;

// Total size of the regular files under `dir` (0 when it does not exist). Symbolic links and junctions are not followed.
std::uint64_t FolderSize(const fs::path& dir);

struct Entry {
  fs::path folder;        // one of the two folders above
  std::wstring label;     // "Shader cache", "Update downloads" (English source text for i18n)
  std::uint64_t bytes = 0;
  std::vector<fs::path> files;  // what Clean would remove (direct children only)
};

// What could be cleaned under `dataRoot` (folders that do not exist or hold nothing of ours are left out).
std::vector<Entry> Scan(const fs::path& dataRoot);
std::uint64_t Total(const std::vector<Entry>& e);

// Sends the listed files (each re-checked: a regular file, inside one of the two folders, of a cache extension) to the Recycle
// Bin (recycle.h). Returns the bytes freed; `failed` (when given) counts files that could not be removed. `status` (when given)
// is NoRecycleBin when the volume has none and allowPermanent is false: nothing was deleted, the UI must warn and ask first.
std::uint64_t Clean(const fs::path& dataRoot, const std::vector<Entry>& e, int* failed = nullptr, hp2recycle::Status* status = nullptr,
                    bool allowPermanent = false);

}  // namespace cacheclean
