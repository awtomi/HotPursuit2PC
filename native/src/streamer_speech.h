// Pure logic of EA's streamer speech commands (main.cpp StreamerService): which part of the opened file a speech clip covers and how a
// "1B" clip list is read. Select Car's narrator and the race radio use them.
#pragma once
#include <cstdint>

namespace speech {

// Command 29 gives [offset, length]. The narrator's clips carry length 0: the clip runs from the offset to its own end-of-data flag
// (the mixer stops there), so the length is the rest of the file command 1E opened. Without it the clip never started and the channel
// stayed "playing" for ever (duration ~0), which kept the game from starting the next phrase. Movies (size 0x7FFFFFFF, no LSN) are excluded.
inline std::uint32_t ClipLength(std::uint32_t lsn, std::uint32_t size, std::uint32_t offset, std::uint32_t length) {
  if (length != 0 || lsn == 0 || size == 0x7FFFFFFFu || size <= offset) return length;
  return size - offset;
}

// A speech clip with nothing to play must not hold the channel: it ends at once (duration 0), music keeps its "unbounded" duration.
inline bool ClipHasNothing(bool musicStream, std::uint32_t lsn, std::uint32_t length) { return !musicStream && (lsn == 0 || length == 0); }

struct Clip { std::uint32_t stream = 0, length = 0, offset = 0; };

// Command 1B body: c[0] = id, c[1] = nargs, c[2] = channel, c[3] = count, then 5 words per clip (stream, length hi/lo, offset hi/lo).
// Returns the clips read (at most `max`), never reading past the command's nargs.
inline int ParseClips(const std::uint16_t* c, std::uint32_t nargs, Clip* out, int max) {
  const std::uint32_t count = nargs >= 2 ? c[3] : 0;
  int n = 0;
  for (std::uint32_t k = 0; k < count && n < max; ++k) {
    const std::uint32_t at = 4 + k * 5;
    if (at + 4 >= nargs + 2u) break;
    out[n].stream = c[at] & 7u;
    out[n].length = (static_cast<std::uint32_t>(c[at + 1]) << 16) | c[at + 2];
    out[n].offset = (static_cast<std::uint32_t>(c[at + 3]) << 16) | c[at + 4];
    ++n;
  }
  return n;
}

}  // namespace speech
