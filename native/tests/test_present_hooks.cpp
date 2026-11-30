// Present hooks (present_hooks.h): an overlay drawing from inside IDXGISwapChain::Present makes the presenter keep the graphics
// lock across Present (its context calls and the GS renderer's must not interleave).
#include <cstdint>
#include <cwchar>

#include "minitest.h"
#include "present_hooks.h"

TEST(inline_hook_prologues_are_recognised) {
  const std::uint8_t jmpRel[8] = {0xE9, 0x10, 0x20, 0x30, 0x40, 0x90, 0x90, 0x90};
  const std::uint8_t jmpShort[8] = {0xEB, 0x05, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
  const std::uint8_t jmpRip[8] = {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00, 0x90, 0x90};
  const std::uint8_t movRax[8] = {0x48, 0xB8, 1, 2, 3, 4, 5, 6};
  const std::uint8_t movR11[8] = {0x49, 0xBB, 1, 2, 3, 4, 5, 6};
  const std::uint8_t pushRet[8] = {0x68, 1, 2, 3, 4, 0xC3, 0x90, 0x90};
  CHECK(presenthook::LooksPatched(jmpRel));
  CHECK(presenthook::LooksPatched(jmpShort));
  CHECK(presenthook::LooksPatched(jmpRip));
  CHECK(presenthook::LooksPatched(movRax));
  CHECK(presenthook::LooksPatched(movR11));
  CHECK(presenthook::LooksPatched(pushRet));
}

TEST(ordinary_prologues_are_not_hooks) {
  const std::uint8_t saveRbx[8] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83};  // mov [rsp+8], rbx; push rdi; sub rsp, ..
  const std::uint8_t movR11Rsp[8] = {0x4C, 0x8B, 0xDC, 0x49, 0x89, 0x5B, 0x08, 0x55};  // mov r11, rsp; ...
  const std::uint8_t pushNoRet[8] = {0x68, 1, 2, 3, 4, 0x90, 0x90, 0x90};
  CHECK(!presenthook::LooksPatched(saveRbx));
  CHECK(!presenthook::LooksPatched(movR11Rsp));
  CHECK(!presenthook::LooksPatched(pushNoRet));
  CHECK(!presenthook::LooksPatched(nullptr));
}

TEST(rivatuner_is_a_known_overlay) {
  bool rtss = false;
  for (const wchar_t* m : presenthook::kOverlayModules)
    if (std::wcscmp(m, L"RTSSHooks64.dll") == 0) rtss = true;
  CHECK(rtss);
}

TEST(the_lock_is_kept_with_a_hook_unless_forced) {
  CHECK(!presenthook::KeepLock(-1, false));  // no hook: Present outside the lock (perf C3)
  CHECK(presenthook::KeepLock(-1, true));    // a hook: inside
  CHECK(presenthook::KeepLock(1, false));    // HP2_PRESENT_IN_LOCK=1
  CHECK(!presenthook::KeepLock(0, true));    // HP2_PRESENT_IN_LOCK=0 (development: the race)
}

MINITEST_MAIN()
