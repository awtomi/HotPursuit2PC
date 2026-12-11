#include "branding.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

#include "hp2/discart.h"
#include "lanczos.h"

namespace branding {
namespace {
using Microsoft::WRL::ComPtr;

struct Source {
  const char* paths[2];     // the .LZC and the .BUN twin of one bundle
  const char* textures[3];  // first match wins
};
constexpr Source kLogo = {{"GLOBAL\\GLOBALB.LZC", "GLOBAL\\GLOBALB.BUN"}, {"NFS_LOGO_ALPHA", nullptr, nullptr}};
constexpr Source kHero = {{"FRONTEND\\FRONTB.LZC", "FRONTEND\\FRONTB.BUN"}, {"SPEED_TREE_BG", "PURSUIT_TREE_BG", "FLAT_BG"}};

std::wstring Widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }

// "hash:sector:size" of every candidate bundle the disc has (cheap: the directory only). Identifies this disc's artwork sources.
std::string RecordSignature(const std::vector<hp2::ZdirRecord>& records, const Source& s) {
  std::string out;
  char b[64];
  for (const char* p : s.paths) {
    const auto r = hp2::discart::find_record(records, p);
    if (!r) continue;
    std::snprintf(b, sizeof b, "%s%08X:%u:%u", out.empty() ? "" : ",", r->hash, r->sector, r->size);
    out += b;
  }
  return out;
}

struct Decoded {
  std::vector<std::uint8_t> rgba;  // straight alpha, 8 bit
  int w = 0, h = 0;
  std::string path, texture;
  std::uint64_t fnv = 0;
};

// The first (path, texture) pair that decodes. The GS stores alpha 0..0x80: doubled to 8 bit.
bool Decode(const hp2::ZFileset& set, const Source& s, Decoded& out) {
  for (const char* p : s.paths)
    for (const char* t : s.textures) {
      if (!t) continue;
      std::optional<hp2::discart::Image> img;
      try {
        img = hp2::discart::load_texture(set, p, t);
      } catch (const std::exception&) {
        continue;
      }
      if (!img || img->w == 0 || img->h == 0 || img->rgba.size() < static_cast<std::size_t>(img->w) * img->h) continue;
      out.w = static_cast<int>(img->w);
      out.h = static_cast<int>(img->h);
      out.path = p;
      out.texture = t;
      out.rgba.resize(static_cast<std::size_t>(out.w) * out.h * 4);
      std::uint64_t f = 1469598103934665603ull;
      for (std::size_t i = 0; i < static_cast<std::size_t>(out.w) * out.h; ++i) {
        const std::uint32_t v = img->rgba[i];
        out.rgba[i * 4 + 0] = static_cast<std::uint8_t>(v);
        out.rgba[i * 4 + 1] = static_cast<std::uint8_t>(v >> 8);
        out.rgba[i * 4 + 2] = static_cast<std::uint8_t>(v >> 16);
        out.rgba[i * 4 + 3] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255, ((v >> 24) & 0xFF) * 2));
        f = (f ^ v) * 1099511628211ull;
      }
      out.fnv = f;
      return true;
    }
  return false;
}

// PNG through WIC (straight alpha BGRA). The caller owns the temp name.
bool WritePng(const fs::path& file, const std::vector<std::uint8_t>& rgba, int w, int h) {
  const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool uninit = SUCCEEDED(hrInit);
  bool ok = false;
  {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    std::vector<std::uint8_t> bgra(rgba);
    for (std::size_t i = 0; i + 3 < bgra.size(); i += 4) std::swap(bgra[i], bgra[i + 2]);
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
         SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE)) &&
         SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
         SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, &props)) &&
         SUCCEEDED(frame->Initialize(props.Get())) && SUCCEEDED(frame->SetSize(static_cast<UINT>(w), static_cast<UINT>(h))) &&
         SUCCEEDED(frame->SetPixelFormat(&fmt)) && fmt == GUID_WICPixelFormat32bppBGRA &&
         SUCCEEDED(frame->WritePixels(static_cast<UINT>(h), static_cast<UINT>(w) * 4, static_cast<UINT>(bgra.size()), bgra.data())) &&
         SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit()) && SUCCEEDED(stream->Commit(STGC_DEFAULT));
  }
  if (uninit) CoUninitialize();
  return ok;
}

// PNG bytes in memory (WIC on an HGLOBAL stream), for the 256 px icon entry.
bool EncodePngMemory(const ico::RgbaImage& im, std::vector<std::uint8_t>& out) {
  const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool uninit = SUCCEEDED(hrInit);
  bool ok = false;
  {
    ComPtr<IStream> mem;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    std::vector<std::uint8_t> bgra(im.rgba);
    for (std::size_t i = 0; i + 3 < bgra.size(); i += 4) std::swap(bgra[i], bgra[i + 2]);
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    const UINT n = static_cast<UINT>(im.size);
    ok = SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &mem)) &&
         SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
         SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromIStream(mem.Get())) &&
         SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
         SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, &props)) &&
         SUCCEEDED(frame->Initialize(props.Get())) && SUCCEEDED(frame->SetSize(n, n)) && SUCCEEDED(frame->SetPixelFormat(&fmt)) &&
         fmt == GUID_WICPixelFormat32bppBGRA && SUCCEEDED(frame->WritePixels(n, n * 4, static_cast<UINT>(bgra.size()), bgra.data())) &&
         SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
    if (ok) {
      STATSTG st{};
      LARGE_INTEGER zero{};
      ok = SUCCEEDED(mem->Stat(&st, STATFLAG_NONAME)) && SUCCEEDED(mem->Seek(zero, STREAM_SEEK_SET, nullptr));
      if (ok) {
        out.resize(static_cast<std::size_t>(st.cbSize.QuadPart));
        ULONG got = 0;
        ok = SUCCEEDED(mem->Read(out.data(), static_cast<ULONG>(out.size()), &got)) && got == out.size();
      }
    }
  }
  if (uninit) CoUninitialize();
  return ok;
}

// Writes through "<name>.part" and a rename (replaces an older file).
template <class F>
bool Atomic(const fs::path& file, F write) {
  const fs::path part = fs::path(file).concat(L".part");
  std::error_code ec;
  fs::remove(part, ec);
  if (!write(part)) {
    fs::remove(part, ec);
    return false;
  }
  fs::rename(part, file, ec);
  if (ec) {
    fs::remove(part, ec);
    return false;
  }
  return true;
}

std::map<std::string, std::string> ReadManifest(const fs::path& file) {
  std::map<std::string, std::string> m;
  std::ifstream in(file, std::ios::binary);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const std::size_t eq = line.find('=');
    if (eq != std::string::npos && line[0] != '#') m[line.substr(0, eq)] = line.substr(eq + 1);
  }
  return m;
}

bool NonEmptyFile(const fs::path& f) {
  std::error_code ec;
  return fs::is_regular_file(f, ec) && fs::file_size(f, ec) > 0;
}

std::string Hex64(std::uint64_t v) {
  char b[24];
  std::snprintf(b, sizeof b, "%016llX", static_cast<unsigned long long>(v));
  return b;
}
}  // namespace

bool Available(const fs::path& outDir) {
  return NonEmptyFile(outDir / LogoFile()) && NonEmptyFile(outDir / HeroFile()) && NonEmptyFile(outDir / ManifestFile());
}

// ------------------------------------------------------------------------------------------------ the icon ----
namespace {
struct Rgb { float r, g, b; };
constexpr Rgb kSteelHi{0x6A, 0x78, 0x84}, kInk{0x05, 0x08, 0x0B}, kOrange{0xE4, 0x7C, 0x08}, kOrangeHi{0xFF, 0x9A, 0x2A}, kOrangeLo{0xB0, 0x5A, 0x00};

// Premultiplied float canvas, size x size.
struct Canvas {
  int n;
  std::vector<float> px;
  explicit Canvas(int size) : n(size), px(static_cast<std::size_t>(size) * size * 4, 0.0f) {}
  void Over(int x, int y, Rgb c, float a) {  // c: 0..255, a: 0..1 coverage x opacity
    if (x < 0 || y < 0 || x >= n || y >= n || a <= 0) return;
    float* p = &px[(static_cast<std::size_t>(y) * n + x) * 4];
    const float k = 1.0f - a;
    p[0] = c.r / 255.0f * a + p[0] * k;
    p[1] = c.g / 255.0f * a + p[1] * k;
    p[2] = c.b / 255.0f * a + p[2] * k;
    p[3] = a + p[3] * k;
  }
};

constexpr int kSs = 4;  // 4 x 4 samples per pixel

// Coverage (0..1) of the rounded square of side n, corner radius r, inset by d pixels, at pixel (x, y).
float RoundCover(int x, int y, float n, float r, float d) {
  const float rr = std::max(r - d, 0.5f), half = n / 2 - d;
  int in = 0;
  for (int sy = 0; sy < kSs; ++sy)
    for (int sx = 0; sx < kSs; ++sx) {
      const float fx = x + (sx + 0.5f) / kSs, fy = y + (sy + 0.5f) / kSs;
      const float dx = std::max(std::abs(fx - n / 2) - (half - rr), 0.0f), dy = std::max(std::abs(fy - n / 2) - (half - rr), 0.0f);
      if (dx * dx + dy * dy <= rr * rr && std::abs(fx - n / 2) <= half && std::abs(fy - n / 2) <= half) ++in;
    }
  return static_cast<float>(in) / (kSs * kSs);
}

// Border width in pixels: whole pixels so the amber ring stays crisp at taskbar sizes.
int BorderWidth(int n) { return n <= 16 ? 1 : std::max(2, static_cast<int>(std::lround(n * 0.05))); }

// The badge: rounded square, dark steel-blue diagonal gradient, thick amber ring (brighter on top) so the silhouette reads on any taskbar colour.
void Tile(Canvas& cv) {
  const float n = static_cast<float>(cv.n), r = n * (cv.n <= 16 ? 6.0f : 5.0f) / 32.0f, bw = static_cast<float>(BorderWidth(cv.n));
  constexpr Rgb kBlueHi{0x34, 0x52, 0x7C}, kBlueLo{0x08, 0x10, 0x1E};
  for (int y = 0; y < cv.n; ++y)
    for (int x = 0; x < cv.n; ++x) {
      const float co = RoundCover(x, y, n, r, 0.0f);
      if (co <= 0) continue;
      const float t = (static_cast<float>(x) + y + 1.0f) / (2.0f * n);
      cv.Over(x, y, Rgb{kBlueHi.r + (kBlueLo.r - kBlueHi.r) * t, kBlueHi.g + (kBlueLo.g - kBlueHi.g) * t, kBlueHi.b + (kBlueLo.b - kBlueHi.b) * t}, co);
      const float ring = co * (1.0f - RoundCover(x, y, n, r, bw));
      if (ring <= 0) continue;
      const float v = (y + 0.5f) / n;
      cv.Over(x, y, Rgb{kOrangeHi.r + (kOrangeLo.r - kOrangeHi.r) * v, kOrangeHi.g + (kOrangeLo.g - kOrangeHi.g) * v, kOrangeHi.b + (kOrangeLo.b - kOrangeHi.b) * v}, ring);
    }
}

struct Pt { float x, y; };
// Even-odd polygon fill with a vertical colour ramp lo (bottom) -> hi (top) between y0 and y1.
void Poly(Canvas& cv, const std::vector<Pt>& poly, Rgb hi, Rgb lo, float y0, float y1, float opacity) {
  float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
  for (const Pt& p : poly) minx = std::min(minx, p.x), maxx = std::max(maxx, p.x), miny = std::min(miny, p.y), maxy = std::max(maxy, p.y);
  for (int y = std::max(0, static_cast<int>(std::floor(miny))); y < std::min(cv.n, static_cast<int>(std::ceil(maxy))); ++y)
    for (int x = std::max(0, static_cast<int>(std::floor(minx))); x < std::min(cv.n, static_cast<int>(std::ceil(maxx))); ++x) {
      int in = 0;
      for (int sy = 0; sy < kSs; ++sy)
        for (int sx = 0; sx < kSs; ++sx) {
          const float fx = x + (sx + 0.5f) / kSs, fy = y + (sy + 0.5f) / kSs;
          bool inside = false;
          for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
            if ((poly[i].y > fy) != (poly[j].y > fy) && fx < (poly[j].x - poly[i].x) * (fy - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x) inside = !inside;
          in += inside;
        }
      if (!in) continue;
      const float t = y1 > y0 ? std::clamp((y + 0.5f - y0) / (y1 - y0), 0.0f, 1.0f) : 0.0f;
      cv.Over(x, y, Rgb{hi.r + (lo.r - hi.r) * t, hi.g + (lo.g - hi.g) * t, hi.b + (lo.b - hi.b) * t}, opacity * static_cast<float>(in) / (kSs * kSs));
    }
}

// Chevrons (the launcher's emblem) with the top-left at (x, y), height h, arm width w, stroke t; `pairs` = 1 or 2 (the second fainter).
// infl > 0 draws only the dark outline version (each edge grown by infl, opacity inflOpacity); infl == 0 draws the amber fill.
float ChevronWidth(float w, float t, int pairs) { return (w + t) + static_cast<float>(pairs - 1) * (w + t * 0.35f); }
void Chevrons(Canvas& cv, float x, float y, float h, float w, float t, int pairs, float infl, float inflOpacity) {
  for (int i = 0; i < pairs; ++i) {
    const float ox = x + static_cast<float>(i) * (w + t * 0.35f), e = infl;
    if (infl > 0)
      Poly(cv, {{ox - e, y - e}, {ox + w, y + h / 2 - e}, {ox - e, y + h + e}, {ox + t + e, y + h + e}, {ox + w + t + e, y + h / 2}, {ox + t + e, y - e}}, kInk, kInk, y, y + h, inflOpacity);
    else
      Poly(cv, {{ox, y}, {ox + w, y + h / 2}, {ox, y + h}, {ox + t, y + h}, {ox + w + t, y + h / 2}, {ox + t, y}}, kOrangeHi, kOrangeLo, y, y + h, i == 0 ? 1.0f : 0.7f);
  }
}

// A bold seven-segment style "2" (top, upper right, middle, lower left, bottom bars) in a W x H box at (x, y), stroke t, sheared right by `slant` (x per y).
// infl grows each bar (outline/shadow pass).
void GlyphTwo(Canvas& cv, float x, float y, float W, float H, float t, float slant, float infl, Rgb hi, Rgb lo, float opacity) {
  const float mid = H / 2, e = infl;
  const float bars[5][4] = {{0, 0, W, t}, {W - t, 0, W, mid + t / 2}, {0, mid - t / 2, W, mid + t / 2}, {0, mid - t / 2, t, H}, {0, H - t, W, H}};
  for (const auto& b : bars) {
    const auto sx = [&](float py) { return x + slant * (H - py); };
    const float x0 = b[0] - e, y0 = b[1] - e, x1 = b[2] + e, y1 = b[3] + e;
    Poly(cv, {{sx(y0) + x0, y + y0}, {sx(y0) + x1, y + y0}, {sx(y1) + x1, y + y1}, {sx(y1) + x0, y + y1}}, hi, lo, y, y + H, opacity);
  }
}

// Area-average downscale of the premultiplied logo to tw x th, composited over the canvas at (dx, dy).
struct Crop { int x0, y0, w, h; };
void LogoOver(Canvas& cv, const std::vector<std::uint8_t>& rgba, int stride, const Crop& c, int tw, int th, int dx, int dy, const Rgb* tint = nullptr, float opacity = 1.0f) {
  const int w = c.w, h = c.h;
  for (int y = 0; y < th; ++y) {
    const float sy0 = static_cast<float>(y) * h / th, sy1 = static_cast<float>(y + 1) * h / th;
    for (int x = 0; x < tw; ++x) {
      const float sx0 = static_cast<float>(x) * w / tw, sx1 = static_cast<float>(x + 1) * w / tw;
      double r = 0, g = 0, b = 0, a = 0, wsum = 0;
      for (int yy = static_cast<int>(sy0); yy < std::min(h, static_cast<int>(std::ceil(sy1))); ++yy) {
        const double wy = std::min<double>(yy + 1, sy1) - std::max<double>(yy, sy0);
        for (int xx = static_cast<int>(sx0); xx < std::min(w, static_cast<int>(std::ceil(sx1))); ++xx) {
          const double wgt = wy * (std::min<double>(xx + 1, sx1) - std::max<double>(xx, sx0));
          const std::uint8_t* p = &rgba[(static_cast<std::size_t>(yy + c.y0) * stride + (xx + c.x0)) * 4];
          const double pa = p[3] / 255.0;
          r += wgt * p[0] * pa;
          g += wgt * p[1] * pa;
          b += wgt * p[2] * pa;
          a += wgt * pa;
          wsum += wgt;
        }
      }
      if (wsum <= 0 || a <= 0) continue;
      cv.Over(dx + x, dy + y, tint ? *tint : Rgb{static_cast<float>(r / a), static_cast<float>(g / a), static_cast<float>(b / a)}, opacity * static_cast<float>(a / wsum));
    }
  }
}

// The visible part of the logo (core pixels, alpha > 110), padded a little: the extracted picture has a wide transparent margin and a soft glow.
Crop VisibleBox(const std::vector<std::uint8_t>& rgba, int w, int h) {
  int x0 = w, y0 = h, x1 = -1, y1 = -1;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
      if (rgba[(static_cast<std::size_t>(y) * w + x) * 4 + 3] > 110) x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
  if (x1 < x0) return {0, 0, w, h};
  const int px = std::max(1, w / 100), py = std::max(1, h / 100);
  x0 = std::max(0, x0 - px), y0 = std::max(0, y0 - py), x1 = std::min(w - 1, x1 + px), y1 = std::min(h - 1, y1 + py);
  return {x0, y0, x1 - x0 + 1, y1 - y0 + 1};
}

// Unsharp mask on the premultiplied colour (3x3 box blur), keeps colour <= alpha; sharpens the downscaled logo at the taskbar sizes.
void Sharpen(Canvas& cv, float amount) {
  const std::vector<float> src = cv.px;
  const int n = cv.n;
  for (int y = 0; y < n; ++y)
    for (int x = 0; x < n; ++x) {
      float* p = &cv.px[(static_cast<std::size_t>(y) * n + x) * 4];
      if (p[3] <= 0) continue;
      for (int c = 0; c < 3; ++c) {
        float sum = 0;
        for (int dy = -1; dy <= 1; ++dy)
          for (int dx = -1; dx <= 1; ++dx) {
            const int xx = std::clamp(x + dx, 0, n - 1), yy = std::clamp(y + dy, 0, n - 1);
            sum += src[(static_cast<std::size_t>(yy) * n + xx) * 4 + c];
          }
        p[c] = std::clamp(p[c] + amount * (p[c] - sum / 9.0f), 0.0f, p[3]);
      }
    }
}
}  // namespace

std::vector<ico::RgbaImage> ComposeIcon(const std::vector<std::uint8_t>& logo, int w, int h) {
  std::vector<ico::RgbaImage> out;
  if (w < 1 || h < 1 || logo.size() < static_cast<std::size_t>(w) * h * 4) return out;
  const Crop box = VisibleBox(logo, w, h);
  constexpr Rgb kWhite{0xFF, 0xFF, 0xFF}, kSteelLight{0xB4, 0xC4, 0xD6};
  for (const int n : kIconSizes) {
    Canvas cv(n);
    Tile(cv);
    const float nf = static_cast<float>(n);
    const int bw = BorderWidth(n);
    const float inner = nf - 2.0f * static_cast<float>(bw);
    if (n <= 32) {
      // Simplified glyph, no thin strokes: a big bold "2" (with one chevron from 24 px); whole-pixel geometry below 32 px.
      const bool chev = n >= 24;
      const float H = std::round(nf * (n <= 20 ? 0.68f : n == 24 ? 0.60f : 0.56f)), Wd = std::round(H * (n <= 20 ? 0.70f : 0.66f));
      const float t = std::max(2.0f, std::round(H * 0.20f));
      const float tc = std::max(2.0f, std::round(H * 0.22f)), wc = std::round(H * 0.38f), gap = std::max(1.0f, std::round(nf * 0.05f));
      const float cwid = chev ? ChevronWidth(wc, tc, 1) : 0.0f;
      const float slant = n >= 32 ? 0.06f : 0.0f;
      const float total = cwid + (chev ? gap : 0.0f) + Wd + std::round(slant * H);
      const float x0 = std::floor((nf - total) / 2.0f), y0 = std::floor((nf - H) / 2.0f), gx = x0 + cwid + (chev ? gap : 0.0f);
      if (n >= 32) {
        GlyphTwo(cv, gx, y0, Wd, H, t, slant, 1.0f, kInk, kInk, 0.85f);
        if (chev) Chevrons(cv, x0, y0, H, wc, tc, 1, 1.0f, 0.85f);
      }
      GlyphTwo(cv, gx, y0, Wd, H, t, slant, 0.0f, kWhite, kSteelLight, 1.0f);
      if (chev) Chevrons(cv, x0, y0, H, wc, tc, 1, 0.0f, 0.0f);
    } else {
      // Logo across the top (about 90 % of the width) with a soft shadow, bold emblem row below: chevron pair + big "2".
      const int tw = std::max(1, static_cast<int>(std::lround(inner - 2.0f)));
      const int th = std::max(1, static_cast<int>(std::lround(static_cast<double>(tw) * box.h / box.w)));
      const int dx = (n - tw) / 2, top = bw + std::max(1, static_cast<int>(std::lround(nf * 0.045f)));
      const int sh = std::max(1, static_cast<int>(std::lround(nf / 48.0f)));
      LogoOver(cv, logo, w, box, tw, th, dx + sh, top + sh, &kInk, 0.65f);
      LogoOver(cv, logo, w, box, tw, th, dx, top);
      const float rowTop = static_cast<float>(top + th) + nf * 0.05f, rowBot = nf - static_cast<float>(bw) - nf * 0.06f;
      float H = rowBot - rowTop;
      const float o = std::max(1.0f, nf / 40.0f), avail = inner - 2.0f * o - 2.0f;
      float wc = 0, tc = 0, Wd = 0, gap = 0;
      const auto widths = [&](float hh) {
        wc = hh * 0.30f, tc = hh * 0.17f, Wd = hh * 0.62f, gap = hh * 0.14f;
        return ChevronWidth(wc, tc, 2) + gap + Wd + 0.10f * hh;  // + the "2"'s lean
      };
      float total = widths(H);
      if (total > avail) H *= avail / total, total = widths(H);
      const float x0 = (nf - total) / 2.0f, y0 = rowTop + (rowBot - rowTop - H) / 2.0f;
      const float gx = x0 + ChevronWidth(wc, tc, 2) + gap, st = tc * 1.15f;
      GlyphTwo(cv, gx, y0, Wd, H, st, 0.10f, o, kInk, kInk, 0.85f);
      Chevrons(cv, x0, y0, H, wc, tc, 2, o, 0.85f);
      GlyphTwo(cv, gx, y0, Wd, H, st, 0.10f, 0.0f, kWhite, kSteelLight, 1.0f);
      Chevrons(cv, x0, y0, H, wc, tc, 2, 0.0f, 0.0f);
      if (n <= 48) Sharpen(cv, 0.6f);
      else if (n <= 64) Sharpen(cv, 0.35f);
    }
    ico::RgbaImage im;
    im.size = n;
    im.rgba.resize(static_cast<std::size_t>(n) * n * 4);
    for (std::size_t i = 0; i < static_cast<std::size_t>(n) * n; ++i) {
      const float* p = &cv.px[i * 4];
      const float a = p[3];
      for (int c = 0; c < 3; ++c) im.rgba[i * 4 + c] = a > 0 ? static_cast<std::uint8_t>(std::clamp(p[c] / a * 255.0f + 0.5f, 0.0f, 255.0f)) : 0;
      im.rgba[i * 4 + 3] = static_cast<std::uint8_t>(std::clamp(a * 255.0f + 0.5f, 0.0f, 255.0f));
    }
    out.push_back(std::move(im));
  }
  return out;
}

bool IconAvailable(const fs::path& outDir) { return NonEmptyFile(outDir / IconFile()); }

Outcome Extract(const fs::path& discRoot, const fs::path& outDir, launcher::Progress& pr, bool force) {
  pr.fraction = 0;
  pr.SetStatus(L"Reading the artwork of your disc...");
  std::optional<hp2::ZFileset> set;
  try {
    set.emplace(hp2::ZFileset::open(discRoot));
  } catch (const std::exception& e) {
    return {Result::NoDisc, Widen(e.what())};
  }
  std::vector<hp2::ZdirRecord> records;
  for (const hp2::Entry& e : set->entries()) records.push_back(e.record);
  const std::string logoSig = RecordSignature(records, kLogo), heroSig = RecordSignature(records, kHero);
  if (logoSig.empty() || heroSig.empty()) return {Result::MissingArt, L"The disc has no frontend artwork container."};

  const fs::path manifest = outDir / ManifestFile();
  {
    const auto m = ReadManifest(manifest);
    const auto get = [&](const char* k) { const auto it = m.find(k); return it == m.end() ? std::string() : it->second; };
    if (!force && Available(outDir) && get("tool") == "hp2-branding " + std::to_string(kToolVersion) && get("scale") == std::to_string(kScale) &&
        get("logo.records") == logoSig && get("hero.records") == heroSig) {
      pr.fraction = 1;
      return {Result::UpToDate, {}};
    }
  }
  if (pr.cancel) return {Result::Cancelled, {}};

  Decoded logo, hero;
  if (!Decode(*set, kLogo, logo)) return {Result::MissingArt, L"The title logo was not found on the disc."};
  pr.fraction = 0.2;
  if (pr.cancel) return {Result::Cancelled, {}};
  if (!Decode(*set, kHero, hero)) return {Result::MissingArt, L"The background picture was not found on the disc."};
  pr.fraction = 0.35;
  if (pr.cancel) return {Result::Cancelled, {}};

  std::error_code ec;
  fs::create_directories(outDir, ec);
  if (ec) return {Result::WriteFailed, L"The branding folder could not be created."};

  pr.SetStatus(L"Making the artwork sharper...");
  const std::vector<std::uint8_t> logoUp = hp2lanczos::Upscale(logo.rgba, logo.w, logo.h, kScale);
  pr.fraction = 0.5;
  if (pr.cancel) return {Result::Cancelled, {}};
  const std::vector<std::uint8_t> heroUp = hp2lanczos::Upscale(hero.rgba, hero.w, hero.h, kScale);
  pr.fraction = 0.75;
  if (pr.cancel) return {Result::Cancelled, {}};
  if (logoUp.empty() || heroUp.empty()) return {Result::WriteFailed, L"The artwork could not be resampled."};

  pr.SetStatus(L"Saving the artwork on this PC...");
  if (!Atomic(outDir / LogoFile(), [&](const fs::path& f) { return WritePng(f, logoUp, logo.w * kScale, logo.h * kScale); }) ||
      !Atomic(outDir / HeroFile(), [&](const fs::path& f) { return WritePng(f, heroUp, hero.w * kScale, hero.h * kScale); }))
    return {Result::WriteFailed, L"The artwork could not be saved."};
  pr.fraction = 0.9;
  if (!ico::Write(outDir / IconFile(), ComposeIcon(logoUp, logo.w * kScale, logo.h * kScale), EncodePngMemory))
    return {Result::WriteFailed, L"The program icon could not be saved."};
  pr.fraction = 0.95;

  std::ostringstream o;
  o << "# Artwork read from the player's own disc, kept only on this PC. Never commit or distribute.\n"
    << "tool=hp2-branding " << kToolVersion << "\nscale=" << kScale << "\n"
    << "logo.source=" << logo.path << ":" << logo.texture << "\nlogo.records=" << logoSig << "\nlogo.src_fnv64=" << Hex64(logo.fnv)
    << "\nlogo.size=" << logo.w * kScale << "x" << logo.h * kScale << "\nicon=" << "hp2.ico\n"
    << "hero.source=" << hero.path << ":" << hero.texture << "\nhero.records=" << heroSig << "\nhero.src_fnv64=" << Hex64(hero.fnv)
    << "\nhero.size=" << hero.w * kScale << "x" << hero.h * kScale << "\n";
  const std::string text = o.str();
  if (!Atomic(manifest, [&](const fs::path& f) {
        std::ofstream out(f, std::ios::binary);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        return static_cast<bool>(out);
      }))
    return {Result::WriteFailed, L"The artwork manifest could not be saved."};
  pr.fraction = 1;
  return {Result::Done, {}};
}

}  // namespace branding
