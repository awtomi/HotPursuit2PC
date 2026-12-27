// Guards for the runtime's fixed-address writes (hp2/game_patches.h): a patch is written only when the word it replaces is the
// known original (or the value an earlier write already left there), so an unknown executable is never modified. Header only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "hp2/game_patches.h"

namespace hp2::patches {

// The only executable the patches and address-dependent features are written for: SLUS_203.62 (NTSC-U v1.00).
inline constexpr std::uint32_t kKnownElfSize = 2321608u;
inline constexpr std::string_view kKnownElfSha256Hex = "7335b8ed479481082c648958f4b5be4da65b74d042d0ab2f5237df801eafacc2";

// The translation itself holds fixed addresses of that executable (game_patches.h, native_state.h), so no other is translated.
constexpr bool IsSupportedElf(std::string_view sha256Hex) { return sha256Hex == kKnownElfSha256Hex; }

// True when the current word is the original or the already-patched value (so a repeated write is idempotent).
template <class T>
constexpr bool CanApply(T current, T expected, T patched) {
  static_assert(sizeof(T) == 1 || sizeof(T) == 2 || sizeof(T) == 4, "patch words are 8, 16 or 32 bits");
  return current == expected || current == patched;
}

// A patch of `size` bytes at a guest address: naturally aligned, and inside a RAM of `ramSize` bytes (physical address).
constexpr bool PatchFits(std::uint32_t address, std::uint32_t size, std::uint32_t ramSize) {
  const std::uint32_t phys = address & 0x1FFFFFFFu;
  return (size == 1 || size == 2 || size == 4) && phys % size == 0 && phys <= ramSize && size <= ramSize - phys;
}

// Every word the runtime or the translation replaces, as (address, size, original, patched): the table the probe tool checks
// against the executable on the user's disc. 16-bit entries are the low half of an instruction word (little endian: at `address`).
struct PatchWord {
  const char* name;
  std::uint32_t address;
  std::uint32_t size;
  std::uint32_t original, patched;
};
inline constexpr PatchWord kAllPatchWords[] = {
    {"baked mul.s f28", kBakedPatches[0].address, 4, kBakedPatches[0].original, kBakedPatches[0].patched},
    {"hud lui 160->120", kRuntimeImmediates[0].address, 2, kRuntimeImmediates[0].original, kRuntimeImmediates[0].patched},
    {"hud lui 352->264", kRuntimeImmediates[1].address, 2, kRuntimeImmediates[1].original, kRuntimeImmediates[1].patched},
    {"camera 1.0->0.75", kWidescreenWords[0].address, 4, kWidescreenWords[0].original, kWidescreenWords[0].widescreen},
    {"camera width scale", kWidescreenWords[1].address, 4, kWidescreenWords[1].original, kWidescreenWords[1].widescreen},
    {"hud 0.8->0.6", kWidescreenWords[2].address, 4, kWidescreenWords[2].original, kWidescreenWords[2].widescreen},
    {"hud word 2CFD64", kWidescreenWords[3].address, 4, kWidescreenWords[3].original, kWidescreenWords[3].widescreen},
    {"hud width 853.33", kWidescreenWords[4].address, 4, kWidescreenWords[4].original, kWidescreenWords[4].widescreen},
    {"speed units default", kSpeedUnitDefault.address, 4, kSpeedUnitDefault.original, kSpeedUnitDefault.base},
    {"speed units saved", kSpeedUnitSaved.address, 4, kSpeedUnitSaved.original, kSpeedUnitSaved.base},
    {"frame rate sltiu", kFrameRate.address, 2, kFrameRate.original, kFrameRate.patched},
};

}  // namespace hp2::patches
