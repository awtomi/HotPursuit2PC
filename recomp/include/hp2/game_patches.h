// Game patches for SLUS-20362 (ADR 0015), shared by the recompiler and the native runtime.
// 60 frames per second: "60 FPS" by asasega in the same file (one constant, switchable while the game runs).
// Widescreen 16:9: the camera and HUD values of PCSX2's patch database (pcsx2_patches, SLUS-20362_1D2818AF.pnach,
// "Widescreen 16:9" by nemesis2000 and "HUD fixed for widescreen" by Aero_), applied so that 4:3 and 16:9 can be switched
// while the game runs:
//  - code words that change nothing with the game's own data are built into the translation (kBakedPatches);
//  - `lui` and `sltiu` instructions whose constant differs between the modes read it from guest memory at run time
//    (kRuntimeImmediates): the runtime writes the wanted constant into the instruction word's low half;
//  - data words are written by the runtime (kWidescreenWords).
#pragma once

#include <cstdint>

namespace hp2::patches {

struct CodeWord {
  std::uint32_t address, original, patched;
};

// The camera's horizontal extent: f28 = width * min(0.5, [gp-24736]) becomes width * [gp-24736]. [gp-24736] (0x0032F850)
// is 0.5 in the game's data, so with it unchanged the result is the same as the original instruction's.
inline constexpr CodeWord kBakedPatches[] = {
    {0x0010E994u, 0x460E1702u, 0x46011702u},  // mul.s f28, f2, f14 -> mul.s f28, f2, f1
};

// Instructions (`lui`, `sltiu`) translated to read their 16-bit constant from the instruction word in guest memory.
struct Immediate {
  std::uint32_t address;
  std::uint16_t original, patched;
};
inline constexpr Immediate kRuntimeImmediates[] = {
    {0x0010EDECu, 0x4320u, 0x42F0u},  // HUD: 160.0 -> 120.0
    {0x0010EE0Cu, 0x43B0u, 0x4384u},  // HUD: 352.0 -> 264.0
};

struct DataWord {
  std::uint32_t address, original, widescreen;
};
inline constexpr DataWord kWidescreenWords[] = {
    {0x0032F6ECu, 0x3F800000u, 0x3F400000u},  // camera: 1.0 -> 0.75
    {0x0032F850u, 0x3F000000u, 0x3F2AAAAAu},  // camera width scale: 0.5 -> 2/3
    {0x0032F6F4u, 0x3F4CCCCDu, 0x3F19999Au},  // HUD: 0.8 -> 0.6
    {0x002CFD64u, 0x00000000u, 0x00000040u},  // HUD
    {0x00330188u, 0x00000000u, 0x44555555u},  // HUD: 0 -> 853.33 (640 * 4/3)
};

// A whole 32-bit instruction word. The words are written into guest memory by the runtime, and the translation reads them back
// at run time (the lifter emits, after each of them, "when the word in memory is not the original, the register is `addiu`'s
// immediate from it"), so the code that is translated once still follows what the runtime writes.
struct Word32 {
  std::uint32_t address, original, base;  // `base | K` is written (K: the 16-bit immediate)
};
// Speed units. 0x001EE0A0 fills the options record at 0x0031AB84 (the profile's default): its units byte (+1; 1 km/h, 0 mph) is
//   001EE0C8  beq a0, zero, 0x1EE0D4     ; no saved profile: the delay slot's a2 is the default
//   001EE0CC  daddu a2, v1, zero         -> addiu a2, zero, K   (the default)
//   001EE0D0  lbu a2, -23152(gp)         -> addiu a2, zero, K   (the saved profile's choice: only for an explicit km/h / mph)
inline constexpr Word32 kSpeedUnitDefault = {0x001EE0CCu, 0x0060302Du, 0x24060000u};
inline constexpr Word32 kSpeedUnitSaved = {0x001EE0D0u, 0x9386A590u, 0x24060000u};
inline constexpr Word32 kSpeedUnitWords[] = {kSpeedUnitDefault, kSpeedUnitSaved};
inline constexpr std::uint32_t kSpeedUnitByte = 0x0031AB85u;  // in the options record: 1 km/h, 0 mph
constexpr std::uint32_t WordWith(const Word32& w, unsigned k) { return w.base | (k & 0xFFFFu); }
// What a patched word makes the translated code do: register `rt` of `addiu rt, zero, K`.
constexpr unsigned WordRegister(const Word32& w) { return (w.base >> 16) & 31u; }

// The frame loop waits until the vertical blank counter has advanced by 2 (30 frames per second); 1 gives 60.
inline constexpr Immediate kFrameRate = {0x00113E2Cu, 0x0002u, 0x0001u};  // sltiu v0, v0, 2 -> 1

// Game functions whose entry calls the runtime (ADR 0041, camera): the view set-up, a0 = view record (+56: the camera record whose
// matrix is at +0, position at +80, near/far at +124/+128, field of view at +132 as a 16-bit angle).
inline constexpr std::uint32_t kEntryViewSetup = 0x0010E638u;
// The per-frame render function (it calls the view set-up for each view, then draws): the orbit camera turns the player's camera
// record at its entry, so the visibility pass, the view set-up and the drawing all see the same pose.
inline constexpr std::uint32_t kEntryRender = 0x00112858u;
constexpr bool IsEntryHook(std::uint32_t address) { return address == kEntryViewSetup || address == kEntryRender; }

constexpr bool IsRuntimeImmediate(std::uint32_t address) {
  for (const Immediate& i : kRuntimeImmediates)
    if (i.address == address) return true;
  return address == kFrameRate.address;
}

}  // namespace hp2::patches
