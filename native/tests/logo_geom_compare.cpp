// hp2-logo-geom-compare <disc 1x folder> <4x folder> <reference 4x folder> [folder for the results]
// Developer check of logo_geom.h on the developer's own disc, without the GPU: the 4x pictures are the model's results with the small
// print redrawn. Prints the difference from the reference per logo. Exit code 0: every logo within tolerance; 1: not; 2: usage.
#include "logo_geom.h"
#include "texture_pack.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

int wmain(int argc, wchar_t** argv) {
  if (argc < 4) {
    std::fwprintf(stderr, L"usage: hp2-logo-geom-compare <disc 1x folder> <4x folder> <reference 4x folder> [folder for the results]\n");
    return 2;
  }
  const std::filesystem::path disc = argv[1], current = argv[2], reference = argv[3];
  std::map<std::string, texup::logogeom::Straight> loading;
  bool good = true;
  // (each loading logo before its menu logo)
  for (const char* k : {"3361A69E988F55C9-512x184", "70EC7019CDD5018C-512x184", "9379EBEC8F4DC01A-512x448", "7BB821C724420A72-296x80", "3BF7AAE9E9266E00-296x80"}) {
    const std::string key = k;
    const std::wstring file = std::wstring(key.begin(), key.end()) + L".png";
    std::uint32_t w = 0, h = 0, bw = 0, bh = 0, rw = 0, rh = 0;
    std::vector<std::uint32_t> orig, big, ref;
    if (!texpack::ReadPng((disc / file).wstring(), w, h, orig) || !texpack::ReadPng((current / file).wstring(), bw, bh, big) ||
        !texpack::ReadPng((reference / file).wstring(), rw, rh, ref) || bw != w * 4 || bh != h * 4 || rw != bw || rh != bh) {
      std::wprintf(L"%ls: a picture is missing or has another size\n", file.c_str());
      good = false;
      continue;
    }
    std::string why;
    const std::string from = texup::logogeom::LoadingKeyOf(key);
    const bool done = from.empty() ? texup::logogeom::StraightenLogo(key, big, orig, static_cast<int>(w), static_cast<int>(h), loading[key], &why)
                                   : texup::logogeom::StraightenMenu(key, big, orig, static_cast<int>(w), static_cast<int>(h), loading[from], &why);
    if (!done) {
      std::wprintf(L"%ls: not straightened: %hs\n", file.c_str(), why.c_str());
      good = false;
      continue;
    }
    if (argc > 4 && !texpack::WritePng((std::filesystem::path(argv[4]) / file).wstring(), bw, bh, big)) {
      std::wprintf(L"%ls: cannot write the result\n", file.c_str());
      good = false;
    }
    int most = 0;
    std::uint64_t sum = 0;
    std::size_t over1 = 0, over8 = 0;
    for (std::size_t i = 0; i < big.size(); ++i) {
      if ((big[i] >> 24) == 0 && (ref[i] >> 24) == 0) continue;  // (invisible in both)
      int d = 0;
      for (int shift = 0; shift < 32; shift += 8) d = std::max(d, std::abs(static_cast<int>((big[i] >> shift) & 0xFF) - static_cast<int>((ref[i] >> shift) & 0xFF)));
      most = std::max(most, d), sum += static_cast<std::uint64_t>(d);
      if (d > 1) ++over1;
      if (d > 8) ++over8;
    }
    const bool ok = over8 <= 20 && over1 <= big.size() / 1000;  // (rounding, and ties in a sort, may fall the other way)
    std::wprintf(L"%ls: %ls  largest difference %d, mean %.5f, pixels off by more than 1: %zu, by more than 8: %zu\n", file.c_str(), ok ? L"OK" : L"DIFFERENT", most,
                 static_cast<double>(sum) / static_cast<double>(big.size()), over1, over8);
    good = good && ok;
  }
  return good ? 0 : 1;
}
