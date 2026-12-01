// Pure decisions of hp2-texup's Real-ESRGAN step (no Vulkan calls: tested with fake device lists).
// Background: on some newer NVIDIA GPUs/drivers the native Vulkan device of realesrgan-ncnn-vulkan writes black or wrong
// images (and can fault the GPU), while the same card through the "Microsoft Direct3D12 (...)" Vulkan layer is correct, only
// slower. ncnn's -g index is the order of vkEnumeratePhysicalDevices, which `Gpu` lists keep.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cwctype>
#include <string>
#include <utility>
#include <vector>

namespace esrgan {

enum GpuType { kOther = 0, kIntegrated = 1, kDiscrete = 2, kVirtual = 3, kCpu = 4 };  // VkPhysicalDeviceType

struct Gpu {
  std::wstring name;
  int type = kOther;
  unsigned vramMb = 0;  // the largest device-local memory heap (0: unknown)
};

inline std::wstring Lower(std::wstring s) {
  for (wchar_t& c : s) c = static_cast<wchar_t>(std::towlower(c));
  return s;
}

// CPU / software devices (the "Microsoft Basic Render Driver", llvmpipe...): they crash or hang the tool.
inline bool IsSoftware(const Gpu& g) {
  const std::wstring n = Lower(g.name);
  return g.type == kCpu || n.find(L"basic render") != std::wstring::npos || n.find(L"llvmpipe") != std::wstring::npos ||
         n.find(L"swiftshader") != std::wstring::npos;
}

// "Microsoft Direct3D12 (NVIDIA GeForce RTX 5070 Ti)" -> inner = "NVIDIA GeForce RTX 5070 Ti".
inline bool IsD3D12Layer(const Gpu& g, std::wstring* inner = nullptr) {
  const std::wstring n = Lower(g.name), tag = L"direct3d12";
  if (n.find(L"microsoft") == std::wstring::npos || n.find(tag) == std::wstring::npos) return false;
  if (inner) {
    const std::size_t a = g.name.find(L'('), b = g.name.rfind(L')');
    *inner = a != std::wstring::npos && b != std::wstring::npos && b > a ? g.name.substr(a + 1, b - a - 1) : std::wstring();
  }
  return true;
}

inline bool Usable(const Gpu& g) { return !IsSoftware(g); }

// First native (not the D3D12 layer) device of the best kind: discrete, else integrated/other. -1: none.
inline int FirstNative(const std::vector<Gpu>& d, bool discreteOnly) {
  for (int pass = 0; pass < 2; ++pass)
    for (std::size_t i = 0; i < d.size(); ++i) {
      if (!Usable(d[i]) || IsD3D12Layer(d[i])) continue;
      if (pass == 0 ? d[i].type == kDiscrete : (!discreteOnly && d[i].type != kDiscrete)) return static_cast<int>(i);
    }
  return -1;
}

// "Fast" path: the native driver's discrete GPU. -1: none (then the tool picks by itself).
inline int ChooseFast(const std::vector<Gpu>& d) { return FirstNative(d, false); }

// "Safe" path: never a CPU/software device; the Direct3D 12 layer of a card that also has a native device when there is one;
// otherwise the first discrete GPU (else the first integrated one). -1: nothing usable.
inline int ChooseSafe(const std::vector<Gpu>& d) {
  for (std::size_t i = 0; i < d.size(); ++i) {
    std::wstring inner;
    if (!Usable(d[i]) || !IsD3D12Layer(d[i], &inner) || inner.empty()) continue;
    const std::wstring want = Lower(inner);
    for (std::size_t k = 0; k < d.size(); ++k) {
      if (k == i || !Usable(d[k]) || IsD3D12Layer(d[k])) continue;
      const std::wstring have = Lower(d[k].name);
      if (have == want || have.find(want) != std::wstring::npos || want.find(have) != std::wstring::npos) return static_cast<int>(i);
    }
  }
  for (std::size_t i = 0; i < d.size(); ++i)
    if (Usable(d[i]) && d[i].type == kDiscrete) return static_cast<int>(i);
  for (std::size_t i = 0; i < d.size(); ++i)
    if (Usable(d[i]) && d[i].type == kIntegrated) return static_cast<int>(i);
  return -1;
}

// The tool is never given an image smaller than this on a side (it fails on them on affected drivers); Lanczos instead.
constexpr unsigned kMinToolSide = 16;
inline bool TooSmallForTool(unsigned w, unsigned h) { return w < kMinToolSide || h < kMinToolSide; }

// Retry batches: [begin, end) ranges of at most `maxBatch` items.
constexpr std::size_t kRetryBatch = 16;
inline std::vector<std::pair<std::size_t, std::size_t>> Batches(std::size_t n, std::size_t maxBatch = kRetryBatch) {
  std::vector<std::pair<std::size_t, std::size_t>> r;
  if (maxBatch == 0) maxBatch = 1;
  for (std::size_t b = 0; b < n; b += maxBatch) r.emplace_back(b, std::min(n, b + maxBatch));
  return r;
}

}  // namespace esrgan
