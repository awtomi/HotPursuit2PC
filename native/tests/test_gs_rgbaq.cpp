// The Q of a vertex: an RGBAQ register write (A+D, REGLIST) sets it from bits 32..63, a PACKED ST latches it and a PACKED RGBA
// keeps the latched one. The game's smoke and dust particles give Q = 1 through A+D RGBAQ with their atlas S/T; a Q left over
// from earlier geometry squeezed every puff onto a few texels of its quad (flat, hard-edged particles).
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "gs.h"
#include "minitest.h"

namespace {
using u32 = std::uint32_t;
using u64 = std::uint64_t;

struct Env {
  Env() {
    _putenv("HP2_GS_ASYNC=0");  // register writes act at once, on this thread
    _putenv("HP2_GS_THREADS=0");
    _putenv("HP2_GPU=0");
  }
} g_env;

u32 Bits(float f) {
  u32 b;
  std::memcpy(&b, &f, 4);
  return b;
}

// A 16x16 CT32 texture at block 0x2000: red in columns 0..7, green in 8..15. The frame (CT32, 64 wide) at page 0, nothing else.
void SetUp() {
  gs::Reset();
  std::vector<std::uint8_t> tex(16 * 16 * 4);
  for (u32 y = 0; y < 16; ++y)
    for (u32 x = 0; x < 16; ++x) {
      std::uint8_t* p = &tex[(y * 16 + x) * 4];
      p[0] = x < 8 ? 255 : 0;
      p[1] = x < 8 ? 0 : 255;
      p[2] = 0;
      p[3] = 0x80;
    }
  gs::RegWrite(0x50, (0x2000ull << 32) | (1ull << 48));  // BITBLTBUF: DBP 0x2000, DBW 1, CT32
  gs::RegWrite(0x51, 0);                                // TRXPOS
  gs::RegWrite(0x52, 16ull | (16ull << 32));            // TRXREG 16x16
  gs::RegWrite(0x53, 0);                                // TRXDIR host -> local
  gs::ImageData(tex.data(), tex.size());
  gs::RegWrite(0x4C, 1ull << 16);                                   // FRAME_1: page 0, 64 wide, CT32
  gs::RegWrite(0x4E, 1ull << 32);                                   // ZBUF_1: depth mask
  gs::RegWrite(0x47, 0);                                            // TEST_1: none
  gs::RegWrite(0x40, (63ull << 16) | (63ull << 48));                // SCISSOR_1 0..63
  gs::RegWrite(0x18, 0);                                            // XYOFFSET_1
  gs::RegWrite(0x08, 0);                                            // CLAMP_1: repeat
  gs::RegWrite(0x14, 0);                                            // TEX1_1: nearest
  gs::RegWrite(0x06, 0x2000ull | (1ull << 14) | (4ull << 26) | (4ull << 30) | (1ull << 34) | (1ull << 35));  // TEX0_1: 16x16 CT32, TCC, DECAL
  gs::RegWrite(0x00, 3 | 0x10);                                     // PRIM: triangle, textured, S/T/Q
}

u32 Pixel00() {  // the frame's pixel (0, 0): the first word of block 0
  std::size_t size = 0;
  const std::uint8_t* m = gs::TestLocalMemory(&size);
  u32 v;
  std::memcpy(&v, m, 4);
  return v & 0xFFFFFF;
}
constexpr u32 kGreen = 0x00FF00, kRed = 0x0000FF;
}  // namespace

TEST(an_rgbaq_write_sets_q) {
  SetUp();
  gs::StQ(Bits(0.75f), Bits(0.5f), Bits(44.0f));                          // a Q left by earlier geometry
  gs::RegWrite(0x01, 0x80808080ull | (static_cast<u64>(Bits(1.0f)) << 32));  // A+D RGBAQ, Q = 1
  gs::RegWrite(0x02, Bits(0.75f) | (static_cast<u64>(Bits(0.5f)) << 32));   // A+D ST: u = 0.75 * 16 = 12 (green)
  const u64 xy[3][2] = {{0, 0}, {32 * 16, 0}, {0, 32 * 16}};
  for (const auto& p : xy) gs::RegWrite(0x05, p[0] | (p[1] << 16));
  CHECK_EQ(Pixel00(), kGreen);  // (with Q = 44: u = 0.27, red)
}

TEST(an_rgbaq_write_with_q_zero_gives_q_one) {  // (the race HUD: RGBAQ with the Q half 0, S/T sprites)
  SetUp();
  gs::StQ(Bits(0.75f), Bits(0.5f), Bits(44.0f));
  gs::RegWrite(0x01, 0x80808080ull);                                        // Q = 0
  gs::RegWrite(0x02, Bits(0.75f) | (static_cast<u64>(Bits(0.5f)) << 32));
  const u64 xy[3][2] = {{0, 0}, {32 * 16, 0}, {0, 32 * 16}};
  for (const auto& p : xy) gs::RegWrite(0x05, p[0] | (p[1] << 16));
  CHECK_EQ(Pixel00(), kGreen);  // (Q = 0 sampled texel 0: red)
}

TEST(a_packed_rgba_keeps_the_q_of_the_packed_st) {
  SetUp();
  gs::RegWrite(0x01, 0x80808080ull | (static_cast<u64>(Bits(1.0f)) << 32));
  // GIF tag: 3 loops, EOP, PACKED, 3 registers ST, RGBA, XYZ2
  std::vector<u32> q = {3u | (1u << 15),  // NLOOP 3, EOP
                        3u << 28,          // FLG 0 (PACKED), NREG 3 (bits 60..63)
                        0x512u, 0u};       // REGS: ST (2), RGBA (1), XYZ2 (5)
  const u32 xy[3][2] = {{0, 0}, {32 * 16, 0}, {0, 32 * 16}};
  for (const auto& p : xy) {
    const u32 st[4] = {Bits(0.1875f), Bits(0.125f), Bits(0.25f), 0};  // s/q = 0.75: u = 12 (green); with Q = 1: u = 3 (red)
    const u32 rgba[4] = {128, 128, 128, 128};
    const u32 v[4] = {p[0], p[1], 0, 0};
    q.insert(q.end(), st, st + 4);
    q.insert(q.end(), rgba, rgba + 4);
    q.insert(q.end(), v, v + 4);
  }
  gs::GifPacket(reinterpret_cast<const std::uint8_t*>(q.data()), q.size() / 4);
  CHECK_EQ(Pixel00(), kGreen);
  CHECK(Pixel00() != kRed);
}

// Paths 2/3 (VIF DIRECT, DMA channel 2) are decoded on the game's side (main.cpp GifFeed), one register at a time: their PACKED
// ST then RGBA must keep the ST's Q too. A colour-only RGBAQ write there (Q = 0 -> 1) put the race minimap's track picture out
// of reach (the box showed the scene through it).
TEST(a_packed_rgba_of_path_2_keeps_the_q_of_the_packed_st) {
  SetUp();
  gs::RegWrite(0x01, 0x80808080ull | (static_cast<u64>(Bits(1.0f)) << 32));
  const u64 xy[3][2] = {{0, 0}, {32 * 16, 0}, {0, 32 * 16}};
  for (const auto& p : xy) {
    gs::RegWrite(0x02, Bits(0.1875f) | (static_cast<u64>(Bits(0.125f)) << 32));
    gs::StQ(Bits(0.1875f), Bits(0.125f), Bits(0.25f));  // s/q = 0.75: u = 12 (green); with Q = 1: u = 3 (red)
    gs::RgbaPacked(0x80808080u);
    gs::RegWrite(0x05, p[0] | (p[1] << 16));
  }
  CHECK_EQ(Pixel00(), kGreen);
}

MINITEST_MAIN()
