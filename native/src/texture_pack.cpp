// Texture packs (ADR 0018). See texture_pack.h.
#include "texture_pack.h"
#include "hd_option.h"

#include "bc7.h"
#include "gs_colormath.h"
#include "gs_scale.h"
#include "hw_budget.h"
#include "hwinfo.h"
#include "perf.h"
#include "quarantine_file.h"
#include "tex_cache.h"
#include "upscale.h"
#include "userdata.h"
#include "wrap_stats.h"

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
#include <cwctype>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <map>
#include <set>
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
  bool autoMade = false;  // made by the real-time upscaler (no file): asked for again, it is made again
};

std::once_flag g_initOnce;
bool g_dump = false, g_sync = false, g_active = false;
Method g_method = Method::Disc;
bool g_auto = false, g_persist = true;  // the real-time upscaler is on; its results are also written to replace/auto
std::atomic<u32> g_autoScale{4};                    // min([textures] hd_scale, 4): the real-time upscaler's factor
std::wstring g_autoDir;                 // replace\auto
std::unordered_map<u64, std::vector<std::pair<u32, u32>>> g_cropShapes;  // (tw << 32 | th) -> picture sizes with a replacement (immutable after Init)
std::unordered_map<u64, u64> g_autoFirst;  // real-time method: hash -> the refresh it was first used in (g_mutex)
std::deque<std::function<void()>> g_autoQueue;  // upscaling jobs (their own workers: PNG loads never wait behind them)
std::mutex g_autoMutex;
std::condition_variable g_autoWake;
std::atomic<int> g_autoTaken{0};  // real-time images handed to the GPU in this refresh
constexpr int kAutoUploadsPerFrame = 2;
std::atomic<std::uint64_t> g_uploadBudget{[] {  // bytes per refresh, 0 = unlimited
  const char* e = std::getenv("HP2_UPLOAD_BUDGET_MB");
  const long long mb = e ? std::atoll(e) : 0;
  return mb > 0 ? static_cast<std::uint64_t>(mb) << 20 : std::uint64_t{0};
}()};
std::atomic<std::uint64_t> g_frameBytes{0};  // replacement bytes handed to the GPU in this refresh
constexpr std::size_t kMaxAuto = 30000;  // (a safety net, like kMaxDumps)
std::size_t g_autoCount = 0;
std::wstring g_dumpDir;
std::mutex g_mutex;  // g_entries, g_dumped, the queue
std::unordered_map<u64, Entry> g_entries;  // replacements found in the folder
std::unordered_set<u64> g_dumped;
std::unordered_set<u64> g_glyphs;  // glyph list (ADR 0027), immutable after Init
std::unordered_set<u64> g_uiHashes;  // ui.txt (ADR 0037): the textures hp2-texup routed to the UI upscaler (glyph list included by IsUiHash)
std::unordered_map<u64, u64> g_firstUse;  // dump mode: hash -> the refresh it was first used in (not written yet)
std::deque<std::function<void()>> g_queue;
std::condition_variable g_wake;
std::thread g_worker;
std::atomic<bool> g_suspended{false};
std::atomic<bool> g_hdOff{false};  // the F1 menu's HD Textures = Original (1x / Off): no replacement is found or made (SetHd)
bool g_replaceLoaded = false;      // [textures] replace was on at start: the folders were scanned
int g_drawScaleAtLoad = 0;  // the internal resolution factor ([graphics] resolution): finer replacements are never seen
bool g_mipSkipAuto = true;  // [textures] mip_skip_auto=0 / HP2_TEX_MIPSKIP_AUTO=0: only the player's mip_skip
unsigned g_mipSkip = 0;  // [textures] mip_skip in hp2native.ini / HP2_TEX_MIPSKIP: levels dropped from every replacement when it is loaded
// Levels dropped from a replacement of `scale` times the texture: the player's mip_skip, plus what the internal resolution
// can never show (hw::AutoMipSkip).
// (the auto skip keeps one level more than strictly invisible at the screen centre: grazing 3D surfaces like the road still sample it)
unsigned MipSkipFor(std::uint32_t scale) {
  if (!g_mipSkipAuto) return hw::EffectiveMipSkip(g_mipSkip, scale);
  const unsigned k = hw::AutoMipSkip(g_mipSkip, scale, g_drawScaleAtLoad);
  return k > g_mipSkip ? k - 1 : k;
}
constexpr std::size_t kMaxDumps = 50000;  // (a safety net: textures that change every frame would fill the disk)

struct Counters {
  u64 hashed = 0, hashBytes = 0, hashNs = 0, frameNs = 0, maxFrameNs = 0, frames = 0;
  u64 dumped = 0, replaced = 0, replacedUi = 0, rejected = 0, loadNs = 0;
  u64 fromCache = 0, cacheMiss = 0;  // loads from the prepared cache; cache entries that sent the load to the PNG
  u64 autoQueued = 0, autoMade = 0, autoNs = 0, autoPersisted = 0, cropHits = 0;  // real-time upscaler; textures found by their crop key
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

std::mutex g_quarantineMutex;
std::map<std::wstring, std::wstring> g_quarantine;  // replacement files the runtime could not use -> reason (each reported once; never moved or deleted)
bool g_quarantineFile = false;                        // Init() turns it on: <data root>\quarantine.txt follows the set (the launcher reads it)

// Caller holds g_quarantineMutex. Rewrites quarantine.txt (only when its bytes change; rare: a handful of entries per run).
void WriteQuarantineFile() {
  if (!g_quarantineFile) return;
  std::vector<quarantinefile::Entry> v;
  for (const auto& kv : g_quarantine) {
    if (v.size() >= quarantinefile::kMaxEntries) break;
    std::string why;
    for (const wchar_t c : kv.second) why += c < 128 ? static_cast<char>(c) : '?';
    v.emplace_back(quarantinefile::HashFromPath(kv.first), why);
  }
  const std::string t = quarantinefile::Serialize(v);
  userdata::AtomicWrite(userdata::Root() / quarantinefile::kFileName, t.data(), t.size());
}

std::wstring DataFolder() { return (userdata::Root() / L"").wstring(); }  // the player's data root, with a trailing separator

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

// The real-time upscaler's worker (below normal priority: the frame's own threads come first).
void AutoWorker() {
  hw::NameThread(L"texauto");
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  for (;;) {
    std::function<void()> job;
    {
      std::unique_lock<std::mutex> lock(g_autoMutex);
      g_autoWake.wait(lock, [] { return !g_autoQueue.empty(); });
      job = std::move(g_autoQueue.front());
      g_autoQueue.pop_front();
    }
    if (!job) break;
    job();
  }
  if (SUCCEEDED(co)) CoUninitialize();
}

bool IsPow2(u32 v) { return v && (v & (v - 1)) == 0; }
u32 NextPow2(u32 v) {
  u32 p = 1;
  while (p < v && p < (1u << 15)) p <<= 1;
  return p;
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
  if (g_cache.outdated()) Note(L"prepared textures out of date (an older layout): used as before until they are prepared again");
  // A loose file written after the cache was built always wins over the cache entry (stamp 0 matches no entry), whatever its size / time stamp.
  const auto cacheTime = std::filesystem::last_write_time(file, ec);
  if (!ec)
    for (auto& kv : g_entries) {
      std::error_code fec;
      const auto ft = std::filesystem::last_write_time(std::filesystem::path(kv.second.path), fec);
      if (!fec && ft > cacheTime) kv.second.stamp = 0;
    }
  std::size_t current = 0;
  for (const auto& kv : g_entries)
    if (const texcache::IndexEntry* c = g_cache.Find(kv.first); c && c->stamp == kv.second.stamp && !(c->flags & texcache::kNoData)) ++current;
  Note(L"prepared textures: " + std::to_wstring(current) + L" of " + std::to_wstring(g_entries.size()) + L" replacement(s) from " + file.wstring());
}

void Init() {
  {
    std::lock_guard<std::mutex> lock(g_quarantineMutex);
    g_quarantineFile = true;  // (this run starts with an empty list: an old quarantine.txt is emptied)
    WriteQuarantineFile();
  }
  const char* dir = std::getenv("HP2_TEX_DIR");
  std::filesystem::path root = dir ? std::filesystem::path(dir) : userdata::Textures();
  const char* dump = std::getenv("HP2_TEX_DUMP");
  g_dump = dump && *dump && *dump != '0';
  // (no "Collect" setting any more, ADR 0026: dumping is a developer's HP2_TEX_DUMP; an old [textures] collect=1 is ignored)
  g_sync = std::getenv("HP2_TEX_SYNC") != nullptr;
  // The launcher's performance presets: [textures] replace=0 turns the pack off, mip_skip=n drops n levels of every replacement.
  const std::wstring ini = DataFolder() + L"hp2native.ini";
  {  // the HD method (ADR 0026): disc | realtime | hybrid
    wchar_t m[32] = {};
    GetPrivateProfileStringW(L"textures", L"hd_method", L"disc", m, 32, ini.c_str());
    std::wstring method = m;
    if (const char* e = std::getenv("HP2_HD_METHOD")) method.assign(e, e + std::strlen(e));
    std::transform(method.begin(), method.end(), method.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    g_method = method == L"realtime" ? Method::Realtime : method == L"hybrid" ? Method::Hybrid : Method::Disc;
    int scale = static_cast<int>(GetPrivateProfileIntW(L"textures", L"hd_scale", 4, ini.c_str()));
    if (const char* e = std::getenv("HP2_HD_SCALE")) scale = std::atoi(e);
    g_autoScale = static_cast<u32>(hdopt::AutoScale(scale));
    g_persist = GetPrivateProfileIntW(L"textures", L"realtime_persist", 1, ini.c_str()) != 0;
    if (const char* e = std::getenv("HP2_REALTIME_PERSIST")) g_persist = std::atoi(e) != 0;
  }
  g_mipSkip = static_cast<unsigned>(std::clamp<int>(static_cast<int>(GetPrivateProfileIntW(L"textures", L"mip_skip", 0, ini.c_str())), 0, 3));
  if (const char* e = std::getenv("HP2_TEX_MIPSKIP")) g_mipSkip = static_cast<unsigned>(std::clamp(std::atoi(e), 0, 3));
  g_mipSkipAuto = GetPrivateProfileIntW(L"textures", L"mip_skip_auto", 1, ini.c_str()) != 0;
  if (const char* e = std::getenv("HP2_TEX_MIPSKIP_AUTO")) g_mipSkipAuto = std::atoi(e) != 0;
  {
    int res = static_cast<int>(GetPrivateProfileIntW(L"graphics", L"resolution", 3, ini.c_str()));
    if (const char* e = std::getenv("HP2_RES"); e && std::atoi(e) != gpuscale::kScaleCount) res = std::atoi(e);  // (7, automatic: the number main.cpp wrote)
    g_drawScaleAtLoad = gpuscale::kScales[std::clamp<int>(res, 0, static_cast<int>(std::size(gpuscale::kScales)) - 1)];
  }
  bool replace = GetPrivateProfileIntW(L"textures", L"replace", 1, ini.c_str()) != 0;
  const char* off = std::getenv("HP2_TEX_REPLACE");  // 0: no replacements (comparisons); 1: on whatever the ini says
  if (off && *off) replace = *off != '0';
  g_replaceLoaded = replace;
  g_hdOff = !replace;
  std::error_code ec;
  if (replace) {
    // The method decides which generated folder is read: disc skips replace\auto, realtime skips replace\disc (the player's own
    // files in the other folders are always read; folder precedence: ScanReplace).
    const unsigned skip = g_method == Method::Disc ? 1u << texcache::kRankAuto : g_method == Method::Realtime ? 1u << texcache::kRankDisc : 0u;
    for (texcache::Source& s : texcache::ScanReplace(root / L"replace", skip)) {  // (the same choice of file per hash as the cache's builder)
      u32 pw = 0, ph = 0;  // a picture that is not a power of two: a crop key (its GS texture's shape is remembered)
      if (texcache::ParseSize(std::filesystem::path(s.path).filename().wstring(), pw, ph) && (!IsPow2(pw) || !IsPow2(ph))) {
        auto& sizes = g_cropShapes[static_cast<u64>(NextPow2(pw)) << 32 | NextPow2(ph)];
        if (std::find(sizes.begin(), sizes.end(), std::make_pair(pw, ph)) == sizes.end()) sizes.emplace_back(pw, ph);
      }
      Entry& e = g_entries[s.hash];
      e.path = std::move(s.path);
      e.stamp = s.stamp;
    }
    OpenCache(root);
    const char* autoEnv = std::getenv("HP2_TEX_AUTO");
    g_auto = g_method != Method::Disc && !(autoEnv && *autoEnv == '0');
    g_autoDir = (root / L"replace" / L"auto").wstring();
  }
  if (g_dump) {
    g_dumpDir = (root / L"dump").wstring();
    std::filesystem::create_directories(g_dumpDir, ec);
    for (const auto& f : std::filesystem::directory_iterator(g_dumpDir, ec)) {  // (written by an earlier run)
      u64 hash = 0;
      if (ParseName(f.path().filename().wstring(), hash)) g_dumped.insert(hash);
    }
  }
  if (replace) {  // the glyph list: next to the replacements (replace\glyphs.txt, replace\<sub-folder>\glyphs.txt) or in the pack's root
    std::vector<std::filesystem::path> lists = {root / L"glyphs.txt", root / L"replace" / L"glyphs.txt"};
    for (const auto& d : std::filesystem::directory_iterator(root / L"replace", ec))
      if (d.is_directory(ec) && !texcache::IsArchiveDir(d.path())) lists.push_back(d.path() / L"glyphs.txt");
    for (const auto& l : lists) {
      std::FILE* f = _wfopen(l.c_str(), L"rb");
      if (!f) continue;
      std::string text;
      char buf[4096];
      for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
      std::fclose(f);
      for (const u64 h : ParseGlyphList(text)) g_glyphs.insert(h);
    }
    for (const auto& l : lists) {  // ui.txt next to each glyphs.txt (ADR 0037)
      std::filesystem::path u = l;
      u.replace_filename(L"ui.txt");
      std::FILE* f = _wfopen(u.c_str(), L"rb");
      if (!f) continue;
      std::string text;
      char buf[4096];
      for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
      std::fclose(f);
      for (const u64 h : ParseGlyphList(text)) g_uiHashes.insert(h);
    }
  }
  g_active = g_dump || !g_entries.empty() || g_auto || !g_glyphs.empty();
  if (g_active) {
    g_worker = std::thread(Worker);
    g_worker.detach();  // (it lives as long as the process; pending dumps of the last moments may be lost)
  }
  if (g_auto && !g_sync) {  // clamp(cores / 4, 1, 2) upscaling workers
    const unsigned n = std::clamp(std::thread::hardware_concurrency() / 4, 1u, 2u);
    for (unsigned i = 0; i < n; ++i) std::thread(AutoWorker).detach();
  }
  Note(std::to_wstring(g_entries.size()) + L" replacement(s) in " + (root / L"replace").wstring() + L", dump " +
       (g_dump ? L"on (" + g_dumpDir + L")" : std::wstring(L"off")) + L", HD method " +
       (g_method == Method::Disc ? L"disc" : g_method == Method::Realtime ? L"realtime" : L"hybrid") + L", " + std::to_wstring(g_cropShapes.size()) +
       L" crop shape(s)" + (g_auto ? L", real-time upscaler on (" + std::to_wstring(g_autoScale) + L"x)" : std::wstring()));
}

void Queue(std::function<void()> job) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_queue.push_back(std::move(job));
  }
  g_wake.notify_one();
}

// Colour of the visible texels dilated into the fully transparent ones (S1, ADR 0024): a filter that mixes a transparent texel's
// hidden colour in (a dark halo around smoke) finds the neighbour's colour instead. Alpha untouched; texels with alpha > 0 untouched.
// True when the image has such texels (the bleed ran).
bool BleedHidden(Image& img) {
  bool any = false;
  for (const u32 t : img.texels)
    if ((t >> 24) == 0) { any = true; break; }
  if (any) gscolor::AlphaBleed(reinterpret_cast<std::uint8_t*>(img.texels.data()), static_cast<int>(img.w), static_cast<int>(img.h), 4);
  return any;
}

// Decodes a replacement file into a GPU image for a texture of w x h (worker thread, or the GS thread with HP2_TEX_SYNC).
// From the prepared cache instead when it holds this file (ADR 0024).
std::unique_ptr<Image> LoadUnpadded(u64 hash, u64 stamp, const std::wstring& path, u32 w, u32 h, const u32* original,
                                    const texcache::Reader& cache = g_cache) {
  bool asPrepared = false;  // the builder checked this file: its PNG must give what preparing it again would
  if (const texcache::IndexEntry* c = cache.Find(hash); c && c->stamp == stamp) {
    std::unique_ptr<Image> img;
    std::wstring why;
    const texcache::Use use = texcache::Load(cache, *c, w, h, original, MipSkipFor(c->scale), img, why);
    if (!why.empty()) {
      Note(path + L": " + why);
      if (why.find(L"damaged") != std::wstring::npos) QuarantineAdd(path, why);  // (its PNG is used instead; the entry should be regenerated)
    }
    std::lock_guard<std::mutex> lock(g_countMutex);
    if (use == texcache::Use::Image) {
      ++g_count.fromCache;
      return img;
    }
    if (use == texcache::Use::Rejected) return nullptr;
    ++g_count.cacheMiss;
    asPrepared = (c->flags & texcache::kChecked) != 0 && original;
  }
  u32 iw = 0, ih = 0;
  std::vector<u32> bgra;
  if (!ReadPng(path, iw, ih, bgra)) {
    Note(path + L" could not be read as an image");
    QuarantineAdd(path, L"could not be read as an image");
    return nullptr;
  }
  const u32 scale = ReplacementScale(iw, ih, w, h);
  if (!scale) {
    Note(path + L" is " + std::to_wstring(iw) + L"x" + std::to_wstring(ih) + L", not the texture's " + std::to_wstring(w) + L"x" +
         std::to_wstring(h) + L" times 1, 2, 4, 8 or 16");
    QuarantineAdd(path, L"size does not match the texture");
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
  // (a file the builder checked is not bled, as the builder never bleeds: the game draws the colour under alpha 0 of some
  // textures, the forest's road shoulder)
  const Prepared p = PrepareReplacement(*img, original, true, !asPrepared);
  if (p.rejected) {
    Note(path + L" not used: its alpha differs from the texture's by " + std::to_wstring(static_cast<int>(p.check.alphaDiff + 0.5)) + L"/128 on average");
    return nullptr;
  }
  if (p.restored)
    Note(path + L": colour under the transparent texels restored from the texture (it differed by " +
         std::to_wstring(static_cast<int>(p.check.hiddenColourDiff + 0.5)) + L" on " + std::to_wstring(static_cast<int>(p.check.hiddenShare * 100 + 0.5)) + L"% of it)");
  if (p.wrapped) Note(path + L": edges made to tile again (the upscaled copy did not wrap like the texture)");
  DropTopLevels(*img, MipSkipFor(scale));
  return img;
}

// A texture smaller than its GS texture (crop key): the loaded image padded to the GS texture's size.
std::unique_ptr<Image> Load(u64 hash, u64 stamp, const std::wstring& path, u32 w, u32 h, const u32* original, u32 padW, u32 padH) {
  std::unique_ptr<Image> img = LoadUnpadded(hash, stamp, path, w, h, original);
  if (img && padW && padH && (padW != w || padH != h)) PadToFull(*img, padW, padH);
  return img;
}

// The real-time upscaler (method A): `original` (w x h RGBA, GS alpha) enlarged on the CPU into the image the GPU receives (BC7
// when its size allows). Flat art (menus, fonts, cut-outs) goes through the edge-directed filter, photographic textures through
// Lanczos and a light sharpen; alpha is always bilinear (faint haze is compared exactly by the renderer). Written to
// replace\auto when persisting is on. Worker thread, or the calling thread with HP2_TEX_SYNC.
void AutoMake(u64 hash, u32 w, u32 h, const std::shared_ptr<const u32[]>& original) {
  const auto t0 = std::chrono::steady_clock::now();
  const std::size_t n = static_cast<std::size_t>(w) * h;
  std::unique_ptr<Image> out;
  bool persisted = false;
  if (original && n) {
    std::vector<u32> bgra(n);
    for (std::size_t i = 0; i < n; ++i) {  // RGBA (GS alpha) -> BGRA (file alpha)
      const u32 v = original[i];
      bgra[i] = ((v >> 16) & 0xFF) | (v & 0xFF00) | ((v & 0xFF) << 16) | (static_cast<u32>(AlphaToFile(v >> 24)) << 24);
    }
    const u32 scale = g_autoScale;
    std::vector<u32> big;
    if (texup::Classify(bgra, w, h) == texup::Kind::Flat) {
      big = texup::Upscale(bgra, w, h, scale, texup::Filter::Edge);
    } else {
      big = texup::Upscale(bgra, w, h, scale, texup::Filter::Lanczos);
      texup::Sharpen(big, w * scale, h * scale, 0.35f);
    }
    big = texup::WithAlpha(big, texup::Upscale(bgra, w, h, scale, texup::Filter::Bilinear));
    // Unstable keys are not kept: a texture of a crop shape's GS size holds whatever the GS memory had around the picture.
    if (g_persist && !g_autoDir.empty() && !g_cropShapes.count(static_cast<u64>(w) << 32 | h)) {
      std::error_code ec;
      std::filesystem::create_directories(g_autoDir, ec);
      persisted = WritePng(g_autoDir + L"\\" + DumpName(hash, w, h), w * scale, h * scale, big);
    }
    auto img = std::make_unique<Image>();
    img->w = w * scale;
    img->h = h * scale;
    img->scale = scale;
    img->texels.resize(big.size());
    for (std::size_t i = 0; i < big.size(); ++i) {  // BGRA (file alpha) -> RGBA (GS alpha)
      const u32 v = big[i];
      img->texels[i] = ((v >> 16) & 0xFF) | (v & 0xFF00) | ((v & 0xFF) << 16) | (AlphaFromFile(v >> 24) << 24);
    }
    big = {};
    PrepareReplacement(*img, original.get(), false);  // (the upscaler's own picture of this texture: never refused)
    DropTopLevels(*img, MipSkipFor(scale));
    if (img->w % 4 == 0 && img->h % 4 == 0) {  // BC7, as the prepared cache holds it
      std::size_t words = 0;
      for (u32 l = 0; l < img->levels; ++l) words += texcache::LevelWords(texcache::kBc7, img->w, img->h, l);
      std::vector<u32> blocks(words);
      std::size_t src = 0, dst = 0;
      for (u32 l = 0; l < img->levels; ++l) {
        const u32 lw = std::max(1u, img->w >> l), lh = std::max(1u, img->h >> l);
        bc7::EncodeImage(img->texels.data() + src, lw, lh, reinterpret_cast<std::uint8_t*>(blocks.data() + dst));
        src += static_cast<std::size_t>(lw) * lh;
        dst += texcache::LevelWords(texcache::kBc7, img->w, img->h, l);
      }
      img->texels = std::move(blocks);
      img->format = 1;
    }
    out = std::move(img);
  }
  const u64 ns = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    Entry& e = g_entries[hash];
    e.state = out ? Entry::Loaded : Entry::Failed;
    e.image = std::move(out);
  }
  std::lock_guard<std::mutex> countLock(g_countMutex);
  g_count.autoNs += ns;
  if (persisted) ++g_count.autoPersisted;
  if (!original) ++g_count.rejected;
  else ++g_count.autoMade;
}

void QueueAuto(std::function<void()> job) {
  {
    std::lock_guard<std::mutex> lock(g_autoMutex);
    g_autoQueue.push_back(std::move(job));
  }
  g_autoWake.notify_one();
}

// "In use long enough" gate shared by the dump and the real-time upscaler (`first`: hash -> first refresh; g_mutex held):
// videos (each frame a few refreshes) and one-frame images never pass, a texture the game uploads again and again does.
bool SeenLongEnough(std::unordered_map<u64, u64>& first, u64 hash, u64 refresh) {
  auto [it, fresh] = first.try_emplace(hash, refresh);
  if (fresh && first.size() > 4 * kMaxDumps) {  // (video frames pile up here: forget the old ones)
    for (auto i = first.begin(); i != first.end();) i = refresh - i->second > 600 ? first.erase(i) : std::next(i);
    it = first.try_emplace(hash, refresh).first;
  }
  if (refresh - it->second > 10 * kDumpAfter) it->second = refresh;  // (back after a pause: count again)
  if (refresh - it->second < kDumpAfter) return false;
  first.erase(it);
  return true;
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

std::unique_ptr<Image> LoadReplacement(std::uint64_t hash, const std::wstring& path, std::uint32_t w, std::uint32_t h, const std::uint32_t* original,
                                       const texcache::Reader* cache, std::uint64_t stamp) {
  return LoadUnpadded(hash, stamp, path, w, h, original, cache ? *cache : g_cache);
}

bool QuarantineAdd(const std::wstring& path, const std::wstring& why) {
  {
    std::lock_guard<std::mutex> lock(g_quarantineMutex);
    if (!g_quarantine.emplace(path, why).second) return false;
    WriteQuarantineFile();
  }
  Note(L"[quarantine] " + path + L": " + why + L" (skipped; regenerate it from the launcher's HD Textures page)");
  return true;
}
std::vector<std::wstring> QuarantineList() {
  std::lock_guard<std::mutex> lock(g_quarantineMutex);
  std::vector<std::wstring> out;
  for (const auto& kv : g_quarantine) out.push_back(kv.first);
  return out;
}
void QuarantineClear() {
  std::lock_guard<std::mutex> lock(g_quarantineMutex);
  g_quarantine.clear();
}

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

void SetUploadBudget(std::uint64_t bytes) { g_uploadBudget = bytes; }

void FrameEnd() {
  g_frameBytes = 0;
  if (!g_active) return;
  g_autoTaken = 0;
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
    if (!SeenLongEnough(g_firstUse, hash, refresh)) return false;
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

bool IsGlyphHash(std::uint64_t hash) { return !g_glyphs.empty() && g_glyphs.count(hash) != 0; }
bool AnyGlyphs() { return !g_glyphs.empty(); }
bool IsUiHash(std::uint64_t hash) { return (!g_glyphs.empty() && g_glyphs.count(hash) != 0) || (!g_uiHashes.empty() && g_uiHashes.count(hash) != 0); }
bool AnyUiList() { return !g_uiHashes.empty(); }

std::vector<std::uint64_t> ParseGlyphList(const std::string& text) {
  std::vector<std::uint64_t> out;
  std::size_t at = 0;
  while (at < text.size()) {
    std::size_t end = text.find('\n', at);
    if (end == std::string::npos) end = text.size();
    std::size_t a = at, b = end;
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
    while (a < b && blank(text[a])) ++a;
    while (b > a && blank(text[b - 1])) --b;
    if (b - a == 16) {
      u64 v = 0;
      bool ok = true;
      for (std::size_t i = a; i < b && ok; ++i) {
        const char c = text[i];
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        ok = d >= 0;
        v = (v << 4) | static_cast<u64>(d & 15);
      }
      if (ok) out.push_back(v);
    }
    at = end + 1;
  }
  return out;
}

bool Has(std::uint64_t hash) {
  if (g_hdOff || KeepOriginal(hash)) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_entries.count(hash) != 0;
}

Method CurrentMethod() {
  std::call_once(g_initOnce, Init);
  return g_method;
}

bool AutoWanted() {
  std::call_once(g_initOnce, Init);
  return g_auto && !g_hdOff;
}

bool AutoRequest(std::uint64_t hash, std::uint32_t w, std::uint32_t h, const std::shared_ptr<const std::uint32_t[]>& original, std::uint64_t refresh) {
  if (!g_auto || g_hdOff || KeepOriginal(hash)) return true;
  if (g_suspended) return false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_entries.count(hash) || g_autoCount >= kMaxAuto) return true;  // (already known, loading or made; or enough)
    if (!SeenLongEnough(g_autoFirst, hash, refresh)) return false;
    Entry& e = g_entries[hash];
    e.state = Entry::Queued;
    e.autoMade = true;
    e.w = w;
    e.h = h;
    ++g_autoCount;
  }
  {
    std::lock_guard<std::mutex> lock(g_countMutex);
    ++g_count.autoQueued;
  }
  const auto job = [hash, w, h, original] { AutoMake(hash, w, h, original); };
  if (g_sync) job();
  else QueueAuto(job);
  return true;
}

bool FindCropKey(const std::uint32_t* rgba, std::uint32_t tw, std::uint32_t th, CropKey& out) {
  std::call_once(g_initOnce, Init);
  if (g_hdOff || g_cropShapes.empty()) return false;
  const auto shape = g_cropShapes.find(static_cast<u64>(tw) << 32 | th);
  if (shape == g_cropShapes.end()) return false;
  thread_local std::vector<u32> crop;
  for (const auto& [w, h] : shape->second) {
    if (w > tw || h > th) continue;
    crop.resize(static_cast<std::size_t>(w) * h);
    for (u32 y = 0; y < h; ++y) std::memcpy(&crop[static_cast<std::size_t>(y) * w], rgba + static_cast<std::size_t>(y) * tw, static_cast<std::size_t>(w) * 4);
    const u64 hash = HashCounted(crop.data(), w, h);
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      if (!g_entries.count(hash)) continue;
    }
    auto keep = std::make_shared<u32[]>(crop.size());
    std::memcpy(keep.get(), crop.data(), crop.size() * 4);
    out.hash = hash;
    out.w = w;
    out.h = h;
    out.texels = std::move(keep);
    std::lock_guard<std::mutex> lock(g_countMutex);
    ++g_count.cropHits;
    return true;
  }
  return false;
}

void PadToFull(Image& img, std::uint32_t padW, std::uint32_t padH) {
  const u32 s = std::max(1u, img.scale);
  const u32 nw = padW * s, nh = padH * s;
  if (!img.w || !img.h || nw < img.w || nh < img.h || (nw == img.w && nh == img.h)) return;
  const bool bc7 = img.format == 1;
  std::vector<u32> out;
  std::size_t at = 0, edgeWords = 0, edgeAt = 0;
  for (u32 l = 0; bc7 && l < img.levels; ++l)
    edgeWords += (static_cast<std::size_t>((std::max(1u, img.w >> l) + 3) / 4) + (std::max(1u, img.h >> l) + 3) / 4 + 1) * 4;
  const bool edges = bc7 && img.edge.size() == edgeWords;
  for (u32 l = 0; l < img.levels; ++l) {
    const u32 sw = std::max(1u, img.w >> l), sh = std::max(1u, img.h >> l), dw = std::max(1u, nw >> l), dh = std::max(1u, nh >> l);
    if (!bc7) {
      for (u32 y = 0; y < dh; ++y)
        for (u32 x = 0; x < dw; ++x) out.push_back(img.texels[at + static_cast<std::size_t>(std::min(y, sh - 1)) * sw + std::min(x, sw - 1)]);
      at += static_cast<std::size_t>(sw) * sh;
    } else {
      const u32 sbw = (sw + 3) / 4, sbh = (sh + 3) / 4, dbw = (dw + 3) / 4, dbh = (dh + 3) / 4;
      for (u32 by = 0; by < dbh; ++by)
        for (u32 bx = 0; bx < dbw; ++bx) {
          const u32* b = &img.texels[at + (static_cast<std::size_t>(std::min(by, sbh - 1)) * sbw + std::min(bx, sbw - 1)) * 4];
          if (edges && (bx >= sbw || by >= sbh))  // (the right column's sbh blocks, the bottom row's sbw, the corner)
            b = &img.edge[edgeAt + (by < sbh ? by : bx < sbw ? sbh + bx : sbh + sbw) * std::size_t{4}];
          out.insert(out.end(), b, b + 4);
        }
      at += static_cast<std::size_t>(sbw) * sbh * 4;
      edgeAt += (static_cast<std::size_t>(sbw) + sbh + 1) * 4;
    }
  }
  img.texels = std::move(out);
  img.edge = {};
  img.w = nw;
  img.h = nh;
}

Found Find(std::uint64_t hash, std::uint32_t w, std::uint32_t h, const std::shared_ptr<const std::uint32_t[]>& original,
           std::unique_ptr<Image>& out, std::uint32_t padW, std::uint32_t padH) {
  if (g_hdOff || KeepOriginal(hash)) return Found::None;
  std::wstring path;
  u64 stamp = 0;
  bool remake = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_entries.find(hash);
    if (it == g_entries.end()) return Found::None;
    Entry& e = it->second;
    switch (e.state) {
      case Entry::Loaded:
        if (e.autoMade) {  // (real-time images reach the GPU a couple per refresh: the uploads of a burst are spread)
          if (g_autoTaken.load() >= kAutoUploadsPerFrame) return Found::Pending;
        }
        {
          const std::uint64_t bytes = e.image ? static_cast<std::uint64_t>(e.image->texels.size()) * 4u : 0u;
          if (!UploadBudgetAllows(g_frameBytes.load(), bytes, g_uploadBudget.load())) return Found::Pending;  // (over this refresh's budget: later)
          g_frameBytes += bytes;
          perf::Add(perf::g.hdUploadBytes, bytes);
        }
        if (e.autoMade) ++g_autoTaken;
        out = std::move(e.image);
        e.state = Entry::Taken;
        {
          std::lock_guard<std::mutex> countLock(g_countMutex);
          ++g_count.replaced;
          if (g_glyphs.count(hash) || g_uiHashes.count(hash)) ++g_count.replacedUi;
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
        remake = e.autoMade;
        break;
      default: return Found::None;
    }
  }
  if (remake) {  // (a real-time image the caller no longer has: made again from the texture's own texels)
    const auto job = [hash, w, h, original] { AutoMake(hash, w, h, original); };
    if (!g_sync) {
      QueueAuto(job);
      return Found::Pending;
    }
    job();
    return Find(hash, w, h, original, out, padW, padH);
  }
  const auto load = [hash, stamp, path, w, h, original, padW, padH] {
    const auto t0 = std::chrono::steady_clock::now();
    std::unique_ptr<Image> img = Load(hash, stamp, path, w, h, original.get(), padW, padH);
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
  return Find(hash, w, h, original, out, padW, padH);
}

void SetSuspended(bool suspended) { g_suspended = suspended; }
bool SetHd(bool enabled, int scale) {
  std::call_once(g_initOnce, Init);
  g_autoScale = static_cast<u32>(hdopt::AutoScale(scale));
  const bool ok = !enabled || g_replaceLoaded;  // the folders were not scanned when [textures] replace was 0: back on needs a restart
  g_hdOff = !enabled || !g_replaceLoaded;
  return ok;
}
bool HdOn() {
  std::call_once(g_initOnce, Init);
  return !g_hdOff;
}
bool HdLoaded() {
  std::call_once(g_initOnce, Init);
  return g_replaceLoaded;
}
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
  char line[600];
  std::snprintf(line, sizeof line,
                "texture pack: %llu hashed (%.1f MB, %.2f ms; %.3f ms per refresh, at most %.2f ms in one), %llu dumped, %llu replaced, "
                "%llu rejected, loading %.1f ms (%llu prepared, %llu prepared sent to the PNG), crop hits %llu, "
                "autoQueued %llu autoMade %llu (%.1f ms, %llu kept in replace\\auto), ui %llu / world %llu",
                static_cast<unsigned long long>(c.hashed), static_cast<double>(c.hashBytes) / 1048576.0, static_cast<double>(c.hashNs) / 1e6,
                c.frames ? static_cast<double>(c.hashNs) / 1e6 / static_cast<double>(c.frames) : 0.0, static_cast<double>(c.maxFrameNs) / 1e6,
                static_cast<unsigned long long>(c.dumped), static_cast<unsigned long long>(c.replaced), static_cast<unsigned long long>(c.rejected),
                static_cast<double>(c.loadNs) / 1e6, static_cast<unsigned long long>(c.fromCache), static_cast<unsigned long long>(c.cacheMiss),
                static_cast<unsigned long long>(c.cropHits), static_cast<unsigned long long>(c.autoQueued), static_cast<unsigned long long>(c.autoMade),
                static_cast<double>(c.autoNs) / 1e6, static_cast<unsigned long long>(c.autoPersisted),
                static_cast<unsigned long long>(c.replacedUi), static_cast<unsigned long long>(c.replaced - c.replacedUi));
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

void BuildMips(Image& img, bool plainColour) {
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
        const u32 alpha = (t[0] >> 24) + (t[1] >> 24) + (t[2] >> 24) + (t[3] >> 24);
        u32 v = ((alpha + 2) / 4) << 24;
        const bool weighted = alpha && !plainColour;
        for (int c = 0; c < 3; ++c) {
          u32 s = 0;
          for (const u32 q : t) s += ((q >> (c * 8)) & 0xFF) * (weighted ? q >> 24 : 1u);
          v |= (weighted ? (s + alpha / 2) / alpha : (s + 2) / 4) << (c * 8);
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
using texup::WrapStats;  // (wrap_stats.h, shared with the upscale classifier)

// Mean RGB-sum step between texels half the size apart along the axis (every texel): how unlike two unrelated lines are.
double HalfStep(const u32* p, u32 w, u32 h, bool xAxis) {
  const u32 n = xAxis ? w : h, lines = xAxis ? h : w;
  double s = 0;
  for (u32 j = 0; j < lines; ++j)
    for (u32 i = 0; i < n; ++i) {
      const auto at = [&](u32 q) { return p[xAxis ? static_cast<std::size_t>(j) * w + q : static_cast<std::size_t>(q) * w + j]; };
      const u32 a = at(i), b = at((i + n / 2) % n);
      for (int c = 0; c < 3; ++c) s += std::fabs(static_cast<double>((a >> (c * 8)) & 0xFF) - static_cast<double>((b >> (c * 8)) & 0xFF));
    }
  return s / (static_cast<double>(n) * lines);
}

// Whether the original tiles along the axis. `rule`: 1 the first rule, 2 with the picture test (kWrapRule2), 3 with the alpha test
// too (kWrapRule3, today's); the older ones only tell what an older prepared cache did.
bool AxisTiles(const u32* original, u32 w, u32 h, bool xAxis, int rule) {
  double w0, i0;
  WrapStats(original, w, h, xAxis, w0, i0);
  if (w0 > 1.5 * i0 + 4.0) return false;
  // A picture's noisy rows can step as much between neighbours as across its edges (a loading-screen photo: sky row vs road
  // row, 112 vs 78): it tiles only when its two edges are also much closer than lines half the picture apart (the sky that
  // wraps around the track 0.29, that photo 0.58, a sunset sky's top vs bottom 0.48). Measured on 191 disc textures 512x256.
  if (rule >= 2 && w0 > 0.4 * HalfStep(original, w, h, xAxis) + 2.0) return false;
  // The colours alone took cut-out art for tiling (the speedometer's black ring, solid at the right edge, empty at the left) and
  // the blend drew a faint copy of one edge at the other.
  return rule < 3 || texup::AlphaWraps(original, w, h, xAxis);
}

bool AxisBroken(const Image& img, const u32* original, bool xAxis) {
  const u32 k = std::max(1u, img.scale), w = img.w / k, h = img.h / k;
  if ((xAxis ? img.w : img.h) < 8 || w < 4 || h < 4) return false;
  if (!AxisTiles(original, w, h, xAxis, 3)) return false;
  double wh, ih;
  // (the copy's steps per fine texel: a clamped upscaler leaves the whole wrap step in one fine texel, the interior's spread)
  WrapStats(img.texels.data(), img.w, img.h, xAxis, wh, ih);
  return wh > 2.0 * ih + 4.0;
}

// The two edge texels of line j of the original along the axis, and whether its art ends there.
bool LineCut(const u32* original, u32 w, u32 h, bool xAxis, u32 j) {
  const std::size_t first = xAxis ? static_cast<std::size_t>(j) * w : j;
  const std::size_t last = xAxis ? first + w - 1 : static_cast<std::size_t>(h - 1) * w + j;
  return texup::CutAcrossWrap(original[first], original[last]);
}

bool AnyLineCut(const u32* original, u32 w, u32 h, bool xAxis) {
  for (u32 j = 0; j < (xAxis ? h : w); ++j)
    if (LineCut(original, w, h, xAxis, j)) return true;
  return false;
}
}  // namespace

bool WrapBroken(const Image& img, const std::uint32_t* original) {
  return AxisBroken(img, original, true) || AxisBroken(img, original, false);
}

bool WrapRuleChanged(const std::uint32_t* original, std::uint32_t w, std::uint32_t h, int rule) {
  if (w < 4 || h < 4 || rule >= 3) return false;
  for (const bool xAxis : {true, false})
    if (AxisTiles(original, w, h, xAxis, rule) && (!AxisTiles(original, w, h, xAxis, 3) || AnyLineCut(original, w, h, xAxis)))
      return true;
  return false;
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
      const u32 s = std::max(1u, img.scale);
      if (LineCut(original, img.w / s, img.h / s, xAxis, j / s)) continue;  // (judged on the original, as WrapRuleChanged can)
      changed = true;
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
  }
  return changed;
}

Prepared PrepareReplacement(Image& img, const std::uint32_t* original, bool mayReject, bool bleed) {
  Prepared p;
  if (original) {
    p.check = CheckReplacement(img, original);
    if (mayReject && p.check.alphaDiff > kAlphaDiffLimit) {
      p.rejected = true;
      return p;
    }
    p.restored = RestoreHiddenColour(img, original);
    p.wrapped = SeamlessWrap(img, original);
  }
  if (bleed && !p.restored) p.bled = BleedHidden(img);
  BuildMips(img, p.restored);
  return p;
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
