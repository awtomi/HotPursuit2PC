// hp2-texup: makes a texture pack from the textures the game dumped (ADR 0018), on the player's PC.
//   hp2-texup <dump folder> <replace folder> [--scale 2|4|8] [--filter lanczos|nearest|esrgan|auto] [--tool <exe>]
//             [--model <name>] [--only <hash prefix>] [--force] [--mark] [--classify]
// Each <hash>-<w>x<h>.png of the dump folder becomes the same name in the replace folder at `scale` times the size
// (existing files are kept unless --force: hand-made replacements are not overwritten).
//   lanczos  Lanczos-3, premultiplied alpha (default)
//   esrgan   an external ML upscaler with Real-ESRGAN's command line (realesrgan-ncnn-vulkan; --tool is its exe, called
//            by its path; models from <its folder>\models). It sees colour only: transparent texels are first filled from
//            their neighbours, and alpha is upscaled with Lanczos (a model would sharpen faint smoke haze into edges).
//            Its 4x results are halved for --scale 2. All textures go through it in one run (one model load).
//   auto     esrgan for photographic textures, lanczos for flat ones (menu art, fonts, line drawings); see --classify
// --mark draws a magenta frame (tests: a replaced texture is easy to see); --classify only lists each texture's kind.
#include "texture_pack.h"
#include "upscale.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

// Runs the upscaler on every PNG of `in`, results into `out`. Its window is hidden; waits for it.
bool RunTool(const fs::path& tool, const std::wstring& model, const fs::path& in, const fs::path& out) {
  std::wstring cmd = L"\"" + tool.wstring() + L"\" -i \"" + in.wstring() + L"\" -o \"" + out.wstring() + L"\" -n " + model + L" -s 4 -f png -m \"" +
                     (tool.parent_path() / L"models").wstring() + L"\"";
  STARTUPINFOW si = {sizeof si};
  PROCESS_INFORMATION pi = {};
  const std::wstring cwd = in.parent_path().wstring();  // (our own work folder, not the tool's)
  if (!CreateProcessW(tool.wstring().c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, cwd.c_str(), &si, &pi)) {
    std::fwprintf(stderr, L"cannot start %ls (error %lu)\n", tool.c_str(), GetLastError());
    return false;
  }
  WaitForSingleObject(pi.hProcess, INFINITE);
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

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 3) {
    std::fwprintf(stderr, L"usage: hp2-texup <dump folder> <replace folder> [--scale 2|4|8] [--filter lanczos|nearest|esrgan|auto] [--tool <exe>] "
                          L"[--model <name>] [--only <hash prefix>] [--force] [--mark] [--classify]\n");
    return 2;
  }
  const fs::path in = argv[1], out = argv[2];
  std::uint32_t scale = 4;
  std::wstring filter = L"lanczos", only, model = L"realesrgan-x4plus";
  fs::path tool;
  bool force = false, mark = false, classify = false;
  for (int i = 3; i < argc; ++i) {
    const std::wstring a = argv[i];
    if (a == L"--scale" && i + 1 < argc) scale = static_cast<std::uint32_t>(std::wcstoul(argv[++i], nullptr, 10));
    else if (a == L"--filter" && i + 1 < argc) filter = argv[++i];
    else if (a == L"--tool" && i + 1 < argc) tool = argv[++i];
    else if (a == L"--model" && i + 1 < argc) model = argv[++i];
    else if (a == L"--only" && i + 1 < argc) only = argv[++i];
    else if (a == L"--force") force = true;
    else if (a == L"--mark") mark = true;
    else if (a == L"--classify") classify = true;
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
  if (scale != 2 && scale != 4 && (scale != 8 || ml)) {
    std::fwprintf(stderr, ml ? L"--scale must be 2 or 4 with esrgan and auto\n" : L"--scale must be 2, 4 or 8\n");
    return 2;
  }
  std::error_code ec;
  if (ml && !classify && !fs::is_regular_file(tool, ec)) {
    std::fwprintf(stderr, L"--filter %ls needs --tool <path of realesrgan-ncnn-vulkan.exe>\n", filter.c_str());
    return 2;
  }
  if (!classify) fs::create_directories(out, ec);

  const auto finish = [&](const std::wstring& name, std::vector<std::uint32_t> big, std::uint32_t bw, std::uint32_t bh) {
    if (mark) texup::Mark(big, bw, bh, scale * 2);
    if (texpack::WritePng((out / name).wstring(), bw, bh, big)) return true;
    std::fwprintf(stderr, L"cannot write %ls\n", (out / name).c_str());
    return false;
  };
  int made = 0, kept = 0, failed = 0;
  std::vector<Job> forTool;
  for (const auto& f : fs::directory_iterator(in, ec)) {
    const std::wstring name = f.path().filename().wstring();
    std::uint64_t hash = 0;
    if (!f.is_regular_file() || f.path().extension() != L".png" || !texpack::ParseName(name, hash)) continue;
    if (!only.empty() && _wcsnicmp(name.c_str(), only.c_str(), only.size()) != 0) continue;
    if (!classify && !force && fs::exists(out / name, ec)) {
      ++kept;
      continue;
    }
    Job job;
    job.name = name;
    if (!texpack::ReadPng(f.path().wstring(), job.w, job.h, job.bgra)) {
      std::fwprintf(stderr, L"cannot read %ls\n", name.c_str());
      ++failed;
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
    const auto big = texup::Upscale(job.bgra, job.w, job.h, scale, filter == L"nearest" ? texup::Filter::Nearest : texup::Filter::Lanczos);
    if (finish(name, big, job.w * scale, job.h * scale)) ++made;
    else ++failed;
  }

  if (!forTool.empty()) {
    // a work folder of our own next to the results: colour-only inputs, the tool's outputs (removed afterwards)
    fs::path work = out / L".texup-work";
    for (int k = 2; fs::exists(work, ec); ++k) work = out / (L".texup-work-" + std::to_wstring(k));
    fs::create_directories(work / L"in", ec);
    fs::create_directories(work / L"out", ec);
    for (const Job& j : forTool)
      if (!texpack::WritePng((work / L"in" / j.name).wstring(), j.w, j.h, texup::OpaqueFilled(j.bgra, j.w, j.h))) ++failed;
    std::wprintf(L"hp2-texup: %zu texture(s) through %ls (%ls)...\n", forTool.size(), tool.filename().c_str(), model.c_str());
    const bool ran = RunTool(tool, model, work / L"in", work / L"out");
    for (const Job& j : forTool) {
      std::uint32_t rw = 0, rh = 0;
      std::vector<std::uint32_t> rgb;
      if (!ran || !texpack::ReadPng((work / L"out" / j.name).wstring(), rw, rh, rgb) || rw != j.w * 4 || rh != j.h * 4) {
        std::fwprintf(stderr, L"no 4x result for %ls\n", j.name.c_str());
        ++failed;
        continue;
      }
      std::vector<std::uint32_t> big = texup::WithAlpha(rgb, texup::Upscale(j.bgra, j.w, j.h, 4, texup::Filter::Lanczos));
      if (scale == 2) big = texup::Half(big, rw, rh);
      if (finish(j.name, big, j.w * scale, j.h * scale)) ++made;
      else ++failed;
    }
    fs::remove_all(work, ec);  // (only this run's own work files)
  }
  if (!classify) std::wprintf(L"hp2-texup: %d made, %d kept (already there), %d failed\n", made, kept, failed);
  return failed ? 1 : 0;
}
