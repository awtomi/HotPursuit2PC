#pragma once
#include <cstdint>
#include <cstring>
namespace esckey {
constexpr std::uint16_t kStart = 0x0008, kTriangle = 0x1000;
constexpr std::uint16_t kEscResume = kStart;  // Start on "Pause Menu" resumes (switch to kTriangle if the validation fails)
inline std::uint16_t BitFor(const char* screen, bool racing) {
  if (racing || !screen || !*screen) return kStart;
  if (std::strcmp(screen, "Pause Menu") == 0) return kEscResume;
  return kTriangle;
}
// One Esc = one press: held 4 refreshes, then released 6; presses that arrive meanwhile are dropped (no queue, no repeat).
struct Pulse {
  std::uint16_t bit = 0; int left = 0;
  std::uint16_t Tick(bool esc, std::uint16_t want) {
    if (left == 0 && esc) { bit = want; left = 10; }
    if (left == 0) return 0;
    return --left >= 6 ? bit : 0;
  }
};
}  // namespace esckey
