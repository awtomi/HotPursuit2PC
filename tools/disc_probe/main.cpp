// hp2-disc-probe <iso-or-folder> [--out report.txt]
// Read-only: prints a text report (names, sizes, hashes, patch-word checks) and compares it with the hash-only edition registry.
// Exit codes: 0 known profile fully matches, 3 known serial but different hash, 4 unknown edition, 1 error.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include "probe.h"

namespace {
const char kEmbeddedProfiles[] =
#include "edition_profiles.inc"
    ;
}

int main(int argc, char** argv) {
  std::string input, out;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) out = argv[++i];
    else if (input.empty() && argv[i][0] != '-') input = argv[i];
    else input.clear(), i = argc;  // (unknown option: usage below)
  }
  if (input.empty()) {
    std::fputs("usage: hp2-disc-probe <iso-or-folder> [--out report.txt]\nReads only; prints a report of names, sizes and hashes.\n", stderr);
    return 1;
  }
  std::string error;
  std::unique_ptr<hp2probe::DiscSource> disc;
  std::error_code ec;
  if (std::filesystem::is_directory(hp2probe::PathFromUtf8(input), ec)) disc = hp2probe::OpenFolder(input, error);
  else disc = hp2probe::OpenIso(input, error);
  if (!disc) {
    std::fprintf(stderr, "hp2-disc-probe: %s\n", error.c_str());
    return 1;
  }
  const std::vector<hp2probe::Profile> profiles = hp2probe::ParseProfiles(kEmbeddedProfiles);
  const hp2probe::Result r = hp2probe::Probe(*disc, profiles);
  std::fwrite(r.report.data(), 1, r.report.size(), stdout);
  if (!out.empty()) {
    std::ofstream f(hp2probe::PathFromUtf8(out), std::ios::binary | std::ios::trunc);
    f.write(r.report.data(), static_cast<std::streamsize>(r.report.size()));
    if (!f) {
      std::fprintf(stderr, "hp2-disc-probe: cannot write %s\n", out.c_str());
      return 1;
    }
  }
  return r.exitCode;
}
