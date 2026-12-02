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

// DIMX / DTHE: the 4x4 ordered dither of a 16-bit frame buffer. A flat sprite of grey `v` on a CT16 frame (page 0, 64 wide): the
// red field (5 bits) of pixel (0, 0) is the low word's bits 0..4 (CT16 block 0 starts with pixel (0, 0)).
u32 DitheredRed(u32 v, u64 dimx, u64 dthe, u32 fpsm) {
  gs::Reset();
  gs::RegWrite(0x4C, (1ull << 16) | (static_cast<u64>(fpsm) << 24));  // FRAME_1: page 0, 64 wide, CT16 (or CT32)
  gs::RegWrite(0x4E, 1ull << 32);                                    // ZBUF_1: depth mask
  gs::RegWrite(0x47, 0);                                             // TEST_1: none
  gs::RegWrite(0x40, (63ull << 16) | (63ull << 48));                 // SCISSOR_1 0..63
  gs::RegWrite(0x18, 0);                                             // XYOFFSET_1
  gs::RegWrite(0x44, dimx);
  gs::RegWrite(0x45, dthe);
  gs::RegWrite(0x00, 6);  // PRIM: sprite, flat
  gs::RegWrite(0x01, v | (v << 8) | (v << 16) | (0x80u << 24));
  gs::RegWrite(0x05, 0);
  gs::RegWrite(0x05, (8ull * 16) | ((8ull * 16) << 16));
  std::size_t size = 0;
  const std::uint8_t* m = gs::TestLocalMemory(&size);
  u32 w;
  std::memcpy(&w, m, 4);
  return fpsm == 2 ? (w & 0x1F) : ((w & 0xFF) >> 3);
}

TEST(dimx_entry_decodes_a_signed_three_bit_value_and_adds_before_the_cut) {
  CHECK_EQ(DitheredRed(126, 0, 0, 2), 15u);         // no dither: 126 >> 3
  CHECK_EQ(DitheredRed(126, 3, 1, 2), 16u);         // entry 0 = +3: 129 >> 3
  CHECK_EQ(DitheredRed(128, 0xC, 1, 2), 15u);       // entry 0 = 0xC: low 3 bits 100 = -4 (bit 3 ignored): 124 >> 3
  CHECK_EQ(DitheredRed(128, 0x7, 1, 2), 15u);       // 3-bit 111 = -1: 127 >> 3
  CHECK_EQ(DitheredRed(250, 0x3, 1, 2), 31u);       // clamped at 255 before the cut (no wrap to 0)
}

TEST(dither_needs_dthe_and_a_16_bit_frame) {
  CHECK_EQ(DitheredRed(126, 3, 0, 2), 15u);   // DIMX set, DTHE off
  CHECK_EQ(DitheredRed(126, 3, 1, 0), 15u);   // CT32 frame: 126 >> 3 of the stored 8-bit value (no dither)
}

MINITEST_MAIN()
