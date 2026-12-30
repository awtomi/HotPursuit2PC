// The storage classifier (storage.h): categories, sizes, the deletable predicate, and the data-root escape guard.
#include <process.h>

#include <cstdlib>
#include <fstream>

#include "minitest.h"
#include "recycle.h"
#include "storage.h"

using namespace hp2storage;

namespace {
// Routine runs delete permanently inside .cache/scratch: nothing reaches the real Recycle Bin.
[[maybe_unused]] const bool kTestMode = (hp2recycle::SetTestMode(true), true);
fs::path Scratch() {
  fs::path p = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / (std::string("test-storage-") + std::to_string(_getpid()));
  std::error_code ec;
  fs::remove_all(p, ec);
  fs::create_directories(p);
  return p;
}
void Put(const fs::path& f, std::size_t n) {
  fs::create_directories(f.parent_path());
  std::ofstream(f, std::ios::binary) << std::string(n, 'x');
}
void Drop(const fs::path& p) {
  std::error_code ec;
  fs::remove_all(p, ec);
}
}  // namespace

TEST(storage_classify_every_category) {
  CHECK(ClassifyRelative(L"cache/shaders/a.bin") == Category::Cache);
  CHECK(ClassifyRelative(L"updates/downloads/x-setup.exe") == Category::Cache);
  CHECK(ClassifyRelative(L"hp2native.log") == Category::Cache);
  CHECK(ClassifyRelative(L"cache/hd-pack.hp2tc") == Category::HdTextures);
  CHECK(ClassifyRelative(L"textures/replace/auto/t.png") == Category::HdTextures);
  CHECK(ClassifyRelative(L"textures/replace/disc/generated.ini") == Category::HdTextures);
  CHECK(ClassifyRelative(L"textures/disc/manifest.ini") == Category::HdTextures);
  CHECK(ClassifyRelative(L"textures/dump/d.png") == Category::HdTextures);
  CHECK(ClassifyRelative(L"textures/archive/o.png") == Category::HdTextures);
  CHECK(ClassifyRelative(L"tools/realesrgan/realesrgan-ncnn-vulkan.exe") == Category::HdTextures);
  CHECK(ClassifyRelative(L"upscale-models/4xNomos8kSC-x4.bin") == Category::HdTextures);
  CHECK(ClassifyRelative(L"upscale-models/4xNomos8kSC-x4.param.part") == Category::HdTextures);
  CHECK(ClassifyRelative(L"upscale-models/notes.txt") == Category::Other);
  CHECK(ClassifyRelative(L"upscale-models/sub/x.bin") == Category::Other);
  CHECK(ClassifyRelative(L"branding/title-logo.png") == Category::Branding);
  CHECK(ClassifyRelative(L"branding/manifest.txt") == Category::Branding);
  CHECK(ClassifyRelative(L"nfshp2.exe") == Category::BaseGame);
  CHECK(ClassifyRelative(L"hp2code.dll") == Category::BaseGame);
  CHECK(ClassifyRelative(L"saves/mc0/slot.bin") == Category::Saves);
  CHECK(ClassifyRelative(L"saves/backups/b/mc0/s.bin") == Category::Saves);
  CHECK(ClassifyRelative(L"screenshots/a.png") == Category::Screenshots);
  CHECK(ClassifyRelative(L"disc/SLUS_203.62") == Category::Disc);
  CHECK(ClassifyRelative(L"game.iso") == Category::Disc);
  CHECK(ClassifyRelative(L"ROM/x/SLUS_203.62") == Category::Disc);
  CHECK(ClassifyRelative(L"hp2native.ini") == Category::Other);
  CHECK(ClassifyRelative(L"launcher.ini") == Category::Other);
  CHECK(ClassifyRelative(L"textures/glyphs.txt") == Category::Other);
  CHECK(ClassifyRelative(L"cache/unknown/z.bin") == Category::Other);
  CHECK(ClassifyRelative(L"../cache/shaders/a.bin") == Category::Other);
  CHECK(ClassifyRelative(L"C:/cache/shaders/a.bin") == Category::Other);
}

// An update unzipped where it was downloaded is a copy of the program with saves of its own: "Delete all cache" keeps it.
TEST(storage_a_copy_unzipped_in_the_downloads_is_not_cache) {
  const fs::path r = Scratch(), d = r / L"updates" / L"downloads", copy = d / L"HotPursuit2PC-v0.6.2-win64";
  Put(d / L"HotPursuit2PC-v0.6.2-win64.zip", 100);
  Put(d / L"HotPursuit2PC-v0.6.2-setup.exe.part", 10);
  Put(d / L"HotPursuit2Launcher.exe", 1);  // unzipped flat
  Put(d / L"saves" / L"mc0" / L"s.bin", 1);
  Put(copy / L"HotPursuit2Launcher.exe", 1);  // unzipped into a folder of its own
  Put(copy / L"saves" / L"mc0" / L"s.bin", 1);
  const std::vector<fs::path> t = CollectTargets(r, Category::Cache);
  CHECK_EQ(t.size(), static_cast<std::size_t>(2));
  for (const fs::path& p : t) CHECK(p.parent_path() == d && IsUpdateDownload(p.filename().wstring()));
  CHECK_EQ(MeasureTargets(r, Category::Cache).bytes, static_cast<std::uint64_t>(110));
  CHECK_EQ(Measure(r).at(Category::Cache).bytes, static_cast<std::uint64_t>(110));
  CHECK(ClassifyRelative(L"updates/downloads/HotPursuit2PC-v0.6.2-win64/saves/mc0/s.bin") == Category::Other);
  CHECK(ClassifyRelative(L"updates/downloads/x/y-setup.exe") == Category::Other);
  Drop(r);
}

TEST(storage_deletable_predicate) {
  CHECK(IsDeletable(Category::Cache));
  CHECK(IsDeletable(Category::HdTextures));
  CHECK(IsDeletable(Category::Branding));
  CHECK(!IsDeletable(Category::BaseGame));
  CHECK(!IsDeletable(Category::Saves));
  CHECK(!IsDeletable(Category::Screenshots));
  CHECK(!IsDeletable(Category::Disc));
  CHECK(!IsDeletable(Category::Other));
}

TEST(storage_measure_sizes_and_counts) {
  const fs::path r = Scratch();
  Put(r / L"cache" / L"shaders" / L"a.bin", 100);
  Put(r / L"cache" / L"shaders" / L"b.bin", 50);
  Put(r / L"updates" / L"downloads" / L"HotPursuit2PC-v0.6.2-win64.zip", 1000);
  Put(r / L"hp2native.log", 5);
  Put(r / L"cache" / L"hd-pack.hp2tc", 4000);
  Put(r / L"textures" / L"replace" / L"auto" / L"t.png", 300);
  Put(r / L"textures" / L"disc" / L"o.png", 200);
  Put(r / L"nfshp2.exe", 70);
  Put(r / L"hp2code.dll", 30);
  Put(r / L"saves" / L"mc0" / L"s.bin", 9);
  Put(r / L"screenshots" / L"1.png", 11);
  Put(r / L"screenshots" / L"2.png", 12);
  Put(r / L"disc" / L"SLUS_203.62", 8);
  Put(r / L"hp2native.ini", 3);
  std::error_code ec;
  const Report rep = Measure(r, ec);
  CHECK(!ec);
  CHECK_EQ(rep.at(Category::Cache).bytes, static_cast<std::uint64_t>(1155));
  CHECK_EQ(rep.at(Category::Cache).files, static_cast<std::uint64_t>(4));
  CHECK_EQ(rep.at(Category::HdTextures).bytes, static_cast<std::uint64_t>(4500));
  CHECK_EQ(rep.at(Category::HdTextures).files, static_cast<std::uint64_t>(3));
  CHECK_EQ(rep.at(Category::BaseGame).bytes, static_cast<std::uint64_t>(100));
  CHECK_EQ(rep.at(Category::Saves).bytes, static_cast<std::uint64_t>(9));
  CHECK_EQ(rep.at(Category::Screenshots).bytes, static_cast<std::uint64_t>(23));
  CHECK_EQ(rep.at(Category::Screenshots).files, static_cast<std::uint64_t>(2));
  CHECK_EQ(rep.at(Category::Disc).bytes, static_cast<std::uint64_t>(8));
  CHECK_EQ(rep.at(Category::Other).bytes, static_cast<std::uint64_t>(3));
  CHECK_EQ(TotalOf(rep, true).bytes, static_cast<std::uint64_t>(5655));
  CHECK_EQ(TotalOf(rep).files, static_cast<std::uint64_t>(14));
  // A missing root measures as empty, without throwing.
  const Report none = Measure(r / L"does-not-exist", ec);
  CHECK_EQ(TotalOf(none).files, static_cast<std::uint64_t>(0));
  Drop(r);
}

TEST(storage_root_escape_guard) {
  const fs::path r = Scratch();
  Put(r / L"cache" / L"shaders" / L"a.bin", 1);
  Put(r.parent_path() / (r.filename().wstring() + L"-sibling") / L"x.bin", 1);
  CHECK(IsInsideRoot(r, r / L"cache" / L"shaders" / L"a.bin"));
  CHECK(IsInsideRoot(r, L"cache/shaders"));                       // relative to the root
  CHECK(IsInsideRoot(r, r / L"cache" / L"not-yet" / L"new.bin"));  // may not exist yet
  CHECK(!IsInsideRoot(r, r));                                      // the root itself is never a target
  CHECK(!IsInsideRoot(r, r / L".."));
  CHECK(!IsInsideRoot(r, r / L"cache" / L".." / L".." / L"x"));
  CHECK(!IsInsideRoot(r, L"../outside.bin"));
  CHECK(!IsInsideRoot(r, r.parent_path()));
  CHECK(!IsInsideRoot(r, r.parent_path() / (r.filename().wstring() + L"-sibling") / L"x.bin"));  // prefix-sharing sibling
  CHECK(!IsInsideRoot(r, L"C:/Windows/System32/cmd.exe"));
  CHECK(!IsInsideRoot(r, fs::path()));
  CHECK(!IsInsideRoot(fs::path(), r));
  CHECK(Classify(r, r / L"cache" / L"shaders" / L"a.bin") == Category::Cache);
  CHECK(Classify(r, L"C:/Windows/System32/cmd.exe") == Category::Other);
  CHECK(Classify(r, r / L".." / L"x.bin") == Category::Other);
  Drop(r.parent_path() / (r.filename().wstring() + L"-sibling"));
  Drop(r);
}

TEST(storage_junction_is_not_followed) {
  const fs::path r = Scratch();
  const fs::path outside = r.parent_path() / (r.filename().wstring() + L"-out");
  Put(outside / L"big.bin", 500);
  fs::create_directories(r / L"cache");
  std::error_code ec;
  fs::create_directory_symlink(outside, r / L"cache" / L"shaders", ec);
  if (!ec) {  // (symlinks need a privilege on Windows: skipped when unavailable)
    CHECK(!IsInsideRoot(r, r / L"cache" / L"shaders" / L"big.bin"));
    CHECK_EQ(TotalOf(Measure(r)).bytes, static_cast<std::uint64_t>(0));
  }
  Drop(outside);
  Drop(r);
}

// The shared lists (storage.h) agree with the classifier: whatever the launcher removes is deletable, and only that.
TEST(storage_shared_lists_match_classifier) {
  CHECK(ClassifyRelative(fs::path(kCacheDirs[0].a) / kCacheDirs[0].b / L"x.bin") == Category::Cache);
  CHECK(ClassifyRelative(fs::path(kCacheDirs[1].a) / kCacheDirs[1].b / L"x-win64.zip") == Category::Cache);
  for (const auto& d : kHdGeneratedDirs) {
    const fs::path rel = fs::path(L"textures") / HdGeneratedPath(L"", d) / L"x.png";
    CHECK(ClassifyRelative(rel) == Category::HdTextures);
  }
  CHECK(ClassifyRelative(fs::path(L"cache") / kHdPrepared) == Category::HdTextures);
  CHECK(ClassifyRelative(fs::path(L"cache") / (std::wstring(kHdPrepared) + L".part")) == Category::HdTextures);
}

TEST(recycle_refuses_outside_root_and_root_itself) {
  const fs::path r = Scratch() / L"root";
  const fs::path outside = Scratch() / L"outside";
  Put(r / L"cache" / L"shaders" / L"a.bin", 10);
  Put(outside / L"keep.txt", 10);
  using hp2recycle::Status;
  CHECK(hp2recycle::Recycle(r, {r}).status == Status::Refused);
  CHECK(hp2recycle::Recycle(r, {outside / L"keep.txt"}).status == Status::Refused);
  CHECK(hp2recycle::Recycle(r, {r / L".." / L"outside" / L"keep.txt"}).status == Status::Refused);
  CHECK(hp2recycle::Recycle(r, {fs::path(LR"(C:\Windows\notepad.exe)")}).status == Status::Refused);
  // one bad path among good ones: nothing at all is touched
  CHECK(hp2recycle::Recycle(r, {r / L"cache" / L"shaders" / L"a.bin", outside / L"keep.txt"}).status == Status::Refused);
  CHECK(fs::exists(r / L"cache" / L"shaders" / L"a.bin"));
  CHECK(fs::exists(outside / L"keep.txt"));
  Drop(r.parent_path());
}

TEST(recycle_moves_fake_tree_or_reports_no_bin) {
  const fs::path base = Scratch();
  const fs::path r = base / L"root";
  Put(r / L"cache" / L"shaders" / L"a.bin", 10);
  Put(r / L"cache" / L"shaders" / L"b.bin", 10);
  Put(r / L"saves" / L"mc0" / L"keep.bin", 10);
  using hp2recycle::Status;
  const std::vector<fs::path> victims = {r / L"cache" / L"shaders" / L"a.bin", r / L"cache" / L"shaders"};
  if (hp2recycle::HasRecycleBin(r)) {
    const hp2recycle::Result res = hp2recycle::Recycle(r, victims);
    CHECK(res.status == Status::Ok);
    CHECK(!res.permanent);
    CHECK(!fs::exists(r / L"cache" / L"shaders"));
  } else {  // no bin on this volume: nothing is deleted without the explicit permanent flag
    CHECK(hp2recycle::Recycle(r, victims).status == Status::NoRecycleBin);
    CHECK(fs::exists(r / L"cache" / L"shaders" / L"a.bin"));
    const hp2recycle::Result res = hp2recycle::Recycle(r, victims, true);
    CHECK(res.status == Status::Ok && res.permanent);
    CHECK(!fs::exists(r / L"cache" / L"shaders"));
  }
  CHECK(fs::exists(r / L"saves" / L"mc0" / L"keep.bin"));  // untouched
  CHECK(hp2recycle::Recycle(r, {r / L"cache" / L"shaders" / L"gone.bin"}).status == Status::Ok);  // missing = done
  Drop(base);
}

TEST(recycle_test_mode_only_deletes_inside_scratch) {
  const fs::path base = Scratch();
  Put(base / L"root" / L"cache" / L"shaders" / L"a.bin", 10);
  const hp2recycle::Result res = hp2recycle::Recycle(base / L"root", {base / L"root" / L"cache" / L"shaders"});
  CHECK(res.status == hp2recycle::Status::Ok && !res.permanent);
  CHECK(!fs::exists(base / L"root" / L"cache" / L"shaders"));
  Drop(base);
}

// Optional: sends a fake file to the REAL Recycle Bin. Skipped unless HP2_TEST_REAL_RECYCLE=1.
TEST(recycle_real_bin_optional) {
  const char* env = std::getenv("HP2_TEST_REAL_RECYCLE");
  if (!env || std::string(env) != "1") return;
  hp2recycle::SetTestMode(false);  // (only reached with HP2_TEST_REAL_RECYCLE=1)
  const fs::path base = Scratch();
  Put(base / L"root" / L"cache" / L"shaders" / L"real-bin-test.bin", 10);
  const hp2recycle::Result res = hp2recycle::Recycle(base / L"root", {base / L"root" / L"cache" / L"shaders" / L"real-bin-test.bin"});
  CHECK(res.status == hp2recycle::Status::Ok || res.status == hp2recycle::Status::NoRecycleBin);
  hp2recycle::SetTestMode(true);
  Drop(base);
}

TEST(storage_collect_targets_are_deletable_only) {
  const fs::path r = Scratch();
  Put(r / L"cache" / L"shaders" / L"a.bin", 10);
  Put(r / L"cache" / L"hd-pack.hp2tc", 100);
  Put(r / L"updates" / L"downloads" / L"HotPursuit2PC-v0.6.2-win64.zip", 20);
  Put(r / L"hp2native.log", 5);
  Put(r / L"textures" / L"replace" / L"auto" / L"t.png", 30);
  Put(r / L"textures" / L"dump" / L"d.png", 40);
  Put(r / L"textures" / L"glyphs.txt", 1);
  Put(r / L"saves" / L"mc0" / L"s.bin", 7);
  Put(r / L"screenshots" / L"p.png", 7);
  Put(r / L"disc" / L"SLUS_203.62", 7);
  Put(r / L"nfshp2.exe", 7);
  Put(r / L"branding" / L"hero.png", 60);
  Put(r / L"branding" / L"manifest.txt", 4);
  Put(r / L"hp2native.ini", 7);
  Put(r / L"upscale-models" / L"4xNomos8kSC-x4.bin", 1000);
  Put(r / L"upscale-models" / L"4xNomos8kSC-x4.param", 50);
  Put(r / L"upscale-models" / L"notes.txt", 3);  // not a model file: never offered
  for (Category c : kAllCategories) {
    const std::vector<fs::path> t = CollectTargets(r, c);
    if (!IsDeletable(c)) CHECK(t.empty());
    for (const fs::path& p : t) {  // everything offered, and everything under it, classifies as that category
      CHECK(IsInsideRoot(r, p));
      std::error_code ec;
      if (fs::is_directory(p, ec)) {
        for (const auto& e : fs::recursive_directory_iterator(p))
          if (e.is_regular_file()) CHECK(ClassifyRelative(e.path().lexically_relative(r)) == c);
      } else {
        CHECK(ClassifyRelative(p.lexically_relative(r)) == c);
      }
    }
  }
  CHECK_EQ(MeasureTargets(r, Category::Cache).bytes, static_cast<std::uint64_t>(35));
  CHECK_EQ(MeasureTargets(r, Category::HdTextures).bytes, static_cast<std::uint64_t>(1220));
  CHECK_EQ(MeasureTargets(r, Category::Branding).bytes, static_cast<std::uint64_t>(64));
  CHECK_EQ(MeasureTargets(r, Category::Saves).bytes, static_cast<std::uint64_t>(0));
  Drop(r);
}

MINITEST_MAIN()
