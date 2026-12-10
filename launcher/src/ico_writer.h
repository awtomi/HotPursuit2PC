// Multi-size .ico writer (pure bytes in / bytes out). Sizes up to 255 px are stored as 32-bit BGRA DIBs with an AND mask,
// 256 px as an embedded PNG (the format Windows Vista+ expects), through a caller-supplied PNG encoder so this unit stays free of
// WIC / file access. Used for the local disc-art icon (branding.h); nothing here touches the disc.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <vector>

namespace ico {

struct RgbaImage {
  int size = 0;                     // square: size x size
  std::vector<std::uint8_t> rgba;   // straight alpha, 8 bit, top-down, size*size*4 bytes
};

// PNG bytes of one image (RGBA straight alpha); false when it fails.
using PngEncoder = std::function<bool(const RgbaImage&, std::vector<std::uint8_t>& png)>;

// The .ico file's bytes: ICONDIR, one ICONDIRENTRY per image (in the order given), then the image data. Images with a bad size
// (not 1..256) or a wrong buffer length are skipped; empty result when nothing is left or a 256 px image cannot be encoded.
std::vector<std::uint8_t> Build(const std::vector<RgbaImage>& images, const PngEncoder& png);

// Build + write through "<file>.part" and a rename. False on any failure (the old file is kept).
bool Write(const std::filesystem::path& file, const std::vector<RgbaImage>& images, const PngEncoder& png);

}  // namespace ico
