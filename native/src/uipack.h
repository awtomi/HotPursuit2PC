// UI Pack manifest (ADR 0027): strict, read-only validation of a folder of replacement UI art (menus, HUD, glyphs, fonts).
// Nothing is loaded and nothing is written here: a pack is either fully valid (every path safe, every file present with the
// declared size and SHA-256) or rejected with a reason, and the caller then keeps the built-in art.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace uipack {

struct Version {
  int major = 0, minor = 0, patch = 0;
};
bool ParseVersion(std::string_view text, Version& out);  // "1.2.3" only, each part 0..9999
int Compare(const Version& a, const Version& b);         // <0, 0, >0

struct Replacement {
  std::string path;    // relative to the pack folder, forward slashes
  std::string sha256;  // 64 lowercase hex digits
  std::uint64_t size = 0;
  int scale = 1;  // art pixels per original pixel, 1..16
};

struct Range {
  Version min;
  Version max;
  bool hasMax = false;
};

struct Manifest {
  std::string id, name, version, author, license;
  Range game, launcher;
  std::vector<Replacement> art;
};

constexpr std::size_t kMaxManifestBytes = 1u << 20;
constexpr std::size_t kMaxReplacements = 4096;
constexpr std::uint64_t kMaxFileBytes = 64ull << 20;

// Relative path rules: non-empty, <= 240 chars, '/' separators only, no "." or ".." or empty segment, no drive/colon, no leading
// slash, no control characters, extension png/dds/ttf/otf.
bool PathIsSafe(std::string_view rel);

// Parses and checks the manifest text alone (schema: docs/ui-pack/uipack.schema.json). No file access.
bool ParseManifest(std::string_view json, Manifest& out, std::string& error);

// Does the pack accept these game and launcher versions?
bool IsCompatible(const Manifest& m, const Version& game, const Version& launcher, std::string& error);

// SHA-256 of a file as 64 lowercase hex digits (BCrypt). False if it cannot be read.
bool Sha256File(const std::filesystem::path& file, std::string& hexLower);

// The whole check, read-only: reads <dir>/manifest.json, validates it, checks versions, then for every replacement confirms the
// file is a regular file inside <dir> with the declared size and SHA-256. On false, `out` is empty and `error` says why.
bool Validate(const std::filesystem::path& dir, const Version& game, const Version& launcher, Manifest& out, std::string& error);

}  // namespace uipack
