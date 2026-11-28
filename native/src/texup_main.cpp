// hp2-texup: makes a texture pack from the textures the game dumped (ADR 0018), on the player's PC, with classic filters.
//   hp2-texup <dump folder> <replace folder> [--scale 2|4|8] [--filter lanczos|nearest] [--only <hash prefix>] [--force] [--mark]
// Each <hash>-<w>x<h>.png of the dump folder becomes the same name in the replace folder at `scale` times the size
// (existing files are kept unless --force: hand-made replacements are not overwritten). --mark draws a magenta frame
// (tests: a replaced texture is easy to see).
#include "texture_pack.h"
#include "upscale.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

int wmain(int argc, wchar_t** argv) {
  if (argc < 3) {
    std::fwprintf(stderr, L"usage: hp2-texup <dump folder> <replace folder> [--scale 2|4|8] [--filter lanczos|nearest] [--only <hash prefix>] "
                          L"[--force] [--mark]\n");
    return 2;
  }
  const std::filesystem::path in = argv[1], out = argv[2];
  std::uint32_t scale = 4;
  texup::Filter filter = texup::Filter::Lanczos;
  std::wstring only;
  bool force = false, mark = false;
  for (int i = 3; i < argc; ++i) {
    const std::wstring a = argv[i];
    if (a == L"--scale" && i + 1 < argc) scale = static_cast<std::uint32_t>(std::wcstoul(argv[++i], nullptr, 10));
    else if (a == L"--filter" && i + 1 < argc) filter = std::wstring(argv[++i]) == L"nearest" ? texup::Filter::Nearest : texup::Filter::Lanczos;
    else if (a == L"--only" && i + 1 < argc) only = argv[++i];
    else if (a == L"--force") force = true;
    else if (a == L"--mark") mark = true;
    else {
      std::fwprintf(stderr, L"unknown option %ls\n", a.c_str());
      return 2;
    }
  }
  if (scale != 2 && scale != 4 && scale != 8) {
    std::fwprintf(stderr, L"--scale must be 2, 4 or 8\n");
    return 2;
  }
  std::error_code ec;
  std::filesystem::create_directories(out, ec);
  int made = 0, kept = 0, failed = 0;
  for (const auto& f : std::filesystem::directory_iterator(in, ec)) {
    const std::wstring name = f.path().filename().wstring();
    std::uint64_t hash = 0;
    if (!f.is_regular_file() || f.path().extension() != L".png" || !texpack::ParseName(name, hash)) continue;
    if (!only.empty() && _wcsnicmp(name.c_str(), only.c_str(), only.size()) != 0) continue;
    const std::filesystem::path target = out / name;
    if (!force && std::filesystem::exists(target, ec)) {
      ++kept;
      continue;
    }
    std::uint32_t w = 0, h = 0;
    std::vector<std::uint32_t> bgra;
    if (!texpack::ReadPng(f.path().wstring(), w, h, bgra)) {
      std::fwprintf(stderr, L"cannot read %ls\n", name.c_str());
      ++failed;
      continue;
    }
    std::vector<std::uint32_t> big = texup::Upscale(bgra, w, h, scale, filter);
    if (mark) texup::Mark(big, w * scale, h * scale, scale * 2);
    if (!texpack::WritePng(target.wstring(), w * scale, h * scale, big)) {
      std::fwprintf(stderr, L"cannot write %ls\n", target.c_str());
      ++failed;
      continue;
    }
    ++made;
  }
  std::wprintf(L"hp2-texup: %d made, %d kept (already there), %d failed\n", made, kept, failed);
  return failed ? 1 : 0;
}
