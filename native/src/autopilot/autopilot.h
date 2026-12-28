// TEST-ONLY autopilot (ADR 0049). Compiled only with the CMake option HP2_AUTOPILOT (preset "autotest"), never into a
// release. It drives through the pad alone and only reads guest memory: the RAM it is given is const.
// HP2_AUTOPILOT=<script file> turns it on (script.h has the commands). All of its input goes through Apply.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace autopilot {

struct Frame {
  const std::uint8_t* ram = nullptr;
  std::size_t ramSize = 0;
  std::uint64_t vblank = 0;
  const char* screen = "";  // the game's front-end screen ("" none)
  bool racing = false;      // driving, not paused
};

struct Host {
  std::function<void(const std::string&)> log;
  std::function<void(const std::string&)> shot;  // a window picture into this file
  std::filesystem::path data;                    // the run's data folder: autopilot-input.csv, pictures, dumps
  std::function<void()> altEnter;                // Alt+Enter's message to the game's own window
};

// The one place the autopilot's input enters the pad: its buttons are added to `pressed` (PS2 bit order, 1 = pressed) and,
// while it drives, the left stick's x is set. Does nothing without HP2_AUTOPILOT.
void Apply(const Host& host, const Frame& frame, std::uint16_t& pressed, std::uint8_t* leftStickX);
// The script has ended (done or failed): the run can stop.
bool Finished();

}  // namespace autopilot
