// <data root>\quarantine.txt: the texture replacements the game could not use (unreadable PNG, wrong size, damaged prepared entry).
// Written by the game (texture_pack.cpp), read by the launcher's HD Textures page. One line per file: "<hash hex>\t<reason>\n".
// Pure and header only (no Windows): shared by both programs and the tests.
#pragma once
#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace quarantinefile {

constexpr std::size_t kMaxEntries = 200;   // what is kept (a broken pack must not make a huge file)
constexpr std::size_t kMaxReason = 120;    // bytes per reason
inline constexpr const wchar_t* kFileName = L"quarantine.txt";

using Entry = std::pair<std::string, std::string>;  // hash (hex text, may be empty), reason (one line)

// The hash of a pack file name: "0123456789ABCDEF-16x8.png" (or with a folder) -> "0123456789ABCDEF"; "" when the name does not start with hex.
inline std::string HashFromPath(const std::wstring& path) {
  const std::size_t sep = path.find_last_of(L"\\/");
  std::string out;
  for (std::size_t i = sep == std::wstring::npos ? 0 : sep + 1; i < path.size() && out.size() < 16; ++i) {
    const wchar_t c = path[i];
    if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'))) break;
    out += static_cast<char>(c);
  }
  return out;
}

inline std::string Clean(const std::string& s) {  // one line, bounded
  std::string o;
  for (const char c : s) {
    if (o.size() >= kMaxReason) break;
    o += (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
  }
  return o;
}

inline std::string Serialize(const std::vector<Entry>& entries) {
  std::string t;
  std::size_t n = 0;
  for (const Entry& e : entries) {
    if (n++ >= kMaxEntries) break;
    t += Clean(e.first).substr(0, 16) + '\t' + Clean(e.second) + '\n';
  }
  return t;
}

inline std::vector<Entry> Parse(const std::string& text) {
  std::vector<Entry> out;
  for (std::size_t pos = 0; pos < text.size() && out.size() < kMaxEntries;) {
    std::size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(pos, end - pos);
    pos = end + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) continue;
    const std::size_t tab = line.find('\t');
    out.emplace_back(tab == std::string::npos ? line.substr(0, 16) : line.substr(0, std::min<std::size_t>(tab, 16)),
                     tab == std::string::npos ? std::string() : Clean(line.substr(tab + 1)));
  }
  return out;
}

inline std::size_t Count(const std::string& text) { return Parse(text).size(); }

}  // namespace quarantinefile
