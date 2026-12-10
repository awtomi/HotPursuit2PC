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

// Rounded square (corner radius 5/32 of the size, the launcher icon's tile), diagonal steel -> ink gradient.
void Tile(Canvas& cv) {
  const float n = static_cast<float>(cv.n), r = n * 5.0f / 32.0f;
  for (int y = 0; y < cv.n; ++y)
    for (int x = 0; x < cv.n; ++x) {
      int in = 0;
      for (int sy = 0; sy < kSs; ++sy)
        for (int sx = 0; sx < kSs; ++sx) {
          const float fx = x + (sx + 0.5f) / kSs, fy = y + (sy + 0.5f) / kSs;
          const float dx = std::max(std::abs(fx - n / 2) - (n / 2 - r), 0.0f), dy = std::max(std::abs(fy - n / 2) - (n / 2 - r), 0.0f);
          if (dx * dx + dy * dy <= r * r) ++in;
        }
      if (!in) continue;
      const float t = (static_cast<float>(x) + y + 1.0f) / (2.0f * n);
      const Rgb c{kSteelHi.r + (kInk.r - kSteelHi.r) * t, kSteelHi.g + (kInk.g - kSteelHi.g) * t, kSteelHi.b + (kInk.b - kSteelHi.b) * t};
      cv.Over(x, y, c, static_cast<float>(in) / (kSs * kSs));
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

// The launcher's drawn emblem: two chevrons (the main window's Chevrons(): 6.5, 7, h 18 on the 32 unit tile), the second one fainter.
void Chevrons(Canvas& cv, Rgb accent) {
  const float s = static_cast<float>(cv.n) / 32.0f, h = 18.0f * s;
  const float w = h * 0.42f, t = h * 0.22f, x = 6.5f * s, y = 7.0f * s;
  for (int i = 0; i < 2; ++i) {
    const float ox = x + static_cast<float>(i) * (w + t * 0.35f);
    Poly(cv, {{ox, y}, {ox + w, y + h / 2}, {ox, y + h}, {ox + t, y + h}, {ox + w + t, y + h / 2}, {ox + t, y}}, accent, accent, y, y + h, i == 0 ? 1.0f : 0.65f);
  }
}

// Area-average downscale of the premultiplied logo to tw x th, composited over the canvas at (dx, dy).
struct Crop { int x0, y0, w, h; };
void LogoOver(Canvas& cv, const std::vector<std::uint8_t>& rgba, int stride, const Crop& c, int tw, int th, int dx, int dy) {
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
      cv.Over(dx + x, dy + y, Rgb{static_cast<float>(r / a), static_cast<float>(g / a), static_cast<float>(b / a)}, static_cast<float>(a / wsum));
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

// The logo's accent: the colour of its clearly coloured pixels (saturation weighted); orange when it has none. Brightened to read on the tile.
Rgb Accent(const std::vector<std::uint8_t>& rgba, int w, int h) {
  double r = 0, g = 0, b = 0, wt = 0, opaque = 0;
  const std::size_t step = std::max<std::size_t>(1, static_cast<std::size_t>(w) * h / 40000);
  for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; i += step) {
    const std::uint8_t* p = &rgba[i * 4];
    if (p[3] < 200) continue;
    opaque += 1;
    const int mx = std::max({p[0], p[1], p[2]}), mn = std::min({p[0], p[1], p[2]});
    const double sat = mx ? static_cast<double>(mx - mn) / mx : 0.0;
    if (sat < 0.45 || mx < 90) continue;
    const double k = sat * sat;
    r += p[0] * k, g += p[1] * k, b += p[2] * k, wt += k;
  }
  if (opaque < 1 || wt < opaque * 0.02) return kOrange;
  Rgb c{static_cast<float>(r / wt), static_cast<float>(g / wt), static_cast<float>(b / wt)};
  const float mx = std::max({c.r, c.g, c.b});
  const float up = mx > 1 ? 230.0f / mx : 1.0f;
  return Rgb{std::min(255.0f, c.r * up), std::min(255.0f, c.g * up), std::min(255.0f, c.b * up)};
}
}  // namespace

std::vector<ico::RgbaImage> ComposeIcon(const std::vector<std::uint8_t>& logo, int w, int h) {
  std::vector<ico::RgbaImage> out;
  if (w < 1 || h < 1 || logo.size() < static_cast<std::size_t>(w) * h * 4) return out;
  const Rgb accent = Accent(logo, w, h);
  const Crop box = VisibleBox(logo, w, h);
  for (const int n : kIconSizes) {
    Canvas cv(n);
    Tile(cv);
    if (n <= 24) {
      Chevrons(cv, accent);
    } else {
      const float nf = static_cast<float>(n);
      const int tw = std::max(1, static_cast<int>(std::lround(nf * 0.84f)));  // 8 % margin each side
      const int th = std::max(1, static_cast<int>(std::lround(static_cast<double>(tw) * box.h / box.w)));
      const int accentH = std::max(2, static_cast<int>(std::lround(nf * 0.07f)));
      const int gap = std::max(1, static_cast<int>(std::lround(nf * 0.06f)));
      const int total = th + gap + accentH;
      const int top = std::max(0, (n - total) / 2);
      LogoOver(cv, logo, w, box, tw, th, (n - tw) / 2, top);
      // The amber line: a parallelogram leaning like the chevrons, brighter on top.
      const float y0 = static_cast<float>(top + th + gap), y1 = y0 + static_cast<float>(accentH), lean = static_cast<float>(accentH) * 0.8f;
      const float x0 = (nf - static_cast<float>(tw)) / 2, x1 = x0 + static_cast<float>(tw);
      Poly(cv, {{x0 + lean, y0}, {x1, y0}, {x1 - lean, y1}, {x0, y1}}, kOrangeHi, kOrangeLo, y0, y1, 1.0f);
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
