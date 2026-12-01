// hp2-texup: makes a texture pack from the textures the game dumped (ADR 0018), on the player's PC.
//   hp2-texup <dump folder> <replace folder> [--scale 2|4|8] [--upgrade] [--filter lanczos|nearest|flat|esrgan|auto] [--tool <exe>]
//             [--model <name>] [--only <hash prefix>] [--force] [--mark] [--classify] [--coverage] [--progress]
//             [--usage maximum|high|balanced|moderate|low|background] [--threads N]
// --usage (hd_gen_usage.h, default balanced): the share of this PC's hardware the run may use: CPU threads of the parallel stages
// (PNG decode/encode, classification, filters, colour restore), the video memory of one Real-ESRGAN batch (the tool is started once
// per batch, not per texture), its -j load:proc:save and -t tile, and this process's priority class (the tool inherits it).
// The results are the same bytes whatever the usage and thread count: every texture is made on its own and written under its own
// name; only the time changes. --threads N overrides the preset's thread count.
// Each <hash>-<w>x<h>.png of the dump folder becomes the same name in the replace folder at `scale` times the size
// (existing files are kept unless --force: hand-made replacements are not overwritten).
//   lanczos  Lanczos-3, premultiplied alpha (default)
//   esrgan   an external ML upscaler with Real-ESRGAN's command line (realesrgan-ncnn-vulkan; --tool is its exe, called
//            by its path; models from <its folder>\models). It sees colour only: transparent texels are first filled from
//            their neighbours, and alpha is upscaled with Lanczos (a model would sharpen faint smoke haze into edges).
//            Its 4x results are halved for --scale 2 and doubled with Lanczos for --scale 8. All textures go through it in one run (one model load).
//   flat     lanczos, except flat art of at most 8 colours (fonts, icons, logos): vector-style few-colour upscaler (no tool needed)
//   auto     esrgan for photographic textures; for flat ones the few-colour upscaler when they qualify, else lanczos; see --classify
// --tool-gpu auto|fast|N: the tool's -g. auto = the Safe device (the Direct3D 12 layer of the card when it has a native one too,
// never a CPU device: on some newer GPUs/drivers the native Vulkan device writes black images), fast = the native discrete GPU,
// N = that device number (--list-gpus shows them). Results the brightness guard rejects are retried on the Safe device in batches
// of 16, then Lanczos; images under 16 px never go to the tool; a tool that writes nothing new for 120 s is stopped (the rest: Lanczos).
// --upgrade: files in the replace folder at a lower scale than --scale are made again; the old ones are moved (never deleted)
// to <replace folder>\..\archive\<k>x.
// --mark draws a magenta frame (tests: a replaced texture is easy to see); --classify only lists each texture's kind;
// --coverage only compares existing replacements with their originals: the share of texels an alpha test at half opacity
// keeps, in the original and in each mip level the game would draw (cut-out foliage must not thin out or thicken).
// --progress prints "progress <done> <total>" lines (flushed) as textures complete, for a front end (the launcher). Every
// result file is written whole under a temporary name and renamed (texpack::WritePng), so an interrupted run leaves no
// half image that a rerun would keep (only "*.png.part" files, which nothing reads).
#include "esrgan_policy.h"
#include "hd_gen_usage.h"
#include "hwinfo.h"
#include "tex_cache.h"
#include "texture_pack.h"
#include "upscale.h"

#include "hp2/fileset.h"
#include "hp2/lzc.h"
#include "hp2/tpk.h"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_set>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

// The Vulkan devices in vkEnumeratePhysicalDevices order (= ncnn's -g index). vulkan-1.dll is loaded at run time and only an
// instance is made (no device): an empty list when Vulkan is not there.
std::vector<esrgan::Gpu> EnumerateGpus() {
  std::vector<esrgan::Gpu> out;
  HMODULE vk = LoadLibraryW(L"vulkan-1.dll");
  if (!vk) return out;
  struct InstanceInfo {  // VkInstanceCreateInfo
    std::uint32_t sType = 1;
    const void* next = nullptr;
    std::uint32_t flags = 0;
    const void* app = nullptr;
    std::uint32_t layers = 0;
    const char* const* layerNames = nullptr;
    std::uint32_t exts = 0;
    const char* const* extNames = nullptr;
  } info;
  using Create = int(__stdcall*)(const InstanceInfo*, const void*, void**);
  using Destroy = void(__stdcall*)(void*, const void*);
  using Enum = int(__stdcall*)(void*, std::uint32_t*, void**);
  using Props = void(__stdcall*)(void*, void*);
  using MemProps = void(__stdcall*)(void*, void*);
  const auto create = reinterpret_cast<Create>(GetProcAddress(vk, "vkCreateInstance"));
  const auto destroy = reinterpret_cast<Destroy>(GetProcAddress(vk, "vkDestroyInstance"));
  const auto enumerate = reinterpret_cast<Enum>(GetProcAddress(vk, "vkEnumeratePhysicalDevices"));
  const auto props = reinterpret_cast<Props>(GetProcAddress(vk, "vkGetPhysicalDeviceProperties"));
  const auto memProps = reinterpret_cast<MemProps>(GetProcAddress(vk, "vkGetPhysicalDeviceMemoryProperties"));
  void* inst = nullptr;
  if (create && destroy && enumerate && props && create(&info, nullptr, &inst) == 0 && inst) {
    std::uint32_t n = 0;
    if (enumerate(inst, &n, nullptr) == 0 && n > 0 && n < 64) {
      std::vector<void*> devs(n);
      if (enumerate(inst, &n, devs.data()) >= 0) {
        for (std::uint32_t i = 0; i < n; ++i) {
          alignas(8) unsigned char buf[2048] = {};  // VkPhysicalDeviceProperties (824 bytes): deviceType at 16, deviceName[256] at 20
          props(devs[i], buf);
          std::uint32_t type = 0;
          std::memcpy(&type, buf + 16, 4);
          char name[257] = {};
          std::memcpy(name, buf + 20, 256);
          esrgan::Gpu g;
          const int wn = MultiByteToWideChar(CP_UTF8, 0, name, -1, nullptr, 0);
          if (wn > 1) {
            g.name.assign(static_cast<std::size_t>(wn), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, name, -1, g.name.data(), wn);
            g.name.resize(static_cast<std::size_t>(wn) - 1);
          }
          g.type = static_cast<int>(type);
          if (memProps) {  // VkPhysicalDeviceMemoryProperties: typeCount at 0, types[32] (8 bytes each), heapCount at 260, heaps[16] {size u64, flags u32} at 264
            alignas(8) unsigned char mem[520] = {};
            memProps(devs[i], mem);
            std::uint32_t heaps = 0;
            std::memcpy(&heaps, mem + 260, 4);
            std::uint64_t best = 0;
            for (std::uint32_t k = 0; k < heaps && k < 16; ++k) {
              std::uint64_t size = 0;
              std::uint32_t flags = 0;
              std::memcpy(&size, mem + 264 + 16 * k, 8);
              std::memcpy(&flags, mem + 264 + 16 * k + 8, 4);
              if (flags & 1) best = std::max(best, size);  // VK_MEMORY_HEAP_DEVICE_LOCAL_BIT
            }
            g.vramMb = static_cast<unsigned>(std::min<std::uint64_t>(best >> 20, 0xFFFFFFFFull));
          }
          out.push_back(std::move(g));
        }
      }
    }
    destroy(inst, nullptr);
  }
  FreeLibrary(vk);
  return out;
}

const wchar_t* GpuTypeName(int t) {
  return t == esrgan::kDiscrete ? L"discrete" : t == esrgan::kIntegrated ? L"integrated" : t == esrgan::kVirtual ? L"virtual" : t == esrgan::kCpu ? L"cpu" : L"other";
}

// --list-gpus: the Vulkan devices, in the order ncnn numbers them, and what each path would use.
int ListGpus() {
  const auto d = EnumerateGpus();
  const int safe = esrgan::ChooseSafe(d), fast = esrgan::ChooseFast(d);
  if (d.empty()) std::wprintf(L"no Vulkan devices (vulkan-1.dll missing or no driver)\n");
  for (std::size_t i = 0; i < d.size(); ++i)
    std::wprintf(L"%zu\t%ls\t%ls%ls%ls%ls\n", i, d[i].name.c_str(), GpuTypeName(d[i].type), esrgan::IsSoftware(d[i]) ? L"\t(software: never used)" : L"",
                 static_cast<int>(i) == safe ? L"\t<- auto / Safe" : L"", static_cast<int>(i) == fast ? L"\t<- Fast" : L"");
  std::wprintf(L"auto (Safe) picks: %ls\nFast picks: %ls\n", safe >= 0 ? std::to_wstring(safe).c_str() : L"none (-g is not passed)",
               fast >= 0 ? std::to_wstring(fast).c_str() : L"none (-g is not passed)");
  return 0;
}

std::size_t CountPng(const fs::path& p) {
  std::error_code ec;
  if (fs::is_directory(p, ec)) {
    std::size_t n = 0;
    for (const auto& f : fs::directory_iterator(p, ec)) n += f.path().extension() == L".png" ? 1 : 0;
    return n;
  }
  return fs::exists(p, ec) ? 1 : 0;
}

constexpr ULONGLONG kToolStallMs = 120000;  // no new result for this long: the tool is stopped

// Runs the upscaler on every PNG of `in`, results into `out` (gpu >= 0: its -g). Its window is hidden; waits for it (calling
// `tick` about twice a second meanwhile). Watchdog: if no new result file appears for 120 s the tool (our child only) is
// terminated. `stalled` is set then; false is returned for a stall or a non-zero exit.
bool RunTool(const fs::path& tool, const std::wstring& model, int gpu, const hw::GenPreset& usage, const fs::path& in, const fs::path& out,
             const std::function<void()>& tick, bool& stalled) {
  stalled = false;
  std::wstring cmd = L"\"" + tool.wstring() + L"\" -i \"" + in.wstring() + L"\" -o \"" + out.wstring() + L"\" -n " + model + L" -s 4 -f png -m \"" +
                     (tool.parent_path() / L"models").wstring() + L"\"";
  if (gpu >= 0) cmd += L" -g " + std::to_wstring(gpu);
  cmd += L" -j " + std::to_wstring(usage.jLoad) + L":" + std::to_wstring(usage.jProc) + L":" + std::to_wstring(usage.jSave) + L" -t " + std::to_wstring(usage.tile);
  STARTUPINFOW si = {sizeof si};
  PROCESS_INFORMATION pi = {};
  const std::wstring cwd = in.parent_path().wstring();  // (our own work folder, not the tool's)
  if (!CreateProcessW(tool.wstring().c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, cwd.c_str(), &si, &pi)) {
    std::fwprintf(stderr, L"cannot start %ls (error %lu)\n", tool.c_str(), GetLastError());
    return false;
  }
  std::size_t seen = CountPng(out);
  ULONGLONG last = GetTickCount64();
  while (WaitForSingleObject(pi.hProcess, 500) == WAIT_TIMEOUT) {
    tick();
    const std::size_t now = CountPng(out);
    if (now != seen) seen = now, last = GetTickCount64();
    else if (GetTickCount64() - last > kToolStallMs) {
      std::fwprintf(stderr, L"%ls produced no new result for %llu s: stopped (the rest uses Lanczos)\n", tool.filename().c_str(), kToolStallMs / 1000);
      TerminateProcess(pi.hProcess, 1);
      WaitForSingleObject(pi.hProcess, 5000);
      stalled = true;
      break;
    }
  }
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  if (!stalled && code != 0) std::fwprintf(stderr, L"%ls ended with code %lu\n", tool.filename().c_str(), code);
  return !stalled && code == 0;
}

struct Job {
  std::wstring name;
  std::uint32_t w = 0, h = 0;
  std::vector<std::uint32_t> bgra;
};

// --upgrade: the scale of an existing replacement (its PNG header against the size in its name), 0 when it cannot be told.
std::uint32_t FileScale(const fs::path& file, const std::wstring& name) {
  unsigned w = 0, h = 0;
  const std::size_t dash = name.find(L'-');
  if (dash == std::wstring::npos || std::swscanf(name.c_str() + dash + 1, L"%ux%u", &w, &h) != 2) return 0;
  std::FILE* f = _wfopen(file.c_str(), L"rb");
  if (!f) return 0;
  unsigned char hdr[24] = {};
  const bool ok = std::fread(hdr, 1, sizeof hdr, f) == sizeof hdr && std::memcmp(hdr + 12, "IHDR", 4) == 0;
  std::fclose(f);
  if (!ok) return 0;
  const auto be = [&](int at) { return static_cast<std::uint32_t>(hdr[at]) << 24 | static_cast<std::uint32_t>(hdr[at + 1]) << 16 | static_cast<std::uint32_t>(hdr[at + 2]) << 8 | hdr[at + 3]; };
  return texpack::ReplacementScale(be(16), be(20), w, h);
}

// ---- --extract (ADR 0026): the game's own textures, as the GS decodes them, straight from the disc's texture packs ----
std::uint64_t Fnv1a(const std::uint8_t* p, std::size_t n, std::uint64_t h = 0xCBF29CE484222325ull) {
  for (std::size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
  return h;
}

// What the manifest remembers of the disc: the size of ZZDATA.BIN and a hash of ZDIR.BIN.
std::string DiscFingerprint(const fs::path& root) {
  std::error_code ec;
  const std::uint64_t size = fs::file_size(root / L"NFSHP2" / L"ZZDATA.BIN", ec);
  std::uint64_t h = 0xCBF29CE484222325ull;
  if (std::FILE* f = _wfopen((root / L"NFSHP2" / L"ZDIR.BIN").c_str(), L"rb")) {
    std::uint8_t buf[65536];
    for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) h = Fnv1a(buf, n, h);
    std::fclose(f);
  }
  char s[64];
  std::snprintf(s, sizeof s, "%llu-%016llX", static_cast<unsigned long long>(size), static_cast<unsigned long long>(h));
  return s;
}

std::string ReadIniValue(const fs::path& file, const char* key) {
  std::FILE* f = _wfopen(file.c_str(), L"rb");
  if (!f) return {};
  char line[512];
  const std::size_t klen = std::strlen(key);
  std::string out;
  while (std::fgets(line, sizeof line, f))
    if (std::strncmp(line, key, klen) == 0 && line[klen] == '=') {
      out = line + klen + 1;
      while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
      break;
    }
  std::fclose(f);
  return out;
}

// hp2-texup --extract <disc folder> <out folder> [--progress] [--threads N] [--oracle <folder of PNGs named by hash>]
// Every texture of the disc's texture packs once (identical pictures once), as <key>-<w>x<h>.png at 1x. The key is texpack::Hash
// of the decoded texels: of the whole GS texture, or - for the textures smaller than the power-of-two GS texture they live in
// (the 512x320 car skins) - of the picture alone (the crop key; the file name carries the picture's size). Resumable: files that
// exist are kept; <out>\manifest.ini says it is complete for this disc, and then nothing is done.
int RunExtract(int argc, wchar_t** argv) {
  if (argc < 4) {
    std::fwprintf(stderr, L"usage: hp2-texup --extract <disc folder> <out folder> [--progress] [--threads N] [--oracle <png folder>]\n");
    return 2;
  }
  const fs::path disc = fs::absolute(argv[2]), out = fs::absolute(argv[3]);
  bool progress = false;
  unsigned threads = 0;
  fs::path oracle;
  for (int i = 4; i < argc; ++i) {
    const std::wstring a = argv[i];
    if (a == L"--progress") progress = true;
    else if (a == L"--threads" && i + 1 < argc) threads = static_cast<unsigned>(std::wcstoul(argv[++i], nullptr, 10));
    else if (a == L"--oracle" && i + 1 < argc) oracle = argv[++i];
    else {
      std::fwprintf(stderr, L"unknown option %ls\n", a.c_str());
      return 2;
    }
  }
  if (!threads) threads = std::max(1u, std::thread::hardware_concurrency() > 1 ? std::thread::hardware_concurrency() - 1 : 1u);
  std::error_code ec;
  const std::string fingerprint = DiscFingerprint(disc);
  const fs::path manifest = out / L"manifest.ini";
  if (oracle.empty() && ReadIniValue(manifest, "version") == "1" && ReadIniValue(manifest, "disc") == fingerprint) {
    if (progress) std::wprintf(L"progress 1 1\n");
    std::wprintf(L"hp2-texup: textures of this disc already extracted (%hs)\n", ReadIniValue(manifest, "count").c_str());
    return 0;
  }
  std::unique_ptr<hp2::ZFileset> set;
  try {
    set = std::make_unique<hp2::ZFileset>(hp2::ZFileset::open(disc));
  } catch (const std::exception& e) {
    std::fwprintf(stderr, L"cannot read the disc in %ls: %hs\n", disc.c_str(), e.what());
    return 1;
  }
  fs::create_directories(out, ec);
  std::vector<const hp2::Entry*> work;
  for (const hp2::Entry& e : set->entries()) {
    const std::string_view kind = e.kind.id;
    if (e.record.size == 0 || e.duplicate_of) continue;
    if (kind == "texture-pack" || kind == "bundle" || kind == "bundle-lzc") work.push_back(&e);
  }
  struct Shared {
    std::mutex m;
    std::unordered_set<std::uint64_t> seen, fullKeys, cropKeys;
    std::set<std::pair<std::uint64_t, std::uint64_t>> shapes;  // (tw << 32 | th, w << 32 | h)
    std::size_t written = 0, kept = 0, records = 0, skipped = 0, done = 0;
  } sh;
  std::mutex readMutex;
  std::atomic<std::size_t> next{0};
  const auto worker = [&] {
    std::vector<std::uint32_t> rgba;
    std::vector<std::uint32_t> bgra;
    for (;;) {
      const std::size_t i = next.fetch_add(1);
      if (i >= work.size()) return;
      const hp2::Entry& e = *work[i];
      hp2::Bytes data;
      try {
        {
          std::lock_guard<std::mutex> lock(readMutex);
          data = set->read(e);
        }
        if (e.kind.id == "bundle-lzc") data = hp2::lzc_decompress(data);
      } catch (const std::exception& ex) {
        std::fwprintf(stderr, L"cannot read %hs: %hs\n", e.name.c_str(), ex.what());
        std::lock_guard<std::mutex> lock(sh.m);
        ++sh.skipped;
        ++sh.done;
        continue;
      }
      for (const std::size_t at : hp2::find_tpks(data))
        for (const hp2::TpkTexture& t : hp2::parse_tpk(data, at)) {
          if (!hp2::decode_tpk_texture(data, t, rgba)) {
            std::fwprintf(stderr, L"skipped %hs in %hs: format 0x%02X (%hux%hu) not covered\n", t.name.c_str(), e.name.c_str(), t.psm, static_cast<unsigned short>(t.w), static_cast<unsigned short>(t.h));
            std::lock_guard<std::mutex> lock(sh.m);
            ++sh.records;
            ++sh.skipped;
            continue;
          }
          const std::uint64_t key = texpack::Hash(rgba.data(), t.w, t.h);
          bool fresh;
          {
            std::lock_guard<std::mutex> lock(sh.m);
            ++sh.records;
            fresh = sh.seen.insert(key).second;
            if (fresh) (t.cropped() ? sh.cropKeys : sh.fullKeys).insert(key);
            if (t.cropped()) sh.shapes.insert({static_cast<std::uint64_t>(t.tw) << 32 | t.th, static_cast<std::uint64_t>(t.w) << 32 | t.h});
          }
          if (!fresh) continue;
          const fs::path file = out / texpack::DumpName(key, t.w, t.h);
          std::error_code fec;
          if (fs::exists(file, fec)) {
            std::lock_guard<std::mutex> lock(sh.m);
            ++sh.kept;
            continue;
          }
          bgra.resize(rgba.size());
          for (std::size_t p = 0; p < rgba.size(); ++p) {  // RGBA (GS alpha) -> BGRA (file alpha), as the game's dump writes it
            const std::uint32_t v = rgba[p];
            bgra[p] = ((v >> 16) & 0xFF) | (v & 0xFF00) | ((v & 0xFF) << 16) | (static_cast<std::uint32_t>(texpack::AlphaToFile(v >> 24)) << 24);
          }
          const bool ok = texpack::WritePng(file.wstring(), t.w, t.h, bgra);
          std::lock_guard<std::mutex> lock(sh.m);
          if (ok) ++sh.written;
          else {
            ++sh.skipped;
            std::fwprintf(stderr, L"cannot write %ls\n", file.c_str());
          }
        }
      std::lock_guard<std::mutex> lock(sh.m);
      ++sh.done;
      if (progress) {
        std::wprintf(L"progress %zu %zu\n", sh.done, work.size());
        std::fflush(stdout);
      }
    }
  };
  if (progress) {
    std::wprintf(L"progress 0 %zu\n", work.size());
    std::fflush(stdout);
  }
  {
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < std::min<unsigned>(threads, static_cast<unsigned>(std::max<std::size_t>(1, work.size()))); ++t) pool.emplace_back(worker);
    for (std::thread& t : pool) t.join();
  }
  std::wprintf(L"hp2-texup: %zu records, %zu textures (%zu by their whole GS texture, %zu by picture), %zu written, %zu kept, %zu skipped, %zu crop shapes\n",
               sh.records, sh.seen.size(), sh.fullKeys.size(), sh.cropKeys.size(), sh.written, sh.kept, sh.skipped, sh.shapes.size());
  if (!oracle.empty()) {  // developer check: a Collect dump's files (named by the whole GS texture's hash) against the keys made here
    std::size_t total = 0, byFull = 0, byCrop = 0;
    for (const auto& f : fs::directory_iterator(oracle, ec)) {
      std::uint64_t hash = 0;
      const std::wstring name = f.path().filename().wstring();
      if (f.path().extension() != L".png" || !texpack::ParseName(name, hash)) continue;
      ++total;
      if (sh.fullKeys.count(hash)) {
        ++byFull;
        continue;
      }
      unsigned W = 0, H = 0;
      if (!texcache::ParseSize(name, W, H)) continue;
      std::uint32_t iw = 0, ih = 0;
      std::vector<std::uint32_t> img;
      bool loaded = false, hit = false;
      for (const auto& [shape, pic] : sh.shapes) {
        if (shape != (static_cast<std::uint64_t>(W) << 32 | H)) continue;
        if (!loaded) {
          loaded = true;
          if (!texpack::ReadPng(f.path().wstring(), iw, ih, img) || iw != W || ih != H) break;
          for (std::uint32_t& v : img) v = ((v >> 16) & 0xFF) | (v & 0xFF00) | ((v & 0xFF) << 16) | (texpack::AlphaFromFile(v >> 24) << 24);
        }
        const std::uint32_t cw = static_cast<std::uint32_t>(pic >> 32), ch = static_cast<std::uint32_t>(pic);
        std::vector<std::uint32_t> crop(static_cast<std::size_t>(cw) * ch);
        for (std::uint32_t y = 0; y < ch; ++y) std::memcpy(&crop[static_cast<std::size_t>(y) * cw], &img[static_cast<std::size_t>(y) * iw], static_cast<std::size_t>(cw) * 4);
        if (sh.cropKeys.count(texpack::Hash(crop.data(), cw, ch))) {
          hit = true;
          break;
        }
      }
      if (hit) ++byCrop;
    }
    std::wprintf(L"oracle: %zu/%zu full %zu crop %zu\n", byFull + byCrop, total, byFull, byCrop);
    return 0;
  }
  if (!sh.seen.empty()) {  // (complete for this disc: a rerun does nothing; skipped records are noted, they would fail again)
    std::FILE* f = _wfopen(manifest.c_str(), L"wb");
    if (f) {
      std::fprintf(f, "[extract]\nversion=1\ncount=%zu\ndisc=%s\ncrop_shapes=%zu\nskipped=%zu\n", sh.seen.size(), fingerprint.c_str(), sh.shapes.size(), sh.skipped);
      std::fclose(f);
    }
  }
  return sh.seen.empty() ? 1 : 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc >= 2 && std::wstring(argv[1]) == L"--extract") return RunExtract(argc, argv);
  if (argc >= 2 && std::wstring(argv[1]) == L"--list-gpus") return ListGpus();
  // hp2-texup --prebuild [<textures folder>] [--rgba8] [--threads N] [--progress] [--check]: the prepared texture cache
  // (ADR 0024) from <textures folder>\replace (default: HP2_TEX_DIR, else the textures folder next to this program).
  if (argc >= 2 && std::wstring(argv[1]) == L"--prebuild") {
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const wchar_t* dir = _wgetenv(L"HP2_TEX_DIR");
    return texcache::RunCli(argc, argv, 2, dir && *dir ? fs::path(dir) : fs::path(self).parent_path() / L"textures");
  }
  if (argc < 3) {
    std::fwprintf(stderr, L"usage: hp2-texup <dump folder> <replace folder> [--scale 2|4|8] [--filter lanczos|nearest|flat|esrgan|auto] [--tool <exe>] "
                          L"[--tool-gpu <auto|fast|N>] [--model <name>] [--only <hash prefix>] [--force] [--upgrade] [--mark] [--classify] [--coverage] [--progress] [--usage <maximum|high|balanced|moderate|low|background>] [--threads N]\n");
    return 2;
  }
  const fs::path in = fs::absolute(argv[1]), out = fs::absolute(argv[2]);  // (the upscaler runs in its work folder)
  std::uint32_t scale = 4;
  std::wstring filter = L"lanczos", only, model = L"realesrgan-x4plus", toolGpu, usageKey;
  unsigned threadsArg = 0;
  fs::path tool;
  bool force = false, mark = false, classify = false, coverage = false, progress = false, upgrade = false;
  for (int i = 3; i < argc; ++i) {
    const std::wstring a = argv[i];
    if (a == L"--scale" && i + 1 < argc) scale = static_cast<std::uint32_t>(std::wcstoul(argv[++i], nullptr, 10));
    else if (a == L"--filter" && i + 1 < argc) filter = argv[++i];
    else if (a == L"--tool" && i + 1 < argc) tool = argv[++i];
    else if (a == L"--model" && i + 1 < argc) model = argv[++i];
    else if (a == L"--tool-gpu" && i + 1 < argc) toolGpu = argv[++i];
    else if (a == L"--only" && i + 1 < argc) only = argv[++i];
    else if (a == L"--usage" && i + 1 < argc) usageKey = argv[++i];
    else if (a == L"--threads" && i + 1 < argc) threadsArg = static_cast<unsigned>(std::wcstoul(argv[++i], nullptr, 10));
    else if (a == L"--force") force = true;
    else if (a == L"--upgrade") upgrade = true;
    else if (a == L"--mark") mark = true;
    else if (a == L"--classify") classify = true;
    else if (a == L"--coverage") coverage = true;
    else if (a == L"--progress") progress = true;
    else {
      std::fwprintf(stderr, L"unknown option %ls\n", a.c_str());
      return 2;
    }
  }
  if (filter != L"lanczos" && filter != L"nearest" && filter != L"flat" && filter != L"esrgan" && filter != L"auto") {
    std::fwprintf(stderr, L"--filter must be lanczos, nearest, flat, esrgan or auto\n");
    return 2;
  }
  const bool ml = filter == L"esrgan" || filter == L"auto";
  if (!toolGpu.empty() && toolGpu != L"auto" && toolGpu != L"fast" && toolGpu.find_first_not_of(L"0123456789") != std::wstring::npos) {
    std::fwprintf(stderr, L"--tool-gpu must be auto, fast or a device number\n");
    return 2;
  }
  if (scale != 2 && scale != 4 && scale != 8) {
    std::fwprintf(stderr, L"--scale must be 2, 4 or 8\n");
    return 2;
  }
  std::error_code ec;
  if (ml && !classify && !fs::is_regular_file(tool, ec)) {
    std::fwprintf(stderr, L"--filter %ls needs --tool <path of realesrgan-ncnn-vulkan.exe>\n", filter.c_str());
    return 2;
  }
  // Hardware usage (hd_gen_usage.h): threads of the parallel stages, the process priority (the upscaler inherits it)
  const hw::GenUsage usageKind = hw::ParseGenUsage(usageKey.c_str());
  const unsigned cores = hw::PhysicalCores();
  const unsigned threads = threadsArg ? threadsArg : hw::GenPresetFor(usageKind, cores, 0).threads;
  if (!classify && !coverage) SetPriorityClass(GetCurrentProcess(), hw::GenPresetFor(usageKind, cores, 0).priorityClass);
  if (coverage) {  // (file alpha 128 = GS alpha 64: half opacity)
    const auto share = [](const std::uint32_t* t, std::size_t n) {
      std::size_t k = 0;
      for (std::size_t i = 0; i < n; ++i) k += (t[i] >> 24) >= 128 ? 1 : 0;
      return n ? static_cast<double>(k) / static_cast<double>(n) : 0.0;
    };
    double worst = 0;
    int cut = 0;
    for (const auto& f : fs::directory_iterator(in, ec)) {
      std::uint64_t hash = 0;
      const std::wstring name = f.path().filename().wstring();
      if (!f.is_regular_file() || !texpack::ParseName(name, hash) || !fs::exists(out / name, ec)) continue;
      std::uint32_t w = 0, h = 0, rw = 0, rh = 0;
      std::vector<std::uint32_t> orig, rep;
      if (!texpack::ReadPng(f.path().wstring(), w, h, orig) || !texpack::ReadPng((out / name).wstring(), rw, rh, rep)) continue;
      const double o = share(orig.data(), orig.size());
      if (o < 0.05 || o > 0.95) continue;  // (no cut-out: opaque or nearly empty)
      texpack::Image img;
      img.w = rw;
      img.h = rh;
      img.scale = texpack::ReplacementScale(rw, rh, w, h);
      if (!img.scale) continue;
      img.texels = std::move(rep);
      texpack::BuildMips(img);
      std::wprintf(L"%ls\toriginal %.3f", name.c_str(), o);
      std::size_t at = 0;
      for (std::uint32_t l = 0; l < img.levels; ++l) {
        const std::size_t n = static_cast<std::size_t>(std::max(1u, img.w >> l)) * std::max(1u, img.h >> l);
        const double c = share(img.texels.data() + at, n);
        std::wprintf(L"\tlevel %u %.3f", l, c);
        worst = std::max(worst, std::abs(c - o));
        at += n;
      }
      std::wprintf(L"\n");
      ++cut;
    }
    std::wprintf(L"hp2-texup: %d cut-out texture(s), largest coverage difference %.3f\n", cut, worst);
    return 0;
  }
  if (!classify) {
    fs::create_directories(out, ec);
    // leftovers of an interrupted run (our own temporary files): half-written "*.png.part" and the work folders
    std::vector<fs::path> stale;
    for (const auto& f : fs::directory_iterator(out, ec)) {
      const std::wstring n = f.path().filename().wstring();
      if ((f.is_directory(ec) && n.rfind(L".texup-work", 0) == 0) || (n.size() > 9 && n.compare(n.size() - 9, 9, L".png.part") == 0))
        stale.push_back(f.path());
    }
    for (const fs::path& s : stale) fs::remove_all(s, ec);
  }

  const auto finish = [&](const std::wstring& name, std::vector<std::uint32_t> big, std::uint32_t bw, std::uint32_t bh) {
    if (mark) texup::Mark(big, bw, bh, scale * 2);
    if (texpack::WritePng((out / name).wstring(), bw, bh, big)) return true;
    std::fwprintf(stderr, L"cannot write %ls\n", (out / name).c_str());
    return false;
  };
  int made = 0, kept = 0, failed = 0, rejected = 0, tiny = 0, fewColour = 0, glyphs = 0;
  std::vector<Job> forTool;
  // --progress: the textures that need work (the rest are kept), counted first
  std::size_t total = 0, done = 0, shown = static_cast<std::size_t>(-1);
  const auto report = [&](std::size_t d) {
    if (!progress || d == shown) return;
    shown = d;
    std::wprintf(L"progress %zu %zu\n", d, total);
    std::fflush(stdout);
  };
  if (progress && !classify)
    for (const auto& f : fs::directory_iterator(in, ec)) {
      const std::wstring name = f.path().filename().wstring();
      std::uint64_t hash = 0;
      if (!f.is_regular_file() || f.path().extension() != L".png" || !texpack::ParseName(name, hash)) continue;
      if (!only.empty() && _wcsnicmp(name.c_str(), only.c_str(), only.size()) != 0) continue;
      if (force || !fs::exists(out / name, ec)) ++total;
      else if (upgrade) {
        const std::uint32_t had = FileScale(out / name, name);
        if (had && had < scale) ++total;
      }
    }
  report(0);
  // The work list (decided on this thread: the order and the --upgrade archive copies), then the pool makes each texture on its own.
  // Every texture's result depends on its own pixels only and goes to its own file or slot, so the output is the same whatever the
  // number of threads and the scheduling (the tests compare it with the one-thread run byte for byte).
  struct Cand {
    std::wstring name;
    fs::path file;
  };
  std::vector<Cand> cands;
  for (const auto& f : fs::directory_iterator(in, ec)) {
    const std::wstring name = f.path().filename().wstring();
    std::uint64_t hash = 0;
    if (!f.is_regular_file() || f.path().extension() != L".png" || !texpack::ParseName(name, hash)) continue;
    if (!only.empty() && _wcsnicmp(name.c_str(), only.c_str(), only.size()) != 0) continue;
    if (!classify && !force && fs::exists(out / name, ec)) {
      const std::uint32_t had = upgrade ? FileScale(out / name, name) : 0;
      if (!had || had >= scale) {
        ++kept;
        continue;
      }
      // --upgrade: a lower-scale file is made again; the old one is first copied (never deleted) to <textures>\archive\<k>x
      const fs::path dir = (out.has_filename() ? out : out.parent_path()).parent_path() /L"archive" / (std::to_wstring(had) + L"x");
      fs::create_directories(dir, ec);
      fs::path to = dir / name;
      for (int n = 1; fs::exists(to, ec); ++n) to = dir / (fs::path(name).stem().wstring() + L"-" + std::to_wstring(n) + L".png");
      fs::copy_file(out / name, to, fs::copy_options::overwrite_existing, ec);
      if (ec) {
        std::fwprintf(stderr, L"cannot copy %ls to the archive: kept\n", name.c_str());
        ++kept;
        continue;
      }
    }
    cands.push_back({name, f.path()});
  }
  struct Slot {
    bool toTool = false;
    Job job;
    std::wstring text;  // --classify: the line of this texture (printed in order afterwards)
  };
  std::vector<Slot> slots(cands.size());
  std::mutex mx;  // the counters, the progress line
  const auto bump = [&](int& counter) {
    std::lock_guard<std::mutex> lock(mx);
    ++counter;
  };
  const auto step = [&] {
    std::lock_guard<std::mutex> lock(mx);
    report(++done);
  };
  const std::uint64_t ram = hw::InstalledRam();
  hw::ParallelForIndex(cands.size(), hw::StageThreads(threads, 1024ull * 1024 * scale * scale * 16, ram), [&](std::size_t i) {
    const std::wstring& name = cands[i].name;
    Job job;
    job.name = name;
    if (!texpack::ReadPng(cands[i].file.wstring(), job.w, job.h, job.bgra)) {
      std::fwprintf(stderr, L"cannot read %ls\n", name.c_str());
      bump(failed);
      step();
      return;
    }
    texup::KindStats st;
    const texup::Kind kind = texup::Classify(job.bgra, job.w, job.h, &st);
    if (classify) {
      wchar_t line[1024];
      const int n = std::swprintf(line, 1024, L"%ls\t%ls\tequal neighbours %.2f\ttransparent %.2f\tpartly %.2f\t%ls\n", name.c_str(),
                                  kind == texup::Kind::Flat ? L"flat" : L"photo", st.equalNeighbours, st.transparent, st.partial,
                                  texup::IsGlyph(job.bgra, job.w, job.h) ? L"glyph" : L"-");
      if (n > 0) slots[i].text.assign(line, static_cast<std::size_t>(n));
      return;
    }
    if (filter == L"esrgan" || (filter == L"auto" && kind == texup::Kind::Photo)) {
      if (!esrgan::TooSmallForTool(job.w, job.h)) {  // (the tool fails on images under 16 px on a side: Lanczos for them)
        slots[i].toTool = true;
        slots[i].job = std::move(job);
        return;
      }
      bump(tiny);
    }
    std::vector<std::uint32_t> big;
    // flat art of a few colours (fonts, icons): the vector-style upscaler; not applicable (or another filter): Lanczos as before
    // glyph art (anti-aliased fonts and UI text, ADR 0027) first: merged inks, one crisp transition per edge
    const bool glyph = (filter == L"flat" || filter == L"auto") && texup::IsGlyph(job.bgra, job.w, job.h);
    if (glyph && texup::UpscaleGlyph(job.bgra, job.w, job.h, scale, big)) {
      bump(glyphs);
      if (finish(name, std::move(big), job.w * scale, job.h * scale)) bump(made);
      else bump(failed);
      step();
      return;
    }
    if ((filter == L"flat" || filter == L"auto") && kind == texup::Kind::Flat && texup::IsFewColourFlat(job.bgra, job.w, job.h) &&
        texup::UpscaleFewColour(job.bgra, job.w, job.h, scale, big)) {
      bump(fewColour);
      if (finish(name, std::move(big), job.w * scale, job.h * scale)) bump(made);
      else bump(failed);
      step();
      return;
    }
    big = texup::Upscale(job.bgra, job.w, job.h, scale, filter == L"nearest" ? texup::Filter::Nearest : texup::Filter::Lanczos);
    if (filter != L"nearest") big = texup::WithAlpha(big, texup::Upscale(job.bgra, job.w, job.h, scale, texup::Filter::Bilinear));
    if (finish(name, std::move(big), job.w * scale, job.h * scale)) bump(made);
    else bump(failed);
    step();
  });
  for (Slot& sl : slots) {
    if (!sl.text.empty()) std::wprintf(L"%ls", sl.text.c_str());
    if (sl.toTool) forTool.push_back(std::move(sl.job));
  }
  slots.clear();

  int upscaled = 0, retried = 0, fellBack = tiny;
  if (!forTool.empty()) {
    // a work folder of our own next to the results: colour-only inputs (one folder per batch), the tool's outputs (removed afterwards)
    const fs::path work = out / L".texup-work";
    fs::create_directories(work / L"out", ec);
    // GPU path: "auto" = the Safe device (never a CPU one; the Direct3D 12 layer of a card that has both), a number = that device
    int gpu = -1, safeGpu = -1;
    const auto devices = EnumerateGpus();
    if (!toolGpu.empty()) {
      safeGpu = esrgan::ChooseSafe(devices);
      gpu = toolGpu == L"auto" ? safeGpu : toolGpu == L"fast" ? esrgan::ChooseFast(devices) : static_cast<int>(std::wcstol(toolGpu.c_str(), nullptr, 10));
      for (std::size_t i = 0; i < devices.size(); ++i)
        std::wprintf(L"hp2-texup: Vulkan device %zu: %ls (%ls)%ls\n", i, devices[i].name.c_str(), GpuTypeName(devices[i].type), static_cast<int>(i) == gpu ? L" <- used" : L"");
    }
    // The video memory of the device in use bounds one batch (the usage preset's share of what is left after 1 GiB for Windows)
    const int vramDevice = gpu >= 0 ? gpu : esrgan::ChooseSafe(devices);
    const unsigned vramMb = vramDevice >= 0 && static_cast<std::size_t>(vramDevice) < devices.size() ? devices[static_cast<std::size_t>(vramDevice)].vramMb : 0;
    const hw::GenPreset usage = hw::GenPresetFor(usageKind, cores, vramMb);
    std::vector<std::uint64_t> estimates(forTool.size());
    std::uint64_t maxPixels = 1;
    for (std::size_t k = 0; k < forTool.size(); ++k) {
      estimates[k] = hw::ToolEstimateBytes(forTool[k].w, forTool[k].h, usage.tile);
      maxPixels = std::max<std::uint64_t>(maxPixels, static_cast<std::uint64_t>(forTool[k].w) * forTool[k].h);
    }
    const auto batches = hw::PlanBatches(estimates, static_cast<std::uint64_t>(usage.vramBudgetMb) << 20);
    const unsigned toolThreads = hw::StageThreads(threads, maxPixels * 16 * std::max<std::uint64_t>(16, static_cast<std::uint64_t>(scale) * scale), ram);
    std::wprintf(L"hp2-texup: %zu texture(s) through %ls (%ls, GPU %ls), %zu batch(es), usage %ls: %u thread(s), %u MB, -j %d:%d:%d -t %d...\n", forTool.size(),
                 tool.filename().c_str(), model.c_str(), gpu >= 0 ? std::to_wstring(gpu).c_str() : L"chosen by the tool", batches.size(),
                 hw::GenUsageKey(usageKind), threads, usage.vramBudgetMb, usage.jLoad, usage.jProc, usage.jSave, usage.tile);
    // (progress while the tool runs: the results it has written so far)
    const std::size_t before = done;
    const auto polled = [&] {
      if (!progress) return;
      report(before + std::min(CountPng(work / L"out"), forTool.size()));
    };
    // The model sometimes writes black (or nearly black) images and still succeeds (149 of 402 in one run, drawn as black
    // hillsides): its result must keep the brightness of a plain Lanczos enlargement, or it is not used.
    enum class Got { Ok, Missing, Rejected };
    struct Outcome {
      Got got = Got::Missing;
      std::vector<std::uint32_t> rgb;  // the model's 4x colour
    };
    std::vector<Outcome> res(forTool.size());
    const auto judge = [&](std::size_t k, const fs::path& file) {
      const Job& j = forTool[k];
      std::uint32_t rw = 0, rh = 0;
      std::vector<std::uint32_t> rgb;
      if (!texpack::ReadPng(file.wstring(), rw, rh, rgb) || rw != j.w * 4 || rh != j.h * 4) return Got::Missing;
      const std::vector<std::uint32_t> plain = texup::Upscale(j.bgra, j.w, j.h, 4, texup::Filter::Lanczos);
      const auto brightness = [&](const std::vector<std::uint32_t>& img) {
        double sum = 0, n = 0;
        for (std::size_t i = 0; i < img.size(); ++i)
          if (plain[i] >> 24) sum += ((img[i] >> 16) & 0xFF) + ((img[i] >> 8) & 0xFF) + (img[i] & 0xFF), n += 3;
        return n ? sum / n : 0.0;
      };
      const double want = brightness(plain), got = brightness(rgb);
      if (want > 16 && (got < want * 0.6 || got > want * 1.6 + 16)) {
        std::fwprintf(stderr, L"model result for %ls rejected (brightness %.0f, expected about %.0f)\n", j.name.c_str(), got, want);
        return Got::Rejected;
      }
      res[k].rgb = std::move(rgb);
      return Got::Ok;
    };
    // the colour-only input of texture k, written whole under a temporary name and renamed (texpack::WritePng)
    const auto writeInput = [&](const fs::path& dir, std::size_t k) {
      const Job& j = forTool[k];
      if (!texpack::WritePng((dir / j.name).wstring(), j.w, j.h, texup::OpaqueFilled(j.bgra, j.w, j.h))) bump(failed);
    };
    // main pass, one tool run per batch (the batch is sized by the video memory budget: the shaders are not rebuilt per texture); a stall
    // or a failed run is final: what it did not write goes to Lanczos (never hang, never loop on a sick GPU)
    bool stalled = false, toolFailed = false;
    for (std::size_t b = 0; b < batches.size() && !toolFailed; ++b) {
      const auto [first, last] = batches[b];
      const fs::path batchIn = work / (L"in-" + std::to_wstring(b));
      fs::create_directories(batchIn, ec);
      hw::ParallelForIndex(last - first, toolThreads, [&](std::size_t n) { writeInput(batchIn, first + n); });
      if (!RunTool(tool, model, gpu, usage, batchIn, work / L"out", polled, stalled)) {
        std::wprintf(L"hp2-texup: the upscaler %ls; the textures without a result use Lanczos\n", stalled ? L"stopped answering" : L"failed");
        toolFailed = true;
      }
      fs::remove_all(batchIn, ec);  // (only this run's own work files)
    }
    hw::ParallelForIndex(forTool.size(), toolThreads, [&](std::size_t k) { res[k].got = judge(k, work / L"out" / forTool[k].name); });
    std::vector<std::size_t> again;
    for (std::size_t k = 0; k < forTool.size(); ++k)
      if (res[k].got == Got::Rejected) again.push_back(k), ++rejected;
    // retry the rejected ones in batches of at most 16 on the Safe device (not when this pass already was it)
    if (!again.empty() && safeGpu >= 0 && safeGpu != gpu && !stalled) {
      std::wprintf(L"hp2-texup: %zu rejected result(s) again on GPU %d in batches of %zu\n", again.size(), safeGpu, esrgan::kRetryBatch);
      bool dead = false;
      int n = 0;
      for (const auto& [b, e] : esrgan::Batches(again.size())) {
        if (dead) break;
        const fs::path rin = work / (L"retry-in-" + std::to_wstring(n)), rout = work / (L"retry-out-" + std::to_wstring(n));
        ++n;
        fs::create_directories(rin, ec);
        fs::create_directories(rout, ec);
        hw::ParallelForIndex(e - b, toolThreads, [&](std::size_t i) { writeInput(rin, again[b + i]); });
        retried += static_cast<int>(e - b);
        bool st = false;
        RunTool(tool, model, safeGpu, usage, rin, rout, polled, st);
        dead = st;
        hw::ParallelForIndex(e - b, toolThreads, [&](std::size_t i) { res[again[b + i]].got = judge(again[b + i], rout / forTool[again[b + i]].name); });
      }
    }
    // the last stage: colour restore, enlargement to the asked scale, alpha, the file
    hw::ParallelForIndex(forTool.size(), toolThreads, [&](std::size_t k) {
      const Job& j = forTool[k];
      std::uint32_t rw = j.w * 4, rh = j.h * 4;
      std::vector<std::uint32_t> rgb = std::move(res[k].rgb);
      if (res[k].got == Got::Ok) {
        bump(upscaled);
      } else {
        std::fwprintf(stderr, L"%ls: %ls: Lanczos instead\n", j.name.c_str(), res[k].got == Got::Missing ? L"no 4x result" : L"result rejected");
        rgb = texup::Upscale(j.bgra, j.w, j.h, 4, texup::Filter::Lanczos);
        bump(fellBack);
      }
      std::vector<std::uint32_t> big;
      if (scale == 8)  // the model's 4x result, then 2x Lanczos; alpha straight to 8x
        big = texup::WithAlpha(texup::Upscale(rgb, rw, rh, 2, texup::Filter::Lanczos), texup::Upscale(j.bgra, j.w, j.h, 8, texup::Filter::Bilinear));
      else {
        big = texup::WithAlpha(rgb, texup::Upscale(j.bgra, j.w, j.h, 4, texup::Filter::Bilinear));
        if (scale == 2) big = texup::Half(big, rw, rh);
      }
      if (finish(j.name, std::move(big), j.w * scale, j.h * scale)) bump(made);
      else bump(failed);
    });
    fs::remove_all(work, ec);  // (only this run's own work files)
    done = before + forTool.size();
  }
  if (!classify && (filter == L"flat" || filter == L"auto")) {
    // The glyph list (ADR 0027): the hashes of the glyph textures (made now or kept from before), one per line, for the runtime's text
    // path. <replace folder>/glyphs.txt; --only limits it like everything else.
    std::vector<std::uint64_t> list;
    for (const auto& f : fs::directory_iterator(in, ec)) {
      const std::wstring name = f.path().filename().wstring();
      std::uint64_t hash = 0;
      if (!f.is_regular_file() || f.path().extension() != L".png" || !texpack::ParseName(name, hash)) continue;
      if (!only.empty() && _wcsnicmp(name.c_str(), only.c_str(), only.size()) != 0) continue;
      std::uint32_t gw = 0, gh = 0;
      std::vector<std::uint32_t> px;
      if (texpack::ReadPng(f.path().wstring(), gw, gh, px) && texup::IsGlyph(px, gw, gh)) list.push_back(hash);
    }
    std::sort(list.begin(), list.end());
    list.erase(std::unique(list.begin(), list.end()), list.end());
    if (std::FILE* gf = _wfopen((out / L"glyphs.txt").c_str(), L"wb")) {
      for (const std::uint64_t hash : list) std::fprintf(gf, "%016llX\n", static_cast<unsigned long long>(hash));
      std::fclose(gf);
      std::wprintf(L"hp2-texup: %zu glyph texture(s) listed in glyphs.txt (%d made now)\n", list.size(), glyphs);
    }
  }
  if (!forTool.empty() || tiny > 0)
    std::wprintf(L"hp2-texup: %d textures upscaled with Real-ESRGAN, %d retried, %d fell back to Lanczos, %d few-colour flat\n", upscaled, retried, fellBack, fewColour);
  else if (fewColour > 0)
    std::wprintf(L"hp2-texup: %d few-colour flat texture(s) upscaled with the vector-style filter\n", fewColour);
  report(total);
  if (!classify) std::wprintf(L"hp2-texup: %d made, %d kept (already there), %d failed, %d model results rejected\n", made, kept, failed, rejected);
  return failed ? 1 : 0;
}
