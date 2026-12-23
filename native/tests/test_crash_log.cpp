// The log after a failure (crash_log.h): previous log kept, size limit, crash line. Files only under the test's scratch folder.
#include "crash_log.h"
#include "log_path.h"
#include "minitest.h"
#include "testkit.h"

#include <map>
#include <string>

namespace {
namespace fs = std::filesystem;
void Put(const fs::path& p, const std::string& text) { std::ofstream(p, std::ios::binary) << text; }
std::string Get(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}
}  // namespace

TEST(the_previous_log_is_kept_once) {
  testkit::TempDir d("crashlog");
  const fs::path log = d.path() / L"\u03a0 nfshp2.log";
  CHECK(crashlog::PreviousLog(log) == d.path() / L"\u03a0 nfshp2.prev.log");
  crashlog::KeepPreviousLog(log);  // no log yet: nothing happens
  CHECK(!fs::exists(crashlog::PreviousLog(log)));
  Put(log, "first");
  crashlog::KeepPreviousLog(log);
  CHECK(!fs::exists(log));
  CHECK_EQ(Get(crashlog::PreviousLog(log)), std::string("first"));
  Put(log, "second");
  crashlog::KeepPreviousLog(log);
  CHECK_EQ(Get(crashlog::PreviousLog(log)), std::string("second"));
}

TEST(past_the_limit_only_the_end_of_the_run_is_written) {
  crashlog::LogLimit limit{20};
  CHECK(limit.Allow("0123456789"));
  CHECK(limit.Allow("0123456789"));  // the line that crosses the limit is still whole
  CHECK(!limit.Allow("more"));
  CHECK(limit.Allow("Stopped: the window was closed"));
  CHECK(limit.Allow("error: x"));
  CHECK(limit.Allow("crash: y"));
}

TEST(crash_line_names_module_offset_and_state_without_folders) {
  EXCEPTION_RECORD e = {};
  e.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
  e.ExceptionAddress = reinterpret_cast<void*>(&crashlog::KeepPreviousLog);
  e.NumberParameters = 2;
  e.ExceptionInformation[1] = 0x10;
  char line[2048];
  crashlog::CrashLine(e, "game pc 00250AB0", line, sizeof line);
  const std::string s = line;
  CHECK(s.starts_with("crash: exception C0000005 at test_crash_log.exe+0x"));
  CHECK(s.find("(data address 0x0000000000000010); game pc 00250AB0; stack ") != std::string::npos);
  CHECK(s.find('\\') == std::string::npos);
  char small[24];
  crashlog::CrashLine(e, "state", small, sizeof small);  // cut, never past the end
  CHECK(std::string(small).size() == sizeof small - 1);
}

TEST(a_stop_shows_its_address_return_address_and_callers) {
  std::map<std::uint32_t, std::uint32_t> ram = {
      {0x0012F000, 0x0C094000},  // jal
      {0x00140000, 0x0040F809},  // jalr ra, v0
      {0x00150000, 0x24020001},  // not a call
      {0x01FFF000, 0x0012F008}, {0x01FFF004, 0x00150008}, {0x01FFF008, 7}, {0x01FFF010, 0x00140008}, {0x01FFF014, 0x00140009}};
  const auto word = [&](std::uint32_t a) { return ram.count(a) ? ram[a] : 0u; };
  constexpr std::uint32_t kRam = 32u << 20;
  CHECK_EQ(crashlog::GuestPlace(word, 0x00250AB0, 0x0012F008, 0x81FFF000, kRam),  // (a kseg0 stack pointer reads the same)
           std::string("at 00250AB0 (return address 0012F008, on the stack 0012F008 00140008)"));
  CHECK_EQ(crashlog::GuestPlace(word, 4, 0, 0x01FFFFFC, kRam), std::string("at 00000004 (return address 00000000)"));
}

TEST(log_lines_name_folders_by_tag_and_hide_the_rest) {
  const std::vector<logpath::Root<char>> roots = {{"D:\\Juegos\\HP2", "<data>"}, {"D:\\Juegos\\HP2\\disc", "<disc>"},
                                                  {"D:\\Juegos\\HP2", "<exe>"}, {"C:\\Users\\Jos\xc3\xa9 P", "<profile>"}};
  const auto p = [&](const char* line) { return logpath::Private(std::string(line), roots); };
  CHECK_EQ(p("Data root: D:\\Juegos\\HP2 (portable)"), std::string("Data root: <data> (portable)"));
  CHECK_EQ(p("Memory card: D:\\Juegos\\HP2\\saves\\mc0"), std::string("Memory card: <data>\\saves\\mc0"));
  CHECK_EQ(p("Disc folder: D:\\Juegos\\HP2\\disc (<data>\\disc)"), std::string("Disc folder: <disc> (<data>\\disc)"));
  CHECK_EQ(p("migration: no saves in C:\\Users\\Jos\xc3\xa9 P\\Old"), std::string("migration: no saves in <profile>\\Old"));
  CHECK_EQ(p("cannot open 'E:\\Ana Ruiz\\x.iso' for reading"), std::string("cannot open '<path>' for reading"));
  CHECK_EQ(p("io: sceOpen(\"cdrom0:\\NFSHP2\\X.BIN;1\") -> fd 3"), std::string("io: sceOpen(\"cdrom0:\\NFSHP2\\X.BIN;1\") -> fd 3"));
}

MINITEST_MAIN()
