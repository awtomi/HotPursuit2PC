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
  unsigned driver = 0;  // VkPhysicalDeviceProperties::driverVersion (part of the verdict key)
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

// Native (not the D3D12 layer) device of the best kind: discrete first (the one with the most video memory, the first on a tie),
// else integrated/other likewise. -1: none.
inline int FirstNative(const std::vector<Gpu>& d, bool discreteOnly) {
  for (int pass = 0; pass < 2; ++pass) {
    int best = -1;
    for (std::size_t i = 0; i < d.size(); ++i) {
      if (!Usable(d[i]) || IsD3D12Layer(d[i])) continue;
      if (!(pass == 0 ? d[i].type == kDiscrete : (!discreteOnly && d[i].type != kDiscrete))) continue;
      if (best < 0 || d[i].vramMb > d[static_cast<std::size_t>(best)].vramMb) best = static_cast<int>(i);
    }
    if (best >= 0) return best;
  }
  return -1;
}

// "Fast" path: the native driver's discrete GPU. -1: none (then the tool picks by itself).
inline int ChooseFast(const std::vector<Gpu>& d) { return FirstNative(d, false); }

// "Safe" path: never a CPU/software device; the Direct3D 12 layer of a card that also has a native device when there is one;
// otherwise the first discrete GPU (else the first integrated one). -1: nothing usable.
// The fastest card wins: among the layers of native cards the discrete one with the most video memory (never an iGPU while a discrete
// card exists), then the native discrete cards by video memory, then the integrated ones.
inline int ChooseSafe(const std::vector<Gpu>& d) {
  int bestLayer = -1;
  int bestRank = -1;  // discrete 1, other 0
  unsigned bestVram = 0;
  for (std::size_t i = 0; i < d.size(); ++i) {
    std::wstring inner;
    if (!Usable(d[i]) || !IsD3D12Layer(d[i], &inner) || inner.empty()) continue;
    const std::wstring want = Lower(inner);
    for (std::size_t k = 0; k < d.size(); ++k) {
      if (k == i || !Usable(d[k]) || IsD3D12Layer(d[k])) continue;
      const std::wstring have = Lower(d[k].name);
      if (have == want || have.find(want) != std::wstring::npos || want.find(have) != std::wstring::npos) {
        const int rank = d[k].type == kDiscrete ? 1 : 0;
        const unsigned vram = std::max(d[k].vramMb, d[i].vramMb);
        if (bestLayer < 0 || rank > bestRank || (rank == bestRank && vram > bestVram)) bestLayer = static_cast<int>(i), bestRank = rank, bestVram = vram;
        break;
      }
    }
  }
  if (bestLayer >= 0) return bestLayer;
  int best = -1;
  for (const int kind : {kDiscrete, kIntegrated})
    for (std::size_t i = 0; i < d.size(); ++i)
      if (Usable(d[i]) && d[i].type == kind && (best < 0 || (d[static_cast<std::size_t>(best)].type == kind && d[i].vramMb > d[static_cast<std::size_t>(best)].vramMb)))
        best = static_cast<int>(i);
  return best >= 0 ? best : -1;
}

// "auto" path (v0.5.4): the fastest NATIVE discrete Vulkan GPU (measured ~17x faster than the D3D12 layer); the Safe device when there is
// no native discrete GPU, or when `nativeBad` (a persisted failed probe of this machine+GPU+driver). Never a software device.
inline int ChooseAuto(const std::vector<Gpu>& d, bool nativeBad = false) {
  if (!nativeBad) {
    const int n = FirstNative(d, true);
    if (n >= 0) return n;
  }
  return ChooseSafe(d);
}

// Probe verdict of the "auto" run on the native device: the tool failed/stalled, or at least a quarter of its results were
// anomalous (black/garbled, judged by the brightness check). A handful of rejects is not a sick device.
inline bool NativeProbeFailed(bool toolFailed, bool stalled, int rejected, std::size_t total) {
  return toolFailed || stalled || (total > 0 && static_cast<std::size_t>(rejected) * 4 >= total && rejected > 0);
}

// Verdict text is plain ASCII on one line: '=', CR/LF -> '_' in keys, CR/LF -> '_' in values, anything outside 32..126 -> '?'.
inline std::wstring SanitizeVerdictKey(std::wstring k) {
  for (wchar_t& c : k)
    if (c == L'=' || c == L'\n' || c == L'\r') c = L'_';
    else if (c > 126 || c < 32) c = L'?';
  return k;
}
inline std::wstring SanitizeVerdictValue(std::wstring v) {
  for (wchar_t& c : v)
    if (c == L'\n' || c == L'\r') c = L'_';
    else if (c > 126 || c < 32) c = L'?';
  return v;
}

// "machine|gpu name|driver" (the ini key, already in its sanitized form so lookups from any caller agree)
inline std::wstring VerdictKey(const std::wstring& machine, const Gpu& g) {
  return SanitizeVerdictKey(machine + L"|" + g.name + L"|" + std::to_wstring(g.driver));
}

// Persisted verdicts: lines "key=good" / "key=bad:reason". Kept in a sorted vector so the text is deterministic.
using Verdicts = std::vector<std::pair<std::wstring, std::wstring>>;
// Adds/overwrites by (sanitized) key; true when the stored content changed. False for an empty key.
inline bool SetVerdict(Verdicts& v, const std::wstring& rawKey, const std::wstring& rawValue) {
  const std::wstring key = SanitizeVerdictKey(rawKey), value = SanitizeVerdictValue(rawValue);
  if (key.empty()) return false;
  for (auto& e : v)
    if (e.first == key) {
      if (e.second == value) return false;
      e.second = value;
      return true;
    }
  v.emplace_back(key, value);
  std::sort(v.begin(), v.end());
  return true;
}
inline Verdicts ParseVerdicts(const std::wstring& text) {
  Verdicts v;
  std::size_t pos = 0;
  while (pos < text.size()) {
    std::size_t e = text.find(L'\n', pos);
    if (e == std::wstring::npos) e = text.size();
    std::wstring line = text.substr(pos, e - pos);
    pos = e + 1;
    while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
    if (line.empty() || line[0] == L';' || line[0] == L'#') continue;
    const std::size_t eq = line.find(L'=');
    if (eq == std::wstring::npos || eq == 0) continue;
    SetVerdict(v, line.substr(0, eq), line.substr(eq + 1));  // (duplicate keys: the last one wins)
  }
  std::sort(v.begin(), v.end());
  return v;
}
inline std::wstring FormatVerdicts(Verdicts v) {
  std::sort(v.begin(), v.end());
  std::wstring t;
  for (const auto& [k, val] : v) t += k + L"=" + val + L"\n";
  return t;
}
inline const std::wstring* FindVerdict(const Verdicts& v, const std::wstring& rawKey) {
  const std::wstring key = SanitizeVerdictKey(rawKey);
  for (const auto& e : v)
    if (e.first == key) return &e.second;
  return nullptr;
}
inline bool VerdictIsBad(const Verdicts& v, const std::wstring& key) {
  const std::wstring* s = FindVerdict(v, key);
  return s && s->compare(0, 3, L"bad") == 0;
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
