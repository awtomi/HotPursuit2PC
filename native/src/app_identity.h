// Shared identity of the two executables: the embedded icon's resource id and the AppUserModelIDs.
// The IDs must match the installer shortcuts' `AppUserModelID:` (installer/hp2.iss) so a pinned shortcut and the running window share one taskbar button.
#pragma once
#include <windows.h>
#include <shobjidl.h>

namespace appid {
constexpr int kIconResource = 1;  // IDI_HP2_APP in res/*.rc.in
constexpr const wchar_t* kGame = L"HotPursuit2PC.Game";
constexpr const wchar_t* kLauncher = L"HotPursuit2PC.Launcher";

inline void SetProcessId(const wchar_t* id) { SetCurrentProcessExplicitAppUserModelID(id); }
inline HICON Load(int size) {  // the embedded icon at that pixel size; nullptr when the exe has no resource
  return static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(kIconResource), IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
}
}  // namespace appid
