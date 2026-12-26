// The import's disc check (disc_files.h) on invented entries: missing, another size, other contents, big and optional files.
#include <map>
#include <string>

#include "disc_files.h"
#include "minitest.h"

namespace {
struct Entry {
  const wchar_t* path;
  std::uint64_t size;
  const char* sha256;
};
struct File {
  std::uint64_t size;
  std::string sha256;
};
constexpr std::uint64_t kBig = launcher::kDiscHashLimit + 1;
const Entry kList[] = {{L"A/SMALL.BIN", 10, "aa"}, {L"A/VSSVER.SCC", 2, "bb"}, {L"BIG.BIN", kBig, "cc"}};

// The index of the first bad entry (3: none).
int Bad(const std::map<std::wstring, File>& disc) {
  const Entry* e = launcher::FirstBadDiscFile(
      std::begin(kList), std::end(kList),
      [&](const Entry& m) -> std::optional<std::uint64_t> {
        const auto f = disc.find(m.path);
        if (f == disc.end()) return std::nullopt;
        return f->second.size;
      },
      [&](const Entry& m) { return disc.at(m.path).sha256; });
  return static_cast<int>(e - kList);
}
std::map<std::wstring, File> Good() { return {{L"A/SMALL.BIN", {10, "aa"}}, {L"BIG.BIN", {kBig, "other"}}}; }
}  // namespace

TEST(a_matching_disc_passes) { CHECK_EQ(Bad(Good()), 3); }  // (no optional file; a big file is not hashed)

TEST(missing_size_and_contents_are_refused) {
  auto d = Good();
  d.erase(L"A/SMALL.BIN");
  CHECK_EQ(Bad(d), 0);
  d = Good();
  d[L"A/SMALL.BIN"].sha256 = "zz";
  CHECK_EQ(Bad(d), 0);
  d = Good();
  d[L"BIG.BIN"].size -= 1;
  CHECK_EQ(Bad(d), 2);
}

TEST(the_optional_file_never_refuses) {
  auto d = Good();
  d[L"A/VSSVER.SCC"] = {99, "zz"};
  CHECK_EQ(Bad(d), 3);
}

MINITEST_MAIN()
