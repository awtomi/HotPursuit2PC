// Taking personal paths out of log lines and reports (shared by the game and the launcher; pure, no system calls).
// Two steps: ScrubRoots names the folders the program knows (<data>, <disc>, <exe>) and keeps what is below them;
// HidePaths then replaces whatever absolute Windows path is left, spaces and all, by <path>.
// Works on UTF-8 (std::string, the game's log) and UTF-16 (std::wstring, the launcher's reports).
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace logpath {

template <class Char>
struct Root {
  std::basic_string<Char> path, tag;  // e.g. L"D:\\Games\\HP2", L"<data>"
};

namespace detail {

template <class Char>
bool IsSep(Char c) { return c == Char('\\') || c == Char('/'); }
template <class Char>
bool IsAlpha(Char c) { return (c >= Char('a') && c <= Char('z')) || (c >= Char('A') && c <= Char('Z')); }
template <class Char>
bool IsAlnum(Char c) { return IsAlpha(c) || (c >= Char('0') && c <= Char('9')); }
// ASCII case folding only: the roots and the log lines come from the same system calls.
template <class Char>
Char Lower(Char c) { return c >= Char('A') && c <= Char('Z') ? static_cast<Char>(c + 32) : c; }

// "X:\..." or "\\server\..." begins at i.
template <class Char>
bool PathStarts(const std::basic_string<Char>& s, std::size_t i) {
  if (i + 2 < s.size() && IsAlpha(s[i]) && s[i + 1] == Char(':') && IsSep(s[i + 2])) return i == 0 || !IsAlnum(s[i - 1]);
  if (i + 2 < s.size() && s[i] == Char('\\') && s[i + 1] == Char('\\'))
    return (IsAlnum(s[i + 2]) || s[i + 2] == Char('?') || s[i + 2] == Char('.')) && (i == 0 || s[i - 1] != Char('\\'));
  return false;
}

template <class Char>
bool EndsWithFileType(const std::basic_string<Char>& s, std::size_t from, std::size_t end) {
  static const char* const kTypes[] = {"dll", "exe", "iso", "bin", "img", "ini", "log", "txt", "png", "bmp", "sys", "elf", "zip", "dat", "dds", "csv"};
  for (const char* t : kTypes) {
    if (end < from + 5 || s[end - 4] != Char('.')) continue;
    if (Lower(s[end - 3]) == Char(t[0]) && Lower(s[end - 2]) == Char(t[1]) && Lower(s[end - 1]) == Char(t[2])) return true;
  }
  return false;
}

// Where the path that begins at i ends. Folder names hold spaces, brackets and apostrophes, so only what a Windows name
// cannot hold ends it (quotes, <, >, |, a second colon), plus: the closing single quote of a quoted path, the space
// after a file name of a known type when no further folder follows, and the start of another path.
template <class Char>
std::size_t PathEnd(const std::basic_string<Char>& s, std::size_t i) {
  const bool quoted = i > 0 && s[i - 1] == Char('\'');
  std::size_t j = i + 3;
  if (s[i] == Char('\\') && j + 2 < s.size() && s[j - 1] == Char('?')) j += 3;  // "\\?\C:\..."
  for (; j < s.size(); ++j) {
    const Char c = s[j];
    if (c == Char('"') || c == Char('<') || c == Char('>') || c == Char('|') || c == Char('\t') || c == Char('\r') || c == Char('\n')) break;
    if (c == Char(':')) {
      if (PathStarts(s, j - 1)) --j;  // "... D:\..." is the next path
      break;
    }
    if (quoted && c == Char('\'') && (j + 1 == s.size() || !IsAlnum(s[j + 1]))) break;
    if (c == Char(' ')) {
      if (PathStarts(s, j + 1)) break;
      if (EndsWithFileType(s, i, j)) {
        bool folderFollows = false;
        for (std::size_t k = j + 1; k < s.size() && !folderFollows; ++k) {
          if (PathStarts(s, k)) break;
          folderFollows = IsSep(s[k]);
        }
        if (!folderFollows) break;
      }
    }
  }
  while (j > i + 3 && (s[j - 1] == Char(' ') || s[j - 1] == Char('.') || s[j - 1] == Char(','))) --j;
  return j;
}

// The text after a matched root must end the folder's name, so "C:\Game" does not match inside "C:\Game saves".
template <class Char>
bool RootEnds(const std::basic_string<Char>& s, std::size_t at) {
  if (at == s.size()) return true;
  const Char c = s[at];
  if (IsSep(c) || c == Char('"') || c == Char('\'') || c == Char(':') || c == Char(',') || c == Char(';') || c == Char(')')) return true;
  if (c != Char(' ') || at + 2 >= s.size()) return false;
  if (s[at + 1] == Char('-')) return true;
  if (s[at + 1] != Char('(')) return false;
  if (s[at + 2] == Char('<') || s[at + 2] == Char('-')) return true;  // the log's own notes: "(<data>\disc)", "(--rom)"
  for (std::size_t k = at + 2; k < s.size(); ++k) {
    if (IsSep(s[k])) return false;
    if (s[k] == Char(')')) return true;
  }
  return false;
}

}  // namespace detail

// Every occurrence of a known folder becomes its tag (longest folder first; case and slash direction do not matter).
// Folders that are not absolute, or are only a drive's root, are ignored.
template <class Char>
std::basic_string<Char> ScrubRoots(std::basic_string<Char> text, std::vector<Root<Char>> roots) {
  for (auto& r : roots)
    while (!r.path.empty() && detail::IsSep(r.path.back())) r.path.pop_back();
  std::stable_sort(roots.begin(), roots.end(), [](const Root<Char>& a, const Root<Char>& b) { return a.path.size() > b.path.size(); });
  for (const Root<Char>& r : roots) {
    if (r.path.size() < 4 || !detail::PathStarts(r.path, 0)) continue;
    for (std::size_t i = 0; i + r.path.size() <= text.size(); ++i) {
      std::size_t k = 0;
      while (k < r.path.size() && (detail::IsSep(r.path[k]) ? detail::IsSep(text[i + k]) : detail::Lower(text[i + k]) == detail::Lower(r.path[k]))) ++k;
      if (k != r.path.size() || !detail::RootEnds(text, i + k)) continue;
      text.replace(i, k, r.tag);
      i += r.tag.size() - 1;
    }
  }
  return text;
}

template <class Char>
std::basic_string<Char> HidePaths(std::basic_string<Char> text) {
  static const char kPath[] = "<path>";
  const std::basic_string<Char> mark(kPath, kPath + sizeof kPath - 1);
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (!detail::PathStarts(text, i)) continue;
    text.replace(i, detail::PathEnd(text, i) - i, mark);
    i += mark.size() - 1;
  }
  return text;
}

// Both steps, for a line that is about to be stored.
template <class Char>
std::basic_string<Char> Private(std::basic_string<Char> text, const std::vector<Root<Char>>& roots) {
  return HidePaths(ScrubRoots(std::move(text), roots));
}

}  // namespace logpath
