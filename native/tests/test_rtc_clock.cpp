// The clock answered to sceCdReadClock: BCD, field order, Japan time, midnight, month and year ends, leap day (header only).
#include "rtc_clock.h"

#include "minitest.h"

#include <cstdio>
#include <string>

TEST(bcd) {
  CHECK_EQ(rtc::ToBcd(0), 0x00);
  CHECK_EQ(rtc::ToBcd(9), 0x09);
  CHECK_EQ(rtc::ToBcd(10), 0x10);
  CHECK_EQ(rtc::ToBcd(59), 0x59);
}

TEST(reply_fields_and_japan_time) {
  std::uint8_t r[rtc::kReplyBytes] = {};
  rtc::WriteReply(r, {2026, 12, 26, 8, 5, 7});  // 08:05:07 local -> 17:05:07 Japan time
  CHECK_EQ(r[0], 1);
  CHECK_EQ(r[4], 0);  // status
  CHECK_EQ(r[5], 0x07);
  CHECK_EQ(r[6], 0x05);
  CHECK_EQ(r[7], 0x17);
  CHECK_EQ(r[9], 0x26);
  CHECK_EQ(r[10], 0x12);  // month: the game takes its name from this (1 = January)
  CHECK_EQ(r[11], 0x26);
}

TEST(japan_time_past_midnight_and_year_end) {
  std::uint8_t r[rtc::kReplyBytes] = {};
  rtc::WriteReply(r, {2026, 12, 31, 18, 24, 0});
  CHECK_EQ(r[7], 0x03);
  CHECK_EQ(r[9], 0x01);
  CHECK_EQ(r[10], 0x01);
  CHECK_EQ(r[11], 0x27);
}

TEST(leap_day) {
  const rtc::Time a = rtc::Add({2028, 2, 28, 23, 59, 59}, 1);
  CHECK_EQ(a.month, 2);
  CHECK_EQ(a.day, 29);
  CHECK_EQ(a.hour, 0);
  CHECK_EQ(a.second, 0);
  const rtc::Time b = rtc::Add({2027, 2, 28, 23, 59, 59}, 1);
  CHECK_EQ(b.month, 3);
  CHECK_EQ(b.day, 1);
}

TEST(fixed_clock_runs_with_the_refreshes) {
  const rtc::Time a = rtc::Fixed(0), b = rtc::Fixed(3596), c = rtc::Fixed(3600);
  CHECK_EQ(a.year, 2002);
  CHECK_EQ(a.hour, 18);
  CHECK_EQ(a.minute, 24);
  CHECK_EQ(a.second, 0);
  CHECK_EQ(b.minute, 24);
  CHECK_EQ(b.second, 59);
  CHECK_EQ(c.minute, 25);
  CHECK_EQ(c.second, 0);
}

TEST(long_month_names_for_all_twelve_months) {
  const char* shortName[12] = {"Jan", "Feb", "Mar", "Apr", "May", "June", "July", "Aug", "Sept", "Oct", "Nov", "Dec"};  // the disc's strings
  const char* full[12] = {"January", "February", "March",     "April",   "May",      "June",
                          "July",    "August",   "September", "October", "November", "December"};
  for (int m = 1; m <= 12; ++m) {
    std::uint8_t format[rtc::kUsDateFormatBytes] = "%s %d 20%02d";
    REQUIRE(rtc::WriteLongDateFormat(format, m, 2026));
    CHECK_EQ(format[rtc::kUsDateFormatBytes - 1], 0);
    char got[64] = {}, want[64] = {};
    std::snprintf(got, sizeof got, reinterpret_cast<const char*>(format), shortName[m - 1], 30, 26);
    std::snprintf(want, sizeof want, "%s 30 2026", full[m - 1]);
    CHECK(std::string(got) == want);
    REQUIRE(rtc::WriteLongDateFormat(format, m, 2027));  // (again, over its own format)
    std::snprintf(got, sizeof got, reinterpret_cast<const char*>(format), shortName[m - 1], 5, 27);
    std::snprintf(want, sizeof want, "%s 5 2027", full[m - 1]);
    CHECK(std::string(got) == want);
  }
  std::uint8_t other[rtc::kUsDateFormatBytes] = "%d %s 20%02d";
  CHECK(!rtc::WriteLongDateFormat(other, 9, 2026));
  CHECK_EQ(other[1], 'd');
}

MINITEST_MAIN()
