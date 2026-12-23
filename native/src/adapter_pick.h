// Which graphics card the game draws on, and what it offers: one rule for the game (gfx::Device, the first run without a
// launcher) and the launcher's recommendation. DXGI and Direct3D 11 are loaded at run time: nothing is imported.
#pragma once
#include "hw_budget.h"

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>

#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>

namespace gpuadapter {

struct Card {
  std::wstring name;
  std::uint64_t dedicated = 0, shared = 0;
  bool software = false;  // WARP / Basic Render Driver
  int level = 0;          // the highest Direct3D feature level it gives (11.0 = 110); 0: no device
};

// The card in use: the high-performance one when it gives Direct3D 11.0, else Windows' first one (what gfx::Device falls back to).
inline const Card* InUse(const Card* highPerformance, const Card* first, bool useDefault) {
  if (!useDefault && highPerformance && highPerformance->level >= 110) return highPerformance;
  return first ? first : highPerformance;
}

// The card as the recommendation reads it: without a device the PC gets the Minimum preset.
inline void Apply(const Card& c, hw::HwProfile& p) {
  p.vramDedicated = c.dedicated;
  p.integrated = c.dedicated != 0 && c.dedicated < hw::kGiB;  // (shares the system's memory)
  p.softwareAdapter = c.software;
  p.featureLevel = c.level > 0 ? c.level : 1;
}

// The card's name without the maker's words, for a line of the launcher ("" when still too long to fit in one).
inline std::wstring ShortName(std::wstring name) {
  for (const wchar_t* word : {L"(R)", L"(TM)", L"NVIDIA ", L"GeForce ", L"AMD ", L"Intel "})
    for (std::size_t at; (at = name.find(word)) != std::wstring::npos;) name.erase(at, std::wcslen(word));
  while (!name.empty() && name.back() == L' ') name.pop_back();
  return name.size() <= 18 ? name : std::wstring();
}

// The "no Direct3D 11" message is shown once for a card: true the first time `card` is seen, remembered in the ini.
inline bool FirstNoDirect3D11(const wchar_t* ini, const std::wstring& card) {
  wchar_t seen[256] = {};
  GetPrivateProfileStringW(L"overlay", L"d3d11_message_card", L"", seen, 256, ini);
  if (card == seen) return false;
  WritePrivateProfileStringW(L"overlay", L"d3d11_message_card", card.c_str(), ini);
  return true;
}

// HP2_ADAPTER=default: Windows' first adapter, whatever else there is.
inline bool UseDefault() {
  const char* want = std::getenv("HP2_ADAPTER");
  return want && std::strcmp(want, "default") == 0;
}

inline IDXGIFactory1* Factory() {
  using CreateFn = HRESULT(WINAPI*)(REFIID, void**);
  const HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
  const auto create = dxgi ? reinterpret_cast<CreateFn>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1"))) : nullptr;
  IDXGIFactory1* f = nullptr;
  if (create && FAILED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&f)))) f = nullptr;
  return f;
}
// The high-performance GPU (IDXGIFactory6::EnumAdapterByGpuPreference, Windows 10 1803+). nullptr = use the default adapter
// (older Windows, no such adapter, or HP2_ADAPTER=default). The caller releases the adapter.
inline IDXGIAdapter1* HighPerformance() {
  if (UseDefault()) return nullptr;
  IDXGIFactory1* f1 = Factory();
  IDXGIFactory6* f6 = nullptr;
  IDXGIAdapter1* adapter = nullptr;
  if (f1 && SUCCEEDED(f1->QueryInterface(__uuidof(IDXGIFactory6), reinterpret_cast<void**>(&f6)))) {
    if (FAILED(f6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&adapter))))
      adapter = nullptr;
  }
  if (f6) f6->Release();
  if (f1) f1->Release();
  return adapter;
}

// What D3D11CreateDevice answers with no list of levels, as major * 10 + minor: 0 when it creates no device.
inline int ProbeLevel(IDXGIAdapter1* adapter) {
  using CreateFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**, D3D_FEATURE_LEVEL*,
                                    ID3D11DeviceContext**);
  const HMODULE d3d = LoadLibraryW(L"d3d11.dll");
  const auto create = d3d ? reinterpret_cast<CreateFn>(reinterpret_cast<void*>(GetProcAddress(d3d, "D3D11CreateDevice"))) : nullptr;
  if (!create) return 0;
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  D3D_FEATURE_LEVEL got = {};
  int code = 0;
  if (SUCCEEDED(create(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &got, &ctx)))
    code = ((static_cast<int>(got) >> 12) & 0xF) * 10 + ((static_cast<int>(got) >> 8) & 0xF);
  if (ctx) ctx->Release();
  if (dev) dev->Release();
  return code;
}

// The card in use on this PC; false when DXGI lists none.
inline bool Read(Card& out) {
  const auto describe = [](IDXGIAdapter1* a, Card& c) {
    DXGI_ADAPTER_DESC1 d = {};
    if (!a || FAILED(a->GetDesc1(&d))) return false;
    c.name.assign(d.Description, wcsnlen(d.Description, 128));
    c.dedicated = d.DedicatedVideoMemory;
    c.shared = d.SharedSystemMemory;
    c.software = (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 || (d.VendorId == 0x1414 && d.DeviceId == 0x8C);
    c.level = ProbeLevel(a);
    return true;
  };
  IDXGIAdapter1 *fast = HighPerformance(), *first = nullptr;
  if (IDXGIFactory1* f = Factory()) {
    if (FAILED(f->EnumAdapters1(0, &first))) first = nullptr;
    f->Release();
  }
  Card a, b;
  const bool hasFast = describe(fast, a), hasFirst = describe(first, b);
  if (fast) fast->Release();
  if (first) first->Release();
  const Card* used = InUse(hasFast ? &a : nullptr, hasFirst ? &b : nullptr, UseDefault());
  if (!used) return false;
  out = *used;
  return true;
}

}  // namespace gpuadapter
