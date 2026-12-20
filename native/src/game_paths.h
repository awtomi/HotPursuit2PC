// Where the game finds its disc and its code package when it runs without the launcher, and what it calls its log (pure; the
// caller supplies the file system's answers, so tests need no disk).
#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace gamepaths {

namespace fs = std::filesystem;
using Exists = std::function<bool(const fs::path&)>;

// Disc order: --rom, hp2native.ini [game] disc (if it exists), <data>\disc (if it exists), <exe>\..\rom (also the answer when none exists).
enum class DiscSource { Cli, Ini, DataDisc, SiblingRom };
struct DiscChoice {
  fs::path path;
  DiscSource source;
};

// hp2native.ini [game] disc as typed by a person or the launcher: trimmed, one pair of quotes removed; empty when malformed.
inline std::wstring CleanIniPath(std::wstring_view raw) {
  const auto blank = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; };
  while (!raw.empty() && blank(raw.front())) raw.remove_prefix(1);
  while (!raw.empty() && blank(raw.back())) raw.remove_suffix(1);
  if (raw.size() >= 2 && raw.front() == L'"' && raw.back() == L'"') raw = raw.substr(1, raw.size() - 2);
  for (const wchar_t c : raw)
    if (c < 32 || c == L'"' || c == L'<' || c == L'>' || c == L'|' || c == L'*' || c == L'?') return {};
  return std::wstring(raw);
}

inline DiscChoice ResolveDisc(const fs::path& cli, std::wstring_view iniValue, const fs::path& dataDir, const fs::path& exeDir, const Exists& exists) {
  if (!cli.empty()) return {cli, DiscSource::Cli};
  const std::wstring ini = CleanIniPath(iniValue);
  if (!ini.empty() && exists(fs::path(ini))) return {fs::path(ini), DiscSource::Ini};
  if (!dataDir.empty() && exists(dataDir / L"disc")) return {dataDir / L"disc", DiscSource::DataDisc};
  return {exeDir.parent_path() / L"rom", DiscSource::SiblingRom};
}

// hp2code.dll order: --code, <exe dir>, <data root> (the exe dir's path also when none exists, so the error names it).
enum class CodeSource { Cli, ExeDir, DataDir };
struct CodeChoice {
  fs::path path;
  CodeSource source;
};
inline CodeChoice ResolveCode(const fs::path& cli, const fs::path& exeDir, const fs::path& dataDir, const Exists& exists) {
  if (!cli.empty()) return {cli, CodeSource::Cli};
  if (exists(exeDir / L"hp2code.dll")) return {exeDir / L"hp2code.dll", CodeSource::ExeDir};
  if (!dataDir.empty() && exists(dataDir / L"hp2code.dll")) return {dataDir / L"hp2code.dll", CodeSource::DataDir};
  return {exeDir / L"hp2code.dll", CodeSource::ExeDir};
}

// The game's logs are named after its executable (a test copy does not overwrite the log of a game being played).
inline std::wstring LogFileName(std::wstring_view stem) { return stem.empty() ? std::wstring(L"native.log") : std::wstring(stem) + L".log"; }
inline std::wstring StutterFileName(std::wstring_view stem) { return stem.empty() ? std::wstring(L"stutter.log") : std::wstring(stem) + L"-stutter.log"; }
// The launcher reads <stem>.log of the game it starts; a data folder from before the change only has native.log.
inline fs::path LogToRead(const fs::path& dataDir, std::wstring_view stem, const Exists& exists) {
  const fs::path named = dataDir / LogFileName(stem);
  if (exists(named)) return named;
  const fs::path old = dataDir / L"native.log";
  return exists(old) ? old : named;
}

}  // namespace gamepaths
