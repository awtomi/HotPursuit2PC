// The log after a failure (crash_log.h): previous log kept, size limit, crash line. Files only under the test's scratch folder.
#include "crash_log.h"
#include "log_path.h"
#include "minitest.h"
#include "testkit.h"

#include <cstdlib>
#include <exception>
#include <map>
#include <string>
#include <thread>

namespace {
namespace fs = std::filesystem;
void Put(const fs::path& p, const std::string& text) { std::ofstream(p, std::ios::binary) << text; }
std::string Get(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

// ---- the failing child processes ----
std::FILE* g_childLog = nullptr;
void ChildWrite(const char* line) {
  std::fprintf(g_childLog, "%s\n", line);
  std::fflush(g_childLog);
}
void ChildState(char* out, std::size_t size) { std::snprintf(out, size, "child state"); }

volatile int g_depth = 1 << 30;
__declspec(noinline) int Recurse(int n) {
  volatile char frame[512];
  frame[n & 511] = static_cast<char>(n);
  if (n >= g_depth) return 0;
  return Recurse(n + 1) + frame[0];
}
struct Base {
  Base() { Indirect(); }
  virtual void Pure() = 0;
  __declspec(noinline) void Indirect() { Pure(); }
};
struct Derived : Base {
  void Pure() override {}
};
void CALLBACK OverflowFiber(void*) {
  crashlog::PrepareStack();
  Recurse(0);
}
void Named(const wchar_t* name, void (*what)()) {
  std::thread([&] {
    crashlog::PrepareThread(name);
    what();
  }).join();
}
void Fail(const std::string& how) {
  if (how == "terminate") std::terminate();
  if (how == "terminate-thread") Named(L"worker", [] { std::terminate(); });
  if (how == "throw-thread") Named(L"worker", [] { throw 1; });
  if (how == "abort") std::abort();
  if (how == "purecall") {
    Derived d;
    (void)d;
  }
  if (how == "invalid") {
    std::FILE* volatile none = nullptr;
    std::fclose(none);
  }
  if (how == "overflow") Recurse(0);
  if (how == "overflow-thread") Named(L"worker", [] { Recurse(0); });
  if (how == "overflow-fiber") {
    ConvertThreadToFiber(nullptr);
    SwitchToFiber(CreateFiber(1 << 20, &OverflowFiber, nullptr));
  }
  if (how == "access-thread") Named(L"worker", [] { *static_cast<volatile int*>(nullptr) = 1; });
}
int Child(const char* how, const char* log) {
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);  // no dialog and no error report from a test
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
  if (fopen_s(&g_childLog, log, "w") != 0) return 0;
  crashlog::Install(&ChildWrite, &ChildState);
  crashlog::g_reporter.invalidEnd = [] { TerminateProcess(GetCurrentProcess(), 0xC0000409); };
  Fail(how);
  return 0;  // (reached only when the case did not fail: the parent expects a failure)
}

// Runs one case in a child; returns its log.
std::string Crash(const char* how, const fs::path& dir, DWORD& code) {
  char self[MAX_PATH] = {};
  GetModuleFileNameA(nullptr, self, MAX_PATH);
  const fs::path log = dir / (std::string(how) + ".log");
  std::string command = "\"" + std::string(self) + "\" --crash " + how + " \"" + log.string() + "\"";
  STARTUPINFOA si = {sizeof si};
  PROCESS_INFORMATION pi = {};
  code = 0;
  if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return "not started";
  if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 0);  // (our own child, hung)
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return Get(log);
}
}  // namespace

TEST(every_kind_of_crash_writes_one_line_and_still_fails) {
  testkit::TempDir d("crashcases");
  const struct {
    const char* how;
    const char* begins;
    const char* holds;
  } cases[] = {
      {"terminate", "crash: std::terminate; ", "'game'; child state; stack "},
      {"terminate-thread", "crash: std::terminate; ", "'worker' (not the game thread); child state"},
      {"throw-thread", "crash: std::terminate; ", "'worker' (not the game thread)"},
      {"abort", "crash: abort; ", "'game'; child state; stack "},
      {"purecall", "crash: pure virtual call; ", "child state"},
      {"invalid", "crash: invalid parameter in a runtime call; ", "child state"},
      {"overflow", "crash: exception C00000FD at test_crash_log.exe+0x", "'game'; child state"},
      {"overflow-thread", "crash: exception C00000FD at test_crash_log.exe+0x", "'worker' (not the game thread)"},
      {"overflow-fiber", "crash: exception C00000FD at test_crash_log.exe+0x", "'game'; child state"},
      {"access-thread", "crash: exception C0000005 at test_crash_log.exe+0x", "'worker' (not the game thread)"},
  };
  for (const auto& c : cases) {
    DWORD code = 0;
    const std::string log = Crash(c.how, d.path(), code);
    const bool ok = log.starts_with(c.begins) && log.find(c.holds) != std::string::npos && log.find("crash:", 1) == std::string::npos &&
                    log.find('\\') == std::string::npos && code != 0 && code != STILL_ACTIVE;
    if (!ok) std::printf("case %s: exit %08lX, log: %s\n", c.how, code, log.c_str());
    CHECK(ok);
  }
}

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

int main(int argc, char** argv) {
  if (argc == 4 && std::string(argv[1]) == "--crash") return Child(argv[2], argv[3]);
  return ::minitest::run_all(argc, argv);
}
