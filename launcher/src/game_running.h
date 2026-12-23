// Is the game running? A restore moves the card folder aside; the game would still hold the old state and its next save would
// overwrite what was restored. The launcher normally hides during play, but a second start brings it back, and a game can have
// been started without it, so its window is looked for as well as the process this launcher started.
#pragma once
#include <windows.h>

namespace hp2 {

inline constexpr wchar_t kGameWindowClass[] = L"HP2NativeWindow";  // native/src/gs.cpp

inline bool GameRunning(const void* startedByUs, const wchar_t* windowClass = kGameWindowClass) {
  return startedByUs != nullptr || FindWindowW(windowClass, nullptr) != nullptr;
}

}  // namespace hp2
