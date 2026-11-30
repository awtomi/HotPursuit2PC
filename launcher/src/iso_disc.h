// Reads a disc image (ISO 9660) directly, so the launcher can take the user's own .iso without mounting it: validates that
// it is the supported disc and extracts its files into the game folder. No Windows API besides the C++ library; the
// image is only ever read. Plain 2048-byte sectors (.iso) and raw 2352/2336-byte sectors (.bin, .img) are understood.
#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

namespace launcher {

enum class IsoError {
  None,
  Unreadable,   // the file cannot be opened or a read failed
  NotIso,       // no ISO 9660 volume in it
  Corrupt,      // the directory structure points outside the image or is malformed
  NoSystemCnf,  // an ISO volume, but not a PlayStation 2 disc
  OtherRegion,  // another game or edition: IsoImage::bootCode holds its code
  NoExecutable, // SYSTEM.CNF names a file the image does not hold
  Cancelled,
  WriteFailed,  // the destination could not be written
  NoSpace,      // not enough free space at the destination
};

struct IsoEntry {
  std::string path;  // relative, '/' separated, without ";1"
  bool dir = false;
  std::uint64_t lba = 0;  // first sector (the data is contiguous: no multi-extent files on PS2 discs)
  std::uint64_t size = 0;
};

class IsoImage {
 public:
  // Opens and parses the volume (directories only; no file data is read). Sets `error`.
  bool Open(const std::filesystem::path& file, IsoError& error);
  // Opens, then requires a PlayStation 2 disc whose boot file is `expectedCode` (e.g. "SLUS_203.62").
  bool OpenDisc(const std::filesystem::path& file, const std::string& expectedCode, IsoError& error);

  const std::vector<IsoEntry>& Entries() const { return entries_; }
  const IsoEntry* Find(const std::string& path) const;  // case-insensitive
  std::string bootCode;                                 // from SYSTEM.CNF ("SLUS_203.62", ""), set by OpenDisc
  std::uint64_t TotalBytes() const;                     // of all files

  // Reads `n` bytes of a file from `from`. False on a read error.
  bool Read(const IsoEntry& e, std::uint64_t from, void* out, std::size_t n);
  // Reads a whole (small) file.
  bool ReadAll(const IsoEntry& e, std::vector<unsigned char>& out);
  // Writes every file under `to` (created). `progress(done, total)` returns false to cancel. `failed` names the file at fault.
  IsoError Extract(const std::filesystem::path& to, const std::function<bool(std::uint64_t, std::uint64_t)>& progress,
                   std::string& failed);

 private:
  bool ReadSector(std::uint64_t lba, unsigned char* out2048);
  bool ReadDirectory(const std::string& prefix, std::uint32_t lba, std::uint32_t size, int depth, IsoError& error);

  std::ifstream in_;
  std::uint64_t fileSize_ = 0;
  std::uint32_t sectorSize_ = 2048, dataOffset_ = 0;
  std::vector<IsoEntry> entries_;
};

}  // namespace launcher
