// "Copy diagnostics" on the About page: the plain-text block a player pastes into a bug report. Pure (no Windows API, no file
// access, no network): the launcher collects the values into a Diag and this composes the text. Privacy: the user's name and the
// home folder never appear (RedactPath), nothing leaves the PC by itself.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace diagnostics {

constexpr std::size_t kLogLines = 20;

struct Diag {
  std::wstring launcher, game, buildDate, windows, cpu, gpu, driver;
  unsigned threads = 0;
  std::uint64_t ramBytes = 0, vramBytes = 0;
  std::vector<std::pair<std::wstring, std::wstring>> settings;  // aspect, internal resolution, HD scale, texture mode, themes, language...
  std::wstring dataRoot;
  bool cacheMeasured = false;                                   // false: the Storage page has not measured yet
  std::uint64_t shaderCacheFiles = 0, shaderCacheBytes = 0, hdFiles = 0, hdBytes = 0;
  bool hdPackPresent = false;
  std::wstring disc;                                            // e.g. "verified" / "not verified" / "not set"
  std::wstring user, pc;                                        // for redaction only; never printed
  std::vector<std::wstring> logLines;                           // oldest first; only the last kLogLines are used
};

// A path under <drive>:\Users\<anything> (also with '/') becomes %USERPROFILE%\...; `user` (>= 2 characters) anywhere else becomes
// <user>, and `pc` becomes <pc>. Case-insensitive; the rest of the text is untouched.
std::wstring RedactPath(const std::wstring& text, const std::wstring& user, const std::wstring& pc = std::wstring());

// The block, in a fixed order, '\n' line ends, every free-form value redacted.
std::wstring Compose(const Diag& d);

}  // namespace diagnostics
