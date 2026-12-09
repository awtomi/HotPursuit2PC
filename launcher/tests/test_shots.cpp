// The screenshots manager's pure logic (shots.h): listing by date, the selection model, rename validation, the delete guard.
#include <process.h>

#include <chrono>
#include <fstream>

#include "minitest.h"
#include "recycle.h"
#include "shots.h"

using namespace hp2shots;

namespace {
[[maybe_unused]] const bool kTestMode = (hp2recycle::SetTestMode(true), true);  // deletes are permanent and only inside .cache/scratch
fs::path Scratch() {
  fs::path p = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / (std::string("test-shots-") + std::to_string(_getpid()));
  std::error_code ec;
  fs::remove_all(p, ec);
  fs::create_directories(p);
  return p;
}
void Put(const fs::path& f, std::size_t n, int ageMinutes = 0) {
  fs::create_directories(f.parent_path());
  std::ofstream(f, std::ios::binary) << std::string(n, 'x');
  std::error_code ec;
  fs::last_write_time(f, fs::file_time_type::clock::now() - std::chrono::minutes(ageMinutes), ec);
}
void Drop(const fs::path& p) {
  std::error_code ec;
  fs::remove_all(p, ec);
}
}  // namespace

TEST(shots_list_newest_first_images_only) {
  const fs::path r = Scratch();
  Put(r / L"old.png", 10, 60);
  Put(r / L"new.PNG", 20, 1);
  Put(r / L"mid.bmp", 30, 30);
  Put(r / L"j.jpg", 5, 90);
  Put(r / L"notes.txt", 7, 0);
  fs::create_directories(r / L"sub.png");  // a folder with an image name is not a screenshot
  Put(r / L"sub.png" / L"inner.png", 9, 0);
  const std::vector<Item> v = List(r);
  CHECK_EQ(v.size(), static_cast<std::size_t>(4));
  CHECK(v[0].path.filename() == L"new.PNG");
  CHECK(v[1].path.filename() == L"mid.bmp");
  CHECK(v[2].path.filename() == L"old.png");
  CHECK(v[3].path.filename() == L"j.jpg");
  CHECK_EQ(TotalBytes(v), static_cast<std::uint64_t>(65));
  CHECK(List(r / L"missing").empty());
  Drop(r);
}

TEST(shots_selection_plain_ctrl_shift) {
  Selection s;
  s.Resize(10);
  CHECK_EQ(s.Count(), 0);
  s.Click(2, false, false);
  CHECK(s.Has(2) && s.Count() == 1);
  s.Click(5, true, false);  // Ctrl adds
  CHECK(s.Has(2) && s.Has(5) && s.Count() == 2);
  s.Click(2, true, false);  // Ctrl on a selected one removes it
  CHECK(!s.Has(2) && s.Count() == 1);
  s.Click(4, false, false);
  s.Click(7, false, true);  // Shift: range from the anchor, replacing
  CHECK_EQ(s.Count(), 4);
  CHECK(s.Has(4) && s.Has(5) && s.Has(6) && s.Has(7) && !s.Has(3));
  s.Click(1, false, true);  // another range from the same anchor
  CHECK_EQ(s.Count(), 4);
  CHECK(s.Has(1) && s.Has(4) && !s.Has(7));
  s.Click(9, true, true);  // Ctrl+Shift extends
  CHECK(s.Has(1) && s.Has(9) && s.Has(4));
  s.SelectAll();
  CHECK(s.AllSelected() && s.Count() == 10);
  CHECK_EQ(s.Indices().size(), static_cast<std::size_t>(10));
  s.Clear();
  CHECK(s.Count() == 0 && !s.AllSelected());
  s.Click(-1, false, false);  // out of range: ignored
  s.Click(10, true, false);
  CHECK_EQ(s.Count(), 0);
  s.Resize(0);
  CHECK(!s.AllSelected());  // (an empty list is never "all selected")
}

TEST(shots_selection_resize_keeps_valid_marks) {
  Selection s;
  s.Resize(6);
  s.Toggle(1);
  s.Toggle(5);
  s.Resize(3);
  CHECK(s.Has(1) && !s.Has(5) && s.Count() == 1);
  s.Resize(8);
  CHECK(s.Count() == 1 && !s.Has(5));
}

TEST(shots_rename_validation) {
  const fs::path r = Scratch();
  Put(r / L"a.png", 1);
  Put(r / L"b.png", 1);
  const fs::path a = r / L"a.png";
  std::wstring n;
  CHECK(ValidateRename(a, L"holiday", &n) == RenameResult::Ok && n == L"holiday.png");
  CHECK(ValidateRename(a, L"holiday.PNG", &n) == RenameResult::Ok && n == L"holiday.png");  // the extension is kept, never doubled
  CHECK(ValidateRename(a, L"v1.5", &n) == RenameResult::Ok && n == L"v1.5.png");
  CHECK(ValidateRename(a, L"", &n) == RenameResult::Empty);
  CHECK(ValidateRename(a, L".png", &n) == RenameResult::Empty);
  CHECK(ValidateRename(a, L"a/b", &n) == RenameResult::BadChars);
  CHECK(ValidateRename(a, L"..\\x", &n) == RenameResult::BadChars);
  CHECK(ValidateRename(a, L"c:x", &n) == RenameResult::BadChars);
  CHECK(ValidateRename(a, L"what?", &n) == RenameResult::BadChars);
  CHECK(ValidateRename(a, L"dot.", &n) == RenameResult::BadChars);
  CHECK(ValidateRename(a, L"con", &n) == RenameResult::Reserved);
  CHECK(ValidateRename(a, L"NUL.txt", &n) == RenameResult::Reserved);
  CHECK(ValidateRename(a, L"com3", &n) == RenameResult::Reserved);
  CHECK(ValidateRename(a, L"lpt9", &n) == RenameResult::Reserved);
  CHECK(ValidateRename(a, L"com10", &n) == RenameResult::Ok);
  CHECK(ValidateRename(a, std::wstring(121, L'x'), &n) == RenameResult::TooLong);
  CHECK(ValidateRename(a, L"b", &n) == RenameResult::Exists);  // never overwrites
  CHECK(ValidateRename(a, L"B.PNG", &n) == RenameResult::Exists);
  CHECK(ValidateRename(a, L"a", &n) == RenameResult::Unchanged);
  Drop(r);
}

TEST(shots_rename_does_it_and_keeps_others) {
  const fs::path r = Scratch();
  Put(r / L"a.png", 3);
  Put(r / L"b.png", 4);
  fs::path np;
  CHECK(Rename(r / L"a.png", L"c", &np) == RenameResult::Ok);
  CHECK(np == r / L"c.png" && fs::exists(np) && !fs::exists(r / L"a.png"));
  CHECK(Rename(r / L"c.png", L"b", &np) == RenameResult::Exists);
  CHECK(fs::exists(r / L"c.png") && fs::file_size(r / L"b.png") == 4);
  CHECK(Rename(r / L"c.png", L"C", &np) == RenameResult::Ok);  // case-only change
  Drop(r);
}

TEST(shots_delete_guard_only_regular_images_of_the_folder) {
  const fs::path base = Scratch();
  const fs::path shots = base / L"screenshots";
  Put(shots / L"p.png", 5);
  Put(shots / L"readme.txt", 5);
  Put(base / L"other" / L"q.png", 5);
  fs::create_directories(shots / L"dir.png");
  CHECK(IsShotOf(shots, shots / L"p.png"));
  CHECK(!IsShotOf(shots, shots / L"readme.txt"));      // not an image
  CHECK(!IsShotOf(shots, shots / L"dir.png"));         // a folder
  CHECK(!IsShotOf(shots, shots));                      // the folder itself
  CHECK(!IsShotOf(shots, base / L"other" / L"q.png")); // elsewhere
  CHECK(!IsShotOf(shots, shots / L".." / L"other" / L"q.png"));
  CHECK(!IsShotOf(shots, shots / L"missing.png"));
  // the Recycle seam (permanent in test mode) with the screenshots folder as the guard root: only files inside go
  using hp2recycle::Status;
  CHECK(hp2recycle::Recycle(shots, {base / L"other" / L"q.png"}).status == Status::Refused);
  CHECK(hp2recycle::Recycle(shots, {shots}).status == Status::Refused);
  CHECK(fs::exists(base / L"other" / L"q.png"));
  CHECK(hp2recycle::Recycle(shots, {shots / L"p.png"}).status == Status::Ok);
  CHECK(!fs::exists(shots / L"p.png") && fs::exists(shots / L"readme.txt"));
  Drop(base);
}

MINITEST_MAIN()
