// Speed units (units.h) and the game patch words that carry them (hp2/game_patches.h).
#include "minitest.h"
#include "units.h"

#include "hp2/game_patches.h"

using namespace units;

TEST(region_decides_before_the_measurement_system) {
  CHECK(PrefersMetricFor(L"DE", 0));
  CHECK(PrefersMetricFor(L"ES", -1));
  CHECK(PrefersMetricFor(L"CA", 0));
  CHECK(!PrefersMetricFor(L"US", 1));
  CHECK(!PrefersMetricFor(L"us", 1));
  CHECK(!PrefersMetricFor(L"GB", 0));  // the UK number format is metric, its road signs are mph
  CHECK(!PrefersMetricFor(L"LR", 0));
  CHECK(!PrefersMetricFor(L"MM", 0));
  CHECK(PrefersMetricFor(L"AU", 1));   // a known region wins over a US measurement setting
}

TEST(without_a_region_the_measurement_system_decides) {
  CHECK(!PrefersMetricFor(nullptr, 1));
  CHECK(!PrefersMetricFor(L"", 1));
  CHECK(PrefersMetricFor(nullptr, 0));
  CHECK(PrefersMetricFor(nullptr, -1));  // nothing known: metric
  CHECK(PrefersMetricFor(L"001", -1));   // not an alpha-2 code
}

TEST(parse_and_names_round_trip) {
  CHECK(ParseSpeedUnits(std::wstring(L"KPH")) == SpeedUnits::Kph);
  CHECK(ParseSpeedUnits(std::wstring(L"mph")) == SpeedUnits::Mph);
  CHECK(ParseSpeedUnits(std::wstring(L"Auto")) == SpeedUnits::Auto);
  CHECK(ParseSpeedUnits(std::wstring(L"nonsense")) == SpeedUnits::Auto);
  CHECK(ParseSpeedUnits("kph") == SpeedUnits::Kph);
  CHECK(ParseSpeedUnits("MPH") == SpeedUnits::Mph);
  CHECK(ParseSpeedUnits(static_cast<const char*>(nullptr)) == SpeedUnits::Auto);
  for (SpeedUnits u : {SpeedUnits::Auto, SpeedUnits::Kph, SpeedUnits::Mph}) CHECK(ParseSpeedUnits(std::wstring(IniName(u))) == u);
  CHECK(std::wstring(Label(SpeedUnits::Kph)) == L"KPH");
}

TEST(resolve_keeps_a_manual_choice) {
  CHECK(Resolve(SpeedUnits::Kph) == SpeedUnits::Kph);  // never overwritten by the detection
  CHECK(Resolve(SpeedUnits::Mph) == SpeedUnits::Mph);
  const SpeedUnits a = Resolve(SpeedUnits::Auto);  // whatever this PC says, never Auto itself
  CHECK(a == SpeedUnits::Kph || a == SpeedUnits::Mph);
  CHECK((a == SpeedUnits::Kph) == HostPrefersMetric());
}

TEST(conversions) {
  CHECK(KphToMph(100.0f) > 62.13f && KphToMph(100.0f) < 62.14f);
  CHECK(MphToKph(KphToMph(180.0f)) > 179.99f && MphToKph(KphToMph(180.0f)) < 180.01f);
}

TEST(speed_unit_patch_words) {
  namespace p = hp2::patches;
  // `addiu a2, zero, K`: opcode 9, rs 0, rt 6
  CHECK_EQ(p::WordWith(p::kSpeedUnitDefault, 1), 0x24060001u);
  CHECK_EQ(p::WordWith(p::kSpeedUnitSaved, 0), 0x24060000u);
  CHECK_EQ(p::WordRegister(p::kSpeedUnitDefault), 6u);
  CHECK_EQ(p::WordRegister(p::kSpeedUnitSaved), 6u);
  CHECK_EQ(p::kSpeedUnitDefault.original, 0x0060302Du);  // daddu a2, v1, zero
  CHECK_EQ(p::kSpeedUnitSaved.original, 0x9386A590u);    // lbu a2, -23152(gp)
  CHECK(p::kSpeedUnitDefault.address + 4 == p::kSpeedUnitSaved.address);
  CHECK_EQ(p::kSpeedUnitByte, 0x0031AB85u);
}

MINITEST_MAIN()
