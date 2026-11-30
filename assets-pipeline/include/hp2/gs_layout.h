// PS2 Graphics Synthesizer memory layout (swizzle tables), header only. The values are the same as the native runtime's
// (native/src/gs.cpp, "GS memory"); tests pin them. Used by the TPK decoder to undo the layout the textures are stored in.
// GS RAM is 4 MiB, pages are 8 KiB, `bp` is in units of 256 bytes, `bw` in units of 64 pixels.
#pragma once

#include <algorithm>
#include <cstdint>

namespace hp2::gs {

enum class Kind { C32, C16, I8, I4 };  // CT32/CT24, CT16, PSMT8, PSMT4

inline constexpr int kBlk32[4][8] = {{0, 1, 4, 5, 16, 17, 20, 21}, {2, 3, 6, 7, 18, 19, 22, 23}, {8, 9, 12, 13, 24, 25, 28, 29}, {10, 11, 14, 15, 26, 27, 30, 31}};
inline constexpr int kCol32[2][8] = {{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}};
inline constexpr int kBlk16[8][4] = {{0, 2, 8, 10}, {1, 3, 9, 11}, {4, 6, 12, 14}, {5, 7, 13, 15}, {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31}};
inline constexpr int kCol16[2][16] = {{0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27}, {4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31}};
inline constexpr int kColWord[2][2][8] = {{{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}}, {{8, 9, 12, 13, 0, 1, 4, 5}, {10, 11, 14, 15, 2, 3, 6, 7}}};

inline constexpr std::uint32_t kMemBytes = 4u << 20;
inline constexpr std::uint32_t PageWidth(Kind k) { return k == Kind::I8 || k == Kind::I4 ? 128u : 64u; }
inline constexpr std::uint32_t PageHeight(Kind k) { return k == Kind::C32 ? 32u : k == Kind::C16 || k == Kind::I8 ? 64u : 128u; }

// Offset of pixel (x, y) (inside one page: x < PageWidth, y < PageHeight) from the page's start: a byte offset, except for
// I4 where it is a nibble offset.
inline std::uint32_t PageOffset(Kind kind, std::uint32_t x, std::uint32_t y) {
  switch (kind) {
    case Kind::C32: return static_cast<std::uint32_t>(kBlk32[y / 8][x / 8] * 256 + ((y % 8) / 2) * 64 + 4 * kCol32[y & 1][x & 7]);
    case Kind::C16: return static_cast<std::uint32_t>(kBlk16[y / 8][x / 16] * 256 + ((y % 8) / 2) * 64 + 2 * kCol16[y & 1][x & 15]);
    case Kind::I8: {
      const int blk = kBlk32[y / 16][x / 16];
      std::uint32_t wy = y % 16, wx = x % 16;
      const std::uint32_t col = wy / 4;
      wy %= 4;
      std::uint32_t table = (wy & 2) >> 1;
      const std::uint32_t byte = ((wx & 8) >> 2) + ((wy & 2) >> 1);
      table ^= (y / 4) & 1;
      wx &= 7;
      wy &= 1;
      return static_cast<std::uint32_t>(blk * 256) + col * 64 + static_cast<std::uint32_t>(kColWord[table][wy][wx]) * 4 + byte;
    }
    case Kind::I4: {
      const int blk = kBlk16[y / 16][x / 32];
      std::uint32_t wy = y % 16, wx = x % 32;
      const std::uint32_t col = wy / 4;
      wy %= 4;
      const std::uint32_t shift = (wx & 0x18) + ((wy & 2) << 1);
      const std::uint32_t nib = shift / 4;
      const std::uint32_t sub = ((wy & 2) >> 1) ^ (col & 1);
      wx &= 7;
      wy &= 1;
      return (col * 64 + static_cast<std::uint32_t>(blk * 256) + static_cast<std::uint32_t>(kColWord[sub][wy][wx]) * 4) * 2 + nib;
    }
  }
  return 0;
}

// Address of pixel (x, y) of an image at block pointer `bp` with buffer width `bw`: a byte address in the 4 MiB, a nibble
// address (twice the bytes) for I4.
inline std::uint32_t PixelAddress(Kind kind, std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y) {
  const std::uint32_t pw = PageWidth(kind), ph = PageHeight(kind);
  const std::uint32_t perRow = std::max<std::uint32_t>(1, bw * 64 / pw);
  const std::uint32_t page = x / pw + (y / ph) * perRow;
  const std::uint32_t off = PageOffset(kind, x % pw, y % ph);
  const std::uint32_t base = bp * 256 + page * 8192;
  return kind == Kind::I4 ? (base * 2 + off) & (kMemBytes * 2 - 1) : (base + off) & (kMemBytes - 1);
}

// CSM1 palette order for 256-entry palettes: entry i of the stored palette is used for index Swap34(i) (bits 3 and 4 swapped).
inline constexpr std::uint32_t Swap34(std::uint32_t e) { return (e & 0xE7) | ((e & 8) << 1) | ((e & 16) >> 1); }

}  // namespace hp2::gs
