// Channel copies through 16-bit views (ADR 0047). The GS stores a 32-bit pixel as two halfwords, and a page read or drawn as PSMCT16
// shows both side by side: columns 0-7 of each 16-pixel block hold the low halves (R, G), columns 8-15 the high halves (B, A). A
// game copies one channel of a frame buffer into another by drawing 8-pixel strips from one kind of column to the other. For a whole
// strip of a page (8 x 64 halfwords) the pixels it stands for are a plain rectangle of the 32-bit page (64 x 64 / 8 = 64 x 8), so a
// renderer that keeps the buffers as 32-bit images can do the copy there. Pure logic; tests: test_channel_copy.cpp.
#pragma once
#include <cmath>
#include <cstdint>

#include "colorpack.h"

namespace channelcopy {

struct Registers {  // of the sprite's context, as sent
  std::uint64_t prim = 0, frame = 0, zbuf = 0, test = 0, tex0 = 0, tex1 = 0, clamp = 0, scissor = 0, texa = 0, fba = 0, dthe = 0;
};
struct Corner {  // GS pixels, texels
  float x = 0, y = 0, u = 0, v = 0;
};
struct Strip {
  std::uint32_t srcPage = 0, dstPage = 0;
  int srcColumn = 0, dstColumn = 0;        // 0..3: the 16-pixel block column, rows column * 8 .. + 7 of the 32-bit page
  bool srcHigh = false, dstHigh = false;   // B and A (else R and G)
  bool writeFirst = false, writeSecond = false;  // R or B, G or A of the destination
};

inline int RowOf(int column) { return column * 8; }

// The sprite (corners a, b; vertex colour rgba8) as a channel copy; false: something else, to be drawn the ordinary way.
inline bool Parse(const Registers& r, const Corner& a, const Corner& b, std::uint32_t rgba, Strip& out) {
  const auto bits = [](std::uint64_t v, int at, int n) { return static_cast<std::uint32_t>((v >> at) & ((1ull << n) - 1)); };
  // a plain textured sprite with UV: no fog, blending or antialiasing
  if (bits(r.prim, 0, 3) != 6 || !bits(r.prim, 4, 1) || !bits(r.prim, 8, 1) || bits(r.prim, 5, 3)) return false;
  // both sides one PSMCT16 page wide, on a page boundary (PSMCT16S orders its blocks differently)
  if (bits(r.frame, 24, 6) != 0x02 || bits(r.frame, 16, 6) != 1 || bits(r.tex0, 20, 6) != 0x02 || bits(r.tex0, 14, 6) != 1 || bits(r.tex0, 0, 5) != 0)
    return false;
  if (bits(r.tex0, 26, 4) < 6 || bits(r.tex0, 30, 4) < 6 || bits(r.clamp, 0, 2) > 1 || bits(r.clamp, 2, 2) > 1 || bits(r.tex1, 5, 1)) return false;
  // every bit of the texel arrives: decal or a neutral modulation, alpha bit through TEXA and back, no FBA, no dither
  const std::uint32_t tfx = bits(r.tex0, 35, 2);
  if (!bits(r.tex0, 34, 1) || !(tfx == 1 || (tfx == 0 && rgba == 0x80808080u))) return false;
  if (bits(r.texa, 0, 8) >= 0x80 || bits(r.texa, 32, 8) < 0x80 || (tfx == 0 && bits(r.texa, 32, 8) != 0x80) || (r.fba & 1) || (r.dthe & 1)) return false;
  // every pixel writes colour, none writes depth
  const bool ate = bits(r.test, 0, 1) != 0, zte = bits(r.test, 16, 1) != 0;
  const std::uint32_t atst = bits(r.test, 1, 3), afail = bits(r.test, 12, 2);
  const bool colourOnly = ate && atst == 0 && afail == 1;
  if ((ate && atst != 1 && !colourOnly) || bits(r.test, 14, 1) || (zte && bits(r.test, 17, 2) != 1)) return false;
  if (zte && !colourOnly && !bits(r.zbuf, 32, 1)) return false;
  // one whole strip to one whole strip, texel for pixel
  const int x = static_cast<int>(a.x), u = static_cast<int>(std::floor(a.u));
  if (static_cast<float>(x) != a.x || a.y != 0 || b.x - a.x != 8 || b.y != 64 || b.u - a.u != 8 || b.v - a.v != 64) return false;
  if (x < 0 || x > 56 || x % 8 || u < 0 || u > 56 || u % 8 || a.v < 0 || a.v >= 1) return false;
  if (bits(r.scissor, 0, 11) > static_cast<std::uint32_t>(x) || bits(r.scissor, 16, 11) < static_cast<std::uint32_t>(x + 7) || bits(r.scissor, 32, 11) != 0 ||
      bits(r.scissor, 48, 11) < 63)
    return false;
  // whole channels: a byte is kept, or written but for its lowest bit at most (the mask in use, 0x7FFF, keeps that bit)
  const std::uint32_t mask = colorpack::FrameMask(0x02, static_cast<std::uint32_t>(r.frame >> 32));
  const std::uint32_t first = mask & 0xFF, second = mask >> 8;
  if ((first > 1 && first != 0xFF) || (second > 1 && second != 0xFF)) return false;
  out.srcPage = bits(r.tex0, 5, 9);
  out.dstPage = bits(r.frame, 0, 9);
  out.srcColumn = u / 16;
  out.dstColumn = x / 16;
  out.srcHigh = (u & 8) != 0;
  out.dstHigh = (x & 8) != 0;
  out.writeFirst = first != 0xFF;
  out.writeSecond = second != 0xFF;
  return true;
}

}  // namespace channelcopy
