// hp2-texup: makes a texture pack from the textures the game dumped (ADR 0018), on the player's PC.
//   hp2-texup <dump folder> <replace folder> [--scale 2|4|8] [--upgrade] [--filter lanczos|nearest|esrgan|auto] [--tool <exe>]
//             [--model <name>] [--only <hash prefix>] [--force] [--mark] [--classify] [--coverage] [--progress]
// Each <hash>-<w>x<h>.png of the dump folder becomes the same name in the replace folder at `scale` times the size
// (existing files are kept unless --force: hand-made replacements are not overwritten).
//   lanczos  Lanczos-3, premultiplied alpha (default)
//   esrgan   an external ML upscaler with Real-ESRGAN's command line (realesrgan-ncnn-vulkan; --tool is its exe, called
//            by its path; models from <its folder>\models). It sees colour only: transparent texels are first filled from
//            their neighbours, and alpha is upscaled with Lanczos (a model would sharpen faint smoke haze into edges).
//            Its 4x results are halved for --scale 2 and doubled with Lanczos for --scale 8. All textures go through it in one run (one model load).
//   auto     esrgan for photographic textures, lanczos for flat ones (menu art, fonts, line drawings); see --classify
// --upgrade: files in the replace folder at a lower scale than --scale are made again; the old ones are moved (never deleted)
// to <replace folder>\..\archive\<k>x.
// --mark draws a magenta frame (tests: a replaced texture is easy to see); --classify only lists each texture's kind;
// --coverage only compares existing replacements with their originals: the share of texels an alpha test at half opacity
// keeps, in the original and in each mip level the game would draw (cut-out foliage must not thin out or thicken).
// --progress prints "progress <done> <total>" lines (flushed) as textures complete, for a front end (the launcher). Every
// result file is written whole under a temporary name and renamed (texpack::WritePng), so an interrupted run leaves no
// half image that a rerun would keep (only "*.png.part" files, which nothing reads).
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

// Runs the upscaler on every PNG of `in`, results into `out`. Its window is hidden; waits for it (calling `tick` about
// twice a second meanwhile).
bool RunTool(const fs::path& tool, const std::wstring& model, const fs::path& in, const fs::path& out, const std::function<void()>& tick) {
  std::wstring cmd = L"\"" + tool.wstring() + L"\" -i \"" + in.wstring() + L"\" -o \"" + out.wstring() + L"\" -n " + model + L" -s 4 -f png -m \"" +
                     (tool.parent_path() / L"models").wstring() + L"\"";
  STARTUPINFOW si = {sizeof si};
  PROCESS_INFORMATION pi = {};
  const std::wstring cwd = in.parent_path().wstring();  // (our own work folder, not the tool's)
  if (!CreateProcessW(tool.wstring().c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, cwd.c_str(), &si, &pi)) {
    std::fwprintf(stderr, L"cannot start %ls (error %lu)\n", tool.c_str(), GetLastError());
    return false;
  }
  while (WaitForSingleObject(pi.hProcess, 500) == WAIT_TIMEOUT) tick();
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  if (code != 0) std::fwprintf(stderr, L"%ls ended with code %lu\n", tool.filename().c_str(), code);
  return code == 0;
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
  // hp2-texup --prebuild [<textures folder>] [--rgba8] [--threads N] [--progress] [--check]: the prepared texture cache
  // (ADR 0024) from <textures folder>\replace (default: HP2_TEX_DIR, else the textures folder next to this program).
  if (argc >= 2 && std::wstring(argv[1]) == L"--prebuild") {
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const wchar_t* dir = _wgetenv(L"HP2_TEX_DIR");
    return texcache::RunCli(argc, argv, 2, dir && *dir ? fs::path(dir) : fs::path(self).parent_path() / L"textures");
  }
  if (argc < 3) {
    std::fwprintf(stderr, L"usage: hp2-texup <dump folder> <replace folder> [--scale 2|4|8] [--filter lanczos|nearest|esrgan|auto] [--tool <exe>] "
                          L"[--model <name>] [--only <hash prefix>] [--force] [--upgrade] [--mark] [--classify] [--coverage] [--progress]\n");
    return 2;
  }
  const fs::path in = fs::absolute(argv[1]), out = fs::absolute(argv[2]);  // (the upscaler runs in its work folder)
  std::uint32_t scale = 4;
  std::wstring filter = L"lanczos", only, model = L"realesrgan-x4plus";
  fs::path tool;
  bool force = false, mark = false, classify = false, coverage = false, progress = false, upgrade = false;
  for (int i = 3; i < argc; ++i) {
    const std::wstring a = argv[i];
    if (a == L"--scale" && i + 1 < argc) scale = static_cast<std::uint32_t>(std::wcstoul(argv[++i], nullptr, 10));
    else if (a == L"--filter" && i + 1 < argc) filter = argv[++i];
    else if (a == L"--tool" && i + 1 < argc) tool = argv[++i];
    else if (a == L"--model" && i + 1 < argc) model = argv[++i];
    else if (a == L"--only" && i + 1 < argc) only = argv[++i];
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
  if (filter != L"lanczos" && filter != L"nearest" && filter != L"esrgan" && filter != L"auto") {
    std::fwprintf(stderr, L"--filter must be lanczos, nearest, esrgan or auto\n");
    return 2;
  }
  const bool ml = filter == L"esrgan" || filter == L"auto";
  if (scale != 2 && scale != 4 && scale != 8) {
    std::fwprintf(stderr, L"--scale must be 2, 4 or 8\n");
    return 2;
  }
  std::error_code ec;
  if (ml && !classify && !fs::is_regular_file(tool, ec)) {
    std::fwprintf(stderr, L"--filter %ls needs --tool <path of realesrgan-ncnn-vulkan.exe>\n", filter.c_str());
    return 2;
  }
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
  int made = 0, kept = 0, failed = 0, rejected = 0;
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
    Job job;
    job.name = name;
    if (!texpack::ReadPng(f.path().wstring(), job.w, job.h, job.bgra)) {
      std::fwprintf(stderr, L"cannot read %ls\n", name.c_str());
      ++failed;
      report(++done);
      continue;
    }
    texup::KindStats st;
    const texup::Kind kind = texup::Classify(job.bgra, job.w, job.h, &st);
    if (classify) {
      std::wprintf(L"%ls\t%ls\tequal neighbours %.2f\ttransparent %.2f\tpartly %.2f\n", name.c_str(),
                   kind == texup::Kind::Flat ? L"flat" : L"photo", st.equalNeighbours, st.transparent, st.partial);
      continue;
    }
    if (filter == L"esrgan" || (filter == L"auto" && kind == texup::Kind::Photo)) {
      forTool.push_back(std::move(job));
      continue;
    }
    auto big = texup::Upscale(job.bgra, job.w, job.h, scale, filter == L"nearest" ? texup::Filter::Nearest : texup::Filter::Lanczos);
    if (filter != L"nearest") big = texup::WithAlpha(big, texup::Upscale(job.bgra, job.w, job.h, scale, texup::Filter::Bilinear));
    if (finish(name, big, job.w * scale, job.h * scale)) ++made;
    else ++failed;
    report(++done);
  }

  if (!forTool.empty()) {
    // a work folder of our own next to the results: colour-only inputs, the tool's outputs (removed afterwards)
    const fs::path work = out / L".texup-work";
    fs::create_directories(work / L"in", ec);
    fs::create_directories(work / L"out", ec);
    for (const Job& j : forTool)
      if (!texpack::WritePng((work / L"in" / j.name).wstring(), j.w, j.h, texup::OpaqueFilled(j.bgra, j.w, j.h))) ++failed;
    std::wprintf(L"hp2-texup: %zu texture(s) through %ls (%ls)...\n", forTool.size(), tool.filename().c_str(), model.c_str());
    // (the tool stops at an image it cannot handle: what it wrote is kept, the rest goes through it one image at a time)
    const auto result = [&](const Job& j, std::uint32_t& rw, std::uint32_t& rh, std::vector<std::uint32_t>& rgb) {
      return texpack::ReadPng((work / L"out" / j.name).wstring(), rw, rh, rgb) && rw == j.w * 4 && rh == j.h * 4;
    };
    // (progress while the tool runs: the results it has written so far)
    const std::size_t before = done;
    const auto polled = [&] {
      if (!progress) return;
      std::size_t n = 0;
      std::error_code pec;
      for (const auto& f : fs::directory_iterator(work / L"out", pec)) n += f.path().extension() == L".png" ? 1 : 0;
      report(before + std::min(n, forTool.size()));
    };
    if (!RunTool(tool, model, work / L"in", work / L"out", polled)) {
      int again = 0;
      for (const Job& j : forTool) {
        std::uint32_t rw = 0, rh = 0;
        std::vector<std::uint32_t> rgb;
        if (result(j, rw, rh, rgb)) continue;
        ++again;
        RunTool(tool, model, work / L"in" / j.name, work / L"out" / j.name, polled);
      }
      std::wprintf(L"hp2-texup: %d texture(s) again one at a time\n", again);
    }
    for (const Job& j : forTool) {
      std::uint32_t rw = 0, rh = 0;
      std::vector<std::uint32_t> rgb;
      if (!result(j, rw, rh, rgb)) {
        std::fwprintf(stderr, L"no 4x result for %ls\n", j.name.c_str());
        ++failed;
        continue;
      }
      // The model sometimes writes black (or nearly black) images and still succeeds (149 of 402 in one run, drawn as
      // black hillsides): its result must keep the brightness of a plain Lanczos enlargement, or that is used instead.
      const std::vector<std::uint32_t> plain = texup::Upscale(j.bgra, j.w, j.h, 4, texup::Filter::Lanczos);
      const auto brightness = [&](const std::vector<std::uint32_t>& img) {
        double s = 0, n = 0;
        for (std::size_t i = 0; i < img.size(); ++i)
          if (plain[i] >> 24) s += ((img[i] >> 16) & 0xFF) + ((img[i] >> 8) & 0xFF) + (img[i] & 0xFF), n += 3;
        return n ? s / n : 0.0;
      };
      const double want = brightness(plain), got = brightness(rgb);
      if (want > 16 && (got < want * 0.6 || got > want * 1.6 + 16)) {
        std::fwprintf(stderr, L"model result for %ls rejected (brightness %.0f, expected about %.0f): Lanczos instead\n", j.name.c_str(), got, want);
        rgb = plain;
        ++rejected;
      }
      std::vector<std::uint32_t> big;
      if (scale == 8)  // the model's 4x result, then 2x Lanczos; alpha straight to 8x
        big = texup::WithAlpha(texup::Upscale(rgb, rw, rh, 2, texup::Filter::Lanczos), texup::Upscale(j.bgra, j.w, j.h, 8, texup::Filter::Bilinear));
      else {
        big = texup::WithAlpha(rgb, texup::Upscale(j.bgra, j.w, j.h, 4, texup::Filter::Bilinear));
        if (scale == 2) big = texup::Half(big, rw, rh);
      }
      if (finish(j.name, big, j.w * scale, j.h * scale)) ++made;
      else ++failed;
    }
    fs::remove_all(work, ec);  // (only this run's own work files)
    done = before + forTool.size();
  }
  report(total);
  if (!classify) std::wprintf(L"hp2-texup: %d made, %d kept (already there), %d failed, %d model results rejected\n", made, kept, failed, rejected);
  return failed ? 1 : 0;
}
