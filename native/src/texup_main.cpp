// hp2-texup: makes a texture pack from the textures the game dumped (ADR 0018), on the player's PC.
//   hp2-texup <dump folder> <replace folder> [--scale 2|4|8] [--upgrade] [--filter lanczos|nearest|flat|esrgan|auto] [--tool <exe>]
//             [--method standard|balanced|nomos|lanczos] [--models-dir <dir>] [--retry-model-change] (upscale_method.h)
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
// --tool-gpu auto|fast|N: the tool's -g. auto (v0.5.4) = the fastest native discrete GPU (~17x the Direct3D 12 layer), validated by
// the run itself (probe); tool failure/stall or >= 25% black results => the affected textures are redone on the Safe device (the D3D12
// layer), the verdict is kept per machine+GPU+driver in <textures>\gpu-verdict.ini; never a CPU device. fast = the native discrete GPU,
// N = that device number (--list-gpus shows them). Results the brightness guard rejects are retried on the Safe device in batches
// of 16, then Lanczos; images under 16 px never go to the tool; a tool that writes nothing new for 120 s is stopped (the rest: Lanczos).
// --upgrade: files in the replace folder at a lower scale than --scale are made again; the old ones are moved (never deleted)
// to <replace folder>\..\_to_delete\<k>x.
// --retry-low-quality (needs a model filter): textures whose result exists are made again when <replace folder>\.quality (hd_quality.h:
// one record per texture: scale, class, result, device) says the result is weak (lower scale, Lanczos fallback, rejected/missing
// model result, Lanczos by choice on a photo) or has no record at all; the old file goes to _to_delete\<k>x first. Without the flag
// existing files are kept as before. .quality is written once at the end, and only when it changed.
// --mark draws a magenta frame (tests: a replaced texture is easy to see); --classify only lists each texture's kind;
// --coverage only compares existing replacements with their originals: the share of texels an alpha test at half opacity
// keeps, in the original and in each mip level the game would draw (cut-out foliage must not thin out or thicken).
// --progress also prints "hp2-texup: plan ..." once and throttled "hp2-texup: work ..." lines (hd_progress.h) for an accurate ETA.
// --progress prints "progress <done> <total>" lines (flushed) as textures complete, for a front end (the launcher). Every
// result file is written whole under a temporary name and renamed (texpack::WritePng), so an interrupted run leaves no
// half image that a rerun would keep (only "*.png.part" files, which nothing reads).
#include "esrgan_policy.h"
#include "glyph_shape.h"
#include "hd_gen_pipeline.h"
#include "hd_gen_stream.h"
#include "hd_gen_usage.h"
#include "hd_progress.h"
#include "hd_quality.h"
#include "hwinfo.h"
#include "logo_art.h"
#include "logo_geom.h"
#include "tex_cache.h"
#include "texup_health.h"
#include "texture_pack.h"
#include "upscale.h"
#include "upscale_method.h"
#include "upscale_overrides.h"
#include "userdata.h"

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
#include <optional>
#include <set>
#include <string_view>
#include <thread>
#include <unordered_map>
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
          std::memcpy(&g.driver, buf + 4, 4);  // driverVersion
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

// The consolidated summary goes out in ONE write (console: WriteConsoleW; a pipe or file: UTF-8 through WriteFile), after what the
// CRT buffered so far, so a launcher that logs line by line gets it whole and in order.
void WriteWholeToStdout(const std::wstring& text) {
  std::fflush(stdout);
  std::fflush(stderr);
  const HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
  if (!h || h == INVALID_HANDLE_VALUE || text.empty()) return;
  DWORD mode = 0, written = 0;
  if (GetConsoleMode(h, &mode)) {
    WriteConsoleW(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    return;
  }
  const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
  if (n <= 0) return;
  std::string utf8(static_cast<std::size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), utf8.data(), n, nullptr, nullptr);
  WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
}

// Background preset: the tool's I/O priority low (NtSetInformationProcess ProcessIoPriority = 33, IoPriorityLow = 1) and its memory
// priority very low. Best effort: a refusal changes nothing else.
void SetChildBackgroundIo(HANDLE process) {
  using NtSet = LONG(__stdcall*)(HANDLE, int, void*, ULONG);
  if (const HMODULE nt = GetModuleHandleW(L"ntdll.dll"))
    if (const auto set = reinterpret_cast<NtSet>(reinterpret_cast<void*>(GetProcAddress(nt, "NtSetInformationProcess")))) {
      ULONG io = 1;
      set(process, 33, &io, sizeof io);
    }
  MEMORY_PRIORITY_INFORMATION mem = {MEMORY_PRIORITY_VERY_LOW};
  SetProcessInformation(process, ProcessMemoryPriority, &mem, sizeof mem);
}

std::atomic<int> g_toolSpawns{0};  // tool processes started (summary)

// What the running tool's output says about its health (see texup_health.h). `failures` counts failing lines of the CURRENT run;
// `hold` keeps the consumer from taking results while a failed run's outputs are being discarded.
struct ToolHealth {
  std::atomic<int> failures{0};
  std::atomic<bool> hold{false};
  std::atomic<int> totalFailures{0};  // over the whole hp2-texup run (log)
};

// Runs the upscaler on every PNG of `in`, results into `out` (gpu >= 0: its -g). Its window is hidden; waits for it (calling
// `tick` about twice a second meanwhile). Watchdog: if no new result file appears for 120 s the tool (our child only) is
// terminated. `stalled` is set then; false is returned for a stall or a non-zero exit.
// The tool's stderr+stdout go through a pipe read by a thread into a bounded monitor (texup_health.h): the first failing line
// (vkQueueSubmit failed -4 ...) sets health.failures and the tool is stopped at once, because it keeps EXITING 0 and writing
// garbage after a lost device. false is returned then too.
bool RunTool(const fs::path& tool, const std::wstring& model, const fs::path& modelsDir, int gpu, const hw::GenPreset& usage, const fs::path& in, const fs::path& out,
             const std::function<void()>& tick, bool& stalled, ToolHealth& health) {
  stalled = false;
  health.failures = 0;
  std::wstring cmd = L"\"" + tool.wstring() + L"\" -i \"" + in.wstring() + L"\" -o \"" + out.wstring() + L"\" -n " + model + L" -s 4 -f png -m \"" +
                     modelsDir.wstring() + L"\"";
  if (gpu >= 0) cmd += L" -g " + std::to_wstring(gpu);
  // -j: Maximum is 4:4:6. docs/research/texture-batching-benchmark.md: device lost showed up in 2 of 4 runs of 4:4:6, but 1:2:2 and
  // 2:4:2 were worse on the one machine measured; retuning the profile needs a GPU test (not done here).
  cmd += L" -j " + std::to_wstring(usage.jLoad) + L":" + std::to_wstring(usage.jProc) + L":" + std::to_wstring(usage.jSave) + L" -t " + std::to_wstring(usage.tile);
  SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};
  HANDLE rd = nullptr, wr = nullptr;
  const bool piped = CreatePipe(&rd, &wr, &sa, 0) && SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
  STARTUPINFOW si = {sizeof si};
  if (piped) {
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = nullptr;
  }
  PROCESS_INFORMATION pi = {};
  const std::wstring cwd = in.parent_path().wstring();  // (our own work folder, not the tool's)
  // the tool gets the preset's priority class explicitly (not only by inheritance: NORMAL parents give NORMAL children)
  if (!CreateProcessW(tool.wstring().c_str(), cmd.data(), nullptr, nullptr, piped ? TRUE : FALSE, CREATE_NO_WINDOW | usage.priorityClass, nullptr, cwd.c_str(), &si, &pi)) {
    std::fwprintf(stderr, L"cannot start %ls (error %lu)\n", tool.c_str(), GetLastError());
    if (piped) CloseHandle(rd), CloseHandle(wr);
    return false;
  }
  if (piped) CloseHandle(wr);  // (the child holds its own copy: the reader ends when the tool does)
  ++g_toolSpawns;
  if (usage.backgroundIo) SetChildBackgroundIo(pi.hProcess);
  texhealth::OutputMonitor monitor;
  std::thread reader;
  if (piped)
    reader = std::thread([&] {
      char buf[4096];
      DWORD got = 0;
      while (ReadFile(rd, buf, sizeof buf, &got, nullptr) && got > 0) {
        const int found = monitor.Feed(std::string_view(buf, got));
        if (found > 0) health.failures += found, health.totalFailures += found, health.hold = true;
      }
    });
  std::size_t seen = CountPng(out);
  ULONGLONG last = GetTickCount64();
  int polls = 0;
  while (WaitForSingleObject(pi.hProcess, 100) == WAIT_TIMEOUT) {
    if (health.failures.load() > 0) {
      TerminateProcess(pi.hProcess, 1);  // (our child only; its device is lost: whatever it writes now is garbage)
      WaitForSingleObject(pi.hProcess, 5000);
      break;
    }
    if (++polls % 5 != 0) continue;  // (progress and the stall watchdog about twice a second, as before)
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
  if (reader.joinable()) reader.join();
  if (piped) CloseHandle(rd);
  if (monitor.Failures() > 0 && health.failures.load() == 0) health.failures = monitor.Failures(), health.totalFailures += monitor.Failures(), health.hold = true;  // (a late line)
  if (health.failures.load() > 0) {
    std::fwprintf(stderr, L"%ls reported %d GPU failure line(s) (exit code %lu): its results are discarded\n", tool.filename().c_str(), health.failures.load(), code);
    return false;
  }
  if (!stalled && code != 0) std::fwprintf(stderr, L"%ls ended with code %lu\n", tool.filename().c_str(), code);
  return !stalled && code == 0;
}

struct Job {
  std::wstring name;
  std::uint32_t w = 0, h = 0;
  std::vector<std::uint32_t> bgra;
  texup::Model model = texup::Model::Std;  // which model's group runs it (--method balanced/nomos; Std otherwise)
  const texup::LogoArt* logo = nullptr;    // one of the five logos (logo_art.h): 4x, small print redrawn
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
// --letters <disc folder> <letters.bin> (ADR 0054): fits the wide italic's outlines to the disc's own atlas and keeps them, the same
// work (and the same file) as the game's at its first start. The launcher runs it as the end of Prepare, so that the first game has them.
int RunLetters(int argc, wchar_t** argv) {
  if (argc != 4) {
    std::fwprintf(stderr, L"usage: hp2-texup --letters <disc folder> <letters.bin>\n");
    return 2;
  }
  int font = 0;
  while (font < glyphs::kFontCount && glyphs::kFontSpecs[font].face) ++font;  // (the one font without a Windows face is the fitted one)
  if (font == glyphs::kFontCount) return 1;
  const texup::SharpFont& atlas = texup::kSharpFonts[font];
  const fs::path file = fs::absolute(argv[3]);
  std::vector<std::uint32_t> pixels, rgba;
  std::vector<glyphs::TableGlyph> table;
  try {
    const hp2::ZFileset set = hp2::ZFileset::open(fs::absolute(argv[2]));
    for (const hp2::Entry& e : set.entries()) {
      const std::string_view kind = e.kind.id;
      if (e.record.size == 0 || e.duplicate_of || (kind != "texture-pack" && kind != "bundle" && kind != "bundle-lzc")) continue;
      hp2::Bytes data = set.read(e);
      if (kind == "bundle-lzc") data = hp2::lzc_decompress(data);
      if (table.empty() && !glyphs::FindTable(reinterpret_cast<const std::uint8_t*>(data.data()), data.size(), glyphs::kFontSpecs[font].tableId, atlas.w, atlas.h, table)) table.clear();
      if (pixels.empty())
        for (const std::size_t at : hp2::find_tpks(data))
          for (const hp2::TpkTexture& t : hp2::parse_tpk(data, at))
            if (pixels.empty() && t.w == atlas.w && t.h == atlas.h && hp2::decode_tpk_texture(data, t, rgba) && texpack::Hash(rgba.data(), t.w, t.h) == atlas.hash) pixels = rgba;
      if (!table.empty() && !pixels.empty()) break;
    }
  } catch (const std::exception& e) {
    std::fwprintf(stderr, L"letters: cannot read the disc: %hs\n", e.what());
    return 1;
  }
  if (table.empty() || pixels.empty()) {
    std::fwprintf(stderr, L"letters: %ls not found on this disc\n", pixels.empty() ? L"the atlas was" : L"the letter table was");
    return 1;
  }
  std::uint32_t opaque = 0;
  const std::vector<std::uint32_t> cells = texup::BuildFontCells(pixels, atlas.w, atlas.h, atlas.row, opaque);
  bool saved = false, had = false;
  glyphs::Store store;
  store.load = [&](std::vector<std::uint8_t>& b) { return had = userdata::ReadWholeFile(file, b); };
  store.save = [&](const std::vector<std::uint8_t>& b) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    saved = userdata::AtomicWrite(file, b.data(), b.size());
    had = false;
  };
  glyphs::FontData data;
  glyphs::Texture made;
  if (cells.empty() || !glyphs::BuildFont(font, cells, atlas.w, atlas.h, table, store, data, made)) {
    std::fwprintf(stderr, L"letters: the atlas could not be fitted\n");
    return 1;
  }
  std::wprintf(L"letters: %d letters, %ls\n", data.fitted, had ? L"already there" : saved ? L"written" : L"NOT written");
  return had || saved ? 0 : 1;
}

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
  if (argc >= 2 && std::wstring(argv[1]) == L"--letters") return RunLetters(argc, argv);
  if (argc >= 2 && std::wstring(argv[1]) == L"--list-gpus") return ListGpus();
  // hp2-texup --prebuild [<textures folder>] [--rgba8] [--threads N] [--progress] [--check]: the prepared texture cache
  // (ADR 0024) from <textures folder>\replace (default: HP2_TEX_DIR, else the textures folder next to this program).
  if (argc >= 2 && std::wstring(argv[1]) == L"--prebuild") {
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const wchar_t* dir = _wgetenv(L"HP2_TEX_DIR");
    return texcache::RunCli(argc, argv, 2, dir && *dir ? fs::path(dir) : fs::path(self).parent_path() / L"textures");
  }
  // --classify-models <folder of PNGs> [overrides file]: CPU only; per texture the statistics and the model the classifier (and the
  // optional hp2-upscale-classes.txt) picks. Used to tune upscale_class.h's thresholds on the sample set.
  if (argc >= 3 && std::wstring(argv[1]) == L"--classify-models") {
    texup::Overrides ov;
    if (argc >= 4) {
      std::string raw;
      if (hdquality::ReadWholeFile(argv[3], raw)) ov = texup::Overrides::Parse(raw);
    }
    std::vector<fs::path> files;
    std::error_code lec;
    for (const auto& f : fs::directory_iterator(fs::absolute(argv[2]), lec))
      if (f.is_regular_file(lec) && f.path().extension() == L".png") files.push_back(f.path());
    std::sort(files.begin(), files.end());
    for (const fs::path& f : files) {
      std::uint32_t w = 0, h = 0;
      std::vector<std::uint32_t> px;
      if (!texpack::ReadPng(f.wstring(), w, h, px)) continue;
      texup::ClassStats st;
      texup::Choice c = texup::PickModel(px, w, h, &st);
      const std::string key = hdquality::KeyOf(f.filename().wstring());
      const std::optional<texup::Model> forced = ov.Lookup(key);
      const char* rule = forced ? "override" : c.rule;
      if (forced) c.model = *forced;
      std::printf("%s\t%s\t%s\teq %.2f\ttr %.2f\tpart %.2f\tcol %d\tsat %.2f\tlum %.0f\tlumsd %.0f\tgreen %.2f\tedge %.2f\tgradx %.1f\twrap %.2f/%.2f\n", key.c_str(),
                  c.cpuArt && !forced ? "cpu-art" : texup::ModelName(c.model), rule, st.equalNeighbours, st.transparent, st.partial, st.colours, st.satMean,
                  st.lumMean, st.lumStd, st.greenShare, st.edgeDensity, st.gradX, st.wrapX, st.wrapY);
    }
    return 0;
  }
  if (argc < 3) {
    std::fwprintf(stderr, L"usage: hp2-texup <dump folder> <replace folder> [--scale 2|4|8] [--filter lanczos|nearest|flat|esrgan|auto] [--tool <exe>] "
                          L"[--tool-gpu <auto|fast|N>] [--model <name>] [--only <hash prefix>] [--force] [--upgrade] [--retry-low-quality] [--method <standard|balanced|nomos|lanczos>] [--ui-upscaler <id>] [--world-upscaler <id>] [--only-category <ui|world>] [--models-dir <dir>] [--retry-model-change] [--mark] [--classify] [--coverage] [--progress] [--usage <maximum|high|balanced|moderate|low|background>] [--threads N]\n");
    return 2;
  }
  const fs::path in = fs::absolute(argv[1]), out = fs::absolute(argv[2]);  // (the upscaler runs in its work folder)
  std::uint32_t scale = 4;
  std::wstring filter = L"lanczos", only, stdModel = L"realesrgan-x4plus", toolGpu, usageKey;
  texup::MethodOptions mo;
  unsigned threadsArg = 0;
  fs::path tool;
  bool force = false, mark = false, classify = false, coverage = false, progress = false, upgrade = false, retryLow = false;
  for (int i = 3; i < argc; ++i) {
    const std::wstring a = argv[i];
    if (a == L"--scale" && i + 1 < argc) scale = static_cast<std::uint32_t>(std::wcstoul(argv[++i], nullptr, 10));
    else if (a == L"--filter" && i + 1 < argc) filter = argv[++i];
    else if (a == L"--tool" && i + 1 < argc) tool = argv[++i];
    else if (a == L"--model" && i + 1 < argc) stdModel = argv[++i];
    else if (a == L"--tool-gpu" && i + 1 < argc) toolGpu = argv[++i];
    else if (a == L"--only" && i + 1 < argc) only = argv[++i];
    else if (a == L"--usage" && i + 1 < argc) usageKey = argv[++i];
    else if (a == L"--threads" && i + 1 < argc) threadsArg = static_cast<unsigned>(std::wcstoul(argv[++i], nullptr, 10));
    else if (a == L"--force") force = true;
    else if (a == L"--upgrade") upgrade = true;
    else if (a == L"--retry-low-quality") retryLow = true;
    else if (a == L"--mark") mark = true;
    else if (a == L"--classify") classify = true;
    else if (a == L"--coverage") coverage = true;
    else if (a == L"--progress") progress = true;
    else {  // --method, --models-dir, --retry-model-change (upscale_method.h); anything else is an error
      const std::wstring next = i + 1 < argc ? argv[i + 1] : L"";
      std::wstring err;
      const int used = texup::ConsumeMethodArg(a, i + 1 < argc ? &next : nullptr, mo, err);
      if (used < 0) {
        std::fwprintf(stderr, L"%ls\n", err.c_str());
        return 2;
      }
      if (used == 0) {
        std::fwprintf(stderr, L"unknown option %ls\n", a.c_str());
        return 2;
      }
      i += used - 1;
    }
  }
  if (filter != L"lanczos" && filter != L"nearest" && filter != L"flat" && filter != L"esrgan" && filter != L"auto") {
    std::fwprintf(stderr, L"--filter must be lanczos, nearest, flat, esrgan or auto\n");
    return 2;
  }
  const bool ml = filter == L"esrgan" || filter == L"auto";
  if (retryLow && !ml) {  // (a retry with a classic filter would only make the same Lanczos result again)
    std::fwprintf(stderr, L"hp2-texup: --retry-low-quality needs --filter esrgan or auto: ignored\n");
    retryLow = false;
  }
  if (!toolGpu.empty() && toolGpu != L"auto" && toolGpu != L"fast" && toolGpu.find_first_not_of(L"0123456789") != std::wstring::npos) {
    std::fwprintf(stderr, L"--tool-gpu must be auto, fast or a device number\n");
    return 2;
  }
  if (scale != 2 && scale != 4 && scale != 8) {
    std::fwprintf(stderr, L"--scale must be 2, 4 or 8\n");
    return 2;
  }
  std::error_code ec;
  if (ml && !classify && mo.method != texup::Method::Lanczos && !fs::is_regular_file(tool, ec)) {  // (--method lanczos: CPU only, no tool)
    std::fwprintf(stderr, L"--filter %ls needs --tool <path of realesrgan-ncnn-vulkan.exe>\n", filter.c_str());
    return 2;
  }
  // --method balanced|nomos: where the Nomos model lives (--models-dir first, then <tool folder>\models); missing = Nomos textures use x4plus
  const fs::path toolModels = tool.parent_path() / L"models";
  if (!mo.modelsDir.empty()) mo.modelsDir = fs::absolute(mo.modelsDir);  // (the tool runs in its own work folder)
  const auto fileExists = [](const fs::path& p) {
    std::error_code fec;
    return fs::is_regular_file(p, fec);
  };
  // ADR 0037: the (ui, world) slots of the run (--ui-upscaler / --world-upscaler, else the --method alias)
  const texup::SlotPair upSlots = texup::SlotsOf(mo);
  const bool pairMode = mo.PairMode();
  const bool wantsNomos = pairMode ? texup::PairUsesNomos(upSlots) : (mo.method == texup::Method::Balanced || mo.method == texup::Method::Nomos);
  const bool wantsAuto = pairMode ? (upSlots.ui == texup::kSlotAuto || upSlots.world == texup::kSlotAuto) : mo.method == texup::Method::Balanced;
  const fs::path nomosDir = wantsNomos && ml && !classify ? texup::FindModelDir(texup::NomosModelName(), mo.modelsDir, toolModels, fileExists) : fs::path();
  const bool nomosInstalled = !nomosDir.empty();
  if (wantsNomos && ml && !classify && !nomosInstalled)
    std::fwprintf(stderr, L"hp2-texup: WARNING 4xNomos8kSC-x4 (.param/.bin) not found in --models-dir or %ls: its textures use realesrgan-x4plus\n", toolModels.c_str());
  texup::Overrides overrides;  // (auto only) <data root>\hp2-upscale-classes.txt, the data root being the parent of --models-dir (or of <data>\tools)
  if (wantsAuto && !mo.modelsDir.empty()) {
    std::string raw;
    const fs::path up = fs::absolute(mo.modelsDir).parent_path();
    if (hdquality::ReadWholeFile(up / L"hp2-upscale-classes.txt", raw) || (up.has_parent_path() && hdquality::ReadWholeFile(up.parent_path() / L"hp2-upscale-classes.txt", raw)))
      overrides = texup::Overrides::Parse(raw);
  }
  // The five logos (logo_art.h) go to the x4plus model at 4x with their small print redrawn, unless the built-in filter was chosen
  // (--filter lanczos/nearest/flat, --method lanczos, a builtin UI slot), there is no tool, or only the world textures are wanted.
  const bool logosOn = ml && !classify && upSlots.ui != texup::kSlotBuiltin && fs::is_regular_file(tool, ec) && mo.onlyCategory != texup::Category::World;
  const auto logoOf = [](const std::wstring& name) { return texup::FindLogo(hdquality::KeyOf(name)); };
  // Hardware usage (hd_gen_usage.h): threads of the parallel stages, the process priority (the upscaler inherits it)
  // An unknown key is an error (exit 2), never a silent Balanced; no --usage at all is Balanced and says so in the log.
  hw::GenUsage usageKind = hw::kDefaultGenUsage;
  const bool usageGiven = !usageKey.empty();
  if (usageGiven && !hw::TryParseGenUsage(usageKey.c_str(), usageKind)) {
    std::fwprintf(stderr, L"hp2-texup: ERROR unknown --usage \"%ls\" (maximum, high, balanced, moderate, low or background)\n", usageKey.c_str());
    return 2;
  }
  const unsigned cores = hw::LogicalCpus();  // logical processors: the presets are shares of the hardware threads
  const unsigned threads = threadsArg ? threadsArg : hw::GenPresetFor(usageKind, cores, 0).threads;
  if (!classify && !coverage) {
    const hw::GenPreset p0 = hw::GenPresetFor(usageKind, cores, 0);
    // Background: process background mode (idle CPU priority + low I/O and memory priority); the others: the preset's class
    if (!(p0.backgroundIo && SetPriorityClass(GetCurrentProcess(), PROCESS_MODE_BACKGROUND_BEGIN))) SetPriorityClass(GetCurrentProcess(), p0.priorityClass);
  }
  const ULONGLONG startedAt = GetTickCount64();
  std::wstring summary;  // the one consolidated summary, written once at the end (texup.log)
  std::vector<std::wstring> errors;
  std::mutex errorMutex;
  const auto note = [&](std::wstring s) {
    std::lock_guard<std::mutex> lock(errorMutex);
    if (errors.size() < 40) errors.push_back(std::move(s));
  };
  const auto phaseSec = [&](ULONGLONG from) { return static_cast<double>(GetTickCount64() - from) / 1000.0; };
  double secPrepare = 0, secGpu = 0, secFinish = 0;
  std::wstring gpuName = L"-";
  unsigned gpuVramMb = 0;
  std::wstring gpuChoice = L"-", probeResult = L"not applicable";  // (summary: how the device was chosen, the probe verdict + fallback reason)
  hw::GenPreset usedPreset = hw::GenPresetFor(usageKind, cores, 0);
  std::size_t batchCount = 0, batchItems = 0, batchItemCap = 0;
  std::uint64_t batchPixelCap = 0;
  int runCount = 0;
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

  // The per-texture quality record (hd_quality.h): loaded once, updated under qMutex by every texture made, saved at the end
  // (and once after the CPU stage), only when it changed.
  hdquality::Map quality;
  if (!classify) quality = hdquality::LoadFile(out / L".quality");
  std::mutex qMutex;
  std::atomic<bool> qualityDirty{false};
  const auto saveQuality = [&] {
    if (classify || !qualityDirty.load()) return;
    std::lock_guard<std::mutex> lock(qMutex);
    if (!hdquality::SaveFileIfChanged(out / L".quality", quality)) note(L"cannot write .quality");
  };
  const auto finish = [&](const std::wstring& name, std::vector<std::uint32_t> big, std::uint32_t bw, std::uint32_t bh, const char* cls, const char* result,
                          const std::string& device, std::uint32_t fileScale = 0) {
    const std::uint32_t outScale = fileScale ? fileScale : scale;
    if (mark) texup::Mark(big, bw, bh, outScale * 2);
    if (texpack::WritePng((out / name).wstring(), bw, bh, big)) {
      hdquality::Entry e;
      e.key = hdquality::KeyOf(name);
      e.scale = outScale;
      e.cls = cls;
      e.result = result;
      e.device = device;
      e.encoder = hdquality::kEncoderVersion;
      std::lock_guard<std::mutex> lock(qMutex);
      quality[e.key] = std::move(e);
      qualityDirty = true;
      return true;
    }
    std::fwprintf(stderr, L"cannot write %ls\n", (out / name).c_str());
    note(L"cannot write " + (out / name).wstring());
    return false;
  };
  int made = 0, kept = 0, failed = 0, rejected = 0, tiny = 0, fewColour = 0, glyphs = 0;
  int gpuFailLines = 0, gpuFailedRuns = 0, gpuRetryProcs = 0, gpuRecovered = 0, gpuUnrecovered = 0;  // (device-lost handling, texup_health.h)
  std::vector<Job> forTool;
  // --method: which model (or none) a texture that goes to the tool gets; standard (the default) is always x4plus, nothing is computed
  const auto pickModel = [&](const std::wstring& name, const std::vector<std::uint32_t>& bgra, std::uint32_t w, std::uint32_t h) {
    if (pairMode) {  // ADR 0037: the category of the texture decides the slot (the classifier runs only when the answer depends on it)
      if (!texup::NeedsClassifier(upSlots)) return texup::ResolveModelFor(texup::Category::World, upSlots, nullptr, std::nullopt, nomosInstalled);
      const texup::Choice c = texup::PickModel(bgra, w, h);
      const texup::Category cat = texup::CategoryOf(c, texup::IsGlyph(bgra, w, h));
      return texup::ResolveModelFor(cat, upSlots, &c, overrides.Lookup(hdquality::KeyOf(name)), nomosInstalled);
    }
    if (mo.method == texup::Method::Balanced) {
      const texup::Choice c = texup::PickModel(bgra, w, h);
      return texup::ResolveModel(mo.method, &c, overrides.Lookup(hdquality::KeyOf(name)), nomosInstalled);
    }
    return texup::ResolveModel(mo.method, nullptr, std::nullopt, nomosInstalled);
  };
  // --retry-model-change: the record says a photo texture was made by another model than the one wanted now (read here, single-threaded)
  std::unordered_map<std::wstring, bool> changedMemo;
  const auto modelChanged = [&](const std::wstring& name) {
    const auto memo = changedMemo.find(name);
    if (memo != changedMemo.end()) return memo->second;
    bool changed = false;
    const hdquality::Entry* e = hdquality::Find(quality, hdquality::KeyOf(name));
    std::uint32_t w = 0, h = 0;
    std::vector<std::uint32_t> px;
    if (e && e->cls == texup::kLogoClass)
      changed = upSlots.ui == texup::kSlotBuiltin;
    else if (e && e->cls == "photo" && texpack::ReadPng((in / name).wstring(), w, h, px))
      changed = texup::ModelChanged(e->cls, e->result, pickModel(name, px, w, h));
    changedMemo[name] = changed;
    return changed;
  };
  // An existing result: is it made again (--upgrade: a lower scale; --retry-low-quality: its record says it is weak, or has none;
  // --retry-model-change: made by another model than --method wants now)? `oldScale` gets its scale (for the _to_delete folder).
  const std::function<bool(const std::wstring&, std::uint32_t&)> needsWork = [&](const std::wstring& name, std::uint32_t& oldScale) {
    oldScale = 0;
    const bool logo = logosOn && logoOf(name);
    if (logo) {  // a recorded file from before the logo pass is made again (one without a record may be the player's: kept)
      const hdquality::Entry* e = hdquality::Find(quality, hdquality::KeyOf(name));
      bool again = e && e->cls != texup::kLogoClass;
      if (e && !again) {  // a loading logo is needed again to make its menu logo (logo_geom.h)
        const std::string menuKey = texup::logogeom::MenuKeyOf(hdquality::KeyOf(name));
        if (!menuKey.empty()) {
          const std::wstring menu = std::wstring(menuKey.begin(), menuKey.end()) + L".png";
          std::uint32_t menuScale = 0;
          again = (only.empty() || _wcsnicmp(menu.c_str(), only.c_str(), only.size()) == 0) && fs::exists(in / menu, ec) &&
                  (!fs::exists(out / menu, ec) || needsWork(menu, menuScale));
        }
      }
      if (again) {
        oldScale = FileScale(out / name, name);
        if (!oldScale) oldScale = e->scale;
        return true;
      }
    }
    const std::uint32_t target = logo ? texup::kLogoScale : scale;  // (a logo is 4x at every pack scale: never made again for 8x)
    if (!upgrade && !retryLow && !(mo.retryModelChange && ml)) return false;
    const std::uint32_t had = FileScale(out / name, name);
    oldScale = had;
    if (upgrade && had && had < target) return true;
    if (mo.retryModelChange && ml && modelChanged(name)) {
      if (!oldScale) {
        const hdquality::Entry* e = hdquality::Find(quality, hdquality::KeyOf(name));
        if (e) oldScale = e->scale;
      }
      return true;
    }
    if (!retryLow) return false;
    const std::string key = hdquality::KeyOf(name);
    std::uint32_t w = 0, h = 0;
    hdquality::KeySize(key, w, h);
    const hdquality::Entry* e = hdquality::Find(quality, key);  // (single-threaded here: before the pool starts)
    if (!oldScale && e) oldScale = e->scale;
    return (had && had < target) || hdquality::ShouldRetry(e, target, w, h);
  };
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
      std::uint32_t oldScale = 0;
      if (force || !fs::exists(out / name, ec) || needsWork(name, oldScale)) ++total;
    }
  report(0);
  // The work list (decided on this thread: the order and the --upgrade archive copies), then the pool makes each texture on its own.
  // Every texture's result depends on its own pixels only and goes to its own file or slot, so the output is the same whatever the
  // number of threads and the scheduling (the tests compare it with the one-thread run byte for byte).
  struct Cand {
    std::wstring name;
    fs::path file;
    std::uint64_t px = 0;  // input pixels (from the name: <hash>-<w>x<h>)
  };
  std::vector<Cand> cands;
  for (const auto& f : fs::directory_iterator(in, ec)) {
    const std::wstring name = f.path().filename().wstring();
    std::uint64_t hash = 0;
    if (!f.is_regular_file() || f.path().extension() != L".png" || !texpack::ParseName(name, hash)) continue;
    if (!only.empty() && _wcsnicmp(name.c_str(), only.c_str(), only.size()) != 0) continue;
    if (!classify && !force && fs::exists(out / name, ec)) {
      std::uint32_t oldScale = 0;
      if (!needsWork(name, oldScale)) {
        ++kept;
        continue;
      }
      // --upgrade / --retry-low-quality: the old file is first MOVED (never deleted, never overwritten) to <textures>\_to_delete\<k>x
      if (!hdquality::MoveToDelete(out / name, out, oldScale ? oldScale : scale)) {
        std::fwprintf(stderr, L"cannot move %ls to _to_delete: kept\n", name.c_str());
        ++kept;
        continue;
      }
      quality.erase(hdquality::KeyOf(name));  // (its record described the file that just left; the new one writes a new record)
      qualityDirty = true;
    }
    std::uint32_t pw = 0, ph = 0;
    const bool sized = hdquality::KeySize(hdquality::KeyOf(name), pw, ph);
    cands.push_back({name, f.path(), sized ? static_cast<std::uint64_t>(pw) * ph : 0});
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
  // Machine-readable progress (hd_progress.h): atomics bumped by the pool threads; the lines are throttled and printed under workMx.
  std::atomic<std::uint64_t> fastDone{0}, fastPxDone{0}, toolDone{0}, toolPxDone{0};
  std::atomic<bool> safeMode{false};
  std::mutex workMx;
  hdprogress::Throttle workThrottle;
  const auto emitWork = [&](bool force) {
    if (!progress || classify) return;
    const hdprogress::Work w{fastDone.load(), fastPxDone.load(), toolDone.load(), toolPxDone.load(), safeMode.load()};
    std::lock_guard<std::mutex> lock(workMx);
    if (!workThrottle.ShouldPrint(GetTickCount64(), w, force)) return;
    std::wprintf(L"%hs\n", hdprogress::FormatWork(w).c_str());
    std::fflush(stdout);
  };
  const auto emitPlan = [&](const hdprogress::Plan& p) {
    if (!progress || classify) return;
    std::lock_guard<std::mutex> lock(workMx);
    std::wprintf(L"%hs\n", hdprogress::FormatPlan(p).c_str());
    std::fflush(stdout);
  };
  // a texture made on the CPU (or one that could not be read) is finished: `i` is its place in `cands`
  const auto step = [&](std::size_t i) {
    fastDone.fetch_add(1);
    fastPxDone.fetch_add(cands[i].px);
    {
      std::lock_guard<std::mutex> lock(mx);
      report(++done);
    }
    emitWork(false);
  };
  if (!ml) {  // (no tool: the split is known now: everything is CPU work)
    std::uint64_t px = 0;
    for (const Cand& c : cands) px += c.px;
    emitPlan({cands.size(), px, 0, 0, scale});
  }
  const std::uint64_t ram = hw::InstalledRam();
  hw::ParallelForIndex(cands.size(), hw::StageThreads(threads, 1024ull * 1024 * scale * scale * 16, ram), [&](std::size_t i) {
    const std::wstring& name = cands[i].name;
    Job job;
    job.name = name;
    if (!texpack::ReadPng(cands[i].file.wstring(), job.w, job.h, job.bgra)) {
      std::fwprintf(stderr, L"cannot read %ls\n", name.c_str());
      note(L"cannot read " + name);
      bump(failed);
      step(i);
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
    if (logosOn) {
      if (const texup::LogoArt* logo = logoOf(name)) {  // (not the glyph, flat or classifier paths)
        job.logo = logo;
        job.model = texup::Model::Std;
        slots[i].toTool = true;
        slots[i].job = std::move(job);
        return;
      }
    }
    if (mo.onlyCategory) {  // --only-category: the other category's textures are left as they are (ADR 0037)
      const texup::Choice oc = texup::PickModel(job.bgra, job.w, job.h);
      if (texup::CategoryOf(oc, texup::IsGlyph(job.bgra, job.w, job.h)) != *mo.onlyCategory) {
        step(i);
        return;
      }
    }
    if (filter != L"nearest" && texup::IsCarSkin(job.w, job.h)) {  // never the model, never the flat-art filters (upscale_method.h)
      std::vector<std::uint32_t> skin = texup::Upscale(job.bgra, job.w, job.h, scale, texup::Filter::Lanczos);
      skin = texup::WithAlpha(skin, texup::Upscale(job.bgra, job.w, job.h, scale, texup::Filter::Bilinear));
      if (finish(name, std::move(skin), job.w * scale, job.h * scale, "skin", "ok", "cpu")) bump(made);
      else bump(failed);
      step(i);
      return;
    }
    bool isTiny = false, lanczosByChoice = false;
    if (filter == L"esrgan" || (filter == L"auto" && kind == texup::Kind::Photo)) {
      const texup::Model pick = pickModel(name, job.bgra, job.w, job.h);
      if (pick == texup::Model::Lanczos) {
        lanczosByChoice = true;
      } else if (!esrgan::TooSmallForTool(job.w, job.h)) {  // (the tool fails on images under 16 px on a side: Lanczos for them)
        job.model = pick;
        slots[i].toTool = true;
        slots[i].job = std::move(job);
        return;
      } else {
        bump(tiny);
        isTiny = true;
      }
    }
    std::vector<std::uint32_t> big;
    // flat art of a few colours (fonts, icons): the vector-style upscaler; not applicable (or another filter): Lanczos as before
    // glyph art (anti-aliased fonts and UI text, ADR 0027) first: merged inks, one crisp transition per edge
    const bool glyph = (filter == L"flat" || filter == L"auto") && texup::IsGlyph(job.bgra, job.w, job.h);
    if (glyph && texup::UpscaleGlyph(job.bgra, job.w, job.h, scale, big)) {
      bump(glyphs);
      if (finish(name, std::move(big), job.w * scale, job.h * scale, "glyph", "ok", "cpu")) bump(made);
      else bump(failed);
      step(i);
      return;
    }
    if ((filter == L"flat" || filter == L"auto") && kind == texup::Kind::Flat && texup::IsFewColourFlat(job.bgra, job.w, job.h) &&
        texup::UpscaleFewColour(job.bgra, job.w, job.h, scale, big)) {
      bump(fewColour);
      if (finish(name, std::move(big), job.w * scale, job.h * scale, "fewcolour", "ok", "cpu")) bump(made);
      else bump(failed);
      step(i);
      return;
    }
    big = texup::Upscale(job.bgra, job.w, job.h, scale, filter == L"nearest" ? texup::Filter::Nearest : texup::Filter::Lanczos);
    if (filter != L"nearest") big = texup::WithAlpha(big, texup::Upscale(job.bgra, job.w, job.h, scale, texup::Filter::Bilinear));
    // Lanczos/nearest: flat art made as intended by a flat-aware filter is fine ("ok"); a photo, a tiny texture the tool cannot take
    // or an explicit classic filter is "low" (a model result would be better)
    const bool flatOk = lanczosByChoice || (kind == texup::Kind::Flat && (filter == L"flat" || filter == L"auto"));
    if (finish(name, std::move(big), job.w * scale, job.h * scale, isTiny ? "cpu-tiny" : kind == texup::Kind::Flat ? "flat" : "photo", flatOk ? "ok" : "low", "cpu")) bump(made);
    else bump(failed);
    step(i);
  });
  {  // the split between CPU and tool work is final now; the plan line of a model run comes here (the textures are classified)
    std::uint64_t fastPx = 0, toolPx = 0, toolN = 0;
    for (std::size_t i = 0; i < slots.size(); ++i) {
      if (slots[i].toTool) ++toolN, toolPx += static_cast<std::uint64_t>(slots[i].job.w) * slots[i].job.h;
      else fastPx += cands[i].px;
    }
    if (ml) emitPlan({cands.size() - toolN, fastPx, toolN, toolPx, scale});
  }
  saveQuality();  // (the CPU results are recorded now: a run that is cancelled during the tool stage keeps them)
  for (Slot& sl : slots) {
    if (!sl.text.empty()) std::wprintf(L"%ls", sl.text.c_str());
    if (sl.toTool) forTool.push_back(std::move(sl.job));
  }
  slots.clear();

  int upscaled = 0, retried = 0, fellBack = tiny;
  // One tool run set per model (a tool process loads one model): the textures are grouped by Job.model, Std first. Without --method every
  // texture is Std: one group holding the whole list in its original order, exactly as before.
  const bool toolRan = !forTool.empty();
  std::vector<Job> allTool = std::move(forTool);
  std::vector<texup::Model> modelOfJob;
  for (const Job& j : allTool) modelOfJob.push_back(j.model);
  const std::vector<texup::ModelGroup> groups = texup::GroupByModel(modelOfJob);
  // The logos' letters (logo_geom.h): a menu logo is finished after its loading logo, from the same straightened artwork. All logos
  // use the Std model, so both are always in the same group.
  struct MenuLogo {
    std::wstring name;
    std::vector<std::uint32_t> big, bgra;
    std::uint32_t w = 0, h = 0;
    const char* result = "";
    std::string device;
  };
  std::mutex logoMx;  // the three below
  std::unordered_map<std::string, texup::logogeom::Straight> straightLogos;
  std::unordered_set<std::string> weakLogos;  // loading logos the model gave no usable result for
  std::vector<MenuLogo> menuLogos;
  const auto noteLogo = [&](const std::wstring& name, const std::string& why) {
    std::fwprintf(stderr, L"%ls: letters not straightened: %hs\n", name.c_str(), why.c_str());
    note(name + L": letters not straightened: " + std::wstring(why.begin(), why.end()));
  };
  for (const texup::ModelGroup& grp : groups) {
    forTool.clear();
    for (const std::size_t id : grp.ids) forTool.push_back(std::move(allTool[id]));
    const std::wstring model = texup::ModelNameFor(grp.model, stdModel);
    // -m of this group: the folder that holds its files (--models-dir first, then <tool folder>\models, where x4plus lives)
    const fs::path foundDir = texup::FindModelDir(model, mo.modelsDir, toolModels, fileExists);
    const fs::path modelsDir = foundDir.empty() ? toolModels : foundDir;
    secPrepare = phaseSec(startedAt);
    // a work folder of our own next to the results: colour-only inputs (one folder per batch), the tool's outputs (removed afterwards)
    const fs::path work = out / L".texup-work";
    fs::create_directories(work / L"out", ec);
    // Smaller textures first, equal sizes by name: every batch holds textures of a similar size (the order is a pure function of the
    // work list; the results never depend on it: each texture is made on its own and written under its own name).
    std::stable_sort(forTool.begin(), forTool.end(), [](const Job& a, const Job& b) {
      const std::uint64_t pa = static_cast<std::uint64_t>(a.w) * a.h, pb = static_cast<std::uint64_t>(b.w) * b.h;
      return pa != pb ? pa < pb : a.w != b.w ? a.w < b.w : a.name < b.name;
    });
    // GPU path: "auto" (also no --tool-gpu) = the Safe device (never a CPU one; the Direct3D 12 layer of a card that has both; of the
    // discrete cards the one with the most video memory), a number = that device
    int gpu = -1, safeGpu = -1;
    const auto devices = EnumerateGpus();
    const std::wstring gpuMode = toolGpu.empty() ? L"auto" : toolGpu;
    safeGpu = esrgan::ChooseSafe(devices);
    // auto (v0.5.4): the fastest native discrete GPU, validated by the brightness check of this very run (the probe); a failed probe
    // switches the rest of the queue to the Safe device and is remembered per machine+GPU+driver (gpu-verdict.ini in the cache folder).
    const fs::path verdictFile = out / L"gpu-verdict.ini";
    esrgan::Verdicts verdicts;
    std::wstring verdictOld;
    if (std::FILE* vf = _wfopen(verdictFile.c_str(), L"rb")) {
      std::string raw;
      char vb[1024];
      std::size_t got;
      while ((got = std::fread(vb, 1, sizeof vb, vf)) > 0) raw.append(vb, got);
      std::fclose(vf);
      for (const char ch : raw) verdictOld += static_cast<wchar_t>(static_cast<unsigned char>(ch));  // (plain ASCII)
      verdicts = esrgan::ParseVerdicts(verdictOld);
    }
    std::wstring machine(64, L'\0');
    DWORD machineLen = 64;
    machine.resize(GetComputerNameW(machine.data(), &machineLen) ? machineLen : 0);
    const bool autoMode = gpuMode == L"auto";
    const int nativeAuto = esrgan::ChooseAuto(devices, false);
    std::wstring verdictKey;
    bool skippedBad = false;
    if (autoMode && nativeAuto >= 0 && nativeAuto != safeGpu) {
      verdictKey = esrgan::VerdictKey(machine, devices[static_cast<std::size_t>(nativeAuto)]);
      skippedBad = esrgan::VerdictIsBad(verdicts, verdictKey);
    }
    gpu = autoMode ? esrgan::ChooseAuto(devices, skippedBad) : gpuMode == L"fast" ? esrgan::ChooseFast(devices) : static_cast<int>(std::wcstol(gpuMode.c_str(), nullptr, 10));
    if (gpu >= 0 && gpu == safeGpu) safeMode = true;  // (the main pass already runs on the Safe device)
    const bool probing = autoMode && !skippedBad && !verdictKey.empty() && gpu == nativeAuto;  // (an explicit choice never probes/falls back)
    gpuChoice = autoMode ? (skippedBad ? L"auto (native device skipped: it failed a probe before on this machine and driver)" : L"auto") : gpuMode == L"fast" ? L"explicit fast" : L"explicit device " + gpuMode;
    for (std::size_t i = 0; i < devices.size(); ++i)
      std::wprintf(L"hp2-texup: Vulkan device %zu: %ls (%ls, %u MB)%ls\n", i, devices[i].name.c_str(), GpuTypeName(devices[i].type), devices[i].vramMb, static_cast<int>(i) == gpu ? L" <- used" : L"");
    // The video memory of the device in use bounds one batch (the usage preset's share of what is left after 1 GiB for Windows)
    const int vramDevice = gpu >= 0 ? gpu : safeGpu;
    const bool haveDevice = vramDevice >= 0 && static_cast<std::size_t>(vramDevice) < devices.size();
    const unsigned vramMb = haveDevice ? devices[static_cast<std::size_t>(vramDevice)].vramMb : 0;
    if (haveDevice) gpuName = devices[static_cast<std::size_t>(vramDevice)].name;
    gpuVramMb = vramMb;
    const hw::GenPreset usage = hw::GenPresetFor(usageKind, cores, vramMb);
    usedPreset = usage;
    std::vector<std::uint64_t> estimates(forTool.size()), pixels(forTool.size());
    std::uint64_t maxPixels = 1;
    for (std::size_t k = 0; k < forTool.size(); ++k) {
      estimates[k] = hw::ToolEstimateBytes(forTool[k].w, forTool[k].h, usage.tile);
      pixels[k] = static_cast<std::uint64_t>(forTool[k].w) * forTool[k].h;
      maxPixels = std::max<std::uint64_t>(maxPixels, pixels[k]);
    }
    // One tool process per run (v0.5.3): the run is capped by the disk/RAM sanity limits only (the tool's video memory does not grow
    // with the number of images it works through), so a big set is split into a few runs.
    batchItemCap = hw::MaxRunItemsFor(usage.vramBudgetMb);
    batchPixelCap = hw::MaxRunPixelsFor(usage.vramBudgetMb, ram);
    const auto batches = hw::PlanBatches(estimates, ~0ull, batchItemCap, &pixels, batchPixelCap);
    batchCount += batches.size();
    batchItems += forTool.size();
    const unsigned toolThreads = hw::StageThreads(threads, maxPixels * 16 * std::max<std::uint64_t>(16, static_cast<std::uint64_t>(scale) * scale), ram);
    std::wprintf(L"hp2-texup: %zu texture(s) through %ls (%ls, GPU %ls), %zu run(s), usage %ls: %u thread(s), %u MB, -j %d:%d:%d -t %d...\n", forTool.size(),
                 tool.filename().c_str(), model.c_str(), gpu >= 0 ? std::to_wstring(gpu).c_str() : L"chosen by the tool", batches.size(),
                 hw::GenUsageKey(usageKind), threads, usage.vramBudgetMb, usage.jLoad, usage.jProc, usage.jSave, usage.tile);
    // one machine-readable line for the launcher (its status text): effective threads, -j, video memory budget, device
    std::wprintf(L"hp2-texup: telemetry threads=%u j=%d:%d:%d vram=%u gpu=%d name=%ls\n", threads, usage.jLoad, usage.jProc, usage.jSave, usage.vramBudgetMb, gpu,
                 haveDevice ? gpuName.c_str() : L"chosen by the tool");
    std::fflush(stdout);
    // (progress while the tool runs: the results it has written so far, or the textures finished, whichever is more)
    const std::size_t before = done;
    std::atomic<std::size_t> finished{0};
    std::size_t peak = before;  // (progress only goes forward; under mx)
    const auto polled = [&] {
      if (!progress) return;
      const std::size_t seen = CountPng(work / L"out");
      std::lock_guard<std::mutex> lock(mx);
      const std::size_t d = before + std::min(std::max(seen, finished.load()), forTool.size());
      if (d > peak) peak = d, report(d);
    };
    // The model sometimes writes black (or nearly black) images and still succeeds (149 of 402 in one run, drawn as black
    // hillsides): its result must keep the brightness of a plain Lanczos enlargement, or it is not used.
    // Per texture: the model's 4x colour, and the plain Lanczos 4x enlargement, made ONCE and used by the judgment, the retry
    // judgment and the fallback.
    struct State {
      std::vector<std::uint32_t> rgb, plain;
      fs::path result;  // where the tool wrote (or should have written) this texture's 4x result
      bool viaRetry = false;  // judged in the retry pass (the Safe device)
    };
    std::vector<State> st(forTool.size());
    // Health of the tool's runs (texup_health.h). taken[k]: 0 free, 1 handed to the judgment, 2 held back by the GPU-failure
    // recovery (its output is discarded or being redone; the consumer never takes it until it is released again).
    ToolHealth health;
    std::unique_ptr<std::atomic<char>[]> taken(new std::atomic<char>[forTool.size()]());
    std::atomic<int> failedRuns{0}, retryProcesses{0}, recovered{0}, unrecovered{0};
    const auto plainOf = [&](std::size_t k) -> const std::vector<std::uint32_t>& {
      if (st[k].plain.empty()) st[k].plain = texup::Upscale(forTool[k].bgra, forTool[k].w, forTool[k].h, 4, texup::Filter::Lanczos);
      return st[k].plain;
    };
    // the colour-only input of texture k, written whole under a temporary name and renamed (texpack::WritePng)
    const auto writeInput = [&](const fs::path& dir, std::size_t k) {
      const Job& j = forTool[k];
      if (!texpack::WritePng((dir / j.name).wstring(), j.w, j.h, texup::OpaqueFilled(j.bgra, j.w, j.h))) {
        bump(failed);
        note(L"cannot write the tool input of " + j.name);
      }
    };
    double gpuSeconds = 0;
    std::size_t seq = 0;
    hw::PipelineHooks hooks;
    hooks.cpuThreads = toolThreads;
    hooks.overlap = true;  // streaming: the CPU judges, restores and encodes each result while the same tool process works on the rest
    hooks.chunkPauseMs = usage.batchPauseMs;  // (Background: a pause after every consumed chunk of results)
    hooks.retryRejected = safeGpu >= 0 && safeGpu != gpu;  // (retry on the Safe device: not when the main pass already was it)
    hooks.retryMissing = probing && hooks.retryRejected;   // (auto probe: a crashed/stalled/failed native run is redone on the Safe device)
    // GPU stage: ONE tool process per run over the whole input folder (model and shaders load once per run, not per batch); a stall
    // or a failed run is final: what it did not write goes to Lanczos (never hang, never loop on a sick GPU)
    // The input folder of a group is named after its first item (unique per pass); the inputs of group N+1 are written (on the worker
    // threads) while the tool runs group N, so the GPU never waits for the PNG encoding. Each finished group's folder is removed.
    // The result paths are set before the run starts (the consumer looks at them from the first moment).
    hooks.begin = [&](const std::vector<std::size_t>& ids, bool retry) {
      const std::size_t n = seq++;
      if (n > 0 && usage.batchPauseMs) Sleep(usage.batchPauseMs);  // (Background: the machine breathes between two runs)
      const fs::path dir = retry ? work / (L"retry-out-" + std::to_wstring(n)) : work / L"out";
      std::error_code bec;
      fs::create_directories(dir, bec);
      for (const std::size_t k : ids) st[k].result = dir / forTool[k].name, taken[k] = 0;
    };
    // The files of the pending items that are complete now: named in the folder and (the tool writes in place) not held open by the
    // writer and ending with the PNG's IEND chunk; never a partially written one.
    hooks.listReady = [&](const std::vector<std::size_t>& pending, bool, std::vector<char>& ready) {
      if (pending.empty() || health.hold.load()) return;  // (a GPU failure was seen: nothing of this run is taken any more)
      std::error_code lec;
      std::unordered_set<std::wstring> present;
      for (const auto& f : fs::directory_iterator(st[pending.front()].result.parent_path(), lec)) present.insert(f.path().filename().wstring());
      for (std::size_t i = 0; i < pending.size(); ++i) {
        const std::size_t k = pending[i];
        char free = 0;
        ready[i] = present.count(forTool[k].name) && hw::PngFileComplete(st[k].result.c_str()) && taken[k].compare_exchange_strong(free, 1) ? 1 : 0;
      }
    };
    const auto inDirOf = [&](const std::vector<std::size_t>& ids, bool retry) { return work / ((retry ? L"retry-in-" : L"in-") + std::to_wstring(ids.front())); };
    hooks.prepare = [&](const std::vector<std::size_t>& ids, bool retry) {
      const fs::path in = inDirOf(ids, retry);
      std::error_code pec;
      fs::create_directories(in, pec);
      hw::ParallelForIndex(ids.size(), toolThreads, [&](std::size_t i) { writeInput(in, ids[i]); });
    };
    hooks.gpu = [&](const std::vector<std::size_t>& ids, bool retry) {
      const ULONGLONG t0 = GetTickCount64();
      if (retry) safeMode = true;
      const fs::path in = inDirOf(ids, retry);
      const fs::path outDir = st[ids.front()].result.parent_path();  // (set by begin)
      bool stalled = false;
      const int device = retry ? safeGpu : gpu;
      health.hold = false;
      bool ok = RunTool(tool, model, modelsDir, device, usage, in, outDir, polled, stalled, health);
      // The tool can lose the GPU device and still exit 0 with garbage files (texup_health.h): a run whose output reported a failure,
      // or whose untaken results are missing/empty/the wrong size, is discarded for those textures and redone with safer settings.
      // A clean run changes nothing here (the check only reads the PNG headers of results the consumer has not taken yet).
      const auto claimBad = [&](const std::vector<std::size_t>& of, bool all) {
        std::vector<std::size_t> bad;
        for (const std::size_t k : of) {
          if (taken[k].load() != 0) continue;
          if (!all && texhealth::CheckOutputFile(st[k].result, forTool[k].w, forTool[k].h, 4) == texhealth::OutputCheck::Ok) continue;
          char free = 0;
          if (!taken[k].compare_exchange_strong(free, 2)) continue;  // (the consumer was first: its judgment decides)
          std::error_code rmec;
          fs::remove(st[k].result, rmec);
          bad.push_back(k);
        }
        return bad;
      };
      std::vector<std::size_t> remaining;
      if (!stalled && (health.failures.load() > 0 || ok)) {
        remaining = claimBad(ids, health.failures.load() > 0);
        health.hold = false;
      }
      if (!remaining.empty()) {
        const std::size_t firstBad = remaining.size();
        ++failedRuns;
        std::wprintf(L"hp2-texup: GPU run failed (%d failure line(s) in the tool output): %zu of %zu texture(s) discarded, retrying with safer settings\n",
                     health.failures.load(), remaining.size(), ids.size());
        std::fflush(stdout);
        for (int rung = 1; rung <= texhealth::kMaxRungs && !remaining.empty() && !stalled; ++rung) {
          const texhealth::RetryRung plan = texhealth::PlanRetry(rung, remaining.size());
          hw::GenPreset safer = usage;
          safer.jLoad = plan.jLoad, safer.jProc = plan.jProc, safer.jSave = plan.jSave;
          std::wprintf(L"hp2-texup: retry %d of %d: %zu texture(s), -j %d:%d:%d, %zu per tool process%ls\n", rung, texhealth::kMaxRungs, remaining.size(), plan.jLoad,
                       plan.jProc, plan.jSave, plan.chunk, plan.sleepMs ? L", pause between GPU restarts" : L"");
          std::fflush(stdout);
          std::vector<std::size_t> still;
          for (std::size_t at = 0; at < remaining.size() && !stalled; at += plan.chunk) {
            const std::vector<std::size_t> part(remaining.begin() + static_cast<std::ptrdiff_t>(at),
                                                remaining.begin() + static_cast<std::ptrdiff_t>(std::min(remaining.size(), at + plan.chunk)));
            if (plan.sleepMs) Sleep(plan.sleepMs);
            const fs::path sub = work / (L"in-fix-" + std::to_wstring(rung) + L"-" + std::to_wstring(part.front()));
            std::error_code sec;
            fs::create_directories(sub, sec);
            for (const std::size_t k : part) writeInput(sub, k);
            health.hold = false;
            for (const std::size_t k : part) taken[k] = 0;  // (released: the consumer may take what this process writes)
            ++retryProcesses;
            const bool fixed = RunTool(tool, model, modelsDir, device, safer, sub, outDir, polled, stalled, health);
            const std::vector<std::size_t> bad = claimBad(part, health.failures.load() > 0 || !fixed);
            health.hold = false;
            still.insert(still.end(), bad.begin(), bad.end());
            if (stalled) still.insert(still.end(), remaining.begin() + static_cast<std::ptrdiff_t>(std::min(remaining.size(), at + plan.chunk)), remaining.end());
            fs::remove_all(sub, sec);
          }
          remaining = std::move(still);
        }
        recovered += static_cast<int>(firstBad - remaining.size());
        unrecovered += static_cast<int>(remaining.size());
        for (const std::size_t k : remaining) note(L"the GPU tool failed for " + forTool[k].name + L" even after retries");
        if (!remaining.empty()) {
          std::wprintf(L"hp2-texup: %zu texture(s) could not be upscaled by the GPU tool after %d retries; they use the built-in filter\n", remaining.size(), texhealth::kMaxRungs);
          std::fflush(stdout);
        }
        ok = remaining.empty() && !stalled;
      }
      if (!ok && !retry) std::wprintf(L"hp2-texup: the upscaler %ls; the textures without a result use Lanczos\n", stalled ? L"stopped answering" : L"failed");
      if (!ok) note(std::wstring(L"the upscaler ") + (stalled ? L"stopped answering" : L"failed") + (retry ? L" (retry pass)" : L""));
      std::error_code rec;
      fs::remove_all(in, rec);  // (only this run's own work files)
      gpuSeconds += static_cast<double>(GetTickCount64() - t0) / 1000.0;
      return stalled ? hw::GpuRun::Stalled : ok ? hw::GpuRun::Ok : hw::GpuRun::Failed;
    };
    // CPU stage 1: the quality judgment
    hooks.judge = [&](std::size_t k, bool retry) {
      const Job& j = forTool[k];
      st[k].viaRetry = retry;
      std::uint32_t rw = 0, rh = 0;
      std::vector<std::uint32_t> rgb;
      if (!texpack::ReadPng(st[k].result.wstring(), rw, rh, rgb) || rw != j.w * 4 || rh != j.h * 4) return hw::Verdict::Missing;
      const std::vector<std::uint32_t>& plain = plainOf(k);
      const auto brightness = [&](const std::vector<std::uint32_t>& img) {
        double sum = 0, n = 0;
        for (std::size_t i = 0; i < img.size(); ++i)
          if (plain[i] >> 24) sum += ((img[i] >> 16) & 0xFF) + ((img[i] >> 8) & 0xFF) + (img[i] & 0xFF), n += 3;
        return n ? sum / n : 0.0;
      };
      const double want = brightness(plain), got = brightness(rgb);
      if (want > 16 && (got < want * 0.6 || got > want * 1.6 + 16)) {
        std::fwprintf(stderr, L"model result for %ls rejected (brightness %.0f, expected about %.0f)\n", j.name.c_str(), got, want);
        return hw::Verdict::Rejected;  // (the plain enlargement stays for the retry judgment and the fallback)
      }
      st[k].rgb = std::move(rgb);
      std::vector<std::uint32_t>().swap(st[k].plain);
      return hw::Verdict::Ok;
    };
    // CPU stage 2: colour restore, enlargement to the asked scale, alpha, the file
    const auto finished1 = [&](std::uint32_t w, std::uint32_t h) {  // one texture is done: counters and progress
      toolDone.fetch_add(1);
      toolPxDone.fetch_add(static_cast<std::uint64_t>(w) * h);
      {
        std::lock_guard<std::mutex> lock(mx);
        const std::size_t d = before + std::min(++finished, forTool.size());
        if (progress && d > peak) peak = d, report(d);
      }
      emitWork(false);
    };
    hooks.finish = [&](std::size_t k, hw::Verdict v) {
      const Job& j = forTool[k];
      const std::uint32_t rw = j.w * 4, rh = j.h * 4;
      std::vector<std::uint32_t> rgb;
      if (v == hw::Verdict::Ok) {
        rgb = std::move(st[k].rgb);
      } else {
        std::fwprintf(stderr, L"%ls: %ls: Lanczos instead\n", j.name.c_str(), v == hw::Verdict::Missing ? L"no 4x result" : L"result rejected");
        rgb = plainOf(k);
      }
      // a model result that smoothed the texture away is not used (not the logos: theirs are redrawn below)
      const bool soft = v == hw::Verdict::Ok && !j.logo && texup::LosesDetail(texup::DetailKept(j.bgra, j.w, j.h, rgb, 4));
      if (soft) rgb = plainOf(k);
      std::vector<std::uint32_t> big;
      if (j.logo) {  // always 4x, then the small print again
        big = texup::WithAlpha(rgb, texup::Upscale(j.bgra, j.w, j.h, 4, texup::Filter::Bilinear));
        texup::RepairLogo(*j.logo, big, j.bgra, j.w, j.h);
        const std::string key = j.logo->key;
        if (v == hw::Verdict::Ok && !texup::logogeom::LoadingKeyOf(key).empty()) {  // a menu logo: finished after the pipeline
          MenuLogo m;
          m.name = j.name, m.big = std::move(big), m.w = j.w, m.h = j.h, m.result = texup::ResultWord(j.model);
          m.device = st[k].viaRetry || (gpu >= 0 && gpu == safeGpu) ? "safe-d3d12" : gpu >= 0 ? "native-" + std::to_string(gpu) : "tool-default";
          m.bgra = std::move(forTool[k].bgra);
          std::vector<std::uint32_t>().swap(st[k].plain);
          std::lock_guard<std::mutex> lock(logoMx);
          menuLogos.push_back(std::move(m));
          return;
        }
        if (v == hw::Verdict::Ok) {
          texup::logogeom::Straight straight;
          std::string why;
          if (!texup::logogeom::StraightenLogo(key, big, j.bgra, static_cast<int>(j.w), static_cast<int>(j.h), straight, &why)) noteLogo(j.name, why);
          else if (!texup::logogeom::MenuKeyOf(key).empty()) {
            std::lock_guard<std::mutex> lock(logoMx);
            straightLogos[key] = std::move(straight);
          }
        } else {
          std::lock_guard<std::mutex> lock(logoMx);
          weakLogos.insert(key);
        }
      } else if (scale == 8)  // the model's 4x result, then 2x Lanczos; alpha straight to 8x
        big = texup::WithAlpha(texup::Upscale(rgb, rw, rh, 2, texup::Filter::Lanczos), texup::Upscale(j.bgra, j.w, j.h, 8, texup::Filter::Bilinear));
      else {
        big = texup::WithAlpha(rgb, texup::Upscale(j.bgra, j.w, j.h, 4, texup::Filter::Bilinear));
        if (scale == 2) big = texup::Half(big, rw, rh);
      }
      const std::string device = st[k].viaRetry || (gpu >= 0 && gpu == safeGpu) ? "safe-d3d12" : gpu >= 0 ? "native-" + std::to_string(gpu) : "tool-default";
      const std::uint32_t fileScale = j.logo ? texup::kLogoScale : scale;
      // (its own class: a kept Lanczos result is neither retried as weak nor as "made by another model")
      if (finish(j.name, std::move(big), j.w * fileScale, j.h * fileScale, j.logo ? texup::kLogoClass : soft ? "detail" : "photo", soft ? "ok" : v == hw::Verdict::Ok ? texup::ResultWord(j.model) : v == hw::Verdict::Rejected ? "rejected" : "missing", device, fileScale)) bump(made);
      else bump(failed);
      std::vector<std::uint32_t>().swap(st[k].rgb);  // (what this texture held is freed now)
      std::vector<std::uint32_t>().swap(st[k].plain);
      std::vector<std::uint32_t>().swap(forTool[k].bgra);
      finished1(j.w, j.h);
    };
    const ULONGLONG pipeStart = GetTickCount64();
    const hw::PipelineStats ps = hw::RunBatchPipeline(forTool.size(), batches, hooks);
    for (MenuLogo& m : menuLogos) {  // (this thread only: the pipeline is over)
      const std::string key = hdquality::KeyOf(m.name), from = texup::logogeom::LoadingKeyOf(key);
      const auto straight = straightLogos.find(from);
      const char* cls = texup::kLogoClass;
      if (straight != straightLogos.end()) {
        std::string why;
        if (!texup::logogeom::StraightenMenu(key, m.big, m.bgra, static_cast<int>(m.w), static_cast<int>(m.h), straight->second, &why)) noteLogo(m.name, why);
      } else {
        // Its loading logo was left out by --only, or the model failed on it: this file is written without the straight letters, as a
        // logo of the class before, so the next generation makes both again. (Not on this disc, the player's own file, or letters that
        // cannot be found: the next run would find the same, so it stays.)
        const std::wstring file = std::wstring(from.begin(), from.end()) + L".png";
        const bool leftOut = !only.empty() && _wcsnicmp(file.c_str(), only.c_str(), only.size()) != 0 && fs::exists(in / file, ec) &&
                             (!fs::exists(out / file, ec) || hdquality::Find(quality, from));
        if (leftOut || weakLogos.count(from)) cls = texup::kLogoClassBefore;
      }
      if (finish(m.name, std::move(m.big), m.w * texup::kLogoScale, m.h * texup::kLogoScale, cls, m.result, m.device, texup::kLogoScale)) bump(made);
      else bump(failed);
      finished1(m.w, m.h);
    }
    menuLogos.clear();
    secGpu += gpuSeconds;
    runCount += ps.runs;
    secFinish += phaseSec(pipeStart);
    upscaled += ps.upscaled;
    fellBack += ps.fellBack;
    retried += ps.retried;
    gpuFailLines += health.totalFailures.load(), gpuFailedRuns += failedRuns.load(), gpuRetryProcs += retryProcesses.load(), gpuRecovered += recovered.load(), gpuUnrecovered += unrecovered.load();
    rejected += ps.rejected;
    if (!autoMode) {
      probeResult = L"not applicable (explicit device choice: no probe, no fallback)";
      if (ps.toolFailed || ps.stalled || ps.rejected > 0) std::wprintf(L"hp2-texup: explicit device %ls: tool %ls, %d result(s) rejected (no automatic fallback)\n", gpuMode.c_str(), ps.toolFailed ? L"failed" : ps.stalled ? L"stalled" : L"ok", ps.rejected);
    } else if (probing) {
      const bool bad = esrgan::NativeProbeFailed(ps.toolFailed, ps.stalled, ps.rejected, forTool.size());
      const std::wstring reason = ps.toolFailed ? L"the tool failed" : ps.stalled ? L"the tool stopped answering" : L"anomalous (black/garbled) results: " + std::to_wstring(ps.rejected) + L" of " + std::to_wstring(forTool.size());
      std::wstring newValue;
      if (bad) {
        const bool haveSafe = safeGpu >= 0 && static_cast<std::size_t>(safeGpu) < devices.size();
        const std::wstring fallbackName = haveSafe ? L"the Safe device " + devices[static_cast<std::size_t>(safeGpu)].name : std::wstring(L"Lanczos (no Safe device)");
        probeResult = L"FAILED on " + gpuName + L" (" + reason + L"); fallback to " + fallbackName + L" for the affected textures; remembered for this machine/driver";
        std::wprintf(L"hp2-texup: probe of the native device FAILED (%ls): the affected textures were redone with %ls; this GPU is skipped on later runs\n", reason.c_str(), fallbackName.c_str());
        newValue = L"bad:" + reason;
        for (wchar_t& c : newValue)
          if (c > 126 || c < 32) c = L'?';
        if (esrgan::SetVerdict(verdicts, verdictKey, newValue)) note(L"native GPU probe failed (" + reason + L"); verdict stored");
      } else if (ps.rejected == 0 && !ps.toolFailed && !ps.stalled) {
        probeResult = L"ok on " + gpuName;
        esrgan::SetVerdict(verdicts, verdictKey, L"good");
      } else {
        probeResult = L"ok on " + gpuName + L" (" + std::to_wstring(ps.rejected) + L" isolated result(s) redone on the Safe device)";
      }
      const std::wstring text = esrgan::FormatVerdicts(verdicts);
      if (text != verdictOld) {  // written only when the content changed
        std::string narrow;
        for (const wchar_t c : text) narrow += static_cast<char>(c);
        const fs::path tmpFile = verdictFile.wstring() + L".tmp";
        bool wrote = false;
        if (std::FILE* vf = _wfopen(tmpFile.c_str(), L"wb")) {
          wrote = std::fwrite(narrow.data(), 1, narrow.size(), vf) == narrow.size();
          wrote = std::fclose(vf) == 0 && wrote;
        }
        if (!wrote || !MoveFileExW(tmpFile.c_str(), verdictFile.c_str(), MOVEFILE_REPLACE_EXISTING)) {
          std::error_code rmEc;
          fs::remove(tmpFile, rmEc);  // (the old verdict file stays intact)
        }
      }
    } else {
      probeResult = skippedBad ? L"skipped: the native device failed a probe before on this machine and driver (delete gpu-verdict.ini to retry it)" : L"not applicable (no separate native device)";
    }
    fs::remove_all(work, ec);  // (only this run's own work files)
    done = before + forTool.size();
  }
  if (!classify && (filter == L"flat" || filter == L"auto")) {
    // The glyph list (ADR 0027): the hashes of the glyph textures (made now or kept from before), one per line, for the runtime's text
    // path. <replace folder>/glyphs.txt; --only limits it like everything else.
    std::vector<std::uint64_t> list, uiList;  // uiList (ADR 0037, pair mode only): glyphs plus the classifier's UI category
    for (const auto& f : fs::directory_iterator(in, ec)) {
      const std::wstring name = f.path().filename().wstring();
      std::uint64_t hash = 0;
      if (!f.is_regular_file() || f.path().extension() != L".png" || !texpack::ParseName(name, hash)) continue;
      if (!only.empty() && _wcsnicmp(name.c_str(), only.c_str(), only.size()) != 0) continue;
      std::uint32_t gw = 0, gh = 0;
      std::vector<std::uint32_t> px;
      if (!texpack::ReadPng(f.path().wstring(), gw, gh, px)) continue;
      const bool isGlyph = texup::IsGlyph(px, gw, gh);
      if (isGlyph && !(logosOn && logoOf(name))) list.push_back(hash);
      if (pairMode && (isGlyph || texup::CategoryOf(texup::PickModel(px, gw, gh), false) == texup::Category::UI)) uiList.push_back(hash);
    }
    // written (temporary file + MoveFileExW) only when the content changed; false when it could not be written
    const auto writeList = [&](std::vector<std::uint64_t>& l, const fs::path& file) {
      std::sort(l.begin(), l.end());
      l.erase(std::unique(l.begin(), l.end()), l.end());
      std::string text;
      for (const std::uint64_t hash : l) {
        char line[24];
        std::snprintf(line, sizeof line, "%016llX\n", static_cast<unsigned long long>(hash));
        text += line;
      }
      std::string oldText;
      bool listed = hdquality::ReadWholeFile(file, oldText) && oldText == text;
      if (!listed) {
        const fs::path tmpFile = file.wstring() + L".tmp";
        bool wrote = false;
        if (std::FILE* gf = _wfopen(tmpFile.c_str(), L"wb")) {
          wrote = std::fwrite(text.data(), 1, text.size(), gf) == text.size();
          wrote = std::fclose(gf) == 0 && wrote;
        }
        listed = wrote && MoveFileExW(tmpFile.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
        if (!listed) {
          std::error_code rmEc;
          fs::remove(tmpFile, rmEc);  // (the old list stays intact)
        }
      }
      return listed;
    };
    if (writeList(list, out / L"glyphs.txt")) std::wprintf(L"hp2-texup: %zu glyph texture(s) listed in glyphs.txt (%d made now)\n", list.size(), glyphs);
    if (pairMode && writeList(uiList, out / L"ui.txt")) std::wprintf(L"hp2-texup: %zu UI texture(s) listed in ui.txt\n", uiList.size());
  }
  if (toolRan || tiny > 0)
    std::wprintf(L"hp2-texup: %d textures upscaled with Real-ESRGAN, %d retried, %d fell back to Lanczos, %d few-colour flat\n", upscaled, retried, fellBack, fewColour);
  if (gpuFailedRuns > 0) std::wprintf(L"hp2-texup: gpu-failures: %d run(s) lost the GPU, %d texture(s) recovered by retries, %d could not be upscaled\n", gpuFailedRuns, gpuRecovered, gpuUnrecovered);
  else if (fewColour > 0)
    std::wprintf(L"hp2-texup: %d few-colour flat texture(s) upscaled with the vector-style filter\n", fewColour);
  saveQuality();
  emitWork(true);
  report(total);
  if (!classify) std::wprintf(L"hp2-texup: %d made, %d kept (already there), %d failed, %d model results rejected\n", made, kept, failed, rejected);
  if (!classify) {
    // ONE consolidated summary (texup.log), built here and written with a single call: phase timings, the threads that were active
    // (logical), the Vulkan device, the tool's -j, the video memory budget, the errors.
    const double totalSec = phaseSec(startedAt);
    const auto add = [&](const wchar_t* fmt, auto... args) {
      wchar_t buf[1200];
      const int n = std::swprintf(buf, 1200, fmt, args...);
      if (n > 0) summary.append(buf, static_cast<std::size_t>(n));
      summary += L'\n';
    };
    add(L"summary: ---- hp2-texup run summary ----");
    add(L"summary: usage %ls%ls, scale %ux, filter %ls", hw::GenUsageKey(usageKind), usageGiven ? L"" : L" (no --usage given: default)", scale, filter.c_str());
    add(L"summary: threads %u of %u logical processors (%ls), priority class 0x%X%ls", threads, cores, threadsArg ? L"--threads" : L"preset", usedPreset.priorityClass,
        usedPreset.backgroundIo ? L" + background I/O" : L"");
    if (toolRan || tiny > 0) {
      add(L"summary: GPU %ls (%u MB video memory), choice: %ls", gpuName.c_str(), gpuVramMb, gpuChoice.c_str());
      add(L"summary: GPU probe: %ls", probeResult.c_str());
      add(L"summary: realesrgan -j %d:%d:%d -t %d, video memory budget %u MB, pause %u ms", usedPreset.jLoad, usedPreset.jProc, usedPreset.jSave,
          usedPreset.tile, usedPreset.vramBudgetMb, usedPreset.batchPauseMs);
      add(L"summary: runs planned: %zu, %.1f textures on average (caps: %zu textures, %llu input pixels per run)", batchCount,
          batchCount ? static_cast<double>(batchItems) / static_cast<double>(batchCount) : 0.0, batchItemCap, static_cast<unsigned long long>(batchPixelCap));
      add(L"summary: tool runs %d (main and retry), tool processes started %d", runCount, g_toolSpawns.load());
      add(L"summary: GPU failure lines %d, failed runs %d, retry processes %d, textures recovered %d, not recovered %d", gpuFailLines, gpuFailedRuns, gpuRetryProcs, gpuRecovered, gpuUnrecovered);
    }
    add(L"summary: phases: prepare %.1f s, tool running (GPU busy) %.1f s of %.1f s streaming pipeline wall time, total %.1f s", secPrepare, secGpu, secFinish, totalSec);
    add(L"summary: %d made, %d kept, %d failed, %d upscaled with Real-ESRGAN, %d rejected, %d retried, %d fell back to Lanczos", made, kept, failed, upscaled, rejected, retried, fellBack);
    if (errors.empty()) add(L"summary: no errors");
    for (const std::wstring& e : errors) add(L"summary: error: %ls", e.c_str());
    WriteWholeToStdout(summary);
  }
  return failed ? 1 : 0;
}
