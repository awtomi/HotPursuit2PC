// The runtime's single Direct3D 11 device (ADR 0014), shared by the presenter (window thread) and the GPU renderer of the GS
// (GS thread). Backend files only: D3D types do not leave them.
#pragma once
#include <mutex>

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace gfx {

// The device and its immediate context, created on the first call; both AddRef'd (the caller releases them). False when
// Direct3D 11 is unavailable.
bool Device(ID3D11Device** dev, ID3D11DeviceContext** ctx);
// When Device() failed (L11): the highest Direct3D feature level the machine's GPU does give, as major * 100 + minor * 10
// (110 = 11.0, 101 = 10.1, 100 = 10.0, 93 = 9.3), or 0 when it gives none; -1 while Device() has not failed. The runtime
// needs 11.0: below that the game runs on the software renderer and the player is told why.
int FeatureLevelFound();
// Name of the adapter the shared device runs on (high-performance GPU when the system has IDXGIFactory6), "" before Device().
const char* AdapterName();
// Held around every sequence of calls on the immediate context (a presenter frame, a renderer batch): the two threads set
// their own pipeline state, which the other must not change between their calls.
std::recursive_mutex& Lock();

}  // namespace gfx
