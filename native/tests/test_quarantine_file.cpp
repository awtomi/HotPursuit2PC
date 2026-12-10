// quarantine.txt: hash from a pack file name, serialize / parse round trip, bounds (header only).
#include "quarantine_file.h"

#include "minitest.h"

TEST(hash_from_pack_file_names) {
  CHECK(quarantinefile::HashFromPath(L"D:/t\\replace\\0123456789ABCDEF-16x8.png") == "0123456789ABCDEF");
  CHECK(quarantinefile::HashFromPath(L"a/b/00000000000000aa-4x4.png") == "00000000000000aa");
  CHECK(quarantinefile::HashFromPath(L"deadbeef.txt") == "deadbeef");  // any leading hex digits count (a pack name has 16)
  CHECK(quarantinefile::HashFromPath(L"zzz.png").empty());
}

TEST(round_trip_and_cleaning) {
  const std::vector<quarantinefile::Entry> in = {{"0123456789ABCDEF", "could not be read as an image"}, {"", "line\nbreak\tand tab"}};
  const std::string t = quarantinefile::Serialize(in);
  const auto out = quarantinefile::Parse(t);
  REQUIRE(out.size() == 2);
  CHECK(out[0] == in[0]);
  CHECK(out[1].second == "line break and tab");
  CHECK(quarantinefile::Count(t) == 2);
  CHECK(quarantinefile::Count("") == 0);
  CHECK(quarantinefile::Count("\r\n\n") == 0);
}

TEST(bounded_entries_and_reason_length) {
  std::vector<quarantinefile::Entry> many(quarantinefile::kMaxEntries + 50, {"AB", std::string(500, 'x')});
  const std::string t = quarantinefile::Serialize(many);
  const auto out = quarantinefile::Parse(t);
  CHECK(out.size() == quarantinefile::kMaxEntries);
  CHECK(out[0].second.size() == quarantinefile::kMaxReason);
  CHECK(quarantinefile::Parse(std::string(100000, 'q')).size() == 1);  // garbage without a newline: one bounded line
}

MINITEST_MAIN()
