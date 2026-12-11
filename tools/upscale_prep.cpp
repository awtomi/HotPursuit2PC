// Dev helper for texture-upscale comparisons (not part of the product build).
// usage: upscale_prep <in.raw> <outprefix>   raw = int32 w, int32 h, w*h*4 RGBA bytes
// writes <outprefix>.lanczos.raw (4x, premultiplied Lanczos3 + alpha bleed, repo code),
//        <outprefix>.rgb.raw     (1x, colour bled under alpha-0, alpha forced 255, model input),
//        <outprefix>.pad.raw     (as .rgb but wrap-padded by 16 px each side).
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>
#include "lanczos.h"
static void Save(const char* p, const std::vector<std::uint8_t>& d, int w, int h) {
  FILE* f = std::fopen(p, "wb"); if (!f) return;
  std::fwrite(&w, 4, 1, f); std::fwrite(&h, 4, 1, f); std::fwrite(d.data(), 1, d.size(), f); std::fclose(f);
}
int main(int argc, char** argv) {
  if (argc < 3) return 2;
  FILE* f = std::fopen(argv[1], "rb"); if (!f) return 1;
  int w = 0, h = 0; std::fread(&w, 4, 1, f); std::fread(&h, 4, 1, f);
  std::vector<std::uint8_t> px(static_cast<size_t>(w) * h * 4); std::fread(px.data(), 1, px.size(), f); std::fclose(f);
  std::string o = argv[2];
  Save((o + ".lanczos.raw").c_str(), hp2lanczos::Upscale(px, w, h, 4), w * 4, h * 4);
  std::vector<std::uint8_t> b = px;
  gscolor::AlphaBleed(b.data(), w, h, 8);
  for (size_t i = 3; i < b.size(); i += 4) b[i] = 255;
  Save((o + ".rgb.raw").c_str(), b, w, h);
  const int P = 16, pw = w + 2 * P, ph = h + 2 * P;
  std::vector<std::uint8_t> p(static_cast<size_t>(pw) * ph * 4);
  for (int y = 0; y < ph; ++y) for (int x = 0; x < pw; ++x) {
    int sx = ((x - P) % w + w) % w, sy = ((y - P) % h + h) % h;
    for (int c = 0; c < 4; ++c) p[(static_cast<size_t>(y) * pw + x) * 4 + c] = b[(static_cast<size_t>(sy) * w + sx) * 4 + c];
  }
  Save((o + ".pad.raw").c_str(), p, pw, ph);
}
