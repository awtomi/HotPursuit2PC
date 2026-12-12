// DPI helpers (pure, header only). The game exe is Per-Monitor-V2 aware through its embedded manifest (native/res/hp2-native.manifest):
// every coordinate the window code sees (GetWindowRect, GetClientRect, MONITORINFO, SetWindowPos) is a physical pixel.
#pragma once
#include <cstdint>

namespace dpiutil {

constexpr unsigned kBaseDpi = 96;

// v (pixels at 96 dpi) scaled to dpi, rounded to nearest; a dpi of 0 counts as 96.
inline int ScaleForDpi(int v, unsigned dpi) {
  const long long d = dpi ? dpi : kBaseDpi;
  const long long n = static_cast<long long>(v) * d;
  return static_cast<int>(n >= 0 ? (n + kBaseDpi / 2) / kBaseDpi : -((-n + kBaseDpi / 2) / kBaseDpi));
}

// WM_DPICHANGED: the new DPI is in LOWORD(wParam). The suggested RECT (lParam) is applied only to a normal window; a borderless
// full-screen window stays exactly on its monitor rectangle and is never resized by a DPI change.
inline bool UseSuggestedRect(bool fullscreen) { return !fullscreen; }
inline unsigned DpiFromWParam(std::uintptr_t wParam) { return static_cast<unsigned>(wParam & 0xFFFFu); }

}  // namespace dpiutil
