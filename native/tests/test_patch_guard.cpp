// Runtime patch guards (hp2/patch_guard.h): original / already patched / mismatch, sizes and alignment, the patch table.
#include "minitest.h"

#include <cstring>

#include "hp2/patch_guard.h"

namespace p = hp2::patches;

TEST(u32_matches_original_or_patched_only) {
  CHECK(p::CanApply<std::uint32_t>(0x3F800000u, 0x3F800000u, 0x3F400000u));  // original
  CHECK(p::CanApply<std::uint32_t>(0x3F400000u, 0x3F800000u, 0x3F400000u));  // already patched: idempotent
  CHECK(!p::CanApply<std::uint32_t>(0x3F000000u, 0x3F800000u, 0x3F400000u)); // something else: skipped
  CHECK(!p::CanApply<std::uint32_t>(0u, 0x3F800000u, 0x3F400000u));
}

TEST(u16_and_u8_variants) {
  CHECK(p::CanApply<std::uint16_t>(0x0002, 0x0002, 0x0001));
  CHECK(p::CanApply<std::uint16_t>(0x0001, 0x0002, 0x0001));
  CHECK(!p::CanApply<std::uint16_t>(0x0003, 0x0002, 0x0001));
  CHECK(!p::CanApply<std::uint16_t>(0x0102, 0x0002, 0x0001));  // only the 16 bits compared
  CHECK(p::CanApply<std::uint8_t>(1, 1, 0));
  CHECK(p::CanApply<std::uint8_t>(0, 1, 0));
  CHECK(!p::CanApply<std::uint8_t>(2, 1, 0));
}

TEST(a_mismatching_buffer_is_left_alone) {  // the guard pattern the runtime uses, on a synthetic buffer
  std::uint8_t ram[16] = {};
  std::uint32_t other = 0xDEADBEEFu;
  std::memcpy(ram + 4, &other, 4);
  std::uint32_t cur;
  std::memcpy(&cur, ram + 4, 4);
  if (p::CanApply<std::uint32_t>(cur, 0x3F800000u, 0x3F400000u)) std::memset(ram + 4, 0, 4);
  std::memcpy(&cur, ram + 4, 4);
  CHECK_EQ(cur, 0xDEADBEEFu);
}

TEST(fit_checks_alignment_size_and_range) {
  constexpr std::uint32_t ram = 32u << 20;
  CHECK(p::PatchFits(0x0010E994u, 4, ram));
  CHECK(!p::PatchFits(0x0010E995u, 4, ram));   // unaligned u32
  CHECK(p::PatchFits(0x00113E2Eu, 2, ram));
  CHECK(!p::PatchFits(0x00113E2Du, 2, ram));   // unaligned u16
  CHECK(p::PatchFits(0x0031AB85u, 1, ram));
  CHECK(!p::PatchFits(0x0010E994u, 3, ram));   // odd size
  CHECK(!p::PatchFits(0x0010E994u, 0, ram));
  CHECK(p::PatchFits(ram - 4, 4, ram));
  CHECK(!p::PatchFits(ram, 4, ram));           // past the end
  CHECK(!p::PatchFits(ram - 2, 4, ram));
  CHECK(p::PatchFits(0x8010E994u, 4, ram));    // kseg0 is masked
  CHECK(p::PatchFits(0xA010E994u, 4, ram));
}

TEST(patch_table_is_consistent) {
  constexpr std::uint32_t ram = 32u << 20;
  for (const p::PatchWord& w : p::kAllPatchWords) {
    CHECK(p::PatchFits(w.address, w.size, ram));
    CHECK(w.original != w.patched || w.size == 4);
    if (w.size == 2) CHECK(w.original <= 0xFFFFu && w.patched <= 0xFFFFu);
  }
  CHECK_EQ(sizeof(p::kAllPatchWords) / sizeof(p::kAllPatchWords[0]), 11u);
  CHECK_EQ(p::kKnownElfSha256Hex.size(), 64u);
}

TEST(only_the_known_executable_is_translated) {
  CHECK(hp2::patches::IsSupportedElf(hp2::patches::kKnownElfSha256Hex));
  CHECK(!hp2::patches::IsSupportedElf(""));
  CHECK(!hp2::patches::IsSupportedElf("0000000000000000000000000000000000000000000000000000000000000000"));
}

MINITEST_MAIN()
