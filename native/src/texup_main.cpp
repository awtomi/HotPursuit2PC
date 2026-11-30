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

#include <windows.h>

#include <cstdio>
#include <algorithm>
#include <cstdlib>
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

}  // namespace

int wmain(int argc, wchar_t** argv) {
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
