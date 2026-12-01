// Completeness of a result file the Real-ESRGAN tool is still producing (hp2-texup streaming, v0.5.3). The tool writes its PNGs in
// place (no temporary name), so a file is read only when ALL of this holds: nobody has it open for writing (an exclusive open
// succeeds), it is at least a minimal PNG long, and it ends with the IEND chunk.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

#include <windows.h>

namespace hw {

constexpr std::size_t kPngTailSize = 12;
constexpr std::int64_t kMinPngSize = 8 + 25 + 12;  // signature + IHDR chunk + IEND chunk

// The last 12 bytes of a complete PNG: IEND's length (0), its name and its CRC.
inline bool PngTailIsIend(const unsigned char* tail12) {
  static const unsigned char kIend[kPngTailSize] = {0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xAE, 0x42, 0x60, 0x82};
  return std::memcmp(tail12, kIend, kPngTailSize) == 0;
}

inline bool PngFileComplete(const wchar_t* path) {
  const HANDLE f = CreateFileW(path, GENERIC_READ, 0 /* exclusive: a writer that still holds the file makes this fail */, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return false;
  bool ok = false;
  LARGE_INTEGER size = {};
  if (GetFileSizeEx(f, &size) && size.QuadPart >= kMinPngSize) {
    LARGE_INTEGER at;
    at.QuadPart = size.QuadPart - static_cast<std::int64_t>(kPngTailSize);
    unsigned char tail[kPngTailSize] = {};
    DWORD got = 0;
    ok = SetFilePointerEx(f, at, nullptr, FILE_BEGIN) && ReadFile(f, tail, static_cast<DWORD>(kPngTailSize), &got, nullptr) && got == kPngTailSize &&
         PngTailIsIend(tail);
  }
  CloseHandle(f);
  return ok;
}

}  // namespace hw
