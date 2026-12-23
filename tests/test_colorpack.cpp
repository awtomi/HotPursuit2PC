#include "minitest.h"
#include "colorpack.h"

TEST(ct32_keeps_all_bytes) { CHECK_EQ(colorpack::Pack(0x00, 0x80FF7F01u), 0x80FF7F01u); }
TEST(ct24_drops_alpha) { CHECK_EQ(colorpack::Pack(0x01, 0x80FF7F01u), 0x00FF7F01u); }
TEST(ct16_five_five_five_one) {
  CHECK_EQ(colorpack::Pack(0x02, 0x80000000u | 0xF8u | (0xF8u << 8) | (0xF8u << 16)), 0xFFFFu);
  CHECK_EQ(colorpack::Pack(0x02, 0x08u), 0x0001u);                                       // red 1, alpha below half
  CHECK_EQ(colorpack::Pack(0x0A, 0x40000000u | (0x08u << 16)), 0x8000u | (1u << 10));  // blue 1, alpha at half
}

TEST(wide_alpha_round_trips_every_byte) {
  for (std::uint32_t a = 0; a <= 255; ++a) CHECK_EQ(colorpack::AlphaRaw(colorpack::AlphaStored(a, true), true), a);
}
TEST(normal_alpha_saturates_at_0x80) {
  for (std::uint32_t a = 0; a <= 0x80; ++a) CHECK_EQ(colorpack::AlphaRaw(colorpack::AlphaStored(a, false), false), a);
  for (std::uint32_t a = 0x81; a <= 255; ++a) CHECK_EQ(colorpack::AlphaRaw(colorpack::AlphaStored(a, false), false), 0x80u);
}
TEST(alpha_survives_a_change_of_range_and_back) {  // (what the renderer's conversion passes do, ADR 0043)
  const auto convert = [](float stored, bool toWide) { return colorpack::AlphaStored(colorpack::AlphaRaw(stored, !toWide), toWide); };
  for (std::uint32_t a = 0; a <= 0x80; ++a)
    CHECK_EQ(colorpack::AlphaRaw(convert(convert(colorpack::AlphaStored(a, false), true), false), false), a);
  for (std::uint32_t a = 0x81; a <= 255; ++a) CHECK_EQ(colorpack::AlphaRaw(convert(colorpack::AlphaStored(a, true), false), false), 0x80u);
}
TEST(wide_ct16_alpha_bit_from_half_of_255) {
  CHECK_EQ(colorpack::Pack(0x02, 0x40000000u, true), 0x0000u);
  CHECK_EQ(colorpack::Pack(0x02, 0x80000000u, true), 0x8000u);
}

TEST(the_mask_of_a_16_bit_buffer_is_over_an_8888_pixel) {
  CHECK_EQ(colorpack::FrameMask(0x02, 0x7FFF), 0x01FFu);       // bits 9-15 written: alpha[7:1] of the 32-bit pixel
  CHECK_EQ(colorpack::FrameMask(0x02, 0x3FFF), 0x00FFu);       // bits 8-15 written: the whole alpha byte
  CHECK_EQ(colorpack::FrameMask(0x0A, 0x80000000u), 0x8000u);
  CHECK_EQ(colorpack::FrameMask(0x02, 0xFFFFFFFFu), 0xFFFFu);
  CHECK_EQ(colorpack::FrameMask(0x02, 0), 0u);
  CHECK_EQ(colorpack::FrameMask(0x00, 0x00FFFFFFu), 0x00FFFFFFu);  // 32-bit: as it is
}

MINITEST_MAIN()
