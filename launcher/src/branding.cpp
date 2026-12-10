#include "branding.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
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
  pr.fraction = 0.95;

  std::ostringstream o;
  o << "# Artwork read from the player's own disc, kept only on this PC. Never commit or distribute.\n"
    << "tool=hp2-branding " << kToolVersion << "\nscale=" << kScale << "\n"
    << "logo.source=" << logo.path << ":" << logo.texture << "\nlogo.records=" << logoSig << "\nlogo.src_fnv64=" << Hex64(logo.fnv)
    << "\nlogo.size=" << logo.w * kScale << "x" << logo.h * kScale << "\n"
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
