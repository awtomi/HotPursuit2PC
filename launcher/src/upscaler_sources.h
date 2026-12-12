// Where an upscaler comes from (ADR 0037 section B): the official GitHub page check, and "Import from Downloads...": which zips / folders in the
// player's Downloads folder look like the package of a registry slot. The directory listing is injected (ListFn) so the matching is pure and
// tested without a real Downloads folder; DiskLister() is the real one. Nothing is read, moved or deleted here: the caller installs a candidate
// with hp2upscalers::Install (a local source is copied / extracted, never touched).
#pragma once
#include <algorithm>
#include <cctype>
#include <cwctype>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "esrgan_import.h"
#include "upscaler_registry.h"

namespace hp2sources {
namespace fs = std::filesystem;

struct Entry {
  fs::path path;
  bool isDir = false;
};
using ListFn = std::function<std::vector<Entry>(const fs::path& dir)>;     // top level of `dir`; empty when unreadable
using CheckFn = std::function<bool(const std::string& id, const fs::path& folder)>;  // is this folder a complete package?

// Only https://github.com/<owner>/<repo>/releases[/...] pages are ever opened (no other host, no http, no credentials / odd characters).
inline bool IsGithubReleasesUrl(std::string_view u) {
  constexpr std::string_view kHead = "https://github.com/";
  if (u.rfind(kHead, 0) != 0) return false;
  for (const char c : u)
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '/' || c == '-' || c == '_' || c == '.' || c == ':')) return false;
  const std::string_view rest = u.substr(kHead.size());
  const std::size_t s1 = rest.find('/');
  if (s1 == std::string_view::npos || s1 == 0) return false;
  const std::size_t s2 = rest.find('/', s1 + 1);
  if (s2 == std::string_view::npos || s2 == s1 + 1) return false;
  return rest.substr(s2 + 1).rfind("releases", 0) == 0;
}
inline bool HasReleasesPage(const upscalers::Upscaler& u) { return u.releasesUrl && IsGithubReleasesUrl(u.releasesUrl); }

inline std::wstring Lower(std::wstring s) {
  std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  return s;
}
inline bool Has(const std::wstring& hay, const wchar_t* needle) { return hay.find(needle) != std::wstring::npos; }

// Does the name of a download / folder look like the package of slot `id`?  realesrgan-x4plus: *esrgan* (a Linux / macOS build or a Nomos
// file is not it); nomos8ksc: *nomos*. Zips need the .zip extension; folders any name. Other ids (builtin, auto) never match.
inline bool NameMatches(std::string_view id, const fs::path& p, bool isDir) {
  const std::wstring name = Lower(p.filename().wstring());
  if (!isDir && Lower(p.extension().wstring()) != L".zip") return false;
  if (id == upscalers::kX4plus) return Has(name, L"esrgan") && !Has(name, L"nomos") && !Has(name, L"ubuntu") && !Has(name, L"linux") && !Has(name, L"macos");
  if (id == upscalers::kNomos) return Has(name, L"nomos");
  return false;
}

// The real Downloads listing: top level only, links skipped, unreadable folders give an empty list.
inline ListFn DiskLister() {
  return [](const fs::path& dir) {
    std::vector<Entry> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code e2;
      if (it->is_symlink(e2)) continue;
      const bool d = it->is_directory(e2);
      if (d || it->is_regular_file(e2)) out.push_back({it->path(), d});
    }
    return out;
  };
}

// A folder that holds what the slot needs: the tool (exe + models, directly or inside the one folder a build zip is extracted to) or the
// pinned model files (up to two folders deep).
inline bool FolderLooksComplete(const std::string& id, const fs::path& dir) {
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) return false;
  if (id == upscalers::kX4plus) {
    if (hp2esrgan::ValidateInstall(dir)) return true;
    int subs = 0;
    bool ok = false;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
      if (it->is_directory(ec)) ++subs, ok = hp2esrgan::ValidateInstall(it->path());
    return subs == 1 && ok;
  }
  const upscalers::Upscaler* u = upscalers::Find(id);
  if (!u || u->files.empty()) return false;
  for (const hp2models::FileSpec& f : u->files) {
    bool found = false;
    for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
      if (it.depth() > 2) {
        it.disable_recursion_pending();
        continue;
      }
      std::error_code e2;
      if (it->is_regular_file(e2) && !it->is_symlink(e2) && Lower(it->path().filename().wstring()) == Lower(std::wstring(f.name, f.name + std::char_traits<char>::length(f.name)))) {
        found = true;
        break;
      }
    }
    if (!found) return false;
  }
  return true;
}

// The candidates for slot `id` in `downloads`: matching entries of the top level and of each folder one level in. A folder must pass `check`
// (default FolderLooksComplete) to count; a zip is judged by name (Install verifies its content). Order: top level first, then nested.
inline std::vector<fs::path> FindCandidates(std::string_view id, const fs::path& downloads, const ListFn& list, const CheckFn& check = {}) {
  std::vector<fs::path> out;
  if (downloads.empty() || !list) return out;
  const std::string sid(id);
  const auto consider = [&](const Entry& e) {
    if (!NameMatches(id, e.path, e.isDir)) return;
    if (e.isDir && !(check ? check(sid, e.path) : FolderLooksComplete(sid, e.path))) return;
    if (std::find(out.begin(), out.end(), e.path) == out.end()) out.push_back(e.path);
  };
  const std::vector<Entry> top = list(downloads);
  for (const Entry& e : top) consider(e);
  for (const Entry& e : top)
    if (e.isDir)
      for (const Entry& c : list(e.path)) consider(c);
  return out;
}

}  // namespace hp2sources
