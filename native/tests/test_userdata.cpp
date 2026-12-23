// The player's data root and what lives under it (userdata.h): root resolution order, the migration copy, the zip writer and
// reader, backup rotation, atomic writes that skip unchanged content. Everything happens under the project's own scratch folder
// (.cache\scratch\userdata-tests) - never on the system drive.
#include "minitest.h"
#include <process.h>
#include "userdata.h"

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;
using namespace userdata;

namespace {

// One folder per test process (pid), so parallel ctest runs never share files; removed when the process ends.
struct ScratchRoot {
  fs::path dir = fs::path(HP2_SOURCE_DIR) / ".cache" / "scratch" / "userdata-tests" / std::to_string(_getpid());
  ~ScratchRoot() {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};
const ScratchRoot g_scratchRoot;

fs::path Scratch(const char* name) {
  const fs::path p = g_scratchRoot.dir / name;
  std::error_code ec;
  fs::remove_all(p, ec);
  fs::create_directories(p, ec);
  return p;
}
void Put(const fs::path& file, const std::string& text) {
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  std::ofstream(file, std::ios::binary) << text;
}
std::string Get(const fs::path& file) {
  std::ifstream f(file, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

}  // namespace

TEST(root_resolution_order) {
  RootInputs in;
  in.exeDir = L"D:/Game/bin";
  in.localAppData = L"D:/Users/p/AppData/Local";
  CHECK(ResolveRoot(in) == fs::path(L"D:/Game/bin"));  // portable: the executable folder
  in.installedFlag = true;
  CHECK(ResolveRoot(in) == fs::path(L"D:/Users/p/AppData/Local") / L"HotPursuit2PC");  // installed: local app data
  in.envDir = L"D:/Elsewhere";
  CHECK(ResolveRoot(in) == fs::path(L"D:/Elsewhere"));  // the environment wins over everything
  in.installedFlag = false;
  CHECK(ResolveRoot(in) == fs::path(L"D:/Elsewhere"));
  in.envDir.clear();
  in.installedFlag = true;
  in.localAppData.clear();  // installed but no local app data known: never guess a system folder, stay portable
  CHECK(ResolveRoot(in) == fs::path(L"D:/Game/bin"));
}

TEST(crc32_known_values) {
  CHECK_EQ(Crc32("123456789", 9), 0xCBF43926u);
  CHECK_EQ(Crc32("", 0), 0u);
  const std::uint32_t whole = Crc32("hello world", 11);
  CHECK_EQ(Crc32(" world", 6, Crc32("hello", 5)), whole);  // continued in two pieces
}

TEST(atomic_write_skips_unchanged_content) {
  const fs::path dir = Scratch("atomic");
  const fs::path f = dir / "sub" / "a.bin";
  bool changed = false;
  CHECK(AtomicWrite(f, "abc", 3, &changed));
  CHECK(changed);
  CHECK_EQ(Get(f), std::string("abc"));
  // pin the time of the file: an unchanged write must not touch it
  const auto stamp = fs::file_time_type::clock::now() - std::chrono::hours(48);
  fs::last_write_time(f, stamp);
  CHECK(AtomicWrite(f, "abc", 3, &changed));
  CHECK(!changed);
  CHECK(fs::last_write_time(f) == stamp);
  CHECK(AtomicWrite(f, "abd", 3, &changed));
  CHECK(changed);
  CHECK_EQ(Get(f), std::string("abd"));
  CHECK(AtomicWrite(f, "", 0, &changed));  // an empty file is content too
  CHECK(changed);
  CHECK_EQ(fs::file_size(f), 0u);
  CHECK(!fs::exists(fs::path(f.wstring() + L".tmp")));  // no temp file left behind
}

TEST(replace_if_changed_compares_bytes) {
  const fs::path dir = Scratch("replace");
  const fs::path f = dir / "hp2native.ini", t = dir / "hp2native.ini.new";
  Put(f, "[graphics]\r\nresolution=1\r\n");
  Put(t, "[graphics]\r\nresolution=1\r\n");
  bool changed = true;
  CHECK(ReplaceIfChanged(f, t, &changed));
  CHECK(!changed);
  CHECK(!fs::exists(t));
  Put(t, "[graphics]\r\nresolution=2\r\n");
  CHECK(ReplaceIfChanged(f, t, &changed));
  CHECK(changed);
  CHECK_EQ(Get(f), std::string("[graphics]\r\nresolution=2\r\n"));
  CHECK(!fs::exists(t));
}

TEST(zip_has_a_valid_central_directory_and_round_trips) {
  const fs::path dir = Scratch("zip");
  Put(dir / "src" / "BASLUS-20362" / "icon.sys", "icon data");
  Put(dir / "src" / "BASLUS-20362" / "career.bin", std::string(5000, 'x') + "end");
  Put(dir / "src" / "empty.bin", "");
  const fs::path zip = dir / "out" / "backup.zip";
  std::wstring err;
  const std::vector<ZipSource> files = {{"mc0/BASLUS-20362/icon.sys", dir / "src" / "BASLUS-20362" / "icon.sys"},
                                        {"mc0/BASLUS-20362/career.bin", dir / "src" / "BASLUS-20362" / "career.bin"},
                                        {"mc0/empty.bin", dir / "src" / "empty.bin"}};
  REQUIRE(WriteZip(zip, files, err));
  CHECK(!fs::exists(fs::path(zip.wstring() + L".tmp")));
  std::vector<std::uint8_t> raw;
  REQUIRE(ReadWholeFile(zip, raw));
  REQUIRE(raw.size() > 22);
  // end of central directory: signature, 3 entries, directory inside the file and starting with a central header
  const std::size_t e = raw.size() - 22;
  auto u16 = [&](std::size_t p) { return static_cast<unsigned>(raw[p] | (raw[p + 1] << 8)); };
  auto u32 = [&](std::size_t p) { return static_cast<std::uint32_t>(u16(p)) | (static_cast<std::uint32_t>(u16(p + 2)) << 16); };
  CHECK_EQ(u32(e), 0x06054B50u);
  CHECK_EQ(u16(e + 8), 3u);
  CHECK_EQ(u16(e + 10), 3u);
  const std::uint32_t cdSize = u32(e + 12), cdOff = u32(e + 16);
  CHECK_EQ(static_cast<std::size_t>(cdOff) + cdSize, e);
  CHECK_EQ(u32(cdOff), 0x02014B50u);
  CHECK_EQ(u32(0), 0x04034B50u);  // the first local header
  std::vector<ZipEntry> dirEntries;
  REQUIRE(ReadZipDirectory(zip, dirEntries, err));
  REQUIRE(dirEntries.size() == 3);
  CHECK_EQ(dirEntries[0].name, std::string("mc0/BASLUS-20362/icon.sys"));
  CHECK_EQ(dirEntries[0].size, 9u);
  CHECK_EQ(dirEntries[0].crc, Crc32("icon data", 9));  // the stored CRC-32
  CHECK_EQ(dirEntries[0].offset, 0u);
  CHECK_EQ(dirEntries[1].size, 5003u);
  CHECK_EQ(dirEntries[2].size, 0u);
  CHECK_EQ(dirEntries[2].crc, 0u);
  CHECK_EQ(u32(dirEntries[1].offset), 0x04034B50u);
  // extract: byte for byte
  REQUIRE(ExtractZip(zip, dir / "back", err));
  CHECK_EQ(Get(dir / "back" / "mc0" / "BASLUS-20362" / "icon.sys"), std::string("icon data"));
  CHECK_EQ(Get(dir / "back" / "mc0" / "BASLUS-20362" / "career.bin"), std::string(5000, 'x') + "end");
  CHECK_EQ(fs::file_size(dir / "back" / "mc0" / "empty.bin"), 0u);
}

TEST(zip_refuses_damage_and_unsafe_names) {
  const fs::path dir = Scratch("zip-bad");
  Put(dir / "a.bin", "0123456789");
  std::wstring err;
  REQUIRE(WriteZip(dir / "ok.zip", {{"mc0/a.bin", dir / "a.bin"}}, err));
  std::vector<std::uint8_t> raw;
  REQUIRE(ReadWholeFile(dir / "ok.zip", raw));
  raw[40] ^= 0xFF;  // inside the stored data: the CRC no longer matches
  AtomicWrite(dir / "bad.zip", raw.data(), raw.size());
  CHECK(!ExtractZip(dir / "bad.zip", dir / "out1", err));
  CHECK(!fs::exists(dir / "out1" / "mc0" / "a.bin"));  // nothing is written from a damaged zip
  for (const char* name : {"../evil.bin", "mc0/../../evil.bin", "/abs.bin", "C:/x.bin", "a:b.bin"}) {
    REQUIRE(WriteZip(dir / "evil.zip", {{name, dir / "a.bin"}}, err));
    CHECK(!ExtractZip(dir / "evil.zip", dir / "out2", err));
  }
  CHECK(!fs::exists(dir / "evil.bin"));
  Put(dir / "notzip.zip", "this is not a zip file at all, just text");
  std::vector<ZipEntry> entries;
  CHECK(!ReadZipDirectory(dir / "notzip.zip", entries, err));
  CHECK(!ReadZipDirectory(dir / "missing.zip", entries, err));
}

TEST(rotation_keeps_the_last_ten_automatic_backups_only) {
  const fs::path dir = Scratch("rotate");
  char name[64];
  for (int d = 1; d <= 14; ++d) {  // 14 automatic backups (folders) ...
    std::snprintf(name, sizeof name, "2026-11-%02d 10-00-00 (before restoring)", d);
    Put(dir / name / "mc0" / "x.bin", "x");
  }
  Put(dir / "2026-11-20 08-00-00 (before restoring).zip", "z");  // ... one as a zip, the newest of all
  Put(dir / "2026-10-01 09-00-00" / "mc0" / "y.bin", "y");       // manual backups and exports: never rotated
  Put(dir / "HP2-saves-2026-09-01 09-00-00.zip", "m");
  Put(dir / "my own copy" / "z.bin", "z");
  CHECK(IsAutomaticBackup(L"2026-11-01 10-00-00 (before restoring)"));
  CHECK(IsAutomaticBackup(L"2026-11-01 10-00-00 (before restoring).zip"));
  CHECK(!IsAutomaticBackup(L"2026-11-01 10-00-00"));
  CHECK(IsAutomaticBackup(L"2026-11-01 10-00-00 (before saving)"));
  CHECK(!IsAutomaticBackup(L"HP2-saves-2026-09-01 09-00-00.zip"));
  CHECK_EQ(RotateAutomatic(dir, 10), 5);
  int autos = 0, others = 0;
  for (const auto& e : fs::directory_iterator(dir)) (IsAutomaticBackup(e.path().filename().wstring()) ? autos : others)++;
  CHECK_EQ(autos, 10);
  CHECK_EQ(others, 3);
  CHECK(fs::exists(dir / "2026-11-20 08-00-00 (before restoring).zip"));  // the newest stay
  CHECK(fs::exists(dir / "2026-11-14 10-00-00 (before restoring)"));
  CHECK(fs::exists(dir / "2026-11-06 10-00-00 (before restoring)"));
  CHECK(!fs::exists(dir / "2026-11-05 10-00-00 (before restoring)"));  // the oldest go
  CHECK(!fs::exists(dir / "2026-11-01 10-00-00 (before restoring)"));
  CHECK_EQ(RotateAutomatic(dir, 10), 0);  // nothing more to do
  CHECK_EQ(RotateAutomatic(dir / "no such folder", 10), 0);
}

TEST(migration_copies_saves_once_and_never_touches_the_original) {
  const fs::path base = Scratch("migrate");
  const fs::path old = base / "old install", fresh = base / "appdata" / "HotPursuit2PC";
  Put(old / "saves" / "mc0" / "BASLUS-20362" / "career.bin", std::string(3000, 'c'));
  Put(old / "saves" / "mc0" / "BASLUS-20362" / "icon.sys", "icon");
  Put(old / "saves" / "mc0" / "settings.bin", "s");
  Put(old / "hp2native.ini", "[graphics]\r\nresolution=3\r\n");
  Put(old / "launcher.ini", "[launcher]\r\ntheme=game\r\n");
  const std::uint64_t before = fs::file_size(old / "saves" / "mc0" / "BASLUS-20362" / "career.bin");
  std::string log;
  CHECK(MigrateFirstRun(fresh, {base / "nowhere", old}, log));
  CHECK(log.find("copied 3 file(s)") != std::string::npos);
  CHECK_EQ(Get(fresh / "saves" / "mc0" / "BASLUS-20362" / "career.bin"), std::string(3000, 'c'));
  CHECK_EQ(Get(fresh / "saves" / "mc0" / "settings.bin"), std::string("s"));
  CHECK_EQ(Get(fresh / "hp2native.ini"), std::string("[graphics]\r\nresolution=3\r\n"));
  CHECK_EQ(Get(fresh / "launcher.ini"), std::string("[launcher]\r\ntheme=game\r\n"));
  CHECK(!fs::exists(fresh / "saves" / "mc0.part"));
  CHECK_EQ(fs::file_size(old / "saves" / "mc0" / "BASLUS-20362" / "career.bin"), before);  // the original is intact
  CHECK_EQ(TreeFiles(old / "saves" / "mc0").size(), 3u);
  // a second run finds the data root's own saves and does nothing; even a changed original is never copied over them
  Put(old / "saves" / "mc0" / "settings.bin", "changed");
  log.clear();
  CHECK(!MigrateFirstRun(fresh, {old}, log));
  CHECK_EQ(Get(fresh / "saves" / "mc0" / "settings.bin"), std::string("s"));
}

TEST(accented_and_non_latin_folders_migrate_export_and_restore) {
  const fs::path base = Scratch("unicode") / L"Jos\u00e9 \u0141ukasz";
  const fs::path old = base / L"\u03a0\u03b1\u03bb\u03b9\u03ac", fresh = base / L"\u0414\u0430\u043d\u043d\u044b\u0435";
  Put(old / "saves" / "mc0" / "BASLUS-20362" / "career.bin", "career");
  std::string log;
  CHECK(MigrateFirstRun(fresh, {old}, log));
  CHECK(log.find("\xce\xa0\xce\xb1\xce\xbb\xce\xb9\xce\xac") != std::string::npos);  // the old folder's name, in UTF-8
  fs::path zip;
  std::wstring error, kept;
  CHECK(ExportCard(fresh / "saves", zip, error));
  Put(fresh / "saves" / "mc0" / "BASLUS-20362" / "career.bin", "changed");
  CHECK(RestoreCard(fresh / "saves", zip, kept, error));
  CHECK_EQ(Get(fresh / "saves" / "mc0" / "BASLUS-20362" / "career.bin"), std::string("career"));
}

TEST(migration_skips_what_is_not_there) {
  const fs::path base = Scratch("migrate-none");
  std::string log;
  CHECK(!MigrateFirstRun(base / "root", {base / "a", base / "b"}, log));  // no candidate has saves
  CHECK(log.find("no saves in") != std::string::npos);
  // the candidate that is the data root itself is skipped (portable: nothing to move)
  Put(base / "same" / "saves" / "mc0" / "x.bin", "x");
  CHECK(!MigrateFirstRun(base / "same", {base / "same"}, log));
  // an empty mc0 folder at the destination does not count as saves
  fs::create_directories(base / "dest" / "saves" / "mc0");
  Put(base / "src" / "saves" / "mc0" / "x.bin", "x");
  CHECK(MigrateFirstRun(base / "dest", {base / "src"}, log));
  CHECK_EQ(Get(base / "dest" / "saves" / "mc0" / "x.bin"), std::string("x"));
}

TEST(settings_follow_even_when_the_old_card_is_empty) {
  const fs::path base = Scratch("migrate-settings");
  Put(base / "old" / "hp2native.ini", "old");
  std::string log;
  CHECK(MigrateFirstRun(base / "root", {base / "old"}, log));
  CHECK_EQ(Get(base / "root" / "hp2native.ini"), std::string("old"));
}

TEST(a_named_data_folder_gets_nothing_from_elsewhere) {
  const fs::path base = Scratch("migrate-envdir");
  Put(base / "old" / "saves" / "mc0" / "x.bin", "x");
  Put(base / "old" / "hp2native.ini", "old");
  RootInputs in;
  in.envDir = (base / "named").wstring();
  in.exeDir = base / "old";
  std::string log;
  CHECK(!MigrateFirstRun(in, {base / "old"}, log));
  CHECK(!fs::exists(base / "named"));
  CHECK(log.empty());
  in.envDir.clear();  // an installed build without it still copies
  in.installedFlag = true;
  in.localAppData = (base / "local").wstring();
  CHECK(MigrateFirstRun(in, {base / "old"}, log));
  CHECK_EQ(Get(base / "local" / "HotPursuit2PC" / "saves" / "mc0" / "x.bin"), std::string("x"));
}

TEST(bringing_an_older_copys_data_keeps_both_sides) {
  const fs::path base = Scratch("bring");
  const fs::path old = base / "old", fresh = base / "new";
  Put(old / "saves" / "mc0" / "career.bin", "career");
  Put(old / "launcher.ini", "theirs");
  Put(fresh / "launcher.ini", "mine");
  std::string log;
  CHECK(BringData(old, fresh, log));
  CHECK_EQ(Get(fresh / "saves" / "mc0" / "career.bin"), std::string("career"));
  CHECK_EQ(Get(fresh / "launcher.ini"), std::string("theirs"));
  CHECK_EQ(Get(fresh / "launcher.ini.before-import"), std::string("mine"));
  CHECK_EQ(Get(old / "saves" / "mc0" / "career.bin"), std::string("career"));
  Put(fresh / "saves" / "mc0" / "career.bin", "newer");
  CHECK(BringData(old, fresh, log));  // a card with saves is never written over
  CHECK_EQ(Get(fresh / "saves" / "mc0" / "career.bin"), std::string("newer"));
}

TEST(a_second_import_keeps_the_first_safety_copy) {
  const fs::path base = Scratch("bring-twice");
  Put(base / "a" / "hp2native.ini", "a");
  Put(base / "b" / "hp2native.ini", "b");
  Put(base / "new" / "hp2native.ini", "mine");
  std::string log;
  CHECK(BringData(base / "a", base / "new", log));
  CHECK(BringData(base / "b", base / "new", log));
  CHECK_EQ(Get(base / "new" / "hp2native.ini"), std::string("b"));
  CHECK_EQ(Get(base / "new" / "hp2native.ini.before-import"), std::string("mine"));
  CHECK_EQ(Get(base / "new" / "hp2native.ini.before-import-2"), std::string("a"));
}

TEST(a_failed_import_leaves_the_settings_in_place) {
  const fs::path base = Scratch("bring-fails");
  const fs::path old = base / "old", fresh = base / "new";
  Put(old / "saves" / "mc0" / "career.bin", "career");
  Put(old / "hp2native.ini", "theirs");
  fs::create_directories(old / "launcher.ini");  // the second file cannot be copied
  Put(fresh / "hp2native.ini", "mine");
  Put(fresh / "launcher.ini", "mine too");
  std::string log;
  CHECK(!BringData(old, fresh, log));
  CHECK_EQ(Get(fresh / "hp2native.ini"), std::string("mine"));
  CHECK_EQ(Get(fresh / "launcher.ini"), std::string("mine too"));
  CHECK(!fs::exists(fresh / "hp2native.ini.part"));
  CHECK(!fs::exists(fresh / "saves" / "mc0" / "career.bin"));
  // the second file cannot be replaced (another program holds it): the first one, already replaced, comes back
  fs::remove_all(old / "launcher.ini");
  Put(old / "launcher.ini", "theirs too");
  const HANDLE held = CreateFileW((fresh / "launcher.ini").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  REQUIRE(held != INVALID_HANDLE_VALUE);
  CHECK(!BringData(old, fresh, log));
  CloseHandle(held);
  CHECK_EQ(Get(fresh / "hp2native.ini"), std::string("mine"));
  CHECK_EQ(Get(fresh / "launcher.ini"), std::string("mine too"));
  CHECK(!fs::exists(fresh / "hp2native.ini.part"));
  CHECK(!fs::exists(fresh / "launcher.ini.part"));
  CHECK(!fs::exists(fresh / "saves" / "mc0" / "career.bin"));
  CHECK(BringData(old, fresh, log));  // and it can be tried again
  CHECK_EQ(Get(fresh / "launcher.ini"), std::string("theirs too"));
  CHECK_EQ(Get(fresh / "saves" / "mc0" / "career.bin"), std::string("career"));
}

TEST(copy_tree_verified_refuses_an_existing_destination) {
  const fs::path base = Scratch("copytree");
  Put(base / "s" / "a" / "b.bin", "bb");
  Put(base / "d" / "keep.bin", "k");
  std::wstring err;
  CHECK(!CopyTreeVerified(base / "s", base / "d", err));
  CHECK_EQ(Get(base / "d" / "keep.bin"), std::string("k"));
  CHECK(CopyTreeVerified(base / "s", base / "d2", err));
  CHECK_EQ(Get(base / "d2" / "a" / "b.bin"), std::string("bb"));
}

TEST(export_then_restore_from_zip_and_folder_keeps_the_old_card) {
  const fs::path saves = Scratch("card") / "saves";
  Put(saves / "mc0" / "BASLUS-20362" / "career.bin", "career v1");
  Put(saves / "mc0" / "settings.bin", "s1");
  fs::path zip;
  std::wstring err, kept;
  REQUIRE(ExportCard(saves, zip, err));
  CHECK(zip.parent_path() == saves / "exports");
  CHECK(zip.filename().wstring().rfind(L"HP2-saves-", 0) == 0);
  CHECK(!IsAutomaticBackup(zip.filename().wstring()));  // a manual export is never rotated
  // the card changes, then the export comes back
  Put(saves / "mc0" / "BASLUS-20362" / "career.bin", "career v2 - newer");
  Put(saves / "mc0" / "extra.bin", "extra");
  REQUIRE(RestoreCard(saves, zip, kept, err));
  CHECK_EQ(Get(saves / "mc0" / "BASLUS-20362" / "career.bin"), std::string("career v1"));
  CHECK(!fs::exists(saves / "mc0" / "extra.bin"));
  CHECK(IsAutomaticBackup(kept));  // the card as it was is kept, never lost
  CHECK_EQ(Get(saves / "backups" / kept / "mc0" / "BASLUS-20362" / "career.bin"), std::string("career v2 - newer"));
  CHECK(!fs::exists(saves / "restore.part"));
  // a folder backup works the same way
  Put(saves / "backups" / "manual" / "mc0" / "settings.bin", "from the folder");
  REQUIRE(RestoreCard(saves, saves / "backups" / "manual", kept, err));
  CHECK_EQ(Get(saves / "mc0" / "settings.bin"), std::string("from the folder"));
  CHECK(!fs::exists(saves / "mc0" / "BASLUS-20362"));
  CHECK(fs::exists(saves / "backups" / "manual" / "mc0" / "settings.bin"));  // the source stays
}

TEST(restore_failure_leaves_the_card_untouched) {
  const fs::path saves = Scratch("card-bad") / "saves";
  Put(saves / "mc0" / "keep.bin", "keep me");
  std::wstring err, kept;
  CHECK(!RestoreCard(saves, saves / "backups" / "nothing here", kept, err));
  Put(saves / "bad.zip", "not a zip");
  CHECK(!RestoreCard(saves, saves / "bad.zip", kept, err));
  CHECK_EQ(Get(saves / "mc0" / "keep.bin"), std::string("keep me"));
  CHECK(kept.empty());
  CHECK(!fs::exists(saves / "restore.part"));
  std::error_code ec;
  fs::path none;
  fs::remove_all(saves / "mc0", ec);
  fs::create_directories(saves / "mc0", ec);
  CHECK(!ExportCard(saves, none, err));  // an empty card has nothing to export
}

TEST(repeated_restores_rotate_the_automatic_backups) {
  const fs::path saves = Scratch("card-rot") / "saves";
  Put(saves / "backups" / "src" / "mc0" / "a.bin", "a");
  std::wstring err, kept;
  for (int i = 0; i < 13; ++i) {
    Put(saves / "mc0" / "now.bin", std::to_string(i));  // the card differs each time: every restore keeps one (even within one second)
    REQUIRE(RestoreCard(saves, saves / "backups" / "src", kept, err));
  }
  int autos = 0;
  for (const auto& e : fs::directory_iterator(saves / "backups")) autos += IsAutomaticBackup(e.path().filename().wstring()) ? 1 : 0;
  CHECK_EQ(autos, kKeepAutomaticBackups);
  CHECK(fs::exists(saves / "backups" / "src"));  // manual backups stay
}

MINITEST_MAIN()
