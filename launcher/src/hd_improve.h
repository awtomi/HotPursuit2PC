// "Improve textures" (HD Textures page): one press that gets Real-ESRGAN (after the player's confirmation) and makes the HD textures.
// Pure (no UI, no I/O): what the press has to do, and whether the drive has room. Unit-tested (test_hd_improve.cpp).
#pragma once
#include <cstdint>

#include "disk_need.h"

namespace hdimprove {

struct State {
  bool haveTool = false;       // realesrgan-ncnn-vulkan was found
  bool generated = false;      // there is an HD pack made from the disc
  bool scaleChanged = false;   // the chosen HD scale is not the pack's
  bool methodChanged = false;  // the pack was made with another upscaler than the next run would use
  std::uint32_t lowQuality = 0;  // textures the quality record marks as weak (a retry redoes them)
};
// The button is there as long as pressing it would improve something; a press after a cancel or a failure goes on from there.
inline bool Offer(const State& s) { return !s.haveTool || !s.generated || s.scaleChanged || s.methodChanged || s.lowQuality > 0; }

// Real-ESRGAN: the download (45 MB) stays beside the unpacked copy (53 MB) until the install is done; with room to spare.
constexpr std::uint64_t kToolBytes = 200ull * 1000 * 1000;
constexpr std::uint64_t kToolMb = 45;  // the size the confirmation states (45 474 481 bytes)

// `freeTool`: free bytes where the upscaler goes; `freeTextures`: where the pack goes; `hdNeed`: what the generation still writes.
inline bool Fits(std::uint64_t freeTool, std::uint64_t freeTextures, bool sameDrive, std::uint64_t hdNeed) {
  if (!diskneed::Fits(freeTool, kToolBytes)) return false;
  return diskneed::Fits(freeTextures, hdNeed + (sameDrive ? kToolBytes : 0));
}

}  // namespace hdimprove
