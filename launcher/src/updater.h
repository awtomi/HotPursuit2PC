// The launcher's update check: GET the GitHub releases of the chosen channel (WinHTTP), compare versions, download the asset, verify its SHA-256.
// Nothing about the player is sent (a generic User-Agent, no identifiers). The pure parts (version compare, release JSON, hashing)
// are unit-tested with canned JSON; the network functions are only called by the launcher.
#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace update {
namespace fs = std::filesystem;

inline constexpr const wchar_t* kLatestHost = L"api.github.com";
inline constexpr const wchar_t* kLatestPath = L"/repos/awtomi/HotPursuit2PC/releases/latest";  // (never a pre-release)
inline constexpr const wchar_t* kListPath = L"/repos/awtomi/HotPursuit2PC/releases?per_page=30";  // newest first, pre-releases too

// [updates] channel. Stable (default) never offers a pre-release; Nightly offers the newest of the nightlies and the releases.
enum class Channel { Stable = 0, Nightly = 1 };

struct Version {
  int major = 0, minor = 0, patch = 0;
  bool pre = false;  // "-rc1", "-nightly.2": sorts before the same number without it
  int nightly = 0;   // N of "-nightly.N" (0: not a nightly): 0.6.2-nightly.1 < 0.6.2-nightly.2 < 0.6.2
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
// The releases list (or a single release): the unusable ones are left out. False (with `error`) when the answer is not JSON.
bool ParseReleaseList(std::string_view json, std::vector<Release>& out, std::string& error, bool installed = true);

// ---- network (WinHTTP) ----
// Stable: releases/latest; Nightly: the releases list. 10 s timeouts, https, status 200 only.
bool FetchReleases(Channel channel, std::string& json, std::string& error);
bool Download(const std::string& url, const fs::path& dest, const std::function<void(std::uint64_t done, std::uint64_t total)>& progress,
              const std::atomic<bool>& cancel, std::string& error);  // streams to dest + ".part", renames when complete

// ---- hashing ----
bool Sha256File(const fs::path& file, std::string& hexLower);
// The file's SHA-256 equals `expectedHex` (case-insensitive; an empty or malformed expectation is never a match).
bool VerifySha256(const fs::path& file, std::string_view expectedHex);

struct Offer {
  Release release;
  bool downgrade = false;  // the way back: an older stable release while a nightly runs on the Stable channel
};
// Is there something to offer? The highest release of the channel when it is newer than `current`; on the Stable channel with a
// nightly (or other pre-release) running, the latest stable release even when it is older. `skippedTag` is the tag the player
// chose "never remind me" for.
bool ChooseOffer(const std::vector<Release>& releases, std::string_view current, Channel channel, std::string_view skippedTag, Offer& out);
// Whether an offer may be shown: the way back to an older stable release only when the player asked (the channel button or Check for
// Updates), never by the check at start - Stable is the default channel, also under a nightly installed by hand.
inline bool Announce(const Offer& offer, bool asked) { return asked || !offer.downgrade; }

}  // namespace update
