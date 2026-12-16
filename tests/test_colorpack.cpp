#include "minitest.h"
#include "colorpack.h"

TEST(ct32_keeps_all_bytes) { CHECK_EQ(colorpack::Pack(0x00, 0x80FF7F01u), 0x80FF7F01u); }
TEST(ct24_drops_alpha) { CHECK_EQ(colorpack::Pack(0x01, 0x80FF7F01u), 0x00FF7F01u); }
TEST(ct16_five_five_five_one) {
  CHECK_EQ(colorpack::Pack(0x02, 0x80000000u | 0xF8u | (0xF8u << 8) | (0xF8u << 16)), 0xFFFFu);
  CHECK_EQ(colorpack::Pack(0x02, 0x08u), 0x0001u);                                       // red 1, alpha below half
  CHECK_EQ(colorpack::Pack(0x0A, 0x40000000u | (0x08u << 16)), 0x8000u | (1u << 10));  // blue 1, alpha at half
}

MINITEST_MAIN()
