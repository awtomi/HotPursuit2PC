// Storage classifier: sorts the files of the data root (userdata.cpp: HP2_DATA_DIR / %LOCALAPPDATA% / portable exe dir) into
// categories for the Storage page, sums bytes and file counts, says what may ever be deleted, and checks that a path stays
// inside the data root. Pure, header-only, no throws (error_code overloads only). Mirrors what cache_clean.cpp (kPlaces) and
// tasks.cpp (ClearHdTextures) already remove; the base game, saves, screenshots and the disc copy are never deletable.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <map>
#include <string>
#include <system_error>
#include <vector>

namespace hp2storage {
namespace fs = std::filesystem;

enum class Category {
  Cache,        // shader cache, update downloads, logs
  HdTextures,   // generated HD (textures\replace, textures\disc, dump, archive, prepared cache hd-pack.hp2tc), ESRGAN tool output
  Branding,     // branding\ : artwork read from the player's own disc (branding.h), made again from the disc; local only
  BaseGame,    // nfshp2.exe, hp2code.dll (never deletable)
  Saves,        // saves\ (mc0, backups)  (never deletable)
  Screenshots,  // screenshots\           (never deletable)
  Disc,         // disc\ copy, ISO, ROM   (never deletable)
  Other,        // settings, anything unknown (never deletable)
};

inline constexpr Category kAllCategories[] = {Category::Cache, Category::HdTextures, Category::Branding, Category::BaseGame, Category::Saves,
                                              Category::Screenshots, Category::Disc, Category::Other};

struct Usage {
  std::uint64_t bytes = 0;
  std::uint64_t files = 0;
};
using Report = std::map<Category, Usage>;

// Single source of truth for what the launcher may delete (cache_clean.cpp and tasks.cpp ClearHdTextures use these; the
// classifier below agrees with them, and test_storage checks that). Folders relative to the data root, 2 or 3 parts.
struct RelDir {
  const wchar_t* a;
  const wchar_t* b;
  const wchar_t* c;  // nullptr when the folder has two parts
};
inline constexpr RelDir kCacheDirs[] = {{L"cache", L"shaders", nullptr}, {L"updates", L"downloads", nullptr}};
// Of <data root>\\updates\\downloads only the files the updater itself put there are regenerable: a release's setup or zip, by its name
// (updater.cpp picks assets by these endings), also while it is being written. A copy of the program unzipped there is the player's,
// with saves of its own once it was started.
inline bool IsUpdateDownload(std::wstring name);
// Folders whose generated files ClearHdTextures removes (relative to the TEXTURES root = <data root>\textures).
inline constexpr const wchar_t* kHdGeneratedDirs[][2] = {{L"disc", nullptr}, {L"replace", L"disc"}, {L"replace", L"auto"}};
// Folders of <data root>\textures the Storage page's "Delete all HD textures" removes (generated, dumped, archived, replacements).
inline constexpr const wchar_t* kHdTextureDirs[] = {L"replace", L"disc", L"dump", L"archive"};
inline constexpr const wchar_t* kHdPrepared = L"hd-pack.hp2tc";  // <data root>\cache\ (+ ".part" while being written)
inline fs::path DirPath(const fs::path& root, const RelDir& d) {
  fs::path p = root / d.a / d.b;
  if (d.c) p /= d.c;
  return p;
}
inline fs::path HdGeneratedPath(const fs::path& texRoot, const wchar_t* const (&d)[2]) {
  fs::path p = texRoot / d[0];
  if (d[1]) p /= d[1];
  return p;
}

// Only regenerable data may be offered for deletion.
inline bool IsDeletable(Category c) { return c == Category::Cache || c == Category::HdTextures || c == Category::Branding; }
inline constexpr const wchar_t* kBrandingDir = L"branding";  // <data root>\branding
inline constexpr const wchar_t* kUpscaleModelsDir = L"upscale-models";  // <data root>\upscale-models\<model>.param/.bin (upscale_models.h)

inline const wchar_t* CategoryName(Category c) {
  switch (c) {
    case Category::Cache: return L"Cache";
    case Category::HdTextures: return L"HD textures";
    case Category::Branding: return L"Branding";
    case Category::BaseGame: return L"Base game";
    case Category::Saves: return L"Saves";
    case Category::Screenshots: return L"Screenshots";
    case Category::Disc: return L"Disc copy";
    case Category::Other: return L"Other";
  }
  return L"Other";
}

namespace detail {
inline std::wstring Lower(std::wstring s) {
  std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
  return s;
}
inline std::vector<std::wstring> Parts(const fs::path& rel) {
  std::vector<std::wstring> v;
  for (const fs::path& p : rel) {
    const std::wstring s = p.wstring();
    if (!s.empty() && s != L".") v.push_back(Lower(s));
  }
  return v;
}
inline bool EndsWith(const std::wstring& n, const wchar_t* s) {
  const std::wstring t = s;
  return n.size() >= t.size() && n.compare(n.size() - t.size(), t.size(), t) == 0;
}
}  // namespace detail

inline bool IsUpdateDownload(std::wstring name) {
  name = detail::Lower(std::move(name));
  if (detail::EndsWith(name, L".part")) name.resize(name.size() - 5);
  return detail::EndsWith(name, L"-setup.exe") || detail::EndsWith(name, L"-win64.zip");
}

// Category of a path RELATIVE to the data root. Unknown or escaping ("..") paths are Other (so never deletable).
inline Category ClassifyRelative(const fs::path& rel) {
  using namespace detail;
  const std::vector<std::wstring> p = Parts(rel);
  if (p.empty() || rel.is_absolute() || rel.has_root_name() || rel.has_root_directory()) return Category::Other;
  for (const std::wstring& s : p)
    if (s == L"..") return Category::Other;
  const std::wstring& a = p[0];
  const std::wstring& last = p.back();
  const bool two = p.size() >= 2;
  if (a == kBrandingDir) return Category::Branding;
  if (a == L"saves") return Category::Saves;
  if (a == L"screenshots") return Category::Screenshots;
  if (a == L"disc") return Category::Disc;
  if (EndsWith(last, L".iso") || a == L"rom") return Category::Disc;
  if (p.size() == 1 && (a == L"nfshp2.exe" || a == L"hotpursuit2native.exe" || a == L"hp2code.dll")) return Category::BaseGame;
  for (const RelDir& d : kCacheDirs)
    if (two && a == d.a && p[1] == d.b) return &d != &kCacheDirs[1] || (p.size() == 3 && IsUpdateDownload(last)) ? Category::Cache : Category::Other;
  if (a == L"cache") {
    const std::wstring prep = kHdPrepared;
    if (two && (p[1] == prep || p[1] == prep + L".part")) return Category::HdTextures;
    return Category::Other;
  }
  if (a == L"updates") return Category::Other;
  if (a == L"textures") {
    for (const wchar_t* d : kHdTextureDirs)
      if (two && p[1] == d) return Category::HdTextures;
    return Category::Other;  // glyphs.txt etc.: the player's own
  }
  if (a == kUpscaleModelsDir)  // only the model files the launcher installs (<name>.param / .bin / .part), directly inside
    return (p.size() == 2 && (EndsWith(last, L".param") || EndsWith(last, L".bin") || EndsWith(last, L".part"))) ? Category::HdTextures : Category::Other;
  if (a == L"tools") return (two && p[1] == L"realesrgan") ? Category::HdTextures : Category::Other;
  if (p.size() == 1 && EndsWith(last, L".log")) return Category::Cache;
  return Category::Other;
}

// True when `path` (absolute, or relative to `root`) stays inside `root`: lexical check first (rejects "..", other drives,
// absolute paths elsewhere), then the real location (resolves links/junctions that might lead out). Conservative: any
// error resolving a path means "not inside". The root itself is not "inside" (nothing may delete the root).
inline bool IsInsideRoot(const fs::path& root, const fs::path& path, std::error_code& ec) {
  ec.clear();
  if (root.empty() || path.empty()) return false;
  const fs::path r = root.lexically_normal();
  const fs::path abs = (path.is_absolute() ? path : r / path).lexically_normal();
  const fs::path rel = abs.lexically_relative(r);
  if (rel.empty() || rel == L"." || rel.is_absolute()) return false;
  for (const fs::path& s : rel)
    if (s == L"..") return false;
  // Real locations (weakly_canonical resolves existing links; the tail may not exist yet).
  std::error_code e1, e2;
  const fs::path rr = fs::weakly_canonical(r, e1), ra = fs::weakly_canonical(abs, e2);
  if (e1 || e2) {
    ec = e1 ? e1 : e2;
    return false;
  }
  const fs::path rel2 = ra.lexically_relative(rr);
  if (rel2.empty() || rel2 == L"." || rel2.is_absolute()) return false;
  for (const fs::path& s : rel2)
    if (s == L"..") return false;
  return true;
}
inline bool IsInsideRoot(const fs::path& root, const fs::path& path) {
  std::error_code ec;
  return IsInsideRoot(root, path, ec);
}

// Classify an absolute path under `root`; Other when outside.
inline Category Classify(const fs::path& root, const fs::path& file) {
  if (!IsInsideRoot(root, file)) return Category::Other;
  const fs::path abs = (file.is_absolute() ? file : root / file).lexically_normal();
  return ClassifyRelative(abs.lexically_relative(root.lexically_normal()));
}

// Sum every regular file under the data root by category. Links and junctions are neither counted nor entered.
inline Report Measure(const fs::path& root, std::error_code& ec) {
  Report out;
  for (Category c : kAllCategories) out[c] = Usage{};
  ec.clear();
  if (!fs::is_directory(root, ec)) return out;
  const fs::path r = root.lexically_normal();
  for (fs::recursive_directory_iterator it(r, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code e2;
    if (it->is_symlink(e2)) {
      if (it->is_directory(e2)) it.disable_recursion_pending();
      continue;
    }
    if (!it->is_regular_file(e2)) continue;
    const std::uintmax_t size = it->file_size(e2);
    if (e2) continue;
    Usage& u = out[ClassifyRelative(it->path().lexically_relative(r))];
    u.bytes += size;
    ++u.files;
  }
  return out;
}
inline Report Measure(const fs::path& root) {
  std::error_code ec;
  return Measure(root, ec);
}

// What "delete all <category>" sends to the Recycle Bin: the existing top-level folders/files of that category under `root`
// (never a link). Empty for categories that are not deletable (saves, screenshots, disc copy, base game, other).
inline std::vector<fs::path> CollectTargets(const fs::path& root, Category c) {
  std::vector<fs::path> out;
  if (!IsDeletable(c)) return out;
  std::error_code ec;
  const auto add = [&](const fs::path& p) {
    if (fs::exists(fs::symlink_status(p, ec)) && !fs::is_symlink(p, ec)) out.push_back(p);
  };
  if (c == Category::Cache) {
    add(DirPath(root, kCacheDirs[0]));
    const fs::path downloads = DirPath(root, kCacheDirs[1]);  // the updater's files one by one: the folder and anything else in it stay
    std::error_code de;
    if (fs::is_directory(downloads, de) && !fs::is_symlink(downloads, de))
      for (fs::directory_iterator it(downloads, de), end; !de && it != end; it.increment(de)) {
        std::error_code e2;
        if (it->is_regular_file(e2) && IsUpdateDownload(it->path().filename().wstring())) add(it->path());
      }
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code e2;
      if (it->is_regular_file(e2) && detail::EndsWith(detail::Lower(it->path().filename().wstring()), L".log")) add(it->path());
    }
  } else if (c == Category::Branding) {
    add(root / kBrandingDir);
  } else {
    for (const wchar_t* d : kHdTextureDirs) add(root / L"textures" / d);
    add(root / L"cache" / kHdPrepared);
    add(root / L"cache" / (std::wstring(kHdPrepared) + L".part"));
    // upscale models: individual installed files only (the folder itself and anything else in it stay)
    std::error_code me;
    const fs::path md = root / kUpscaleModelsDir;
    if (fs::is_directory(md, me) && !fs::is_symlink(md, me))
      for (fs::directory_iterator it(md, me), end; !me && it != end; it.increment(me)) {
        std::error_code e2;
        const std::wstring n = detail::Lower(it->path().filename().wstring());
        if (it->is_regular_file(e2) && (detail::EndsWith(n, L".param") || detail::EndsWith(n, L".bin") || detail::EndsWith(n, L".part"))) add(it->path());
      }
  }
  return out;
}

// Bytes and files under exactly those targets (what deleting would free; links are neither counted nor entered).
inline Usage MeasureTargets(const fs::path& root, Category c) {
  Usage u;
  for (const fs::path& t : CollectTargets(root, c)) {
    std::error_code ec;
    if (fs::is_regular_file(t, ec)) {
      u.bytes += fs::file_size(t, ec);
      ++u.files;
      continue;
    }
    for (fs::recursive_directory_iterator it(t, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code e2;
      if (it->is_symlink(e2)) {
        if (it->is_directory(e2)) it.disable_recursion_pending();
        continue;
      }
      if (!it->is_regular_file(e2)) continue;
      const std::uintmax_t size = it->file_size(e2);
      if (e2) continue;
      u.bytes += size;
      ++u.files;
    }
  }
  return u;
}

inline Usage TotalOf(const Report& r, bool deletableOnly = false) {
  Usage t;
  for (const auto& [c, u] : r)
    if (!deletableOnly || IsDeletable(c)) t.bytes += u.bytes, t.files += u.files;
  return t;
}

}  // namespace hp2storage
