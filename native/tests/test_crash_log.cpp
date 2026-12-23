// The log after a failure (crash_log.h): previous log kept, size limit, crash line. Files only under the test's scratch folder.
#include "crash_log.h"
#include "minitest.h"
#include "testkit.h"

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

MINITEST_MAIN()
