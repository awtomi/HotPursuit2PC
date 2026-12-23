// Feedback modal logic (feedback.h): the four checkbox combinations, sanitising, URL escaping and the length cap, the 25-line tail.
#include "feedback.h"
#include "minitest.h"

namespace {
using feedback::Body;
using feedback::Sanitize;

bool Has(const std::wstring& s, const std::wstring& part) { return s.find(part) != std::wstring::npos; }

feedback::Sys SampleSys() {
  feedback::Sys s;
  s.launcher = L"0.5.5";
  s.serial = L"SLUS-20362";
  s.profile = L"Enhanced";
  s.windows = L"10.0 build 26100";
  s.cpu = L"Test CPU 9000";
  s.threads = 16;
  s.ramBytes = 32ull << 30;
  s.gpu = L"Test GPU";
  s.vramBytes = 8ull << 30;
  s.driver = L"31.0.1.2";
  s.settings = {{L"Resolution", L"4x"}, {L"Aspect", L"16:9"}};
  return s;
}
}  // namespace

TEST(four_checkbox_combinations) {
  const std::wstring sys = feedback::SystemSummary(SampleSys());
  const std::vector<std::wstring> log = {L"line one", L"line two"};
  CHECK(Body(false, sys, false, log, false).empty());  // nothing included: the preview shows the "no data" message instead
  const std::wstring a = Body(true, sys, false, log, false);
  CHECK(Has(a, L"SLUS-20362") && Has(a, L"Test GPU, 8.0 GB VRAM") && Has(a, L"16 logical threads") && Has(a, L"32.0 GB"));
  CHECK(Has(a, L"Resolution = 4x") && !Has(a, L"```text"));
  const std::wstring b = Body(false, sys, true, log, false);
  CHECK(Has(b, L"```text\nline one\nline two\n```") && !Has(b, L"SLUS-20362"));
  const std::wstring c = Body(true, sys, true, log, false);
  CHECK(Has(c, L"SLUS-20362") && Has(c, L"```text"));
  CHECK(c.find(L"SLUS-20362") < c.find(L"```text"));
  const std::wstring d = Body(false, sys, true, {}, true, L"No game log found yet.");
  CHECK(Has(d, L"No game log found yet.") && !Has(d, L"```text"));
}

TEST(sanitize_removes_paths_names_and_disc_images) {
  CHECK(Sanitize(L"loaded C:\\Users\\Ann\\Games\\hp2\\x.dll ok", L"Ann", L"PC1") == L"loaded <path> ok");
  CHECK(Sanitize(L"disc \\\\NAS\\share\\hp2.iso end", L"", L"") == L"disc <path> end");
  CHECK(Sanitize(L"at /Users/ann/x and /home/bob/y.", L"", L"") == L"at <path> and <path>");
  CHECK(Sanitize(L"user ANN on pc1-desk", L"ann", L"PC1-Desk") == L"user <user> on <pc>");
  CHECK(Sanitize(L"image HotPursuit2.ISO and disc.bin and a.img", L"", L"") == L"image <redacted> and <redacted> and <redacted>");
  CHECK(Sanitize(L"plain line 123", L"", L"") == L"plain line 123");
  CHECK(!Has(Sanitize(L"D:\\Claude Files\\ROM\\game.iso", L"", L""), L"ROM"));
}

TEST(sanitize_takes_whole_paths_with_spaces_accents_and_quotes) {
  CHECK(Sanitize(L"Data root: C:\\Users\\John Smith\\AppData\\Local\\HotPursuit2PC", L"John Smith", L"PC1") == L"Data root: <path>");
  CHECK(Sanitize(L"Memory card: D:\\Claude Files\\WIP\\hp2\\saves\\mc0", L"", L"") == L"Memory card: <path>");
  CHECK(Sanitize(L"dir E:\\Juegos de Jos\u00e9 \u0141ukasz\\(mis copias)\\x", L"", L"") == L"dir <path>");
  CHECK(Sanitize(L"cannot open 'D:\\My Games\\O'Brien Jr\\a b.dat' for reading", L"", L"") == L"cannot open '<path>' for reading");
  CHECK(Sanitize(L"run \"C:\\Program Files (x86)\\My HP2\\x\" ok", L"", L"") == L"run \"<path>\" ok");
  CHECK(Sanitize(L"slashes D:/My Stuff/hp2/code.dll done", L"", L"") == L"slashes <path> done");
  CHECK(!Has(Sanitize(L"error: C:\\Ann Lee\\a b\\c: access denied", L"", L""), L"Lee"));
}

TEST(sanitize_handles_several_paths_and_network_folders) {
  CHECK(Sanitize(L"copy C:\\Users\\John Smith\\a.ini to D:\\My Stuff\\b.ini", L"", L"") == L"copy <path> to <path>");
  CHECK(Sanitize(L"C:\\One Two\\x D:\\Three Four\\y", L"", L"") == L"<path> <path>");
  CHECK(Sanitize(L"disc \\\\Home NAS\\Public Games\\Hot Pursuit 2 (USA)", L"", L"") == L"disc <path>");
  CHECK(Sanitize(L"from \\\\?\\C:\\Ann Lee\\x", L"", L"") == L"from <path>");
  CHECK(Sanitize(L"a/b and cdrom0:\\SLUS_203.62 stay", L"", L"") == L"a/b and cdrom0:\\SLUS_203.62 stay");
}

TEST(sanitize_names_the_known_folders_and_keeps_what_is_below) {
  const std::vector<logpath::Root<wchar_t>> roots = {
      {L"D:\\My Games\\HP2", L"<exe>"}, {L"D:\\My Games\\HP2\\data\\", L"<data>"}, {L"E:\\", L"<disc>"}};
  CHECK(Sanitize(L"card d:/my games/hp2/data/saves/mc0", L"", L"", roots) == L"card <data>/saves/mc0");
  CHECK(Sanitize(L"Data root: D:\\My Games\\HP2 (portable)", L"", L"", roots) == L"Data root: <exe> (portable)");
  CHECK(Sanitize(L"other D:\\My Games\\HP2 of Ann\\x", L"", L"", roots) == L"other <path>");  // a sibling is not the folder
  CHECK(Sanitize(L"drive E:\\Ann Lee\\x", L"", L"", roots) == L"drive <path>");               // a drive's root is no known folder
}

TEST(report_keeps_the_reason_not_the_counters_after_it) {
  feedback::ReportPicker p;
  for (int i = 1; i <= 200; ++i) p.Add(i == 40 ? L"warning: early trouble\r" : L"row " + std::to_wstring(i));
  p.Add(L"---");
  p.Add(L"Stopped: no native code at 00123456");
  for (int i = 1; i <= 2000; ++i) p.Add(L"  GS reg " + std::to_wstring(i));
  p.Add(L"error: late failure");
  const std::vector<std::wstring> l = p.Lines();
  CHECK(l.size() == 15 + 1 + 25 + 2);  // header, the warning, the lines before the stop, both reasons
  CHECK(l.front() == L"row 1" && l[14] == L"row 15" && l[15] == L"warning: early trouble");
  CHECK(l[16] == L"row 177" && l[40] == L"---");
  CHECK(l[41] == L"Stopped: no native code at 00123456" && l.back() == L"error: late failure");
}

TEST(failures_of_the_previous_run_are_recognised) {
  CHECK(feedback::FailureLine(L"crash: exception C0000005 at nfshp2.exe+0x1"));
  CHECK(feedback::FailureLine(L"error: no disc"));
  CHECK(feedback::FailureLine(L"Stopped: no native code at 00250AB0"));
  CHECK(feedback::FailureLine(L"Stopped by the watchdog: game code did not return"));
  CHECK(!feedback::FailureLine(L"Stopped: the window was closed"));
  CHECK(!feedback::FailureLine(L"  GS: 10 frames"));
}

TEST(report_of_a_run_that_just_died_ends_with_its_last_lines) {
  feedback::ReportPicker p;
  for (int i = 1; i <= 60; ++i) p.Add(L"row " + std::to_wstring(i) + L"\r");
  p.Add(L"");
  const std::vector<std::wstring> l = p.Lines();
  CHECK(l.size() == 15 + 25);
  CHECK(l[15] == L"row 36" && l.back() == L"row 60");
  feedback::ReportPicker small;
  CHECK(small.Lines().empty());
  small.Add(L"only");
  CHECK(small.Lines().size() == 1);
}
TEST(url_encoding_is_utf8_percent_encoding) {
  CHECK(feedback::UrlEncode(L"AZaz09-._~") == L"AZaz09-._~");
  CHECK(feedback::UrlEncode(L"a b&c=d?e#f/g\n") == L"a%20b%26c%3Dd%3Fe%23f%2Fg%0A");
  CHECK(feedback::UrlEncode(L"\u00e9") == L"%C3%A9");          // e acute: two UTF-8 bytes
  CHECK(feedback::UrlEncode(L"\u20ac") == L"%E2%82%AC");       // euro sign: three bytes
  CHECK(feedback::UrlEncode(L"**x**") == L"%2A%2Ax%2A%2A");
}

TEST(url_is_capped_by_dropping_the_oldest_log_lines) {
  const std::wstring sys = feedback::SystemSummary(SampleSys());
  std::vector<std::wstring> log;
  for (int i = 0; i < 25; ++i) log.push_back(L"log line number " + std::to_wstring(i) + L" with some padding text to make it longer");
  const feedback::Link none = feedback::BuildUrl(L"T", false, sys, false, log, false);
  CHECK(none.url == std::wstring(feedback::kNewIssueUrl) + L"?title=T");  // blank template: no body at all
  const feedback::Link full = feedback::BuildUrl(L"T", true, sys, true, log, false, 100000);
  CHECK(full.dropped == 0 && full.url.size() > feedback::kMaxUrl);
  const feedback::Link cut = feedback::BuildUrl(L"T", true, sys, true, log, false);
  CHECK(cut.dropped > 0 && cut.url.size() <= feedback::kMaxUrl);
  CHECK(Has(cut.url, feedback::UrlEncode(L"log line number 24")));  // the newest line survives, the oldest do not
  CHECK(!Has(cut.url, feedback::UrlEncode(L"log line number 0 ")));
}

MINITEST_MAIN()
