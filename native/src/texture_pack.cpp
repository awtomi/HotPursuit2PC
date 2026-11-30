// Texture packs (ADR 0018). See texture_pack.h.
#include "texture_pack.h"

#include "gs_scale.h"
#include "hw_budget.h"
#include "hwinfo.h"
#include "tex_cache.h"

#include <windows.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace texpack {
namespace {

using u32 = std::uint32_t;
using u64 = std::uint64_t;

// ---- settings and state ------------------------------------------------------------------------------------------------
struct Entry {
  std::wstring path;
  u64 stamp = 0;  // of the file (texcache::Stamp): the prepared cache's entry is used only when it was made from this file
  enum State { Known, Queued, Loaded, Taken, Failed } state = Known;
  u32 w = 0, h = 0;  // the texture it is meant for (set when first asked for)
  std::unique_ptr<Image> image;
};

std::once_flag g_initOnce;
bool g_dump = false, g_sync = false, g_active = false;
std::wstring g_dumpDir;
std::mutex g_mutex;  // g_entries, g_dumped, the queue
std::unordered_map<u64, Entry> g_entries;  // replacements found in the folder
std::unordered_set<u64> g_dumped;
std::unordered_map<u64, u64> g_firstUse;  // dump mode: hash -> the refresh it was first used in (not written yet)
std::deque<std::function<void()>> g_queue;
std::condition_variable g_wake;
std::thread g_worker;
std::atomic<bool> g_suspended{false};
int g_drawScaleAtLoad = 0;  // the internal resolution factor ([graphics] resolution): finer replacements are never seen
bool g_mipSkipAuto = true;  // [textures] mip_skip_auto=0 / HP2_TEX_MIPSKIP_AUTO=0: only the player's mip_skip
unsigned g_mipSkip = 0;  // [textures] mip_skip in hp2native.ini / HP2_TEX_MIPSKIP: levels dropped from every replacement when it is loaded
// Levels dropped from a replacement of `scale` times the texture: the player's mip_skip, plus what the internal resolution
// can never show (hw::AutoMipSkip).
unsigned MipSkipFor(std::uint32_t scale) { return g_mipSkipAuto ? hw::AutoMipSkip(g_mipSkip, scale, g_drawScaleAtLoad) : hw::EffectiveMipSkip(g_mipSkip, scale); }
constexpr std::size_t kMaxDumps = 50000;  // (a safety net: textures that change every frame would fill the disk)

struct Counters {
  u64 hashed = 0, hashBytes = 0, hashNs = 0, frameNs = 0, maxFrameNs = 0, frames = 0;
  u64 dumped = 0, replaced = 0, rejected = 0, loadNs = 0;
  u64 fromCache = 0, cacheMiss = 0;  // loads from the prepared cache; cache entries that sent the load to the PNG
} g_count;
texcache::Reader g_cache;  // the prepared cache (ADR 0024); empty when there is none, it is off, or it is damaged
std::mutex g_countMutex;  // (the worker counts loads and dumps)
std::string g_notes;      // set-up and rejected files, for the next StatsText (g_countMutex)

void Note(const std::wstring& text) {
  const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
  std::string utf8(static_cast<std::size_t>(std::max(n, 0)), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(), n, nullptr, nullptr);
  std::lock_guard<std::mutex> lock(g_countMutex);
  if (g_notes.size() < 4000) g_notes += "texture pack: " + utf8 + "\n";
}

std::wstring ExeFolder() {
  wchar_t path[MAX_PATH] = {};
  const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
  std::wstring p(path, n);
  const auto slash = p.find_last_of(L"\\/");
  return slash == std::wstring::npos ? std::wstring() : p.substr(0, slash + 1);
}

void Worker() {
  hw::NameThread(L"texpack");
  const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  for (;;) {
    std::function<void()> job;
    {
      std::unique_lock<std::mutex> lock(g_mutex);
      g_wake.wait(lock, [] { return !g_queue.empty(); });
      job = std::move(g_queue.front());
      g_queue.pop_front();
    }
    if (!job) break;
    job();
  }
  if (SUCCEEDED(co)) CoUninitialize();
}

// The prepared cache next to the pack (HP2_TEX_CACHE=0: not used). Entries made from other files than the ones found now
// are simply not used (their PNGs load as before).
void OpenCache(const std::filesystem::path& root) {
  const char* use = std::getenv("HP2_TEX_CACHE");
  if (use && *use == '0') return Note(L"prepared textures off (HP2_TEX_CACHE=0)");
  const std::filesystem::path file = texcache::CachePath(root);
  std::error_code ec;
  if (!std::filesystem::exists(file, ec)) return Note(L"no prepared textures (" + file.wstring() + L"): the PNGs are decoded while playing");
  if (!g_cache.Open(file)) return Note(file.wstring() + L" is damaged or from another version: the PNGs are decoded while playing");
  std::size_t current = 0;
  for (const auto& kv : g_entries)
    if (const texcache::IndexEntry* c = g_cache.Find(kv.first); c && c->stamp == kv.second.stamp && !(c->flags & texcache::kNoData)) ++current;
  Note(L"prepared textures: " + std::to_wstring(current) + L" of " + std::to_wstring(g_entries.size()) + L" replacement(s) from " + file.wstring());
}

void Init() {
  const char* dir = std::getenv("HP2_TEX_DIR");
  std::filesystem::path root = dir ? std::filesystem::path(dir) : std::filesystem::path(ExeFolder()) / L"textures";
  const char* dump = std::getenv("HP2_TEX_DUMP");
  g_dump = dump && *dump && *dump != '0';
  // The launcher's "Collect textures while playing": [textures] collect=1 in hp2native.ini (HP2_TEX_DUMP=0 still turns it off).
  if (!dump && GetPrivateProfileIntW(L"textures", L"collect", 0, (ExeFolder() + L"hp2native.ini").c_str()) != 0) g_dump = true;
  g_sync = std::getenv("HP2_TEX_SYNC") != nullptr;
  // The launcher's performance presets: [textures] replace=0 turns the pack off, mip_skip=n drops n levels of every replacement.
  const std::wstring ini = ExeFolder() + L"hp2native.ini";
  g_mipSkip = static_cast<unsigned>(std::clamp<int>(static_cast<int>(GetPrivateProfileIntW(L"textures", L"mip_skip", 0, ini.c_str())), 0, 3));
  if (const char* e = std::getenv("HP2_TEX_MIPSKIP")) g_mipSkip = static_cast<unsigned>(std::clamp(std::atoi(e), 0, 3));
  g_mipSkipAuto = GetPrivateProfileIntW(L"textures", L"mip_skip_auto", 1, ini.c_str()) != 0;
  if (const char* e = std::getenv("HP2_TEX_MIPSKIP_AUTO")) g_mipSkipAuto = std::atoi(e) != 0;
  {
    int res = static_cast<int>(GetPrivateProfileIntW(L"graphics", L"resolution", 3, ini.c_str()));
    if (const char* e = std::getenv("HP2_RES")) res = std::atoi(e);
    g_drawScaleAtLoad = gpuscale::kScales[std::clamp<int>(res, 0, static_cast<int>(std::size(gpuscale::kScales)) - 1)];
  }
  bool replace = GetPrivateProfileIntW(L"textures", L"replace", 1, ini.c_str()) != 0;
  const char* off = std::getenv("HP2_TEX_REPLACE");  // 0: no replacements (comparisons); 1: on whatever the ini says
  if (off && *off) replace = *off != '0';
  std::error_code ec;
  if (replace) {
    for (texcache::Source& s : texcache::ScanReplace(root / L"replace")) {  // (the same choice of file per hash as the cache's builder)
      Entry& e = g_entries[s.hash];
      e.path = std::move(s.path);
      e.stamp = s.stamp;
    }
    OpenCache(root);
  }
  if (g_dump) {
    g_dumpDir = (root / L"dump").wstring();
    std::filesystem::create_directories(g_dumpDir, ec);
    for (const auto& f : std::filesystem::directory_iterator(g_dumpDir, ec)) {  // (written by an earlier run)
      u64 hash = 0;
      if (ParseName(f.path().filename().wstring(), hash)) g_dumped.insert(hash);
    }
  }
  g_active = g_dump || !g_entries.empty();
  if (g_active) {
    g_worker = std::thread(Worker);
    g_worker.detach();  // (it lives as long as the process; pending dumps of the last moments may be lost)
  }
  Note(std::to_wstring(g_entries.size()) + L" replacement(s) in " + (root / L"replace").wstring() + L", dump " +
       (g_dump ? L"on (" + g_dumpDir + L")" : std::wstring(L"off")));
}

void Queue(std::function<void()> job) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_queue.push_back(std::move(job));
  }
  g_wake.notify_one();
}

// Decodes a replacement file into a GPU image for a texture of w x h (worker thread, or the GS thread with HP2_TEX_SYNC).
// From the prepared cache instead when it holds this file (ADR 0024).
std::unique_ptr<Image> Load(u64 hash, u64 stamp, const std::wstring& path, u32 w, u32 h, const u32* original) {
  if (const texcache::IndexEntry* c = g_cache.Find(hash); c && c->stamp == stamp) {
    std::unique_ptr<Image> img;
    std::wstring why;
    const texcache::Use use = texcache::Load(g_cache, *c, w, h, original, MipSkipFor(c->scale), img, why);
    if (!why.empty()) Note(path + L": " + why);
    std::lock_guard<std::mutex> lock(g_countMutex);
    if (use == texcache::Use::Image) {
      ++g_count.fromCache;
      return img;
    }
    if (use == texcache::Use::Rejected) return nullptr;
    ++g_count.cacheMiss;
  }
  u32 iw = 0, ih = 0;
  std::vector<u32> bgra;
  if (!ReadPng(path, iw, ih, bgra)) {
    Note(path + L" could not be read as an image");
    return nullptr;
  }
  const u32 scale = ReplacementScale(iw, ih, w, h);
  if (!scale) {
    Note(path + L" is " + std::to_wstring(iw) + L"x" + std::to_wstring(ih) + L", not the texture's " + std::to_wstring(w) + L"x" +
         std::to_wstring(h) + L" times 1, 2, 4, 8 or 16");
    return nullptr;
  }
  auto img = std::make_unique<Image>();
  img->w = iw;
  img->h = ih;
  img->scale = scale;
  img->texels.resize(bgra.size());
  for (std::size_t i = 0; i < bgra.size(); ++i) {  // BGRA (file alpha) -> RGBA (GS alpha)
    const u32 v = bgra[i];
    img->texels[i] = ((v >> 16) & 0xFF) | (v & 0xFF00) | ((v & 0xFF) << 16) | (AlphaFromFile(v >> 24) << 24);
  }
  if (original) {  // (checked against the texture it replaces: see CheckReplacement)
    const ReplacementCheck c = CheckReplacement(*img, original);
    if (c.alphaDiff > kAlphaDiffLimit) {
      Note(path + L" not used: its alpha differs from the texture's by " + std::to_wstring(static_cast<int>(c.alphaDiff + 0.5)) + L"/128 on average");
      return nullptr;
    }
    if (RestoreHiddenColour(*img, original))
      Note(path + L": colour under the transparent texels restored from the texture (it differed by " +
           std::to_wstring(static_cast<int>(c.hiddenColourDiff + 0.5)) + L" on " + std::to_wstring(static_cast<int>(c.hiddenShare * 100 + 0.5)) + L"% of it)");
    if (SeamlessWrap(*img, original)) Note(path + L": edges made to tile again (the upscaled copy did not wrap like the texture)");
  }
  BuildMips(*img);
  DropTopLevels(*img, MipSkipFor(scale));
  return img;
}

std::wstring Hex(u64 v) {
  wchar_t s[17];
  swprintf(s, 17, L"%016llX", static_cast<unsigned long long>(v));
  return s;
}

struct WicSession {  // COM for the calling thread (WIC is free-threaded) and the factory
  HRESULT co;
  IWICImagingFactory* factory = nullptr;
  WicSession() : co(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
  }
  ~WicSession() {
    if (factory) factory->Release();
    if (SUCCEEDED(co)) CoUninitialize();
  }
};

}  // namespace

// ---- hashing -----------------------------------------------------------------------------------------------------------
// Four independent 64-bit lanes over the texels taken two at a time (multiply, rotate), the size in the seed, then a
// splitmix64 finish. About 1 byte per cycle per lane on one core. Never change it: pack files are named by it.
std::uint64_t Hash(const std::uint32_t* rgba, std::uint32_t w, std::uint32_t h) {
  const std::size_t n = static_cast<std::size_t>(w) * h;
  u64 lane[4] = {0x9E3779B97F4A7C15ull ^ w, 0xC2B2AE3D27D4EB4Full ^ h, 0x165667B19E3779F9ull, 0x27D4EB2F165667C5ull ^ n};
  constexpr u64 kMul = 0x9FB21C651E98DF25ull;
  std::size_t i = 0;
  for (; i + 8 <= n; i += 8)
    for (int l = 0; l < 4; ++l) {
      u64 v;
      std::memcpy(&v, rgba + i + l * 2, 8);
      lane[l] = _rotl64((lane[l] ^ v) * kMul, 29);
    }
  for (int l = 0; i < n; ++i, l = (l + 1) & 3) lane[l] = _rotl64((lane[l] ^ rgba[i]) * kMul, 29);
  u64 x = lane[0] ^ _rotl64(lane[1], 17) ^ _rotl64(lane[2], 34) ^ _rotl64(lane[3], 51);
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  return x ^ (x >> 31);
}

bool Active() {
  std::call_once(g_initOnce, Init);
  return g_active;
}

std::uint64_t HashCounted(const std::uint32_t* rgba, std::uint32_t w, std::uint32_t h) {
  const auto t0 = std::chrono::steady_clock::now();
  const u64 hash = Hash(rgba, w, h);
  const u64 ns = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
  std::lock_guard<std::mutex> lock(g_countMutex);
  ++g_count.hashed;
  g_count.hashBytes += static_cast<u64>(w) * h * 4;
  g_count.hashNs += ns;
  g_count.frameNs += ns;
  return hash;
}

void FrameEnd() {
  if (!g_active) return;
  std::lock_guard<std::mutex> lock(g_countMutex);
  g_count.maxFrameNs = std::max(g_count.maxFrameNs, g_count.frameNs);
  g_count.frameNs = 0;
  ++g_count.frames;
}

bool Dumping() {
  std::call_once(g_initOnce, Init);
  return g_dump;
}

bool Dump(std::uint64_t hash, const std::shared_ptr<const std::uint32_t[]>& rgba, std::uint32_t w, std::uint32_t h, std::uint64_t refresh) {
  if (!g_dump) return true;
  if (g_suspended) return false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_dumped.count(hash) || g_dumped.size() >= kMaxDumps) return true;
    auto [first, fresh] = g_firstUse.try_emplace(hash, refresh);
    if (fresh && g_firstUse.size() > 4 * kMaxDumps) {  // (video frames pile up here: forget the old ones)
      for (auto it = g_firstUse.begin(); it != g_firstUse.end();) it = refresh - it->second > 600 ? g_firstUse.erase(it) : std::next(it);
      first = g_firstUse.try_emplace(hash, refresh).first;
    }
    if (refresh - first->second > 10 * kDumpAfter) first->second = refresh;  // (back after a pause: count again)
    if (refresh - first->second < kDumpAfter) return false;
    g_firstUse.erase(first);
    g_dumped.insert(hash);
  }
  const std::wstring path = g_dumpDir + L"\\" + DumpName(hash, w, h);
  Queue([path, rgba, w, h] {
    std::vector<u32> bgra(static_cast<std::size_t>(w) * h);
    for (std::size_t i = 0; i < bgra.size(); ++i) {  // RGBA (GS alpha) -> BGRA (file alpha)
      const u32 v = rgba[i];
      bgra[i] = ((v >> 16) & 0xFF) | (v & 0xFF00) | ((v & 0xFF) << 16) | (static_cast<u32>(AlphaToFile(v >> 24)) << 24);
    }
    if (WritePng(path, w, h, bgra)) {
      std::lock_guard<std::mutex> lock(g_countMutex);
      ++g_count.dumped;
    }
  });
  return true;
}

bool Has(std::uint64_t hash) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_entries.count(hash) != 0;
}

Found Find(std::uint64_t hash, std::uint32_t w, std::uint32_t h, const std::shared_ptr<const std::uint32_t[]>& original,
           std::unique_ptr<Image>& out) {
  std::wstring path;
  u64 stamp = 0;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_entries.find(hash);
    if (it == g_entries.end()) return Found::None;
    Entry& e = it->second;
    switch (e.state) {
      case Entry::Loaded:
        out = std::move(e.image);
        e.state = Entry::Taken;
        {
          std::lock_guard<std::mutex> countLock(g_countMutex);
          ++g_count.replaced;
        }
        return Found::Ready;
      case Entry::Queued: return Found::Pending;
      case Entry::Taken:  // (the caller keeps what it took; asked again only after dropping it)
      case Entry::Known:
        e.state = Entry::Queued;
        e.w = w;
        e.h = h;
        path = e.path;
        stamp = e.stamp;
        break;
      default: return Found::None;
    }
  }
  const auto load = [hash, stamp, path, w, h, original] {
    const auto t0 = std::chrono::steady_clock::now();
    std::unique_ptr<Image> img = Load(hash, stamp, path, w, h, original.get());
    const u64 ns = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    std::lock_guard<std::mutex> lock(g_mutex);
    Entry& e = g_entries[hash];
    e.state = img ? Entry::Loaded : Entry::Failed;
    e.image = std::move(img);
    std::lock_guard<std::mutex> countLock(g_countMutex);
    g_count.loadNs += ns;
    if (e.state == Entry::Failed) ++g_count.rejected;
  };
  if (!g_sync) {
    Queue(load);
    return Found::Pending;
  }
  load();
  return Find(hash, w, h, original, out);
}

void SetSuspended(bool suspended) { g_suspended = suspended; }
bool Suspended() { return g_suspended; }

std::string StatsText() {
  if (!g_active) return {};
  Counters c;
  std::string notes;
  {
    std::lock_guard<std::mutex> lock(g_countMutex);
    c = g_count;
    g_count = Counters{};
    notes.swap(g_notes);
  }
  char line[400];
  std::snprintf(line, sizeof line,
                "texture pack: %llu hashed (%.1f MB, %.2f ms; %.3f ms per refresh, at most %.2f ms in one), %llu dumped, %llu replaced, "
                "%llu rejected, loading %.1f ms (%llu prepared, %llu prepared sent to the PNG)",
                static_cast<unsigned long long>(c.hashed), static_cast<double>(c.hashBytes) / 1048576.0, static_cast<double>(c.hashNs) / 1e6,
                c.frames ? static_cast<double>(c.hashNs) / 1e6 / static_cast<double>(c.frames) : 0.0, static_cast<double>(c.maxFrameNs) / 1e6,
                static_cast<unsigned long long>(c.dumped), static_cast<unsigned long long>(c.replaced), static_cast<unsigned long long>(c.rejected),
                static_cast<double>(c.loadNs) / 1e6, static_cast<unsigned long long>(c.fromCache), static_cast<unsigned long long>(c.cacheMiss));
  return notes + line;
}

// ---- pure helpers ------------------------------------------------------------------------------------------------------
bool ParseName(const std::wstring& fileName, std::uint64_t& hash) {
  if (fileName.size() < 16) return false;
  u64 v = 0;
  for (int i = 0; i < 16; ++i) {
    const wchar_t c = fileName[static_cast<std::size_t>(i)];
    const int d = c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : c >= L'A' && c <= L'F' ? c - L'A' + 10 : -1;
    if (d < 0) return false;
    v = (v << 4) | static_cast<u64>(d);
  }
  if (fileName.size() > 16 && iswxdigit(fileName[16])) return false;  // (longer hexadecimal runs are something else)
  hash = v;
  return true;
}

std::wstring DumpName(std::uint64_t hash, std::uint32_t w, std::uint32_t h) {
  return Hex(hash) + L"-" + std::to_wstring(w) + L"x" + std::to_wstring(h) + L".png";
}

std::uint32_t ReplacementScale(std::uint32_t iw, std::uint32_t ih, std::uint32_t w, std::uint32_t h) {
  if (!w || !h || iw % w || ih % h) return 0;
  const u32 k = iw / w;
  if (k != ih / h) return 0;
  return k == 1 || k == 2 || k == 4 || k == 8 || k == 16 ? k : 0;
}

void BuildMips(Image& img) {
  img.levels = 1;
  std::size_t at = 0;  // the level being reduced
  u32 lw = img.w, lh = img.h;
  img.texels.resize(static_cast<std::size_t>(lw) * lh);
  for (u32 k = img.scale; k > 1; k >>= 1) {
    const u32 nw = std::max(1u, lw / 2), nh = std::max(1u, lh / 2);
    const std::size_t next = img.texels.size();
    img.texels.resize(next + static_cast<std::size_t>(nw) * nh);
    for (u32 y = 0; y < nh; ++y)
      for (u32 x = 0; x < nw; ++x) {
        const u32 x0 = std::min(2 * x, lw - 1), x1 = std::min(2 * x + 1, lw - 1), y0 = std::min(2 * y, lh - 1), y1 = std::min(2 * y + 1, lh - 1);
        const u32 t[4] = {img.texels[at + static_cast<std::size_t>(y0) * lw + x0], img.texels[at + static_cast<std::size_t>(y0) * lw + x1],
                          img.texels[at + static_cast<std::size_t>(y1) * lw + x0], img.texels[at + static_cast<std::size_t>(y1) * lw + x1]};
        u32 v = 0;
        for (int c = 0; c < 4; ++c) {
          const u32 s = ((t[0] >> (c * 8)) & 0xFF) + ((t[1] >> (c * 8)) & 0xFF) + ((t[2] >> (c * 8)) & 0xFF) + ((t[3] >> (c * 8)) & 0xFF);
          v |= ((s + 2) / 4) << (c * 8);
        }
        img.texels[next + static_cast<std::size_t>(y) * nw + x] = v;
      }
    at = next;
    lw = nw;
    lh = nh;
    ++img.levels;
  }
}

ReplacementCheck CheckReplacement(const Image& img, const std::uint32_t* original) {
  ReplacementCheck r;
  const u32 k = std::max(1u, img.scale), w = img.w / k, h = img.h / k;
  if (!original || w == 0 || h == 0 || img.texels.size() < static_cast<std::size_t>(img.w) * img.h) return r;
  double alpha = 0, hidden = 0, colour = 0;
  for (u32 y = 0; y < h; ++y)
    for (u32 x = 0; x < w; ++x) {
      u32 sum[4] = {};
      for (u32 j = 0; j < k; ++j)
        for (u32 i = 0; i < k; ++i) {
          const u32 v = img.texels[static_cast<std::size_t>(y * k + j) * img.w + x * k + i];
          for (int c = 0; c < 4; ++c) sum[c] += (v >> (c * 8)) & 0xFF;
        }
      const double n = static_cast<double>(k) * k;
      const u32 o = original[static_cast<std::size_t>(y) * w + x];
      alpha += std::fabs(sum[3] / n - static_cast<double>(std::min(o >> 24, 128u)));  // (files hold at most 128)
      if ((o >> 24) != 0) continue;
      ++hidden;
      double d = 0;
      for (int c = 0; c < 3; ++c) d = std::max(d, std::fabs(sum[c] / n - static_cast<double>((o >> (c * 8)) & 0xFF)));
      colour += d;
    }
  const double texels = static_cast<double>(w) * h;
  r.alphaDiff = alpha / texels;
  r.hiddenShare = hidden / texels;
  r.hiddenColourDiff = hidden > 0 ? colour / hidden : 0;
  return r;
}

bool RestoreHiddenColour(Image& img, const std::uint32_t* original) {
  const ReplacementCheck c = CheckReplacement(img, original);
  if (c.hiddenShare < kHiddenShareMin || c.hiddenColourDiff <= kHiddenColourLimit) return false;
  const u32 k = std::max(1u, img.scale), w = img.w / k, h = img.h / k;
  const auto at = [&](int x, int y) { return original[static_cast<std::size_t>(std::clamp(y, 0, static_cast<int>(h) - 1)) * w + std::clamp(x, 0, static_cast<int>(w) - 1)]; };
  for (u32 y = 0; y < img.h; ++y)
    for (u32 x = 0; x < img.w; ++x) {
      u32& t = img.texels[static_cast<std::size_t>(y) * img.w + x];
      if ((t >> 24) != 0) continue;
      // (the fine texel's centre on the original's grid: bilinear between the four texel centres around it, edges clamped)
      const double fx = (x + 0.5) / k - 0.5, fy = (y + 0.5) / k - 0.5;
      const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
      const double ax = fx - x0, ay = fy - y0;
      const u32 p[4] = {at(x0, y0), at(x0 + 1, y0), at(x0, y0 + 1), at(x0 + 1, y0 + 1)};
      u32 v = 0;
      for (int ch = 0; ch < 3; ++ch) {
        const auto ch8 = [&](u32 q) { return static_cast<double>((q >> (ch * 8)) & 0xFF); };
        const double top = ch8(p[0]) + (ch8(p[1]) - ch8(p[0])) * ax, bottom = ch8(p[2]) + (ch8(p[3]) - ch8(p[2])) * ax;
        v |= static_cast<u32>(std::clamp(top + (bottom - top) * ay + 0.5, 0.0, 255.0)) << (ch * 8);
      }
      t = v;  // (alpha 0 kept)
    }
  return true;
}

namespace {
// Mean RGB-sum step across the wrap (first vs last texel of each line) and inside (first two / last two), along one axis.
void WrapStats(const u32* p, u32 w, u32 h, bool xAxis, double& wrap, double& inner) {
  const u32 n = xAxis ? w : h, lines = xAxis ? h : w;
  wrap = inner = 0;
  if (n < 4 || !lines) return;
  const auto at = [&](u32 line, u32 i) { return p[xAxis ? static_cast<std::size_t>(line) * w + i : static_cast<std::size_t>(i) * w + line]; };
  const auto diff = [](u32 a, u32 b) {
    double d = 0;
    for (int c = 0; c < 3; ++c) d += std::fabs(static_cast<double>((a >> (c * 8)) & 0xFF) - static_cast<double>((b >> (c * 8)) & 0xFF));
    return d;
  };
  for (u32 j = 0; j < lines; ++j) {
    wrap += diff(at(j, 0), at(j, n - 1));
    inner += (diff(at(j, 0), at(j, 1)) + diff(at(j, n - 2), at(j, n - 1))) * 0.5;
  }
  wrap /= lines;
  inner /= lines;
}

bool AxisBroken(const Image& img, const u32* original, bool xAxis) {
  const u32 k = std::max(1u, img.scale), w = img.w / k, h = img.h / k;
  if ((xAxis ? img.w : img.h) < 8 || w < 4 || h < 4) return false;
  double w0, i0, wh, ih;
  WrapStats(original, w, h, xAxis, w0, i0);
  WrapStats(img.texels.data(), img.w, img.h, xAxis, wh, ih);
  return w0 <= 1.5 * i0 + 4.0 && wh > 2.0 * ih + 4.0;
}
}  // namespace

bool WrapBroken(const Image& img, const std::uint32_t* original) {
  return AxisBroken(img, original, true) || AxisBroken(img, original, false);
}

bool SeamlessWrap(Image& img, const std::uint32_t* original) {
  bool changed = false;
  const bool fix[2] = {AxisBroken(img, original, true), AxisBroken(img, original, false)};
  for (int axis = 0; axis < 2; ++axis) {
    if (!fix[axis]) continue;
    const bool xAxis = axis == 0;
    const u32 n = xAxis ? img.w : img.h, lines = xAxis ? img.h : img.w;
    const u32 k = std::max(1u, std::min(2 * std::max(1u, img.scale), n / 8));
    for (u32 j = 0; j < lines; ++j) {
      const auto ref = [&](u32 i) -> u32& { return img.texels[xAxis ? static_cast<std::size_t>(j) * img.w + i : static_cast<std::size_t>(i) * img.w + j]; };
      const u32 e0 = ref(0), eN = ref(n - 1);
      const bool keepAlpha = (e0 >> 24) == (eN >> 24);
      for (u32 i = 0; i < k; ++i) {
        const double f = 1.0 - static_cast<double>(i) / k;
        u32& a = ref(i);
        u32& b = ref(n - 1 - i);
        u32 va = a, vb = b;
        for (int c = 0; c < 4; ++c) {
          if (c == 3 && keepAlpha) continue;
          const int sh = c * 8;
          const double h0 = (e0 >> sh) & 0xFF, hN = (eN >> sh) & 0xFF, m = (h0 + hN) * 0.5;
          const double hi = c == 3 ? 128.0 : 255.0;
          const double na = std::clamp(static_cast<double>((a >> sh) & 0xFF) + (m - h0) * f + 0.5, 0.0, hi);
          const double nb = std::clamp(static_cast<double>((b >> sh) & 0xFF) + (m - hN) * f + 0.5, 0.0, hi);
          va = (va & ~(0xFFu << sh)) | (static_cast<u32>(na) << sh);
          vb = (vb & ~(0xFFu << sh)) | (static_cast<u32>(nb) << sh);
        }
        a = va;
        b = vb;
      }
    }
    changed = true;
  }
  return changed;
}

void DropTopLevels(Image& img, std::uint32_t n) {
  n = std::min(n, img.levels - 1);  // (the last level, the texture's own size, stays)
  if (!n) return;
  std::size_t cut = 0;
  for (u32 k = 0; k < n; ++k) cut += static_cast<std::size_t>(std::max(1u, img.w >> k)) * std::max(1u, img.h >> k);
  img.texels.erase(img.texels.begin(), img.texels.begin() + static_cast<std::ptrdiff_t>(cut));
  img.texels.shrink_to_fit();
  img.w = std::max(1u, img.w >> n);
  img.h = std::max(1u, img.h >> n);
  img.scale = std::max(1u, img.scale >> n);
  img.levels -= n;
}

bool ReadPng(const std::wstring& path, std::uint32_t& w, std::uint32_t& h, std::vector<std::uint32_t>& bgra) {
  WicSession wic;
  if (!wic.factory) return false;
  IWICBitmapDecoder* decoder = nullptr;
  IWICBitmapFrameDecode* frame = nullptr;
  IWICFormatConverter* conv = nullptr;
  bool ok = SUCCEEDED(wic.factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(wic.factory->CreateFormatConverter(&conv)) &&
            SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(conv->GetSize(&w, &h)) && w > 0 && h > 0 && w <= 16384 && h <= 16384;
  if (ok) {
    bgra.resize(static_cast<std::size_t>(w) * h);
    ok = SUCCEEDED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(bgra.size() * 4), reinterpret_cast<BYTE*>(bgra.data())));
  }
  if (conv) conv->Release();
  if (frame) frame->Release();
  if (decoder) decoder->Release();
  return ok;
}

bool WritePng(const std::wstring& path, std::uint32_t w, std::uint32_t h, const std::vector<std::uint32_t>& bgra) {
  WicSession wic;
  if (!wic.factory || bgra.size() < static_cast<std::size_t>(w) * h) return false;
  IWICStream* stream = nullptr;
  IWICBitmapEncoder* encoder = nullptr;
  IWICBitmapFrameEncode* frame = nullptr;
  WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
  const std::wstring partial = path + L".part";
  bool ok = SUCCEEDED(wic.factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(partial.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(wic.factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
            SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
            SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(w, h)) && SUCCEEDED(frame->SetPixelFormat(&format)) &&
            format == GUID_WICPixelFormat32bppBGRA &&
            SUCCEEDED(frame->WritePixels(h, w * 4, w * h * 4, reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(bgra.data())))) &&
            SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
  if (frame) frame->Release();
  if (encoder) encoder->Release();
  if (stream) stream->Release();
  if (ok) ok = MoveFileExW(partial.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
  if (!ok) DeleteFileW(partial.c_str());  // our own temporary file
  return ok;
}

}  // namespace texpack
