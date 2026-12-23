// Feedback modal, pure logic (no GUI, no network, no system queries): the opt-in summary text, the sanitising of the game log
// lines, the choice of log lines and the GitHub "new issue" URL. The launcher fills `Sys` and reads the game log; nothing here
// touches the machine, so the tests run it on canned input.
#pragma once
#include <windows.h>

#include "log_path.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <deque>
#include <map>
#include <regex>
#include <string>
#include <utility>
#include <vector>

namespace feedback {

constexpr std::size_t kLogLines = 25;
constexpr std::size_t kMaxUrl = 2500;  // browsers and GitHub cope with more, but shorter links survive every shell hand-off
constexpr const wchar_t* kNewIssueUrl = L"https://github.com/awtomi/HotPursuit2PC/issues/new";

// What the anonymous summary may say. Never the user name, the PC name or any path.
struct Sys {
  std::wstring launcher, serial, profile, windows, cpu, gpu, driver;
  unsigned threads = 0;
  std::uint64_t ramBytes = 0, vramBytes = 0;
  std::vector<std::pair<std::wstring, std::wstring>> settings;  // active graphics / HD settings, label -> value
};

inline std::wstring Gb(std::uint64_t bytes) {
  const double g = static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
  wchar_t b[32];
  swprintf_s(b, L"%.1f GB", g);
  return b;
}

inline std::wstring SystemSummary(const Sys& s) {
  std::wstring t = L"**System summary (anonymous)**\n";
  auto row = [&](const wchar_t* k, const std::wstring& v) { t += std::wstring(L"- ") + k + L": " + (v.empty() ? L"unknown" : v) + L"\n"; };
  row(L"Launcher", s.launcher);
  row(L"Game", s.serial);
  row(L"Profile", s.profile);
  row(L"Windows", s.windows);
  row(L"CPU", s.cpu + (s.threads ? L" (" + std::to_wstring(s.threads) + L" logical threads)" : L""));
  row(L"RAM", s.ramBytes ? Gb(s.ramBytes) : L"");
  row(L"GPU", s.gpu + (s.vramBytes ? L", " + Gb(s.vramBytes) + L" VRAM" : L""));
  row(L"Driver", s.driver);
  if (!s.settings.empty()) {
    t += L"- Settings: ";
    for (std::size_t i = 0; i < s.settings.size(); ++i) t += (i ? L", " : L"") + s.settings[i].first + L" = " + s.settings[i].second;
    t += L"\n";
  }
  return t;
}

inline std::wstring ReplaceNoCase(std::wstring s, const std::wstring& needle, const std::wstring& with) {
  if (needle.size() < 2) return s;  // (a one-letter name would mangle everything)
  std::size_t at = 0;
  for (;;) {
    std::size_t hit = std::wstring::npos;
    for (std::size_t i = at; i + needle.size() <= s.size(); ++i) {
      std::size_t k = 0;
      while (k < needle.size() && std::towlower(s[i + k]) == std::towlower(needle[k])) ++k;
      if (k == needle.size()) {
        hit = i;
        break;
      }
    }
    if (hit == std::wstring::npos) return s;
    s.replace(hit, needle.size(), with);
    at = hit + with.size();
  }
}

// One log line with the user's name, the PC's name, every path and every disc-image name removed. `roots` are folders the
// launcher knows (<data>, <disc>, <exe>): what is below them stays readable.
inline std::wstring Sanitize(std::wstring line, const std::wstring& user, const std::wstring& pc,
                             const std::vector<logpath::Root<wchar_t>>& roots = {}) {
  static const std::wregex users(LR"(/Users/[^\s"'<>|]+)");
  static const std::wregex home(LR"(/home/[^\s"'<>|]+)");
  static const std::wregex image(LR"([^\s"'<>|]*\.(iso|bin|img)\b)", std::regex_constants::icase);
  line = logpath::HidePaths(logpath::ScrubRoots(std::move(line), roots));  // (folder names with spaces included)
  line = std::regex_replace(line, users, L"<path>");
  line = std::regex_replace(line, home, L"<path>");
  line = std::regex_replace(line, image, L"<redacted>");
  line = ReplaceNoCase(std::move(line), user, L"<user>");  // (after the paths, so a name never splits one)
  line = ReplaceNoCase(std::move(line), pc, L"<pc>");
  return line;
}

// The lines of the game log worth sending. The game writes hundreds of counters after it stops, so the plain tail never
// holds the reason: this keeps the header, every error / stop / warning line and the last lines before the reason (or
// the end of the file, when the game died without writing one). Feed every line of the log, oldest first.
class ReportPicker {
 public:
  static constexpr std::size_t kHead = 15, kNotable = 20;

  void Add(std::wstring line) {
    while (!line.empty() && (line.back() == L'\r' || line.back() == L' ' || line.back() == L'\t')) line.pop_back();
    if (line.empty()) return;
    const bool reason = line.starts_with(L"Stopped") || line.starts_with(L"error: ") || line.starts_with(L"crash: ");
    if (reason && !stopped_) {
      stopped_ = true;
      before_ = last_;
    }
    const Numbered n{count_++, std::move(line)};
    if (head_.size() < kHead) head_.push_back(n);
    if (reason || n.text.find(L"warning") != std::wstring::npos || n.text.find(L"WARNING") != std::wstring::npos) Keep(notable_, n, kNotable);
    Keep(last_, n, kLogLines);
  }

  std::vector<std::wstring> Lines() const {
    std::map<std::size_t, const std::wstring*> picked;  // by position in the log, each once
    for (const auto* part : {&head_, &notable_, stopped_ ? &before_ : &last_})
      for (const Numbered& n : *part) picked.emplace(n.at, &n.text);
    std::vector<std::wstring> out;
    for (const auto& [at, text] : picked) out.push_back(*text);
    return out;
  }

 private:
  struct Numbered {
    std::size_t at;
    std::wstring text;
  };
  static void Keep(std::deque<Numbered>& q, const Numbered& n, std::size_t cap) {
    q.push_back(n);
    if (q.size() > cap) q.pop_front();
  }
  std::deque<Numbered> head_, notable_, before_, last_;
  std::size_t count_ = 0;
  bool stopped_ = false;
};
// A line of the previous run's log that says it failed: a player often starts the game again before reporting.
inline bool FailureLine(const std::wstring& line) {
  if (line.starts_with(L"crash: ") || line.starts_with(L"error: ") || line.starts_with(L"Stopped by")) return true;
  return line.starts_with(L"Stopped: ") && !line.starts_with(L"Stopped: the window was closed");
}

// The text of the report. Empty when nothing is included (the preview then shows the "no data" message instead).
// `logLines` are already sanitised; `logMissing`: the player asked for the log but there is none.
inline std::wstring Body(bool includeSystem, const std::wstring& systemText, bool includeLog, const std::vector<std::wstring>& logLines,
                         bool logMissing, const wchar_t* missingMsg = L"No game log found yet.") {
  std::wstring t;
  if (includeSystem) t += systemText;
  if (includeLog) {
    if (!t.empty()) t += L"\n";
    t += L"**Game log (start, errors and the last lines before the stop, sanitized)**\n";
    if (logMissing || logLines.empty()) {
      t += std::wstring(missingMsg) + L"\n";
    } else {
      t += L"```text\n";
      for (const std::wstring& l : logLines) t += l + L"\n";
      t += L"```\n";
    }
  }
  return t;
}

// UTF-8 percent-encoding: everything but the unreserved characters (RFC 3986) becomes %XX.
inline std::wstring UrlEncode(const std::wstring& s) {
  std::string u8;
  if (!s.empty()) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    u8.resize(static_cast<std::size_t>(n));
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), u8.data(), n, nullptr, nullptr);
  }
  std::wstring out;
  for (const char ch : u8) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~') {
      out += static_cast<wchar_t>(c);
    } else {
      const wchar_t hex[] = L"0123456789ABCDEF";
      out += L'%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  }
  return out;
}

struct Link {
  std::wstring url;
  std::size_t dropped = 0;  // log lines left out (oldest first) so that the URL fits
};

// The "new issue" URL. When it is longer than `maxUrl`, the OLDEST log lines go first until it fits.
inline Link BuildUrl(const std::wstring& title, bool includeSystem, const std::wstring& systemText, bool includeLog,
                     std::vector<std::wstring> logLines, bool logMissing, std::size_t maxUrl = kMaxUrl,
                     const wchar_t* base = kNewIssueUrl) {
  Link r;
  for (;;) {
    const std::wstring body = Body(includeSystem, systemText, includeLog, logLines, logMissing);
    r.url = std::wstring(base) + L"?title=" + UrlEncode(title);
    if (!body.empty()) r.url += L"&body=" + UrlEncode(body);
    if (r.url.size() <= maxUrl || !includeLog || logLines.empty()) return r;
    logLines.erase(logLines.begin());
    ++r.dropped;
  }
}

// Display only: the text cut into rows of at most `cols` characters (the report itself is never altered).
inline std::vector<std::wstring> WrapRows(const std::wstring& text, std::size_t cols) {
  std::vector<std::wstring> rows;
  std::size_t at = 0;
  while (at <= text.size()) {
    std::size_t e = text.find(L'\n', at);
    if (e == std::wstring::npos) e = text.size();
    const std::wstring l = text.substr(at, e - at);
    if (l.empty()) rows.emplace_back();
    for (std::size_t i = 0; i < l.size(); i += cols) rows.push_back(l.substr(i, cols));
    at = e + 1;
  }
  if (!rows.empty() && rows.back().empty()) rows.pop_back();
  return rows;
}

}  // namespace feedback
