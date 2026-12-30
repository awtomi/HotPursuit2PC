// The last step of a portable copy's update: the verified zip goes next to the program, where the player unzips it. Left in
// <data>\updates\downloads (what Clean Caches empties) it invites unzipping it there.
#pragma once
#include <filesystem>
#include <string>

#include "updater.h"

namespace update {

// Moves `zip` into `programDir` (a copy checked by its SHA-256 when the folders are on different drives); an earlier file of the same
// name is replaced. Returns where the zip is now: `zip` itself when the folder cannot be written.
inline fs::path PlaceNextToProgram(const fs::path& zip, const fs::path& programDir) {
  std::error_code ec;
  const fs::path target = programDir / zip.filename();
  if (fs::equivalent(zip, target, ec)) return zip;
  fs::rename(zip, target, ec);
  if (!ec) return target;
  fs::path part = target;
  part += L".part";
  std::string a, b;
  if (fs::copy_file(zip, part, fs::copy_options::overwrite_existing, ec) && Sha256File(zip, a) && Sha256File(part, b) && a == b) {
    fs::rename(part, target, ec);
    if (!ec) return target;
  }
  fs::remove(part, ec);  // (our own unfinished copy)
  return zip;
}

}  // namespace update
