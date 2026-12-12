// The F1 menu's "Apply changes" shortcut (ADR 0037 addendum): usable from any tab and any focused row. Pure: no Windows headers.
//   Controller: XInput X (Square under the PlayStation glyph style: the style is label-only). Start keeps working as before.
//   Keyboard: F5 (free in the menu: F1 menu, F11 fullscreen, F12 screenshot; the game's keys are not read while the menu is open).
#pragma once
#include "glyph_style.h"

namespace applyshortcut {

constexpr unsigned kPadMask = 0x4000;  // XINPUT_GAMEPAD_X
constexpr int kPadFace = 2;            // glyphstyle face index: 0 A, 1 B, 2 X, 3 Y
constexpr unsigned kKeyVk = 0x74;      // VK_F5
inline const wchar_t* KeyName() { return L"F5"; }

// What the legend says for the shortcut: "X" / "Square" on a pad, "F5" on the keyboard.
inline const wchar_t* Name(glyphstyle::Style s, bool pad) { return pad ? glyphstyle::FaceName(s, kPadFace) : KeyName(); }

// True when this XInput button set / virtual key is the shortcut.
inline bool IsPadButton(unsigned buttons) { return (buttons & kPadMask) != 0; }
inline bool IsKey(unsigned vk) { return vk == kKeyVk; }

}  // namespace applyshortcut
