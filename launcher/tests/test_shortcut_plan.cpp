// Desktop shortcut naming / duplicate rules (shortcut_plan.h): one name shared with the installer, the legacy file is never
// replaced or duplicated.
#include <string>

#include "minitest.h"
#include "shortcut_plan.h"

using namespace shortcutplan;

TEST(names_match_the_installer_and_differ_from_the_legacy_one) {
  CHECK(std::wstring(kName) == L"Hot Pursuit 2 PC.lnk");
  CHECK(std::wstring(kLegacyName) == L"Hot Pursuit 2 (PC).lnk");
  CHECK(std::wstring(kName) != std::wstring(kLegacyName));
}

TEST(nothing_on_the_desktop_creates_the_shortcut) {
  const Plan p = Decide(false, false);
  CHECK(p.action == Action::Write);
  CHECK(!p.legacyLeft);
}

TEST(own_legacy_shortcut_alone_is_kept_and_not_duplicated) {
  const Plan p = Decide(false, true);
  CHECK(p.action == Action::KeepLegacy);
}

TEST(existing_current_shortcut_is_refreshed_in_place) {
  const Plan p = Decide(true, false);
  CHECK(p.action == Action::Write);
  CHECK(!p.legacyLeft);
}

TEST(both_present_refreshes_current_and_reports_the_legacy_one) {
  const Plan p = Decide(true, true);
  CHECK(p.action == Action::Write);
  CHECK(p.legacyLeft);
}

MINITEST_MAIN()
