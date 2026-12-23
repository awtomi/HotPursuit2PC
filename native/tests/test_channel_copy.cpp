// Channel copies through 16-bit views (ADR 0047): which sprites are one. Header only.
#include <cstdint>

#include "channel_copy.h"
#include "minitest.h"

using channelcopy::Corner;
using channelcopy::Parse;
using channelcopy::Registers;
using channelcopy::Strip;

namespace {
using u32 = std::uint32_t;
using u64 = std::uint64_t;

// The sprite the game draws on an arrest: page 5 from page 133, green (G[7:1]) into alpha.
Registers Arrest(u32 mask = 0x7FFF) {
  Registers r;
  r.prim = 6 | 0x10 | 0x100;
  r.frame = 5 | (1ull << 16) | (2ull << 24) | (static_cast<u64>(mask) << 32);
  r.zbuf = 1ull << 32;
  r.test = 0x31001;
  r.tex0 = (133ull * 32) | (1ull << 14) | (2ull << 20) | (6ull << 26) | (6ull << 30) | (1ull << 34);
  r.clamp = 5;
  r.scissor = (511ull << 16) | (511ull << 48);
  r.texa = 0x80ull << 32;
  return r;
}
const Corner kA = {8, 0, 0, 0.5f}, kB = {16, 64, 8, 64.5f};
constexpr u32 kNeutral = 0x80808080u;

bool Is(const Registers& r, const Corner& a = kA, const Corner& b = kB, u32 rgba = kNeutral) {
  Strip s;
  return Parse(r, a, b, rgba, s);
}
}  // namespace

TEST(the_arrest_strip_is_green_into_alpha) {
  Strip s;
  REQUIRE(Parse(Arrest(), kA, kB, kNeutral, s));
  CHECK_EQ(s.srcPage, 133u);
  CHECK_EQ(s.dstPage, 5u);
  CHECK(!s.srcHigh);
  CHECK(s.dstHigh);
  CHECK(!s.writeFirst);
  CHECK(s.writeSecond);
  CHECK_EQ(s.dstColumn, 0);
  REQUIRE(Parse(Arrest(), {56, 0, 48, 0.5f}, {64, 64, 56, 64.5f}, kNeutral, s));
  CHECK_EQ(s.srcColumn, 3);
  CHECK_EQ(s.dstColumn, 3);
  CHECK_EQ(channelcopy::RowOf(3), 24);
}

TEST(other_sprites_are_drawn_the_ordinary_way) {
  CHECK(Is(Arrest()));
  CHECK(!Is(Arrest(), kA, kB, 0x80808040u));                       // coloured
  CHECK(!Is(Arrest(), {9, 0, 0, 0.5f}, {17, 64, 8, 64.5f}));       // not a block column
  CHECK(!Is(Arrest(), kA, {16, 32, 8, 32.5f}));                    // half a page
  CHECK(!Is(Arrest(), kA, {16, 64, 16, 64.5f}));                   // scaled
  CHECK(!Is(Arrest(0x00FF)));                                      // a byte written in part
  Registers r = Arrest();
  r.prim |= 0x40;  // blended
  CHECK(!Is(r));
  r = Arrest();
  r.frame |= 8ull << 24;  // CT16S
  CHECK(!Is(r));
  r = Arrest();
  r.scissor = (12ull << 16) | (511ull << 48);  // cut
  CHECK(!Is(r));
  r = Arrest();
  r.texa = 0;  // the texel's alpha bit is lost
  CHECK(!Is(r));
}

MINITEST_MAIN()
