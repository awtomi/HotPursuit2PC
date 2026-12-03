# Mouse in the Options sub-screens + contextual Escape (Opus investigation, 2026-11-30, base db55921)
Evidence run (one, fresh release exe, SHA-256 29F26543…24C8 = build output): `.cache/native/test/2026-11-30 115250/`
(HP2_NAV_LOG=1, HP2_SCREEN_LOG=1, HP2_NAV_FAKE main→Options→Audio Options→back→Display Options→back). Older: `v042cand/R4-fix-mouse`,
`.cache/showcase/v0.4.2-candidate/pause-run-native.log`.

## Task 3 — diagnosis
Screen names (verified, list chain): "New Main Menu" → "Options" (Audio/Controller/Display/Save-Load/Player Names/Credits) →
"Audio Options", "Display Options" (ELF also: "Joystick PreConfig", "Phils Load Save", "Language Options", "JukeBox Music";
pause family "Pause Options", "Pause audio", "Pause display", "Pause BAC controls"). None is `ScreenExcluded`. Screen detection,
`menu` gate (gs_gpu.cpp:1762), hover mapping and injection all work: in "Options" Down/Up steps reach rows, Cross enters
"Audio Options" (log 366-503), Triangle returns (641, 830). The failure is the **selected-row detection** in the sub-screens:
- **D1 Audio Options (sliders):** every slider has an orange knob = its own run of 2 glyphs, 3 px wide (`x 452..455 glyphs 2
  orange 2`). `runs[i].selected` (mouse_nav.h:153, ≥40 % orange) marks the knob run selected, `AddTo` ORs it into the row ⇒ every
  slider row SELECTED ⇒ `selected -2` on every frame (log 541-611: `orange 2 runs 2 … SELECTED` ×5). Tick: `sel<0` ⇒ no steps,
  clicks/wheel dropped ("wheel dropped (hover 4 selected -2)").
- **D2 Display Options (◄ value ►):** only the selected line draws the arrows: 2-glyph, 10 px runs (`297..307`, `490..500`) ⇒ that
  line has 3-4 runs, the others 2 ⇒ `sameKind < 3` (mouse_nav.h:198) ⇒ the whole screen is taken as a horizontal dialog choice
  of the selected line's runs (log 760-817: `orient horizontal rows 3/4`; pointer on row 1 → no row; Right presses change the
  value instead, "selection did not move twice"). Dim frames are vertical without selection; hold fails (orient differs).
- **D3 (minor, also in "Options"):** the help/description line (`y 320..340`, x0 155 = list edge) flickers in and out of the
  capture. A dim frame that has it while `lastGood` lacks it fails `HoldSelection` (row not found) ⇒ transient `selected -1`
  (log 380-386, 424-430). Not fatal (Tick waits), but costs steps/clicks frames.
Pause Options (pause-run 2120-2178) has the same label+value structure: D1/D2 hit it as soon as a value row is selected.
## Task 3 — patch spec (native/src/mouse_nav.h only)
P1 (fixes D1 + D2). Add after `kSelectedAlignTol` (:27): `constexpr float kMinTextRunW = 14.f;  // narrower 1-2 glyph runs are
decorations`. In `namespace detail` after `CornerRun` (:94):
```cpp
// A slider's orange knob (2 glyphs, 3 px: Audio Options) and the arrows around the selected line's value (2 glyphs, 10 px:
// Display Options) are no text: they made every slider row "selected" and the selected line a horizontal choice.
inline bool DecorationRun(const Run& r) { return r.glyphs <= 2 && r.box.x1 - r.box.x0 < kMinTextRunW; }
```
In `BuildLayoutImpl`, between the `selected/warmSel` loop (:151-155) and the `CornerRun` loop (:156):
```cpp
  { int k = 0; for (int i = 0; i < nr; ++i) if (!detail::DecorationRun(runs[i])) runs[k++] = runs[i]; nr = k; if (nr == 0) return; }
```
(Test fixtures' "OK"/2-glyph values are 34 px wide: unaffected. A 1-digit value is dropped: it is never the row's identity.)
P2 (D3). Replace `HoldSelection` body (:314-325): drop the `cur.n > prev.n` guard; compute `prevBottom = max(prev.rows[j].y1)`;
per cur row: found as today ⇒ `++matched`; else if `cur.rows[i].y0 > prevBottom` ⇒ `++below` (a help line under the list);
else `return false`. Return false if `matched < 2 || below > 1`; else `cur = prev; return true`. Header comment: "rows under the
held list (the help line) do not count".
No change to Tick/Publish/gs_gpu.cpp. Keep kMaxSelectedW 380 (Display Options selected row measured ≤ 371 incl. value).

## Task 4 — design (contextual Esc)
Today: gs.cpp:654-681 handles VK_ESCAPE only while the F1 menu is visible (`MenuInput(Back)`: closes it or cancels its confirm
panel). Otherwise Esc falls to DefWindowProc (no close, no fullscreen change) and no binding maps it (controls.cpp:53-67).
Contexts (all verified in logs unless noted): race running = `RaceInputActive()` (main.cpp:2077; "race input active/inactive"
flips at pause/resume) or empty screen name (race, intro movies, loading: list cur = 0); pause = `screenstate::IsPause(name)`
("Pause Menu", "Pause Options"); front end = any other non-empty name. Back in the front end and in pause pages is Triangle
(verified: Triangle took Options→New Main Menu, Audio/Display Options→Options, Pause Options→Pause Menu, Cops Off→Main).
Pause = Start (ADR 0017, Enter/Space→Start). **Unverified:** Start on "Pause Menu" resumes (PS2 convention; constant below).
Decision: F1 menu open ⇒ Esc acts on the F1 menu only (existing code, never reaches the game; the closing press is not queued, its
auto-repeat is filtered). Rationale: the overlay is modal and already swallows game input (main.cpp:2434).
Map: F1 visible ⇒ nothing to the game · racing or name "" ⇒ Start (pause; skips intro movies) · "Pause Menu" ⇒ `kEscResume`
(Start, resume) · other "Pause…" pages and every front-end screen ⇒ Triangle (back).

## Task 4 — patch spec
E1 new `native/src/escape_key.h` (header-only, testable):
```cpp
#pragma once
#include <cstdint>
#include <cstring>
namespace esckey {
constexpr std::uint16_t kStart = 0x0008, kTriangle = 0x1000;
constexpr std::uint16_t kEscResume = kStart;  // Start on "Pause Menu" resumes (switch to kTriangle if the validation fails)
inline std::uint16_t BitFor(const char* screen, bool racing) {
  if (racing || !screen || !*screen) return kStart;
  if (std::strcmp(screen, "Pause Menu") == 0) return kEscResume;
  return kTriangle;
}
// One Esc = one press: held 4 refreshes, then released 6; presses that arrive meanwhile are dropped (no queue, no repeat).
struct Pulse {
  std::uint16_t bit = 0; int left = 0;
  std::uint16_t Tick(bool esc, std::uint16_t want) {
    if (left == 0 && esc) { bit = want; left = 10; }
    if (left == 0) return 0;
    return --left >= 6 ? bit : 0;
  }
};
}  // namespace esckey
```
E2 gs.cpp: `std::atomic<int> g_escape{0};` near g_cursorHidden (:593). In WndProc `WM_KEYDOWN`, after the `ui::Visible()` block
(:670-680, before `break` :681): `if (w == VK_ESCAPE) { if (!(l & (1 << 30))) g_escape.store(1); return 0; }` (bit 30 =
auto-repeat; while visible the existing case returns earlier). Add `bool TakeEscape() { return g_escape.exchange(0) != 0; }`
next to `OverlayVisible` (:3041), declare in gs.h after :52. Clear `g_escape` in `ToggleMenu()` (:632) so nothing queued crosses.
E3 main.cpp PadPoll, after the screen-name block (:2421), before `gs::OverlayPad` (:2422), `#include "escape_key.h"`:
```cpp
  {  // Esc: the game's Back in menus, Start in the race / on the pause menu (escape_key.h); HP2_ESC_AT="s,s" for scripts
    static esckey::Pulse esc;
    bool fire = gs::TakeEscape() && !gs::OverlayVisible();
    static const std::vector<double> at = ParseSeconds(getenv("HP2_ESC_AT"));  // (helper: comma list, like HP2_DUMP_AT)
    static std::size_t next = 0; std::uint64_t st = 0;
    if (next < at.size() && ScriptTime(st) && static_cast<double>(st) / 59.94 >= at[next]) { ++next; fire = true; }
    const std::uint16_t bit = esc.Tick(fire, esckey::BitFor(screenName, racing));
    if (fire && bit) Log("esc: \"%s\" racing %d -> %s", screenName, racing ? 1 : 0, bit == 0x0008 ? "Start" : "Triangle");
    pressed = static_cast<std::uint16_t>(pressed | bit);  // (pressure: unset entries already read as 0xFF at :2476)
  }
```
(`racing` = the existing local at :2111.) The injected bit counts as a real press for mousenav (`real`), so the mouse stands back.

## Unit tests
native/tests/test_mouse_nav.cpp (add; fixtures from the logs):
- `slider_knobs_do_not_select_every_row`: 6 rows (label Text(155, 68+34i, 10, i==0), knob 2 glyphs {391..394, y+5..y+20,
  orange}); expect Vertical, n 6, selected 0, every `rows[i].runs == 1`.
- `value_arrows_of_the_selected_line_keep_the_list_vertical`: 5 rows label+value (x 155 / 330, 8 and 6 glyphs); row 0 label
  orange plus arrows {297..307} and {490..500} (2 glyphs each, grey); expect Vertical, n 5, selected 0.
- `hold_ignores_a_help_line_under_the_list`: good = List(5,2); dim = List(4,-1) glyphs + Text(155, 320, 12, false, 20.f);
  expect HoldSelection true, selected 2, n 5. A row inside the list span that matches nothing ⇒ false (existing `other` case).
- Existing dialog/label+value tests must pass unchanged. New native/tests/test_escape_key.cpp (register in native/CMakeLists.txt after :44, same pattern + include dir):
- BitFor: ("",false)→Start; ("New Main Menu",true)→Start; ("Pause Menu",false)→kEscResume; ("Pause Options",false)→Triangle;
  ("Audio Options",false)→Triangle; (nullptr,false)→Start. Pulse: fire once ⇒ exactly 4 refreshes with the bit, then ≥6 zero; fire on every tick for 30 ticks ⇒ 3 pulses (no stacking);
  fire during the hold ⇒ ignored.

## Validation
1. `pwsh tools/build.ps1 -Preset dev` (all tests incl. new ones). 2. One run, fresh exe + hash check, no HotPursuit2* process:
`native-test.ps1 -FastBoot -Until 100` (Until is ABSOLUTE game time; main menu ≈ 36 s) with HP2_NAV_LOG=1, HP2_SCREEN_LOG=1,
HP2_NAV_FAKE `row2@4;click@6;row0@9;click@10.5;row2@13;wheel+@15;click@17;rclick@19;row2@22;click@24;row2@27;wheel+@29;rclick@32`
and HP2_ESC_AT `35,38`. Pass: Audio/Display layouts `orient vertical`, `selected` ≥0 (no -2), "reached row 2", "press Right
(wheel on row 2)", Esc lines `-> Triangle` and screens Options→New Main Menu. 3. Pause check (separate run, race): HP2_PRESS
`start@X`, HP2_ESC_AT `X+4,X+8` ⇒ "Pause Menu" → screen "" + "race input active" (else set kEscResume = kTriangle) → Esc pauses
again. 4. Manual: Esc with F1 open closes only the F1 menu; holding Esc sends one press; window/fullscreen unaffected.
