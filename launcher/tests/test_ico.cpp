// ico::Build on synthetic images: ICONDIR / ICONDIRENTRY, DIB layout (doubled height, AND mask), PNG entry through a fake encoder.
#include <cstdint>
#include <vector>

#include "ico_writer.h"
#include "minitest.h"

namespace {
std::uint32_t R16(const std::vector<std::uint8_t>& b, std::size_t o) { return b[o] | (b[o + 1] << 8); }
std::uint32_t R32(const std::vector<std::uint8_t>& b, std::size_t o) { return R16(b, o) | (R16(b, o + 2) << 16); }

ico::RgbaImage Img(int n, std::uint8_t alphaAtOrigin) {
  ico::RgbaImage im;
  im.size = n;
  im.rgba.assign(static_cast<std::size_t>(n) * n * 4, 0);
  for (std::size_t i = 0; i < static_cast<std::size_t>(n) * n; ++i) {  // R = x, G = y, B = 7, opaque except the first pixel
    im.rgba[i * 4] = static_cast<std::uint8_t>(i % n);
    im.rgba[i * 4 + 1] = static_cast<std::uint8_t>(i / n);
    im.rgba[i * 4 + 2] = 7;
    im.rgba[i * 4 + 3] = i == 0 ? alphaAtOrigin : 255;
  }
  return im;
}
bool FakePng(const ico::RgbaImage&, std::vector<std::uint8_t>& out) {
  out = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 1, 2, 3};
  return true;
}
}  // namespace

TEST(ico_header_directory_and_offsets) {
  const int sizes[] = {16, 20, 24, 32, 40, 48, 64, 256};
  std::vector<ico::RgbaImage> v;
  for (const int s : sizes) v.push_back(Img(s, 0));
  const auto b = ico::Build(v, FakePng);
  REQUIRE(b.size() > 6 + 16 * 8);
  CHECK_EQ(R16(b, 0), 0u);
  CHECK_EQ(R16(b, 2), 1u);
  CHECK_EQ(R16(b, 4), 8u);
  std::uint32_t expect = 6 + 16 * 8;
  for (std::size_t i = 0; i < 8; ++i) {
    const std::size_t e = 6 + 16 * i;
    CHECK_EQ(static_cast<int>(b[e]), sizes[i] == 256 ? 0 : sizes[i]);
    CHECK_EQ(static_cast<int>(b[e + 1]), sizes[i] == 256 ? 0 : sizes[i]);
    CHECK_EQ(R16(b, e + 4), 1u);   // planes
    CHECK_EQ(R16(b, e + 6), 32u);  // bit count
    CHECK_EQ(R32(b, e + 12), expect);  // offsets are contiguous, in order
    expect += R32(b, e + 8);
  }
  CHECK_EQ(static_cast<std::size_t>(expect), b.size());
  // The 256 entry is the encoder's PNG.
  const std::uint32_t off = R32(b, 6 + 16 * 7 + 12);
  CHECK_EQ(R32(b, 6 + 16 * 7 + 8), 11u);
  CHECK_EQ(static_cast<int>(b[off]), 0x89);
  CHECK(b[off + 1] == 'P' && b[off + 2] == 'N' && b[off + 3] == 'G');
}

TEST(ico_dib_height_is_doubled_with_a_correct_and_mask) {
  const auto b = ico::Build({Img(20, 0)}, FakePng);  // 20 px: mask rows are 4 bytes (padded)
  REQUIRE(!b.empty());
  const std::uint32_t off = R32(b, 6 + 12), bytes = R32(b, 6 + 8);
  CHECK_EQ(R32(b, off), 40u);        // BITMAPINFOHEADER
  CHECK_EQ(R32(b, off + 4), 20u);    // width
  CHECK_EQ(R32(b, off + 8), 40u);    // height doubled (XOR + AND)
  CHECK_EQ(R16(b, off + 12), 1u);
  CHECK_EQ(R16(b, off + 14), 32u);
  CHECK_EQ(R32(b, off + 20), 20u * 20u * 4u + 4u * 20u);  // SizeImage
  CHECK_EQ(bytes, 40u + 20u * 20u * 4u + 4u * 20u);
  // Bottom-up BGRA: the first stored row is the last image row (y = 19), pixel 0 -> R=0, G=19, B=7.
  CHECK_EQ(static_cast<int>(b[off + 40 + 0]), 7);
  CHECK_EQ(static_cast<int>(b[off + 40 + 1]), 19);
  CHECK_EQ(static_cast<int>(b[off + 40 + 2]), 0);
  CHECK_EQ(static_cast<int>(b[off + 40 + 3]), 255);
  // AND mask: the transparent origin pixel is the top-left = first bit of the LAST mask row; nothing else is set.
  const std::size_t mask = off + 40 + 20 * 20 * 4;
  CHECK_EQ(static_cast<int>(b[mask + 19 * 4]), 0x80);
  int set = 0;
  for (std::size_t i = 0; i < 20 * 4; ++i) set += (b[mask + i] != 0) ? 1 : 0;
  CHECK_EQ(set, 1);
  CHECK_EQ(b.size(), static_cast<std::size_t>(off + bytes));
}

TEST(ico_skips_bad_images_and_fails_without_a_png_encoder) {
  ico::RgbaImage bad = Img(16, 255);
  bad.rgba.pop_back();
  ico::RgbaImage huge;
  huge.size = 300;
  const auto b = ico::Build({bad, huge, Img(16, 255)}, FakePng);
  REQUIRE(!b.empty());
  CHECK_EQ(R16(b, 4), 1u);
  CHECK(ico::Build({bad}, FakePng).empty());
  CHECK(ico::Build({Img(256, 255)}, nullptr).empty());
  CHECK(ico::Build({Img(256, 255)}, [](const ico::RgbaImage&, std::vector<std::uint8_t>&) { return false; }).empty());
  CHECK(!ico::Build({Img(32, 255)}, nullptr).empty());  // DIB sizes need no encoder
}

MINITEST_MAIN()
