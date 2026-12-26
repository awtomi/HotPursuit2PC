#pragma once
// The console's real-time clock as the game reads it (sceCdReadClock: libcdvd system command 1).
// The PS2 keeps Japan time (UTC+9) in BCD; the game turns it into local time with the console's settings (00296140:
// + time zone + 60 x daylight saving - 540 minutes). Our settings word has time zone 0 and no daylight saving, so the
// clock we answer with is the PC's local time + 9 hours and the game shows the PC's local time.
// Header only: no windows, no game.
#include <chrono>
#include <cstdint>
#include <cstdio>

namespace rtc {

struct Time {
  int year, month, day, hour, minute, second;  // (full year, month 1-12)
};

constexpr std::uint8_t ToBcd(int v) { return static_cast<std::uint8_t>((v / 10 % 10) << 4 | (v % 10)); }

inline Time Add(const Time& t, std::int64_t add) {
  using namespace std::chrono;
  const sys_days date = year{t.year} / month{static_cast<unsigned>(t.month)} / day{static_cast<unsigned>(t.day)};
  const sys_seconds at = date + hours{t.hour} + minutes{t.minute} + seconds{t.second + add};
  const sys_days d = floor<days>(at);
  const year_month_day ymd{d};
  const hh_mm_ss hms{at - d};
  return {static_cast<int>(ymd.year()), static_cast<int>(static_cast<unsigned>(ymd.month())), static_cast<int>(static_cast<unsigned>(ymd.day())),
          static_cast<int>(hms.hours().count()), static_cast<int>(hms.minutes().count()), static_cast<int>(hms.seconds().count())};
}

// Recording and replay (ADR 0050): the guest sees no PC clock. A fixed date that runs with the game's refreshes (59.94 Hz).
inline Time Fixed(std::uint64_t vblanks) {
  return Add({2002, 9, 28, 18, 24, 0}, static_cast<std::int64_t>(vblanks * 1001 / 60000));
}

inline constexpr std::uint32_t kReplyBytes = 12;

// The command's reply: the result word (1 = read), then sceCdCLOCK {status, second, minute, hour, pad, day, month, year}.
inline void WriteReply(std::uint8_t* reply, const Time& local) {
  const Time t = Add(local, 9 * 3600);
  const std::uint8_t bytes[kReplyBytes] = {1,
                                           0,
                                           0,
                                           0,
                                           0,
                                           ToBcd(t.second),
                                           ToBcd(t.minute),
                                           ToBcd(t.hour),
                                           0,
                                           ToBcd(t.day),
                                           ToBcd(t.month),
                                           ToBcd(t.year % 100)};
  for (std::uint32_t i = 0; i < kReplyBytes; ++i) reply[i] = bytes[i];
}

// USA edition (SLUS-20362) only: the arrest picture's date with the month in full, "December 26 2026" (no comma, day as the
// game writes it). The game formats it with "%s %d 20%02d" from its month strings "Jan" .. "Sept" .. "Dec"; those stay as they are
// and the format gets the rest of the month's name and the year as text (the two together are what fits its 16 bytes).
inline constexpr std::uint32_t kUsDateFormat = 0x002B4000u, kUsDateFormatBytes = 16u;

// Writes the format for this month and year. Nothing is written (false) when the bytes are not a format that begins with "%s".
inline bool WriteLongDateFormat(std::uint8_t* format, int month, int year) {
  static constexpr const char* kRest[12] = {"uary", "ruary", "ch", "il", "", "", "", "ust", "ember", "ober", "ember", "ember"};
  if (month < 1 || month > 12 || year < 1000 || year > 9999 || format[0] != '%' || format[1] != 's') return false;
  char text[kUsDateFormatBytes] = {};
  std::snprintf(text, sizeof text, "%%s%s %%d %d", kRest[month - 1], year);
  for (std::uint32_t i = 0; i < kUsDateFormatBytes; ++i) format[i] = static_cast<std::uint8_t>(text[i]);
  return true;
}

}  // namespace rtc
