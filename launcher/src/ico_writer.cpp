#include "ico_writer.h"

#include <fstream>

namespace ico {
namespace {
void Put16(std::vector<std::uint8_t>& v, std::uint32_t x) {
  v.push_back(static_cast<std::uint8_t>(x));
  v.push_back(static_cast<std::uint8_t>(x >> 8));
}
void Put32(std::vector<std::uint8_t>& v, std::uint32_t x) {
  Put16(v, x & 0xFFFF);
  Put16(v, x >> 16);
}

// BITMAPINFOHEADER (height doubled), BGRA bottom-up, then the 1 bpp AND mask (set where the pixel is transparent), rows padded to 4 bytes.
std::vector<std::uint8_t> Dib(const RgbaImage& im) {
  const std::size_t n = static_cast<std::size_t>(im.size);
  const std::size_t maskRow = ((n + 31) / 32) * 4;
  std::vector<std::uint8_t> d;
  d.reserve(40 + n * n * 4 + maskRow * n);
  Put32(d, 40);
  Put32(d, static_cast<std::uint32_t>(n));
  Put32(d, static_cast<std::uint32_t>(n * 2));
  Put16(d, 1);
  Put16(d, 32);
  Put32(d, 0);  // BI_RGB
  Put32(d, static_cast<std::uint32_t>(n * n * 4 + maskRow * n));
  Put32(d, 0);
  Put32(d, 0);
  Put32(d, 0);
  Put32(d, 0);
  for (std::size_t y = n; y-- > 0;)
    for (std::size_t x = 0; x < n; ++x) {
      const std::uint8_t* p = &im.rgba[(y * n + x) * 4];
      d.push_back(p[2]);
      d.push_back(p[1]);
      d.push_back(p[0]);
      d.push_back(p[3]);
    }
  for (std::size_t y = n; y-- > 0;) {
    std::vector<std::uint8_t> row(maskRow, 0);
    for (std::size_t x = 0; x < n; ++x)
      if (im.rgba[(y * n + x) * 4 + 3] == 0) row[x / 8] = static_cast<std::uint8_t>(row[x / 8] | (0x80u >> (x % 8)));
    d.insert(d.end(), row.begin(), row.end());
  }
  return d;
}
}  // namespace

std::vector<std::uint8_t> Build(const std::vector<RgbaImage>& images, const PngEncoder& png) {
  std::vector<std::vector<std::uint8_t>> data;
  std::vector<int> sizes;
  for (const RgbaImage& im : images) {
    if (im.size < 1 || im.size > 256 || im.rgba.size() != static_cast<std::size_t>(im.size) * static_cast<std::size_t>(im.size) * 4) continue;
    if (im.size == 256) {
      std::vector<std::uint8_t> p;
      if (!png || !png(im, p) || p.empty()) return {};
      data.push_back(std::move(p));
    } else {
      data.push_back(Dib(im));
    }
    sizes.push_back(im.size);
  }
  if (data.empty()) return {};
  std::vector<std::uint8_t> out;
  Put16(out, 0);  // reserved
  Put16(out, 1);  // type: icon
  Put16(out, static_cast<std::uint32_t>(data.size()));
  std::uint32_t offset = 6 + 16 * static_cast<std::uint32_t>(data.size());
  for (std::size_t i = 0; i < data.size(); ++i) {
    const std::uint8_t dim = sizes[i] == 256 ? 0 : static_cast<std::uint8_t>(sizes[i]);
    out.push_back(dim);
    out.push_back(dim);
    out.push_back(0);  // palette colours
    out.push_back(0);
    Put16(out, 1);     // planes
    Put16(out, 32);    // bits per pixel
    Put32(out, static_cast<std::uint32_t>(data[i].size()));
    Put32(out, offset);
    offset += static_cast<std::uint32_t>(data[i].size());
  }
  for (const auto& d : data) out.insert(out.end(), d.begin(), d.end());
  return out;
}

bool Write(const std::filesystem::path& file, const std::vector<RgbaImage>& images, const PngEncoder& png) {
  const std::vector<std::uint8_t> bytes = Build(images, png);
  if (bytes.empty()) return false;
  const std::filesystem::path part = std::filesystem::path(file).concat(L".part");
  std::error_code ec;
  {
    std::ofstream out(part, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) {
      out.close();
      std::filesystem::remove(part, ec);
      return false;
    }
  }
  std::filesystem::rename(part, file, ec);
  if (ec) {
    std::filesystem::remove(part, ec);
    return false;
  }
  return true;
}

}  // namespace ico
