// What the second pad port is given. The runtime has one controller and hands it to both ports (the game reads a menu press from
// either). On Select Car the game registers the car info toggle (Square) once per port, so one press opened the panel and closed it
// again in the same frame: there the second port does not get Square, and does not get it afterwards either until it is let go.
#pragma once
#include <cstdint>

namespace padports {
inline constexpr std::uint16_t kSquare = 0x8000;
struct SecondPort {
  std::uint16_t latched = 0;  // buttons hidden from the port until they are released
  // `pressed`: 1 = pressed, PS2 bit order; `selectCar`: the screen is "Select Car" ("Select Car2P" has two players and is not).
  std::uint16_t Buttons(std::uint16_t pressed, bool selectCar) {
    if (selectCar) latched = static_cast<std::uint16_t>(latched | (pressed & kSquare));
    latched = static_cast<std::uint16_t>(latched & pressed);
    return static_cast<std::uint16_t>(pressed & ~latched);
  }
};
}  // namespace padports
