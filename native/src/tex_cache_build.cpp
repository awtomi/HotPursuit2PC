// The prepared texture cache: building it (ADR 0024). See tex_cache.h.
#include "bc7.h"
#include "tex_cache.h"

#include <windows.h>
#include <objbase.h>
#include <io.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace texcache {
namespace {

using u32 = std::uint32_t;
using u64 = std::uint64_t;

struct Made {
  IndexEntry e{};
  std::vector<u32> data;
  bool ready = false, reused = false, failed = false;
  double psnr = -1;  // BC7 made now: level 0's PSNR
  std::wstring note;
};

constexpr double kMinPsnr = 30.0;  // a BC7 picture below this (dB, level 0, RGBA) is stored as RGBA8 instead

std::vector<u32> FromFile(const std::vector<u32>& bgra) {  // BGRA (file alpha) -> RGBA (GS alpha), as the game loads it
  std::vector<u32> out(bgra.size());
  for (std::size_t i = 0; i < bgra.size(); ++i) {
    const u32 v = bgra[i];
    out[i] = ((v >> 16) & 0xFF) | (v & 0xFF00) | ((v & 0xFF) << 16) | (texpack::AlphaFromFile(v >> 24) << 24);
  }
  return out;
}

bool IsPow2(u32 v) { return v && (v & (v - 1)) == 0; }

// One replacement: decoded, checked against the game's texture when its dump is there, mipmapped, encoded.
void Make(const Source& s, const std::wstring& dump, bool useBc7, Made& m) {
  m.e.hash = s.hash;
  m.e.stamp = s.stamp;
  m.e.levels = 1;
  u32 ow = 0, oh = 0;
  const std::wstring name = fs::path(s.path).filename().wstring();
  if (!ParseSize(name, ow, oh) && !(dump.size() && ParseSize(fs::path(dump).filename().wstring(), ow, oh))) {
    m.e.flags = kNoData;
    m.note = name + L": no original size in its name (the game loads it as before)";
    return;
  }
  u32 iw = 0, ih = 0;
  std::vector<u32> bgra;
  if (!texpack::ReadPng(s.path, iw, ih, bgra)) {
    m.e.flags = kNoData;
    m.failed = true;
    m.note = name + L" could not be read as an image";
    return;
  }
  const u32 scale = texpack::ReplacementScale(iw, ih, ow, oh);
  if (!scale) {
    m.e.flags = kNoData;
    m.failed = true;
    m.note = name + L" is not its texture's size times 1, 2, 4, 8 or 16";
    return;
  }
  texpack::Image img;
  img.w = iw;
  img.h = ih;
  img.scale = scale;
  img.texels = FromFile(bgra);
  bgra.clear();
  bgra.shrink_to_fit();
  std::uint8_t flags = 0;
  std::vector<u32> original;  // the game's own texture, when its dump is there: the same checks as when the game loads the PNG
  if (!dump.empty()) {
    u32 dw = 0, dh = 0;
    std::vector<u32> d;
    if (texpack::ReadPng(dump, dw, dh, d) && dw == ow && dh == oh) {
      original = FromFile(d);
      if (texpack::Hash(original.data(), ow, oh) == s.hash)
        flags |= kChecked | kWrapRule2 | kWrapRule3;
      else
        original.clear();
    }
  }
  // (never bled: the game draws the colour under alpha 0 of some textures, the forest's road shoulder)
  const texpack::Prepared p = texpack::PrepareReplacement(img, original.empty() ? nullptr : original.data(), true, false);
  if (p.rejected) {
    m.e.flags = kChecked | kRejected;
    m.e.w = iw;
    m.e.h = ih;
    m.e.scale = static_cast<std::uint8_t>(scale);
    m.note = name + L" not used: its alpha differs from the texture's";
    return;
  }
  if (p.restored || p.wrapped) flags |= kRestored;
  for (std::size_t i = 0; i < static_cast<std::size_t>(iw) * ih; ++i)
    if ((img.texels[i] >> 24) == 0) {
      flags |= kZeroAlpha;
      break;
    }
  const bool bc = useBc7 && iw % 4 == 0 && ih % 4 == 0;
  m.e.w = iw;
  m.e.h = ih;
  m.e.scale = static_cast<std::uint8_t>(scale);
  m.e.levels = static_cast<std::uint8_t>(img.levels);
  m.e.format = bc ? kBc7 : kRgba8;
  m.e.flags = flags;
  if (bc) {
    std::size_t words = 0;
    for (u32 l = 0; l < img.levels; ++l) words += LevelWords(kBc7, iw, ih, l);
    m.data.resize(words);
    std::size_t src = 0, dst = 0;
    for (u32 l = 0; l < img.levels; ++l) {
      const u32 lw = std::max(1u, iw >> l), lh = std::max(1u, ih >> l);
      bc7::EncodeImage(img.texels.data() + src, lw, lh, reinterpret_cast<std::uint8_t*>(m.data.data() + dst));
      src += static_cast<std::size_t>(lw) * lh;
      dst += LevelWords(kBc7, iw, ih, l);
    }
    // (the encoder's quality on this picture, for the summary: level 0, every channel; alpha in GS units counts as it is stored)
    std::vector<u32> back(static_cast<std::size_t>(iw) * ih);
    bc7::DecodeImage(reinterpret_cast<const std::uint8_t*>(m.data.data()), iw, ih, back.data());
    double se = 0;
    for (std::size_t i = 0; i < back.size(); ++i)
      for (int c = 0; c < 32; c += 8) {
        const double d = static_cast<double>((back[i] >> c) & 0xFF) - static_cast<double>((img.texels[i] >> c) & 0xFF);
        se += d * d;
      }
    const double mse = se / (static_cast<double>(back.size()) * 4);
    m.psnr = mse > 0 ? 10 * std::log10(255.0 * 255.0 / mse) : 99.0;
    if (m.psnr < kMinPsnr) {  // (noise-like pictures BC7 cannot hold: kept exact)
      m.note = name + L": BC7 quality only " + std::to_wstring(static_cast<int>(m.psnr + 0.5)) + L" dB, kept uncompressed";
      m.psnr = -1;
      m.e.format = kRgba8;
      m.data = std::move(img.texels);
    } else if (!IsPow2(ow) || !IsPow2(oh)) {  // (a crop picture: the game pads it to its GS texture)
      std::size_t edge = m.data.size();
      for (u32 l = 0; l < img.levels; ++l) m.data.resize(m.data.size() + EdgeWords(iw, ih, l));
      std::size_t from = 0;
      for (u32 l = 0; l < img.levels; ++l) {
        const u32 lw = std::max(1u, iw >> l), lh = std::max(1u, ih >> l);
        bc7::EncodeEdges(img.texels.data() + from, lw, lh, reinterpret_cast<std::uint8_t*>(m.data.data() + edge));
        from += static_cast<std::size_t>(lw) * lh;
        edge += EdgeWords(iw, ih, l);
      }
      m.e.flags |= kEdgeBlocks;
    }
  } else {
    m.data = std::move(img.texels);
  }
}

}  // namespace

BuildResult Build(const BuildOptions& o) {
  BuildResult r;
  const auto t0 = std::chrono::steady_clock::now();
  const fs::path out = o.output.empty() ? CachePath(o.texRoot) : o.output;
  const std::vector<Source> sources = ScanReplace(o.texRoot / L"replace");
  std::unordered_map<u64, std::wstring> dumps;
  std::error_code ec;
  for (const wchar_t* folder : {L"disc", L"dump"}) {  // (the 1x originals: the launcher's extraction from the disc, then a developer dump)
    for (fs::directory_iterator it(o.texRoot / folder, ec), end; !ec && it != end; it.increment(ec)) {
      u64 hash = 0;
      if (it->path().extension() == L".png" && texpack::ParseName(it->path().filename().wstring(), hash)) dumps[hash] = it->path().wstring();
    }
    ec.clear();
  }
  for (const Source& s : sources) r.sourceBytes += fs::file_size(s.path, ec);
  const u32 settings = o.bc7 ? 0u : static_cast<u32>(kSettingRgba8);
  Reader old;  // entries of an earlier build whose PNG is unchanged are copied, not made again
  if (!old.Open(out) || old.outdated() || old.header().settings != settings) old.Close();

  fs::create_directories(out.parent_path(), ec);
  const fs::path part = out.wstring() + L".part";
  std::FILE* f = _wfopen(part.c_str(), L"wb");
  if (!f) {
    r.error = L"cannot write " + part.wstring();
    return r;
  }
  Header h{};
  std::memcpy(h.magic, kMagic, 8);
  h.version = kVersion;
  h.encoder = kEncoderVersion;
  h.settings = settings;
  h.fingerprint = Fingerprint(sources);
  h.reserved[0] = o.profile;
  std::unordered_set<u64> uiHashes;  // ui.txt (ADR 0037): the textures routed to the UI upscaler
  if (o.profile != 0) {
    std::string text;
    if (std::FILE* uf = _wfopen((o.texRoot / L"replace" / L"disc" / L"ui.txt").c_str(), L"rb")) {
      char buf[4096];
      for (std::size_t got; (got = std::fread(buf, 1, sizeof buf, uf)) > 0;) text.append(buf, got);
      std::fclose(uf);
    }
    for (const u64 hv : texpack::ParseGlyphList(text)) uiHashes.insert(hv);
  }
  bool writeOk = std::fwrite(&h, sizeof h, 1, f) == 1;
  u64 at = sizeof h;

  const u32 n = static_cast<u32>(sources.size());
  const unsigned threads = std::max(1u, o.threads ? o.threads : std::thread::hardware_concurrency());
  const u32 window = threads * 2 + 2;  // (entries in memory at once: a 2048x2048 one is ~28 MB while it is made)
  std::vector<Made> made(n);
  std::mutex mx;
  std::condition_variable cv;
  u32 next = 0, written = 0;
  const auto cancelled = [&] { return o.cancel && o.cancel->load(); };
  std::vector<std::thread> pool;
  for (unsigned t = 0; t < threads; ++t)
    pool.emplace_back([&] {
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
      const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
      for (;;) {
        u32 i;
        {
          std::unique_lock<std::mutex> lock(mx);
          cv.wait(lock, [&] { return next >= n || next < written + window || cancelled(); });
          if (next >= n || cancelled()) break;
          i = next++;
        }
        Made m;
        const Source& s = sources[i];
        const auto d = dumps.find(s.hash);
        const IndexEntry* prev = old.Find(s.hash);
        // (an unchecked entry is made again once the game's texture has been dumped: it can then be checked here)
        // (a checked, restored entry from before kWrapRule3 is made again: an old wrap rule may have blended a picture's edges)
        const bool oldWrap = prev && (prev->flags & (kChecked | kRestored | kWrapRule3)) == (kChecked | kRestored) && d != dumps.end();
        if (prev && !oldWrap && prev->stamp == s.stamp && ((prev->flags & kChecked) || d == dumps.end()) && old.Read(*prev, m.data)) {
          m.e = *prev;
          m.reused = true;
        } else {
          m.data.clear();
          Make(s, d == dumps.end() ? std::wstring() : d->second, o.bc7, m);
          m.e.bytes = static_cast<u64>(m.data.size()) * 4;
          m.e.checksum = texpack::Hash(m.data.data(), static_cast<u32>(m.data.size()), 1);
        }
        {
          std::lock_guard<std::mutex> lock(mx);
          m.ready = true;
          made[i] = std::move(m);
        }
        cv.notify_all();
      }
      if (SUCCEEDED(co)) CoUninitialize();
    });

  std::vector<IndexEntry> index;
  index.reserve(n);
  for (u32 i = 0; i < n && writeOk; ++i) {
    Made m;
    {
      std::unique_lock<std::mutex> lock(mx);
      cv.wait(lock, [&] { return made[i].ready || cancelled(); });
      if (!made[i].ready) break;
      m = std::move(made[i]);
      made[i] = Made{};
      ++written;
    }
    cv.notify_all();
    if (!m.note.empty() && o.note) o.note(m.note);
    m.e.offset = at;
    if (!m.data.empty()) writeOk = std::fwrite(m.data.data(), 4, m.data.size(), f) == m.data.size();
    at += m.e.bytes;
    if (const u64 pad = (16 - at % 16) % 16; pad && writeOk) {
      static const char zero[16] = {};
      writeOk = std::fwrite(zero, 1, pad, f) == pad;
      at += pad;
    }
    if (o.profile != 0) {  // (category and slot of the entry; a Standard-profile cache keeps its reserved word as it was)
      const bool ui = uiHashes.count(m.e.hash) != 0;
      m.e.reserved = MakeEntryReserved(ui, ui ? o.uiSlot : o.worldSlot);
    }
    index.push_back(m.e);
    ++r.entries;
    r.reused += m.reused ? 1 : 0;
    r.failed += m.failed ? 1 : 0;
    if (m.e.flags & kNoData) ++r.skipped;
    else if (m.e.flags & kRejected) ++r.rejected;
    else (m.e.format == kBc7 ? r.bc7 : r.rgba8) += 1;
    r.checked += (m.e.flags & kChecked) ? 1 : 0;
    r.restored += (m.e.flags & kRestored) ? 1 : 0;
    if (m.psnr >= 0) {
      r.psnrSum += m.psnr;
      r.psnrMin = std::min(r.psnrMin, m.psnr);
      ++r.psnrCount;
    }
    if (o.progress) o.progress(i + 1, n);
  }
  {
    std::lock_guard<std::mutex> lock(mx);
    next = n;  // (no more work: also after a cancel or a write error)
  }
  cv.notify_all();
  for (std::thread& t : pool) t.join();
  if (writeOk && !cancelled() && index.size() == n) {
    h.indexOffset = at;
    h.count = n;
    h.dataBytes = at - sizeof h;
    h.reserved[1] = texpack::Hash(reinterpret_cast<const u32*>(index.data()), static_cast<u32>(index.size() * sizeof(IndexEntry) / 4), 1);
    writeOk = std::fwrite(index.data(), sizeof(IndexEntry), index.size(), f) == index.size() && std::fseek(f, 0, SEEK_SET) == 0 &&
              std::fwrite(&h, sizeof h, 1, f) == 1;
    // (on the disk before the rename: otherwise a power cut could leave the new name on half a file)
    writeOk = writeOk && std::fflush(f) == 0 && FlushFileBuffers(reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(f)))) != 0;
  } else {
    writeOk = false;
  }
  writeOk = std::fclose(f) == 0 && writeOk;
  old.Close();
  if (writeOk) writeOk = MoveFileExW(part.c_str(), out.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
  if (!writeOk) {
    DeleteFileW(part.c_str());  // (our own unfinished file)
    r.error = cancelled() ? L"Cancelled." : L"cannot write " + out.wstring();
    return r;
  }
  r.bytes = at + static_cast<u64>(n) * sizeof(IndexEntry);
  r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  r.ok = true;
  return r;
}

int RunCli(int argc, wchar_t** argv, int first, const fs::path& defaultRoot) {
  fs::path root = defaultRoot;
  BuildOptions o;
  bool progress = false, check = false;
  for (int i = first; i < argc; ++i) {
    const std::wstring a = argv[i];
    if (a == L"--rgba8") o.bc7 = false;
    else if (a == L"--threads" && i + 1 < argc) o.threads = static_cast<unsigned>(std::wcstoul(argv[++i], nullptr, 10));
    else if (a == L"--progress") progress = true;
    else if (a == L"--check") check = true;
    else if (a == L"--profile" && i + 1 < argc) {  // <hex>[:<ui slot>:<world slot>] (the launcher computes it from generated.ini's upscaler pair)
      const std::wstring v = argv[++i];
      wchar_t* end = nullptr;
      o.profile = std::wcstoull(v.c_str(), &end, 16);
      if (end && *end == L':') {
        o.uiSlot = static_cast<unsigned>(std::wcstoul(end + 1, &end, 10));
        if (end && *end == L':') o.worldSlot = static_cast<unsigned>(std::wcstoul(end + 1, nullptr, 10));
      }
    }
    else if (!a.empty() && a[0] != L'-') root = a;
    else {
      std::fwprintf(stderr, L"unknown option %ls\n", a.c_str());
      return 2;
    }
  }
  root = fs::absolute(root);
  if (check) {
    const Status s = Check(root);
    std::wprintf(L"prepared textures: %ls - %u of %u replacements current, %u entries, %.1f MB (%ls)\n",
                 !s.exists ? L"none" : !s.valid ? L"damaged or another version" : s.upToDate ? L"up to date" : L"out of date", s.current,
                 s.sources, s.entries, static_cast<double>(s.bytes) / 1048576.0, CachePath(root).c_str());
    return s.upToDate ? 0 : 1;
  }
  o.texRoot = root;
  std::wprintf(L"prebuild: %ls -> %ls\n", (root / L"replace").c_str(), CachePath(root).c_str());
  std::fflush(stdout);
  o.note = [](const std::wstring& t) {
    std::wprintf(L"prebuild: %ls\n", t.c_str());
    std::fflush(stdout);
  };
  if (progress)
    o.progress = [](u32 d, u32 t) {
      std::printf("progress %u %u\n", d, t);
      std::fflush(stdout);
    };
  const BuildResult r = Build(o);
  if (!r.ok) {
    std::fwprintf(stderr, L"prebuild failed: %ls\n", r.error.c_str());
    return 1;
  }
  std::wprintf(L"prebuild: %u prepared (%u BC7, %u RGBA8, %u reused), %u checked, %u restored, %u rejected, %u not prepared, %u failed; "
               L"%.1f MB from %.1f MB of PNG in %.1f s\n",
               r.bc7 + r.rgba8, r.bc7, r.rgba8, r.reused, r.checked, r.restored, r.rejected, r.skipped, r.failed,
               static_cast<double>(r.bytes) / 1048576.0, static_cast<double>(r.sourceBytes) / 1048576.0, r.seconds);
  if (r.psnrCount)
    std::wprintf(L"prebuild: BC7 quality %.1f dB on average, %.1f dB at worst (%u textures)\n", r.psnrSum / r.psnrCount, r.psnrMin, r.psnrCount);
  return r.failed ? 1 : 0;
}

}  // namespace texcache
