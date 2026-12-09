// The screenshots manager's pure logic (no GUI): listing the screenshots folder newest first, the multi-selection model of the
// thumbnail grid (Ctrl / Shift click, Select all), rename validation, and the "is this really a screenshot of that folder" guard
// used before a per-file delete (folders, links and files from anywhere else are never accepted).
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hp2shots {
namespace fs = std::filesystem;

struct Item {
  fs::path path;
  std::uint64_t bytes = 0;
  fs::file_time_type time{};
};

// .png / .bmp / .jpg (any case) of `folder` itself, no sub-folders, newest first (ties by name). A missing folder is an empty list.
std::vector<Item> List(const fs::path& folder);
std::uint64_t TotalBytes(const std::vector<Item>& items);
bool IsImageName(const fs::path& p);

// True when `file` is a regular (non-link) image file whose parent is exactly `folder`.
bool IsShotOf(const fs::path& folder, const fs::path& file);

// The selection of the grid. Indices refer to the list the grid shows; Resize drops what no longer exists.
class Selection {
 public:
  void Resize(int n);
  void Clear();
  bool Has(int i) const;
  int Count() const { return count_; }
  int Size() const { return static_cast<int>(on_.size()); }
  void Toggle(int i);
  void SelectAll();
  bool AllSelected() const { return !on_.empty() && count_ == Size(); }
  // plain: only i; ctrl: toggles i; shift: the range from the anchor to i (added to the selection with ctrl, else replacing it).
  void Click(int i, bool ctrl, bool shift);
  std::vector<int> Indices() const;
  int Anchor() const { return anchor_; }

 private:
  std::vector<char> on_;
  int count_ = 0;
  int anchor_ = -1;
};

enum class RenameResult { Ok, Empty, BadChars, Reserved, TooLong, Exists, Unchanged };

// `typed` is the new name with or without the extension; the original's extension is always kept. On Ok `finalName` is the file
// name to use (stem + the original extension). Refused: empty, path separators or characters Windows forbids, trailing dot or
// space, reserved device names (CON, NUL, COM1...), more than 120 characters, a different existing file of that name.
RenameResult ValidateRename(const fs::path& original, const std::wstring& typed, std::wstring* finalName);

// Renames inside the original's folder without overwriting anything. Returns the validation result (Ok = done; Exists also when
// the system refused the rename).
RenameResult Rename(const fs::path& original, const std::wstring& typed, fs::path* newPath = nullptr);

}  // namespace hp2shots
