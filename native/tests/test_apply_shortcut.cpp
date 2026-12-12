// F1 menu "Apply changes" shortcut: which button / key, glyph name per [controls] glyphs style. Pure code.
#include "minitest.h"

#include <windows.h>
#include <xinput.h>

#include <string>

#include "apply_shortcut.h"
#include "input_glyphs.h"

TEST(bindings_match_the_windows_constants) {
  CHECK_EQ(static_cast<unsigned>(XINPUT_GAMEPAD_X), applyshortcut::kPadMask);
  CHECK_EQ(static_cast<unsigned>(VK_F5), applyshortcut::kKeyVk);
  CHECK(applyshortcut::IsPadButton(XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_A));
  CHECK(!applyshortcut::IsPadButton(XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_Y | XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_B));
  CHECK(applyshortcut::IsKey(VK_F5));
  CHECK(!applyshortcut::IsKey(VK_F1) && !applyshortcut::IsKey(VK_F11) && !applyshortcut::IsKey(VK_F12));
}

TEST(names_follow_the_glyph_style) {
  using glyphstyle::Style;
  CHECK(std::wstring(applyshortcut::Name(Style::Xbox, true)) == L"X");
  CHECK(std::wstring(applyshortcut::Name(Style::PlayStation, true)) == L"Square");
  CHECK(std::wstring(applyshortcut::Name(Style::Xbox, false)) == L"F5");
  CHECK(std::wstring(applyshortcut::Name(Style::PlayStation, false)) == L"F5");
}

TEST(apply_role_glyphs) {
  using namespace glyphs;
  CHECK(ForRole(Device::Pad, Role::Apply).size() == 1 && ForRole(Device::Pad, Role::Apply)[0].kind == Kind::FaceX);
  CHECK(ForRole(Device::Keyboard, Role::Apply).size() == 1 && ForRole(Device::Keyboard, Role::Apply)[0].label == L"F5");
}

MINITEST_MAIN()
