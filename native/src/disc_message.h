// The window shown when the game cannot use the disc folder (otherwise the reason is only a line in the log).
#pragma once
#include <cstdint>

namespace discmessage {

inline constexpr const wchar_t* kText =
    L"The game cannot use these disc files, so it will close. Only the North American release (SLUS-20362) is supported. "
    L"Copy your disc again in the launcher.";

// Never in a test run (nobody is there to close it): HP2_NO_MESSAGEBOX, HP2_NO_ACTIVATE, --seconds, --until.
inline bool Show(const char* noMessageBox, const char* noActivate, double seconds, std::uint64_t untilVblank) {
  return !noMessageBox && !noActivate && seconds <= 0 && untilVblank == 0;
}

}  // namespace discmessage
