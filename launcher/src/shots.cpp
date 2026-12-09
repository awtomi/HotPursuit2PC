#include "shots.h"

#include <algorithm>
#include <cwctype>

namespace hp2shots {

namespace {
std::wstring Lower(std::wstring s) {
  std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  return s;
}
bool Reserved(const std::wstring& stem) {
  std::wstring base = Lower(stem.substr(0, stem.find(L'.')));  // (CON.txt is CON too)
  while (!base.empty() && base.back() == L' ') base.pop_back();
  static const wchar_t* const names[] = {L"con", L"prn", L"aux", L"nul"};
  for (const wchar_t* n : names)
    if (base == n) return true;
  if (base.size() == 4 && (base.rfind(L"com", 0) == 0 || base.rfind(L"lpt", 0) == 0) && base[3] >= L'1' && base[3] <= L'9') return true;
  return false;
}
}  // namespace

bool IsImageName(const fs::path& p) {
  const std::wstring e = Lower(p.extension().wstring());
  return e == L".png" || e == L".bmp" || e == L".jpg";
}

std::vector<Item> List(const fs::path& folder) {
  std::vector<Item> out;
  std::error_code ec;
  for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code e2;
    const fs::directory_entry& f = *it;
    if (!IsImageName(f.path()) || !f.is_regular_file(e2) || e2) continue;
    Item i;
    i.path = f.path();
    i.bytes = f.file_size(e2);
    if (e2) i.bytes = 0;
    i.time = f.last_write_time(e2);
    out.push_back(std::move(i));
  }
  std::sort(out.begin(), out.end(), [](const Item& a, const Item& b) {
    if (a.time != b.time) return a.time > b.time;
    return a.path.filename().wstring() < b.path.filename().wstring();
  });
  return out;
}

std::uint64_t TotalBytes(const std::vector<Item>& items) {
  std::uint64_t n = 0;
  for (const Item& i : items) n += i.bytes;
  return n;
}

bool IsShotOf(const fs::path& folder, const fs::path& file) {
  std::error_code ec;
  if (folder.empty() || file.empty() || !IsImageName(file)) return false;
  const fs::file_status st = fs::symlink_status(file, ec);
  if (ec || !fs::is_regular_file(st)) return false;  // (a link, a folder or a missing file)
  const fs::path parent = file.parent_path();
  if (parent.empty() || !fs::exists(folder, ec) || ec) return false;
  const bool same = fs::equivalent(parent, folder, ec);
  return same && !ec;
}

void Selection::Resize(int n) {
  on_.resize(static_cast<std::size_t>(std::max(0, n)), 0);
  count_ = static_cast<int>(std::count(on_.begin(), on_.end(), static_cast<char>(1)));
  if (anchor_ >= n) anchor_ = -1;
}
void Selection::Clear() {
  std::fill(on_.begin(), on_.end(), static_cast<char>(0));
  count_ = 0;
  anchor_ = -1;
}
bool Selection::Has(int i) const { return i >= 0 && i < Size() && on_[static_cast<std::size_t>(i)] != 0; }
void Selection::Toggle(int i) {
  if (i < 0 || i >= Size()) return;
  char& c = on_[static_cast<std::size_t>(i)];
  c = c ? 0 : 1;
  count_ += c ? 1 : -1;
  anchor_ = i;
}
void Selection::SelectAll() {
  std::fill(on_.begin(), on_.end(), static_cast<char>(1));
  count_ = Size();
}
void Selection::Click(int i, bool ctrl, bool shift) {
  if (i < 0 || i >= Size()) return;
  if (shift && anchor_ >= 0) {
    if (!ctrl) {
      std::fill(on_.begin(), on_.end(), static_cast<char>(0));
      count_ = 0;
    }
    const int a = std::min(anchor_, i), b = std::max(anchor_, i);
    for (int k = a; k <= b; ++k)
      if (!on_[static_cast<std::size_t>(k)]) {
        on_[static_cast<std::size_t>(k)] = 1;
        ++count_;
      }
    return;  // (the anchor stays: the next Shift click extends from the same place)
  }
  if (ctrl) return Toggle(i);
  std::fill(on_.begin(), on_.end(), static_cast<char>(0));
  on_[static_cast<std::size_t>(i)] = 1;
  count_ = 1;
  anchor_ = i;
}
std::vector<int> Selection::Indices() const {
  std::vector<int> v;
  for (int i = 0; i < Size(); ++i)
    if (on_[static_cast<std::size_t>(i)]) v.push_back(i);
  return v;
}

RenameResult ValidateRename(const fs::path& original, const std::wstring& typed, std::wstring* finalName) {
  std::wstring name = typed;
  while (!name.empty() && name.front() == L' ') name.erase(name.begin());
  const std::wstring ext = original.extension().wstring();
  if (!ext.empty() && name.size() >= ext.size() && Lower(name.substr(name.size() - ext.size())) == Lower(ext)) name.resize(name.size() - ext.size());
  if (name.empty()) return RenameResult::Empty;
  if (name.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos) return RenameResult::BadChars;
  for (wchar_t c : name)
    if (c < 32) return RenameResult::BadChars;
  if (name.back() == L'.' || name.back() == L' ') return RenameResult::BadChars;
  if (Reserved(name)) return RenameResult::Reserved;
  if (name.size() > 120) return RenameResult::TooLong;
  const std::wstring full = name + ext;
  const fs::path target = original.parent_path() / full;
  if (full == original.filename().wstring()) return RenameResult::Unchanged;
  std::error_code ec;
  if (fs::exists(fs::symlink_status(target, ec)) && !ec) {
    const bool sameFile = fs::equivalent(target, original, ec) && !ec;  // (only the case of the letters changes: allowed)
    if (!sameFile) return RenameResult::Exists;
  }
  if (finalName) *finalName = full;
  return RenameResult::Ok;
}

RenameResult Rename(const fs::path& original, const std::wstring& typed, fs::path* newPath) {
  std::wstring name;
  const RenameResult r = ValidateRename(original, typed, &name);
  if (r != RenameResult::Ok) return r;
  const fs::path target = original.parent_path() / name;
  std::error_code ec;
  fs::rename(original, target, ec);
  if (ec) return RenameResult::Exists;  // (could not: the caller shows the generic message)
  if (newPath) *newPath = target;
  return RenameResult::Ok;
}

}  // namespace hp2shots
