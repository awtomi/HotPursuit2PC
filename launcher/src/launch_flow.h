// "Go straight to the game": what stops its countdown, and what the launcher does when the game ends. Pure, for the tests.
#pragma once
#include <windows.h>

namespace launchflow {

// "Press any key to stay here": every key (also Alt, Ctrl and F10), every mouse button (also on the title bar) and the wheel.
inline bool IsPress(UINT m) {
  switch (m) {
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
    case WM_NCLBUTTONDOWN: case WM_NCRBUTTONDOWN: case WM_NCMBUTTONDOWN: case WM_NCXBUTTONDOWN:
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: return true;
    default: return false;
  }
}

// While the countdown is on the screen (`startAt` > 0; -1 is still waiting for the check) the key only stops it: Enter would start
// the game at once. A click still does what it points at, and system keys (Alt+F4) keep their meaning.
inline bool OnlyStops(UINT m, double startAt) { return m == WM_KEYDOWN && startAt > 0; }

// "Close the launcher after the game" gives way when there is something to see: a problem, a question that opened while the game ran
// (an update found after the start), or an update the player asked for that is not installed yet.
inline bool CloseAfterGame(bool wanted, bool problem, bool question, bool installing) { return wanted && !problem && !question && !installing; }

}  // namespace launchflow
