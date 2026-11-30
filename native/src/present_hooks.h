#pragma once
// Present hooks (pure helpers, no Windows calls; tests/test_present_hooks.cpp).
//
// Overlays such as RivaTuner Statistics Server (MSI Afterburner), Steam, Discord, OBS game capture or ReShade hook
// IDXGISwapChain::Present and draw into the picture from inside it, on the device's immediate context, without knowing
// about the runtime's graphics lock (gfx::Lock). The presenter calls Present outside that lock (perf C3) so the GS thread's
// renderer keeps drawing meanwhile: with such a hook the two threads then set state on the same context at the same time -
// a renderer batch drawn with the overlay's shader, texture or target (game textures flicker or turn white) and the
// overlay's text drawn with the renderer's (the overlay flickers). With a hook the presenter keeps the lock across Present.
#include <cstdint>
#include <cwchar>

namespace presenthook {

// The first instruction of a function patched by an inline hook (Detours, MinHook and the like) jumps elsewhere:
// jmp rel32 (E9), jmp [rip+disp32] (FF 25), mov rax/r11, imm64 then jmp (48 B8 / 49 BB), push imm32; ret (68 .. C3).
// `code` holds at least 6 bytes of the function.
inline bool LooksPatched(const std::uint8_t* code) {
  if (!code) return false;
  if (code[0] == 0xE9 || code[0] == 0xEB) return true;
  if (code[0] == 0xFF && code[1] == 0x25) return true;
  if ((code[0] == 0x48 && code[1] == 0xB8) || (code[0] == 0x49 && code[1] == 0xBB)) return true;
  if (code[0] == 0x68 && code[5] == 0xC3) return true;
  return false;
}

// Modules of overlays known to draw from inside Present (file names, compared without case).
inline constexpr const wchar_t* kOverlayModules[] = {
    L"RTSSHooks64.dll",                       // RivaTuner Statistics Server / MSI Afterburner
    L"gameoverlayrenderer64.dll",             // Steam
    L"DiscordHook64.dll",                     // Discord
    L"graphics-hook64.dll",                   // OBS Studio game capture
    L"ReShade64.dll",                         // ReShade (add-on loader name; as dxgi.dll it is found by the patch test)
    L"igo64.dll",                             // EA app / Origin
    L"EOSOverlayRenderer-Win64-Shipping.dll", // Epic Online Services
    L"overlay64.dll",                         // Ubisoft Connect
};

// Present inside the lock? `forced`: HP2_PRESENT_IN_LOCK (-1 unset, 0 always outside, 1 always inside).
inline bool KeepLock(int forced, bool hookSeen) { return forced >= 0 ? forced != 0 : hookSeen; }

}  // namespace presenthook
