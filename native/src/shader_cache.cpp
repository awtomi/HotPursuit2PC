#include "shader_cache.h"

#include <dxgi.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

namespace shadercache {
namespace {

using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
using CreateBlobFn = HRESULT(WINAPI*)(SIZE_T, ID3DBlob**);

constexpr std::uint32_t kMagic = 0x53534850;  // "PHSS"

std::mutex g_mutex;  // g_environment
std::string g_environment;
std::atomic<std::uint64_t> g_hits{0}, g_compiled{0}, g_hitNs{0}, g_compileNs{0};

std::uint64_t Fnv(const void* data, std::size_t n, std::uint64_t h) {
  const auto* p = static_cast<const unsigned char*>(data);
  for (std::size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
  return h;
}

std::wstring Folder() {
  wchar_t path[MAX_PATH] = {};
  const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
  std::wstring p(path, n);
  const auto slash = p.find_last_of(L"\\/");
  return (slash == std::wstring::npos ? std::wstring() : p.substr(0, slash + 1)) + L"cache\\shaders\\";
}

bool Disabled() {
  static const bool off = [] { const char* e = std::getenv("HP2_NO_SHADER_CACHE"); return e && *e && *e != '0'; }();
  return off;
}

// The compiler that makes the bytecode: its file's path, size and date.
std::string CompilerTag(HMODULE compiler) {
  wchar_t path[MAX_PATH] = {};
  GetModuleFileNameW(compiler, path, MAX_PATH);
  WIN32_FILE_ATTRIBUTE_DATA a = {};
  GetFileAttributesExW(path, GetFileExInfoStandard, &a);
  char text[128];
  snprintf(text, sizeof text, "compiler %llu/%08lX%08lX;", (static_cast<unsigned long long>(a.nFileSizeHigh) << 32) | a.nFileSizeLow,
           a.ftLastWriteTime.dwHighDateTime, a.ftLastWriteTime.dwLowDateTime);
  std::string s = text;
  for (const wchar_t* c = path; *c; ++c) s += static_cast<char>(*c < 128 ? *c : '?');
  return s;
}

}  // namespace

void SetDevice(ID3D11Device* device) {
  if (!device) return;
  std::string tag = "device";
  char text[256];
  snprintf(text, sizeof text, " fl=%X", static_cast<unsigned>(device->GetFeatureLevel()));
  tag += text;
  IDXGIDevice* dxgi = nullptr;
  IDXGIAdapter* adapter = nullptr;
  if (SUCCEEDED(device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter))) {
    DXGI_ADAPTER_DESC d = {};
    if (SUCCEEDED(adapter->GetDesc(&d))) {
      snprintf(text, sizeof text, " vendor=%04X device=%04X rev=%u sub=%08X", d.VendorId, d.DeviceId, d.Revision, d.SubSysId);
      tag += text;
    }
    LARGE_INTEGER driver = {};
    if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver))) {
      snprintf(text, sizeof text, " driver=%llX", static_cast<unsigned long long>(driver.QuadPart));
      tag += text;
    }
  }
  if (adapter) adapter->Release();
  if (dxgi) dxgi->Release();
  std::lock_guard<std::mutex> lock(g_mutex);
  g_environment = tag;
}

std::string KeyFor(const std::string& environment, const char* source, std::size_t length, const char* entry, const char* target, UINT flags) {
  std::uint64_t a = 0xCBF29CE484222325ull, b = 0x84222325CBF29CE4ull;
  const auto both = [&](const void* data, std::size_t n) {
    a = Fnv(data, n, a);
    b = Fnv(data, n, b ^ 0x9E3779B97F4A7C15ull);
  };
  both(source, length);
  both(entry, std::char_traits<char>::length(entry) + 1);
  both(target, std::char_traits<char>::length(target) + 1);
  both(&flags, sizeof flags);
  both(environment.data(), environment.size());
  char key[40];
  snprintf(key, sizeof key, "%016llX%016llX", static_cast<unsigned long long>(a), static_cast<unsigned long long>(b));
  return key;
}

HRESULT Compile(const char* source, std::size_t length, const char* name, const char* entry, const char* target, UINT flags, ID3DBlob** code,
                ID3DBlob** errors) {
  static const HMODULE compilerDll = LoadLibraryW(L"d3dcompiler_47.dll");
  const auto compile = compilerDll ? reinterpret_cast<CompileFn>(reinterpret_cast<void*>(GetProcAddress(compilerDll, "D3DCompile"))) : nullptr;
  const auto createBlob = compilerDll ? reinterpret_cast<CreateBlobFn>(reinterpret_cast<void*>(GetProcAddress(compilerDll, "D3DCreateBlob"))) : nullptr;
  if (!compile) return E_FAIL;
  using Clock = std::chrono::steady_clock;
  const auto t0 = Clock::now();
  const auto ns = [&] { return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count()); };

  std::wstring file;
  std::string environment;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    environment = g_environment;
  }
  const bool usable = !Disabled() && createBlob && !environment.empty();  // (no device tag yet: the key would not cover it)
  if (usable) {
    const std::string key = KeyFor(environment + CompilerTag(compilerDll), source, length, entry, target, flags);
    file = Folder() + std::wstring(key.begin(), key.end()) + L".bin";
    if (HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr); h != INVALID_HANDLE_VALUE) {
      std::uint32_t head[4] = {};  // magic, size, hash of the bytecode (low, high)
      DWORD got = 0;
      std::vector<char> bytes;
      if (ReadFile(h, head, sizeof head, &got, nullptr) && got == sizeof head && head[0] == kMagic && head[1] > 0 && head[1] < (64u << 20)) {
        bytes.resize(head[1]);
        if (!ReadFile(h, bytes.data(), head[1], &got, nullptr) || got != head[1]) bytes.clear();
      }
      CloseHandle(h);
      const std::uint64_t hash = bytes.empty() ? 0 : Fnv(bytes.data(), bytes.size(), 0xCBF29CE484222325ull);
      ID3DBlob* blob = nullptr;
      if (!bytes.empty() && hash == ((static_cast<std::uint64_t>(head[3]) << 32) | head[2]) && SUCCEEDED(createBlob(bytes.size(), &blob)) && blob) {
        std::memcpy(blob->GetBufferPointer(), bytes.data(), bytes.size());
        *code = blob;
        ++g_hits;
        g_hitNs += ns();
        return S_OK;
      }
      if (blob) blob->Release();
    }
  }
  const HRESULT hr = compile(source, length, name, nullptr, nullptr, entry, target, flags, 0, code, errors);
  ++g_compiled;
  g_compileNs += ns();
  if (SUCCEEDED(hr) && usable && *code) {
    const std::size_t n = (*code)->GetBufferSize();
    const std::uint64_t hash = Fnv((*code)->GetBufferPointer(), n, 0xCBF29CE484222325ull);
    const std::uint32_t head[4] = {kMagic, static_cast<std::uint32_t>(n), static_cast<std::uint32_t>(hash), static_cast<std::uint32_t>(hash >> 32)};
    const std::wstring shaders = Folder();  // ...\cache\shaders\ (its parent first)
    CreateDirectoryW(shaders.substr(0, shaders.size() - 9).c_str(), nullptr);
    CreateDirectoryW(shaders.substr(0, shaders.size() - 1).c_str(), nullptr);
    const std::wstring partial = file + L".part" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetCurrentThreadId());
    if (HANDLE h = CreateFileW(partial.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr); h != INVALID_HANDLE_VALUE) {
      DWORD wrote = 0;
      const bool ok = WriteFile(h, head, sizeof head, &wrote, nullptr) && wrote == sizeof head &&
                      WriteFile(h, (*code)->GetBufferPointer(), static_cast<DWORD>(n), &wrote, nullptr) && wrote == n;
      CloseHandle(h);
      if (!ok || !MoveFileExW(partial.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(partial.c_str());  // (our own temporary file)
    }
  }
  return hr;
}

std::string Summary() {
  char text[160];
  snprintf(text, sizeof text, "shaders: %llu from the cache (%.0f ms), %llu compiled (%.0f ms)%s", static_cast<unsigned long long>(g_hits.load()),
           static_cast<double>(g_hitNs.load()) / 1.0e6, static_cast<unsigned long long>(g_compiled.load()), static_cast<double>(g_compileNs.load()) / 1.0e6,
           Disabled() ? " [cache off]" : "");
  return text;
}

}  // namespace shadercache
