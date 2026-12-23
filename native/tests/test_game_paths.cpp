// Standalone game: disc resolution order, hp2code.dll lookup order, log names (header only; fake file system).
#include "game_paths.h"

#include <set>
#include "minitest.h"

using namespace gamepaths;

namespace {
const fs::path kExe = L"C:\\Game\\bin", kData = L"C:\\Data";
Exists Has(std::set<fs::path> s) {
  return [s](const fs::path& p) { return s.count(p) != 0; };
}
}  // namespace

TEST(cli_rom_wins_over_everything) {
  const DiscChoice c = ResolveDisc(L"D:\\cli", L"C:\\ini", kData, kExe, Has({L"C:\\ini", kData / L"disc", kExe.parent_path() / L"rom"}));
  CHECK(c.source == DiscSource::Cli);
  CHECK(c.path == fs::path(L"D:\\cli"));
}

TEST(ini_key_used_when_it_exists) {
  const DiscChoice c = ResolveDisc({}, L"C:\\ini", kData, kExe, Has({L"C:\\ini", kData / L"disc"}));
  CHECK(c.source == DiscSource::Ini);
  CHECK(c.path == fs::path(L"C:\\ini"));
}

TEST(ini_key_that_does_not_exist_falls_through_to_data_disc) {
  const DiscChoice c = ResolveDisc({}, L"C:\\gone", kData, kExe, Has({kData / L"disc"}));
  CHECK(c.source == DiscSource::DataDisc);
  CHECK(c.path == kData / L"disc");
}

TEST(missing_empty_or_malformed_key_falls_through) {
  const Exists has = Has({kData / L"disc"});
  for (const wchar_t* v : {L"", L"   ", L"\"\"", L"C:\\bad|name", L"C:\\a<b", L"x\"y"}) {
    const DiscChoice c = ResolveDisc({}, v, kData, kExe, has);
    CHECK(c.source == DiscSource::DataDisc);
  }
}

TEST(quoted_and_padded_key_is_cleaned) {
  CHECK(CleanIniPath(L"  \"C:\\My Games\\disc\"  ") == L"C:\\My Games\\disc");
  const DiscChoice c = ResolveDisc({}, L" \"C:\\ini\" ", kData, kExe, Has({L"C:\\ini"}));
  CHECK(c.source == DiscSource::Ini);
}

TEST(sibling_rom_is_the_last_resort_and_the_default_when_nothing_exists) {
  const DiscChoice a = ResolveDisc({}, L"", kData, kExe, Has({kExe.parent_path() / L"rom"}));
  CHECK(a.source == DiscSource::SiblingRom);
  const DiscChoice b = ResolveDisc({}, L"C:\\gone", kData, kExe, Has({}));
  CHECK(b.source == DiscSource::SiblingRom);
  CHECK(b.path == kExe.parent_path() / L"rom");
}

TEST(code_order_cli_then_exe_dir_then_data) {
  const fs::path cli = L"E:\\mine\\x.dll", exeDll = kExe / L"hp2code.dll", dataDll = kData / L"hp2code.dll";
  CHECK(ResolveCode(cli, kExe, kData, Has({exeDll, dataDll})).path == cli);
  CHECK(ResolveCode({}, kExe, kData, Has({exeDll, dataDll})).source == CodeSource::ExeDir);
  const CodeChoice d = ResolveCode({}, kExe, kData, Has({dataDll}));
  CHECK(d.source == CodeSource::DataDir);
  CHECK(d.path == dataDll);
  const CodeChoice none = ResolveCode({}, kExe, kData, Has({}));  // nothing anywhere: the exe dir, so the error names it
  CHECK(none.source == CodeSource::ExeDir);
  CHECK(none.path == exeDll);
}

TEST(log_named_after_the_exe) {
  CHECK(LogFileName(L"nfshp2") == L"nfshp2.log");
  CHECK(LogFileName(L"nfshp2") == L"nfshp2.log");
  CHECK(LogFileName(L"") == L"native.log");
  CHECK(StutterFileName(L"nfshp2") == L"nfshp2-stutter.log");
}

TEST(launcher_reads_the_exe_log_and_falls_back_to_native_log) {
  CHECK(LogToRead(kData, L"nfshp2", Has({kData / L"nfshp2.log", kData / L"native.log"})) == kData / L"nfshp2.log");
  CHECK(LogToRead(kData, L"nfshp2", Has({kData / L"native.log"})) == kData / L"native.log");
  CHECK(LogToRead(kData, L"nfshp2", Has({})) == kData / L"nfshp2.log");  // nothing yet: the new name
}

TEST(accented_and_non_latin_folders_resolve) {
  const fs::path data = L"C:\\Users\\Jos\u00e9 \u0141ukasz\\\u0414\u0430\u043d\u043d\u044b\u0435";
  const std::wstring ini = L"  \"D:\\\u03a0\u03b1\u03b9\u03c7\u03bd\u03af\u03b4\u03b9\u03b1\\disc\"  ";
  const fs::path disc = L"D:\\\u03a0\u03b1\u03b9\u03c7\u03bd\u03af\u03b4\u03b9\u03b1\\disc";
  const DiscChoice c = ResolveDisc({}, ini, data, kExe, Has({disc}));
  CHECK(c.source == DiscSource::Ini);
  CHECK(c.path == disc);
  const CodeChoice code = ResolveCode({}, kExe, data, Has({data / L"hp2code.dll"}));
  CHECK(code.source == CodeSource::DataDir);
  CHECK(code.path == data / L"hp2code.dll");
}

MINITEST_MAIN()
