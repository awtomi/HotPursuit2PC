// Shader bytecode cache (L9, low-end plan). D3DCompile at -O3 runs for every shader at every start; on a slow CPU that is seconds.
// The compiled bytecode is kept under <folder of the executable>\cache\shaders\<key>.bin, where the key is a hash of the HLSL
// source, the entry point, the target profile, the compile flags, the d3dcompiler_47.dll that compiled it (path, size, date)
// and the device (adapter ids, driver version, feature level): any change compiles again and writes a new file. A file that is
// short, damaged or from another build is ignored and rewritten. HP2_NO_SHADER_CACHE=1: compile every time (the old behaviour).
#pragma once
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include <cstddef>
#include <string>

namespace shadercache {

// The device the shaders are for (its adapter and feature level go into the key). Call once after the device exists; harmless again.
void SetDevice(ID3D11Device* device);
// D3DCompile with the same arguments as the callers used (no macros, no includes, second flag word 0); answers from the cache
// when it can. `errors` is only filled by a real compile.
HRESULT Compile(const char* source, std::size_t length, const char* name, const char* entry, const char* target, UINT flags, ID3DBlob** code,
                ID3DBlob** errors);
// "N shaders from the cache (x ms), M compiled (y ms)" since the start, for the perf lines.
std::string Summary();

// The cache key (hex) for the given parts, exposed for tests.
std::string KeyFor(const std::string& environment, const char* source, std::size_t length, const char* entry, const char* target, UINT flags);

}  // namespace shadercache
