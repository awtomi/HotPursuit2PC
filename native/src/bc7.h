// A small BC7 encoder and decoder of the project's own (ADR 0024): the prepared texture cache stores the texture pack's
// replacements as BC7 blocks (a byte per texel instead of four; DXGI_FORMAT_BC7_UNORM on the GPU). The encoder uses two of
// BC7's eight modes, one subset each, and keeps the better block:
//   mode 6  RGBA together: 7-bit endpoints + a p-bit each (8 bits), 16 levels (4-bit indices)
//   mode 5  colour and alpha apart: 7-bit colour and 8-bit alpha endpoints, 4 levels each (2-bit indices; alpha that is
//           only 0 and 128, the game's cut-outs, stays exact)
// Texels are RGBA u32 (red in the low byte), the GS alpha scale (0..128) as stored for the GPU. The decoder reads modes 5
// and 6 (all the encoder writes); other modes decode as opaque magenta and return false.
#pragma once
#include <cstdint>

namespace bc7 {

// Alpha error counts this many times a colour channel's in the encoder's choice (GS alpha 0..128 spans half the range).
constexpr int kAlphaWeight = 4;

void EncodeBlock(const std::uint32_t texels[16], std::uint8_t out[16]);
bool DecodeBlock(const std::uint8_t in[16], std::uint32_t texels[16]);
// A level of w x h texels (rows of w) into ceil(w/4) x ceil(h/4) blocks, rows of blocks, 16 bytes each; edge blocks repeat
// the last row/column.
void EncodeImage(const std::uint32_t* rgba, std::uint32_t w, std::uint32_t h, std::uint8_t* blocks);
void DecodeImage(const std::uint8_t* blocks, std::uint32_t w, std::uint32_t h, std::uint32_t* rgba);
// The blocks that continue the level beyond its right and bottom edges, repeating its last column / row: ceil(h/4) blocks for
// the right, then ceil(w/4) for below, then the corner; 16 bytes each.
void EncodeEdges(const std::uint32_t* rgba, std::uint32_t w, std::uint32_t h, std::uint8_t* blocks);
inline std::uint64_t ImageBytes(std::uint32_t w, std::uint32_t h) { return static_cast<std::uint64_t>((w + 3) / 4) * ((h + 3) / 4) * 16; }

}  // namespace bc7
