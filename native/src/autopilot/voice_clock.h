// TEST-ONLY (ADR 0050): the sound effect voices in game time. The game is told which voices still play and where they are;
// the real mixer answers that from the PC's sound output, which is different in every run. While a run is recorded or
// replayed the answer comes from here: the sample's blocks in sound memory, the pitch and the refreshes gone by.
// What is heard is unchanged.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace replay {

class Voices {
 public:
  static constexpr std::uint32_t kSize = 2u << 20, kCount = 48;
  Voices() : spu_(kSize) {}

  void Write(std::uint32_t address, const void* data, std::uint32_t bytes) {
    address &= kSize - 1;
    bytes = std::min(bytes, kSize - address);
    std::memcpy(spu_.data() + address, data, bytes);
  }
  void Setup(int v, std::uint32_t address, std::uint16_t pitch) {
    if (!Valid(v)) return;
    voice_[v].setup = address & (kSize - 16);
    voice_[v].pitch = std::min<std::uint32_t>(pitch, 0x3FFF);
  }
  void Pitch(int v, std::uint16_t pitch) {
    if (Valid(v)) voice_[v].pitch = std::min<std::uint32_t>(pitch, 0x3FFF);
  }
  void KeyOn(int v) {
    if (!Valid(v)) return;
    Voice& x = voice_[v];
    x.on = true;
    x.release = 0;
    x.start = x.setup;
    x.done = 0;
    // the blocks up to the end flag; with the repeat flag it goes round from the loop mark for ever
    x.blocks = 0;
    x.loop = 0;
    x.repeats = false;
    for (std::uint32_t a = x.start; a + 16 <= kSize; a += 16) {
      const std::uint8_t flags = spu_[a + 1];
      if (flags & 4) x.loop = x.blocks;
      ++x.blocks;
      if (flags & 1) {
        x.repeats = (flags & 2) != 0;
        break;
      }
    }
  }
  void KeyOff(int v) {
    if (Valid(v) && voice_[v].on && !voice_[v].release) voice_[v].release = 2;  // the mixer's 30 ms release
  }
  void Refresh() {  // one refresh of game time
    for (Voice& x : voice_) {
      if (!x.on) continue;
      x.done += static_cast<std::uint64_t>(x.pitch) * 48000u * 1001u;  // samples x (4096 * 60000)
      if (x.release && --x.release == 0) x.on = false;
      if (!x.repeats && x.done / kBlock >= x.blocks) x.on = false;
    }
  }
  bool Playing(int v, std::uint32_t* address, std::uint32_t* start) const {
    if (!Valid(v)) return false;
    const Voice& x = voice_[v];
    std::uint64_t block = x.done / kBlock;
    if (x.blocks && block >= x.blocks) block = x.repeats ? x.loop + (block - x.loop) % (x.blocks - x.loop) : x.blocks - 1;
    if (address) *address = x.start + static_cast<std::uint32_t>(block) * 16;
    if (start) *start = x.start;
    return x.on;
  }

 private:
  static constexpr std::uint64_t kBlock = 4096ull * 60000ull * 28ull;  // one 16-byte block is 28 samples
  struct Voice {
    bool on = false, repeats = false;
    int release = 0;
    std::uint32_t setup = 0, start = 0, pitch = 0, blocks = 0, loop = 0;
    std::uint64_t done = 0;
  };
  static bool Valid(int v) { return v >= 0 && v < static_cast<int>(kCount); }
  std::vector<std::uint8_t> spu_;
  std::array<Voice, kCount> voice_{};
};

}  // namespace replay
