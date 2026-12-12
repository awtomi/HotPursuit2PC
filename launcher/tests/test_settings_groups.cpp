// Settings groups (settings_groups.h): defaults, the ini round trip of the open state, collapse / expand layout, no overlap.
#include <cmath>
#include <vector>

#include "minitest.h"
#include "settings_groups.h"

using namespace hp2groups;

namespace {
bool Near(float a, float b) { return std::fabs(a - b) < 1e-3f; }
// The real page's shape: 7 Picture rows, 5 Filters, 3 16:9 Layout, 9 General, 4 Audio, 1 Launcher.
std::vector<int> Rows() {
  std::vector<int> r;
  const int counts[kCount] = {7, 5, 3, 9, 4, 1};  // (Versions / Advanced belong to other pages: no Settings rows)
  for (int g = 0; g < kSettingsGroups; ++g)
    for (int i = 0; i < counts[g]; ++i) r.push_back(g);
  return r;
}
}  // namespace

TEST(only_picture_is_open_by_default_and_it_cannot_close) {
  CHECK(DefaultOpen(kPicture));
  for (int g = 1; g < kCount; ++g) CHECK(!DefaultOpen(g) && Collapsible(g) && !IsOpen(DefaultMask(), g));
  CHECK(IsOpen(DefaultMask(), kPicture));
  CHECK_EQ(Toggle(DefaultMask(), kPicture), DefaultMask());
  CHECK(IsOpen(Toggle(DefaultMask(), kFilters), kFilters));
  CHECK_EQ(Toggle(Toggle(DefaultMask(), kGeneral), kGeneral), DefaultMask());
  CHECK(IsOpen(0u, kPicture));
}

TEST(ini_values_parse_and_unknown_keeps_the_default) {
  CHECK(ParseOpen(L"open", false) && ParseOpen(L"1", false));
  CHECK(!ParseOpen(L"closed", true) && !ParseOpen(L"0", true));
  CHECK(ParseOpen(L"", true) && !ParseOpen(L"banana", false));
  for (int g = 0; g < kCount; ++g) CHECK(ParseOpen(OpenText(true), false) && !ParseOpen(OpenText(false), true));
  CHECK(std::wstring(Id(kLayout169)) == L"layout");
}

TEST(versions_and_advanced_groups_have_ids_defaults_and_persist) {
  CHECK_EQ(static_cast<int>(kVersions), static_cast<int>(kLauncher) + 1);
  CHECK_EQ(static_cast<int>(kAdvanced), static_cast<int>(kVersions) + 1);
  CHECK_EQ(static_cast<int>(kStorage), static_cast<int>(kAdvanced) + 1);  // (the Setup page's Storage group, settings organization by task)
  CHECK_EQ(static_cast<int>(kCount), static_cast<int>(kStorage) + 1);
  CHECK(std::wstring(Id(kVersions)) == L"versions" && std::wstring(Id(kAdvanced)) == L"advanced");
  CHECK(std::wstring(Id(kStorage)) == L"storage" && std::wstring(Title(kStorage)) == L"Storage" && Collapsible(kStorage) && !DefaultOpen(kStorage));
  CHECK(std::wstring(Title(kVersions)) == L"Versions" && std::wstring(Title(kAdvanced)) == L"Advanced");
  for (int g : {static_cast<int>(kVersions), static_cast<int>(kAdvanced)}) {
    CHECK(Collapsible(g) && !DefaultOpen(g) && !IsOpen(DefaultMask(), g));  // closed by default
    CHECK(IsOpen(Toggle(DefaultMask(), g), g) && Toggle(Toggle(DefaultMask(), g), g) == DefaultMask());
    CHECK(IsOpen(AllOpen(), g));
    // the ini round trip, as tasks.cpp reads group.<id>
    unsigned mask = DefaultMask();
    if (ParseOpen(OpenText(true), DefaultOpen(g))) mask |= 1u << g;
    CHECK(IsOpen(mask, g) && !IsOpen(DefaultMask(), g));
    CHECK(!ParseOpen(L"", DefaultOpen(g)) && !ParseOpen(L"garbage", DefaultOpen(g)));  // a missing / bad value keeps closed
  }
  CHECK(!IsOpen(Toggle(DefaultMask(), kVersions), kAdvanced));  // independent of each other
  CHECK(std::wstring(Id(kCount)).empty());
}

TEST(collapsed_layout_hides_rows_but_keeps_headers_and_fits_the_viewport) {
  const std::vector<int> rows = Rows();
  Params p;
  p.mask = DefaultMask();
  p.leadingRight = hp2layout::kBtnH + hp2layout::kGapM;
  const Plan plan = Compute(rows.data(), static_cast<int>(rows.size()), p);
  for (std::size_t i = 0; i < rows.size(); ++i) CHECK_EQ(plan.rows[i].visible, rows[i] == kPicture);
  // Picture rows are stacked at kRowH pitch below its header
  CHECK(Near(plan.headY[kPicture], 150.f));
  CHECK(Near(plan.rows[0].y, 150.f + p.headH));
  CHECK(Near(plan.rows[1].y - plan.rows[0].y, hp2layout::kRowH));
  // Filters header follows the last Picture row with the group gap; the other three are in the right column, apart by >= the gap
  CHECK(Near(plan.headY[kFilters], plan.rows[6].y + hp2layout::kRowH + p.groupGap));
  CHECK(plan.headCol[kLayout169] == 1 && plan.headCol[kGeneral] == 1 && plan.headCol[kLauncher] == 1);
  CHECK(plan.headY[kGeneral] - plan.headY[kLayout169] >= p.headH + p.groupGap - 1e-3f);
  CHECK(plan.headY[kLauncher] - plan.headY[kGeneral] >= p.headH + p.groupGap - 1e-3f);
  CHECK(plan.colEnd[0] <= 524.f && plan.colEnd[1] <= 524.f);  // no scrolling needed at 100 %
}

TEST(expanding_a_group_grows_only_its_column_and_rows_never_overlap) {
  const std::vector<int> rows = Rows();
  Params p;
  p.mask = DefaultMask();
  const Plan closed = Compute(rows.data(), static_cast<int>(rows.size()), p);
  p.mask = AllOpen();
  p.subtitleH[kLauncher] = 26;
  const Plan open = Compute(rows.data(), static_cast<int>(rows.size()), p);
  CHECK(open.colEnd[0] > closed.colEnd[0] && open.colEnd[1] > closed.colEnd[1]);
  CHECK(Near(open.colEnd[0] - closed.colEnd[0], 5 * hp2layout::kRowH));
  for (std::size_t i = 0; i < rows.size(); ++i) CHECK(open.rows[i].visible);
  for (std::size_t i = 1; i < rows.size(); ++i) {
    const RowPos& a = open.rows[i - 1];
    const RowPos& b = open.rows[i];
    if (a.col == b.col) CHECK(b.y >= a.y + a.h - 1e-3f);
  }
  for (int g = 1; g < kSettingsGroups; ++g) {  // a header sits above its first row
    std::size_t first = 0;
    while (rows[first] != g) ++first;
    CHECK(open.rows[first].y >= open.headY[g] + p.headH - 1e-3f);
  }
}

TEST(stacked_layout_is_one_column) {
  const std::vector<int> rows = Rows();
  Params p;
  p.stack = true;
  p.mask = AllOpen();
  const Plan plan = Compute(rows.data(), static_cast<int>(rows.size()), p);
  for (const RowPos& r : plan.rows) CHECK_EQ(r.col, 0);
  CHECK(Near(plan.colEnd[1], p.top));
  CHECK(plan.headY[kLauncher] > plan.headY[kGeneral] && plan.headY[kGeneral] > plan.headY[kLayout169]);
}

TEST(empty_input_is_safe) {
  const Plan plan = Compute(nullptr, 0, Params{});
  CHECK(plan.rows.empty());
}

MINITEST_MAIN()
