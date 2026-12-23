// The launcher's update check: GET the latest GitHub release (WinHTTP), compare versions, download the asset, verify its SHA-256.
// Nothing about the player is sent (a generic User-Agent, no identifiers). The pure parts (version compare, release JSON, hashing)
// are unit-tested with canned JSON; the network functions are only called by the launcher.
#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace update {
namespace fs = std::filesystem;

inline constexpr const wchar_t* kLatestHost = L"api.github.com";
inline constexpr const wchar_t* kLatestPath = L"/repos/awtomi/HotPursuit2PC/releases/latest";

struct Version {
  int major = 0, minor = 0, patch = 0;
  bool pre = false;  // "-rc1", "-beta": sorts before the same number without it
};
// "v0.5.1", "0.5.1-rc1", "1.2": false when no number is found.
bool ParseVersion(std::string_view text, Version& out);
int Compare(const Version& a, const Version& b);  // <0, 0, >0
// True when `latestTag` is a newer version than `current`; false when either is not a version.
bool IsNewer(std::string_view latestTag, std::string_view current);

struct Release {
  std::string tag;      // "v0.5.1"
  std::string name;     // asset file name
  std::string url;      // asset browser_download_url (https only)
  std::string sha256;   // 64 lower-case hex digits ("" when the release states none)
  std::uint64_t size = 0;
  std::string notes;    // the release body
  bool prerelease = false, draft = false;
};
// Reads a releases/latest answer. The asset is the "-setup.exe" for an installed copy and the "-win64.zip" for a
// portable one (the other one when the release has only that). The SHA-256 comes from the
// asset's "digest" ("sha256:<hex>"), else from the release notes' "SHA-256 (`<asset>`): `<hex>`" line. False (with `error`) when it
// is not a usable release (bad JSON, no tag, draft, no asset, a download URL that is not https).
bool ParseRelease(std::string_view json, Release& out, std::string& error, bool installed = true);

// ---- network (WinHTTP) ----
bool FetchLatest(std::string& json, std::string& error);  // 10 s timeouts, https, status 200 only
bool Download(const std::string& url, const fs::path& dest, const std::function<void(std::uint64_t done, std::uint64_t total)>& progress,
              const std::atomic<bool>& cancel, std::string& error);  // streams to dest + ".part", renames when complete

// ---- hashing ----
bool Sha256File(const fs::path& file, std::string& hexLower);
// The file's SHA-256 equals `expectedHex` (case-insensitive; an empty or malformed expectation is never a match).
bool VerifySha256(const fs::path& file, std::string_view expectedHex);

// The first-run decision: is there something to offer? `skippedTag` is the tag the player chose "never remind me" for.
bool ShouldOffer(const Release& r, std::string_view current, std::string_view skippedTag);

}  // namespace update
