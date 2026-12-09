#include "diagnostics.h"

#include <cwchar>
#include <cwctype>

namespace diagnostics {
namespace {

bool EqNoCase(const std::wstring& s, std::size_t at, const std::wstring& n) {
  if (at + n.size() > s.size()) return false;
  for (std::size_t k = 0; k < n.size(); ++k)
    if (std::towlower(s[at + k]) != std::towlower(n[k])) return false;
  return true;
}

std::wstring ReplaceNoCase(const std::wstring& s, const std::wstring& needle, const std::wstring& with) {
  if (needle.size() < 2) return s;  // a one-letter name would mangle everything
  std::wstring out;
  for (std::size_t i = 0; i < s.size();) {
    if (EqNoCase(s, i, needle)) {
      out += with;
      i += needle.size();
    } else {
      out += s[i++];
    }
  }
  return out;
}

bool IsSep(wchar_t c) { return c == L'\\' || c == L'/'; }

// "X:\Users\name" -> %USERPROFILE%
std::wstring HomeToPlaceholder(const std::wstring& s) {
  static const std::wstring kUsers = L"users";
  std::wstring out;
  for (std::size_t i = 0; i < s.size();) {
    if (i + 9 <= s.size() && std::iswalpha(s[i]) && s[i + 1] == L':' && IsSep(s[i + 2]) && EqNoCase(s, i + 3, kUsers) && IsSep(s[i + 8])) {
      std::size_t e = i + 9;
      while (e < s.size() && !IsSep(s[e]) && s[e] != L'"' && s[e] != L'\'' && s[e] != L'|' && s[e] != L'\r' && s[e] != L'\n') ++e;
      if (e > i + 9) {
        out += L"%USERPROFILE%";
        i = e;
        continue;
      }
    }
    out += s[i++];
  }
  return out;
}

std::wstring Gb(std::uint64_t bytes) {
  wchar_t b[32];
  swprintf_s(b, L"%.1f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
  return b;
}
std::wstring Mb(std::uint64_t bytes) {
  wchar_t b[32];
  swprintf_s(b, L"%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  return b;
}

}  // namespace

std::wstring RedactPath(const std::wstring& text, const std::wstring& user, const std::wstring& pc) {
  std::wstring t = ReplaceNoCase(text, user, L"<user>");  // first: "%USERPROFILE%" must not be hit by a user called "profile"
  t = HomeToPlaceholder(t);
  return ReplaceNoCase(t, pc, L"<pc>");
}

std::wstring Compose(const Diag& d) {
  auto R = [&](const std::wstring& v) { return RedactPath(v, d.user, d.pc); };
  auto row = [&](const wchar_t* k, const std::wstring& v) { return std::wstring(k) + L": " + (v.empty() ? L"unknown" : R(v)) + L"\n"; };
  std::wstring t = L"HotPursuit2PC diagnostics\n";
  t += row(L"Launcher", d.launcher);
  t += row(L"Game", d.game);
  t += row(L"Build date", d.buildDate);
  t += row(L"Windows", d.windows);
  t += row(L"CPU", d.cpu.empty() ? L"" : d.cpu + (d.threads ? L" (" + std::to_wstring(d.threads) + L" threads)" : L""));
  t += row(L"RAM", d.ramBytes ? Gb(d.ramBytes) : L"");
  t += row(L"GPU", d.gpu.empty() ? L"" : d.gpu + (d.vramBytes ? L", " + Gb(d.vramBytes) + L" VRAM" : L""));
  t += row(L"Driver", d.driver);
  t += L"Settings:\n";
  for (const auto& s : d.settings) t += L"  " + R(s.first) + L" = " + R(s.second) + L"\n";
  t += row(L"Data folder", d.dataRoot);
  const std::wstring hd = d.hdPackPresent ? L"present" : L"absent";
  if (d.cacheMeasured) {
    t += L"Shader cache: " + std::to_wstring(d.shaderCacheFiles) + L" files, " + Mb(d.shaderCacheBytes) + L"\n";
    t += L"HD textures: " + hd + L", " + std::to_wstring(d.hdFiles) + L" files, " + Mb(d.hdBytes) + L"\n";
  } else {
    t += L"Shader cache: not measured\nHD textures: " + hd + L"\n";
  }
  t += row(L"Disc", d.disc);
  const std::size_t from = d.logLines.size() > kLogLines ? d.logLines.size() - kLogLines : 0;
  t += L"native.log (last " + std::to_wstring(d.logLines.size() - from) + L" lines):\n";
  if (d.logLines.empty()) t += L"  (none)\n";
  for (std::size_t i = from; i < d.logLines.size(); ++i) t += L"  " + R(d.logLines[i]) + L"\n";
  return t;
}

}  // namespace diagnostics
