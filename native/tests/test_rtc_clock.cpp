// The clock answered to sceCdReadClock: BCD, field order, Japan time, midnight, month and year ends, leap day (header only).
#include "rtc_clock.h"

#include "minitest.h"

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

MINITEST_MAIN()
