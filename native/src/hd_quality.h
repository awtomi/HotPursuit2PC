// Per-texture quality record of an HD pack: <replace folder>\.quality (header only, Windows, shared by hp2-texup and the launcher).
// Text file, ASCII, one texture per line, tab separated:
//   # hp2-quality v1
//   <HASH>-<W>x<H> <TAB> scale <TAB> class <TAB> result <TAB> device <TAB> encoderVersion
// key     the original's file name without ".png" (hash and original size)
// scale   the scale of the file that was written (2, 4, 8)
// class   glyph | fewcolour | flat | photo | cpu-tiny | logo2 (what the texture is, how it was made; logo2: logo_art.h; logo1 before 2026-12-28)
// result  esrgan (a model result was used), ok (a CPU class made it as intended: glyph, few-colour, flat), lanczos-fallback (a model
//         was wanted, Lanczos was used), rejected (a model result failed the brightness check, Lanczos used), missing (no model
//         result, Lanczos used), low (Lanczos by choice: --filter lanczos/nearest/flat on photos, or a texture too small for the tool)
// device  native-<N> | safe-d3d12 | cpu
// A pack without the file (legacy) has no records: nothing is assumed about it.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <system_error>

namespace hdquality {

inline constexpr const char* kHeader = "# hp2-quality v1";
inline constexpr const char* kEncoderVersion = "texup-0.5.6";
// The first version that keeps smooth dark pictures out of the few-colour class (upscale.cpp, kFewRealColours).
inline constexpr const char* kFewColourFixedIn = "texup-0.5.6";

struct Entry {
  std::string key;
  std::uint32_t scale = 0;
  std::string cls, result, device, encoder;
  bool operator==(const Entry&) const = default;
};
using Map = std::map<std::string, Entry>;

// A field is one printable word: tabs, line breaks, spaces, control/non-ASCII characters become '_', an empty one '-'.
inline std::string Sanitize(const std::string& s) {
  std::string o;
  for (const char c : s) o += (static_cast<unsigned char>(c) < 33 || static_cast<unsigned char>(c) > 126) ? '_' : c;
  return o.empty() ? std::string("-") : o;
}

inline std::string Format(const Map& m) {
  std::string out = std::string(kHeader) + "\n";
  for (const auto& [k, e] : m)
    out += Sanitize(k) + "\t" + std::to_string(e.scale) + "\t" + Sanitize(e.cls) + "\t" + Sanitize(e.result) + "\t" + Sanitize(e.device) + "\t" + Sanitize(e.encoder) + "\n";
  return out;
}

// Lines that are not a six-field record are ignored (comments, damage). The text is never trusted beyond that.
inline Map Parse(const std::string& text) {
  Map m;
  std::size_t at = 0;
  while (at < text.size()) {
    std::size_t end = text.find('\n', at);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(at, end - at);
    at = end + 1;
    while (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line[0] == '#') continue;
    std::string f[6];
    std::size_t n = 0, from = 0;
    bool bad = false;
    while (true) {
      const std::size_t tab = line.find('\t', from);
      if (n >= 6) {
        bad = true;
        break;
      }
      f[n++] = line.substr(from, tab == std::string::npos ? std::string::npos : tab - from);
      if (tab == std::string::npos) break;
      from = tab + 1;
    }
    if (bad || n != 6 || f[0].empty() || f[1].empty() || f[1].size() > 3 || f[1].find_first_not_of("0123456789") != std::string::npos) continue;
    Entry e;
    e.key = f[0];
    e.scale = static_cast<std::uint32_t>(std::strtoul(f[1].c_str(), nullptr, 10));
    e.cls = f[2];
    e.result = f[3];
    e.device = f[4];
    e.encoder = f[5];
    m[e.key] = e;
  }
  return m;
}

inline bool ReadWholeFile(const std::filesystem::path& file, std::string& out) {
  out.clear();
  std::FILE* f = _wfopen(file.c_str(), L"rb");
  if (!f) return false;
  char buf[4096];
  std::size_t got;
  while ((got = std::fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, got);
  std::fclose(f);
  return true;
}

inline Map LoadFile(const std::filesystem::path& file) {
  std::string raw;
  return ReadWholeFile(file, raw) ? Parse(raw) : Map{};
}

// Written (temporary file + MoveFileExW) only when the content differs from what is on disk. True: the file is as wanted.
inline bool SaveFileIfChanged(const std::filesystem::path& file, const Map& m) {
  const std::string text = Format(m);
  std::string old;
  if (ReadWholeFile(file, old) && old == text) return true;
  const std::filesystem::path tmp = file.wstring() + L".tmp";
  bool wrote = false;
  if (std::FILE* f = _wfopen(tmp.c_str(), L"wb")) {
    wrote = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    wrote = std::fclose(f) == 0 && wrote;
  }
  if (wrote && MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
  std::error_code ec;
  std::filesystem::remove(tmp, ec);  // (our own temporary file; the old record file stays intact)
  return false;
}

// "<HASH>-<W>x<H>" -> W, H.
inline bool KeySize(const std::string& key, std::uint32_t& w, std::uint32_t& h) {
  const std::size_t dash = key.find('-');
  if (dash == std::string::npos) return false;
  char* e1 = nullptr;
  const unsigned long a = std::strtoul(key.c_str() + dash + 1, &e1, 10);
  if (!e1 || *e1 != 'x') return false;
  char* e2 = nullptr;
  const unsigned long b = std::strtoul(e1 + 1, &e2, 10);
  if (e2 == e1 + 1) return false;
  w = static_cast<std::uint32_t>(a);
  h = static_cast<std::uint32_t>(b);
  return true;
}

inline std::string KeyOf(const std::wstring& pngName) {
  std::string k;
  for (const wchar_t c : pngName) k += c < 128 ? static_cast<char>(c) : '_';
  if (k.size() > 4 && k.compare(k.size() - 4, 4, ".png") == 0) k.resize(k.size() - 4);
  return k;
}

inline const Entry* Find(const Map& m, const std::string& key) {
  const auto it = m.find(key);
  return it == m.end() ? nullptr : &it->second;
}

// The scale a record is measured against: the logos (class logo1 or logo2, logo_art.h) are written at 4x at most, whatever the pack's.
inline std::uint32_t TargetFor(const Entry& e, std::uint32_t targetScale) { return e.cls.rfind("logo", 0) == 0 && targetScale > 4 ? 4 : targetScale; }

// Should this texture be made again? `e` is its record (nullptr: none). Under --retry-low-quality "no record" retries (true here
// too; without the flag the caller never asks). A lower scale, a Lanczos fallback, a rejected or missing model result retry; "low"
// (Lanczos by choice) retries unless the texture is a tiny CPU one (a side under 16 px: the tool cannot take it).
inline bool ShouldRetry(const Entry* e, std::uint32_t targetScale, std::uint32_t origW, std::uint32_t origH) {
  if (!e) return true;
  if (e->scale < TargetFor(*e, targetScale)) return true;
  if (e->result == "lanczos-fallback" || e->result == "rejected" || e->result == "missing") return true;
  // a few-colour result of an earlier version may be banded: made again once (the new record carries this version)
  if (e->cls == "fewcolour" && e->encoder < kFewColourFixedIn) return true;
  if (e->result == "low") return !(e->cls == "cpu-tiny" && (origW < 16 || origH < 16));
  return false;
}

// Moves an obsolete result to <textures>\_to_delete\<oldScale>x\ (<textures> = the replace folder's parent; `replaceDir` is that
// folder or its sub-folder of generated files, replace\disc: the archive must not end up inside replace). Never overwrites, never
// deletes: a taken name gets "-1", "-2"...; if the move fails the original stays where it is (false). `moved` gets the new path.
inline bool MoveToDelete(const std::filesystem::path& existing, const std::filesystem::path& replaceDir, std::uint32_t oldScale, std::filesystem::path* moved = nullptr) {
  std::error_code ec;
  std::filesystem::path base = (replaceDir.has_filename() ? replaceDir : replaceDir.parent_path()).parent_path();
  if (_wcsicmp(base.filename().c_str(), L"replace") == 0) base = base.parent_path();
  const std::filesystem::path dir = base / L"_to_delete" / (std::to_wstring(oldScale) + L"x");
  std::filesystem::create_directories(dir, ec);
  if (!std::filesystem::exists(dir, ec)) return false;
  const std::wstring stem = existing.stem().wstring(), ext = existing.extension().wstring();
  for (int n = 0; n < 10000; ++n) {
    const std::filesystem::path to = dir / (n == 0 ? stem + ext : stem + L"-" + std::to_wstring(n) + ext);
    if (std::filesystem::exists(to, ec)) continue;
    // no MOVEFILE_REPLACE_EXISTING: an existing target makes the call fail instead of being overwritten; COPY_ALLOWED lets Windows
    // copy and then remove the source itself, and only after the copy succeeded
    if (MoveFileExW(existing.c_str(), to.c_str(), MOVEFILE_COPY_ALLOWED)) {
      if (moved) *moved = to;
      return true;
    }
    const DWORD err = GetLastError();
    if (err != ERROR_ALREADY_EXISTS && err != ERROR_FILE_EXISTS) return false;
  }
  return false;
}

struct Summary {
  std::uint32_t total = 0;       // replacements found for the originals
  std::uint32_t unrecorded = 0;  // of them, without a record (legacy pack or hand-made)
  std::uint32_t retryable = 0;   // recorded and ShouldRetry
  std::uint32_t fallback = 0;    // result lanczos-fallback or missing
  std::uint32_t rejected = 0;    // result rejected
  std::uint32_t lowerScale = 0;  // recorded at a scale below the target
  std::uint32_t builtinOnly = 0;  // result "low" (made without the upscaler) that a retry with it would really improve
};

inline Summary CountLowQuality(const std::filesystem::path& originalsDir, const std::filesystem::path& replaceDir, std::uint32_t targetScale) {
  Summary s;
  const Map m = LoadFile(replaceDir / L".quality");
  std::error_code ec;
  for (const auto& f : std::filesystem::directory_iterator(originalsDir, ec)) {
    if (!f.is_regular_file(ec) || f.path().extension() != L".png") continue;
    if (!std::filesystem::exists(replaceDir / f.path().filename(), ec)) continue;
    ++s.total;
    const std::string key = KeyOf(f.path().filename().wstring());
    const Entry* e = Find(m, key);
    if (!e) {
      ++s.unrecorded;
      continue;
    }
    std::uint32_t w = 0, h = 0;
    KeySize(key, w, h);
    if (ShouldRetry(e, targetScale, w, h)) ++s.retryable;
    if (e->result == "lanczos-fallback" || e->result == "missing") ++s.fallback;
    if (e->result == "rejected") ++s.rejected;
    if (e->scale < TargetFor(*e, targetScale)) ++s.lowerScale;
    // (a side under 16 px stays Lanczos whatever is installed: counting it would keep the launcher's offer up for good)
    if (e->result == "low" && w >= 16 && h >= 16) ++s.builtinOnly;
  }
  return s;
}

}  // namespace hdquality
