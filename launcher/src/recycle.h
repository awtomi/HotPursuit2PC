// Deletes into the Windows Recycle Bin (ADR 0026 addendum). Every path must stay inside the data root (hp2storage::IsInsideRoot:
// the root itself and anything outside, also through links, is refused and then NOTHING is touched). No dialogs of its own: the
// launcher asks first. When the volume has no Recycle Bin (removable, network, bin disabled) the call returns NoRecycleBin and
// deletes nothing; only an explicit allowPermanent = true (after the UI warned and the player confirmed) deletes for good.
#pragma once
#include <filesystem>
#include <vector>

namespace hp2recycle {
namespace fs = std::filesystem;

enum class Status {
  Ok,             // every path went to the Recycle Bin (or, with allowPermanent on a bin-less volume, was deleted)
  Refused,        // at least one path is outside the data root (or is the root): nothing was touched
  NoRecycleBin,   // the volume has no Recycle Bin and allowPermanent was false: nothing was touched
  Failed,         // some paths could not be removed (see `failed`)
};

struct Result {
  Status status = Status::Ok;
  int moved = 0;
  std::vector<fs::path> failed;  // paths still present afterwards
  bool permanent = false;        // they were deleted for good (no bin + allowPermanent)
};

// Test seam (never called by the launcher): when on, the guard/target logic runs as usual but the deletion is permanent and only
// allowed for paths under a ".cache/scratch" folder (anything else is Refused), so test runs leave nothing in the Recycle Bin.
void SetTestMode(bool on);

// True when deleting on the volume of `p` goes to a Recycle Bin (fixed drive and SHQueryRecycleBinW answers for it).
bool HasRecycleBin(const fs::path& p);

// Moves the (existing) paths to the Recycle Bin; missing paths count as done. See Status.
Result Recycle(const fs::path& dataRoot, const std::vector<fs::path>& paths, bool allowPermanent = false);

}  // namespace hp2recycle
