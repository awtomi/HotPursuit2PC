// Drag and drop onto the launcher: what a set of dropped paths is (pure; the caller fills in "is a folder" from the file system).
#pragma once
#include <cwctype>
#include <string>
#include <vector>

namespace dropclass {

enum class Kind { None, Folder, Iso, Unsupported, Multiple };

struct Item {
  std::wstring path;
  bool isDir = false;
};

// Disc images the launcher reads directly (iso_disc.h): .iso, .bin, .img (case-insensitive).
inline bool IsImageName(const std::wstring& path) {
  const std::size_t dot = path.find_last_of(L'.');
  const std::size_t sep = path.find_last_of(L"\\/");
  if (dot == std::wstring::npos || (sep != std::wstring::npos && dot < sep)) return false;
  std::wstring ext = path.substr(dot);
  for (auto& c : ext) c = static_cast<wchar_t>(std::towlower(c));
  return ext == L".iso" || ext == L".bin" || ext == L".img";
}

inline Kind Classify(const std::vector<Item>& items) {
  if (items.empty()) return Kind::None;
  if (items.size() > 1) return Kind::Multiple;
  if (items[0].isDir) return Kind::Folder;
  return IsImageName(items[0].path) ? Kind::Iso : Kind::Unsupported;
}

}  // namespace dropclass
