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
  const std::wstring d = Body(false, sys, true, {}, true, L"No native.log found yet.");
  CHECK(Has(d, L"No native.log found yet.") && !Has(d, L"```text"));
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

TEST(tail_keeps_the_last_25_non_empty_lines) {
  std::wstring text;
  for (int i = 1; i <= 40; ++i) text += L"row " + std::to_wstring(i) + (i % 2 ? L"\r\n" : L"\n") + L"\n";  // (blank lines in between)
  const std::vector<std::wstring> t = feedback::TailLines(text);
  CHECK(t.size() == 25);
  CHECK(t.front() == L"row 16" && t.back() == L"row 40");
  CHECK(feedback::TailLines(L"").empty());
  CHECK(feedback::TailLines(L"only\n").size() == 1);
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
