// TEST-ONLY recording and replay (ADR 0050): the run's side of replay.h. HP2_RECORD=<file> records a run, HP2_REPLAY=<file>
// feeds one back and compares the game's state with the recorded one. Both switch the virtual clock on (HP2_LOCKSTEP=0
// leaves the PC's clock, to measure what that does). All input goes in and out through the one call in the pad poll.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "autopilot.h"
#include "replay.h"

namespace replay {

struct PadFrame {
  std::uint64_t vblank = 0;
  const std::uint8_t* ram = nullptr;
  std::size_t ramSize = 0;
  const char* screen = "";
  bool sixty = false;  // the frame rate setting
  double speed = 1.0;  // HP2_TURBO
};

// Reads the environment. True: the virtual clock is to be used.
bool Start(const autopilot::Host& host);
// Once per pad poll, before the pad is written. Recording: notes `pad` and the state. Replaying: puts the recorded pad in
// `pad`. A reason to stop the run, or "".
std::string Poll(const autopilot::Host& host, const PadFrame& frame, Pad& pad);
// An autopilot event while recording ("L text", "S shot", "D address bytes file"); replayed at the same refresh.
void Mark(const std::string& text);
// The run ends: the recording is written, the replay's verdict logged. The game's exit code (replay.h): 0, a replay's verdict
// when it did not pass, or kExitRecordFailed when no whole recording was written.
int Finish(const autopilot::Host& host);

}  // namespace replay
