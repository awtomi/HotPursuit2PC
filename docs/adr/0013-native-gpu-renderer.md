# ADR 0013 — Native runtime: Direct3D 11 presentation and GPU renderer, graphics options

- **Status:** Accepted (2026-11-26)
- **Depends on:** ADR 0001 (native track), ADR 0011 (host services); supersedes the GDI window of the native runtime
- **Owner requirements in play:** native with full use of the PC hardware (1), modern graphics settings inside the game (2),
  no emulator layer (4)

## Context

The native runtime renders the GS command stream with its own software rasteriser (`native/src/gs.cpp`) and shows the
result through GDI `StretchDIBits`. That gives a correct picture at the PS2 resolution (≈ 640×448) but no use of the GPU,
no filtering, no full screen and no settings. The owner asked for an exceptional picture on modern hardware and for the
settings to live in the game.

## Decisions

### 1. Graphics API: Direct3D 11 first, behind a backend boundary

| Option | Verdict |
|---|---|
| **Direct3D 11.1 + DXGI flip model** | **chosen** — state objects can be set one by one, which suits the GS (blend, alpha/Z tests, formats, filters combine freely); stable drivers; same picture features as D3D12 for this workload (high internal resolution, SSAA/MSAA, anisotropic filtering, HDR via DXGI 1.6, tearing/VRR) |
| Direct3D 12 | later, if profiling shows draw submission is the limit: every GS state combination becomes a pipeline state object (needs a PSO cache from day one to avoid hitches), explicit barriers/descriptor heaps/fences cost more code before the first picture. PS2 frames have a few thousand draws, so D3D12's lower per-draw CPU cost is not the bottleneck; the GS bookkeeping (render-target vs texture tracking in GS memory, CLUT, PS2 blending) is the same work under either API |
| Vulkan / OpenGL | no gain over D3D11 on the target platform (Windows x64 only) |

No D3D types leave the backend files; `gs.cpp` talks to the presenter (and later the GPU rasteriser) through plain
functions, so a D3D12 backend can be added without touching the GS interpreter. Only Windows system DLLs are used:
`d3d11.dll`, `dxgi.dll`, and `d3dcompiler_47.dll` loaded at run time (shaders are compiled from embedded HLSL; if it is
missing the runtime falls back to GDI).

### 2. Stages

1. **Presenter (this change):** the window thread owns a D3D11 device and a flip-model swap chain; each PS2 frame is uploaded
   as a texture and drawn with a post-processing shader. Options: display mode (window / borderless full screen), V-Sync,
   scaling filter (sharp bilinear, bilinear, nearest), aspect (4:3, stretch, integer), sharpening, CRT scanlines.
2. **GPU rasteriser:** GS primitives become D3D11 draws into render targets kept per GS frame-buffer address at N× internal
   resolution, with a texture cache keyed like the software one (TBP/PSM/CLUT version) and invalidation on GS memory
   writes; read-backs to GS memory only where the game reads a target as data. Options added then: internal resolution
   1×–8×, texture filtering (incl. anisotropic), MSAA/SSAA, widescreen (projection patch, game-specific).
3. Optional: race frame rate 60 (the game draws races at 30; changes game behaviour → opt-in), HDR output.

### 4. Frame rate (owner requirement 2026-11-26)

Unlocked frame rate with limiter presets 60, 90, 120, 144, 240, 320, 360 and a stable frame time, without changing the
speed of the game's physics. Fixed points: the game's logic and physics advance on the emulated vertical blank, which
stays at 59.94 Hz whatever the display does, so the presentation rate never changes game speed.
- **Decision (owner, 2026-11-26): the cap stays at 60.** The frame rate goes above 60 only with real in-between frames
  (level 3); a limiter that repeats frames above the game's rate was built and removed (no added smoothness).
- **Level 2 — races at 60:** the game simulates per vblank but draws every second one in races; making it draw every
  vblank doubles the distinct frames if the simulation is not tied to the draw rate (to verify in the code; opt-in).
- **Level 3 — more than 60 distinct frames:** intermediate frames from the state between two simulation ticks. Candidate:
  interpolate the per-object matrices the game sends to VU1 between consecutive frames (no change to game logic).
  Research item; its own ADR before implementation.

### 5. 16:9 by default (owner requirement 2026-11-26)

The default picture is 16:9 and the interface is laid out for it: (a) the 3D scene uses Hor+ (wider horizontal field of
view from the game's projection, found in its code), (b) 2D elements drawn by the EE paths (menus, HUD: GIF paths 2/3,
not the VU1 path 1 of the 3D scene) are narrowed back to their 4:3 proportions around their anchor so they are not
stretched, full-screen layers (backgrounds, video, fades) excepted, (c) the presenter shows 16:9. 4:3, stretch and
integer scale stay as options.

### 3. Settings inside the game

A native settings overlay opened with **F1** or **Select + Start** on the pad, drawn by the runtime over the game in the
visual language of Hot Pursuit 2 (steel-blue translucent angled panels, amber/orange selection, bold italic type). While
it is open the game receives no input. Settings are stored in `hp2native.ini` next to the executable (nothing is written
outside the game folder).

**Owner requirement (2026-11-26): the extended graphics settings must be reachable from the game's own menus.** Plan:
find the Options screen's menu definition and handler in the game code/data, add a "Graphics" entry (or take over a
console-only entry such as screen centring, which has no meaning on PC) whose selection hands control to the native
settings page; the page keeps the game's look so the flow reads as part of the game. The F1 overlay stays as a shortcut.

## Consequences

- The runtime links `d3d11.lib`/`dxgi.lib` (system import libraries); no third-party code.
- GDI stays as a fallback when D3D11 or the shader compiler is unavailable.
- Stage 2 is the large piece; until it lands, "internal resolution" is not offered (no option is shown that does nothing).

## What would reopen this ADR

- Profiling showing CPU-bound draw submission in stage 2 → add the D3D12 backend.
- The owner preferring the settings inside the game's Options menu from the start.

## Addendum (2026-11-29): mouse, pointer and lettering glint in the F1 menu

- **Pointer.** The window hides the mouse pointer after 3 s without movement and shows it again on the next move
  (`WM_SETCURSOR` + `UpdateCursor` in `gs.cpp`). While the F1 menu is open the pointer stays visible, because the menu is clickable.
- **Mouse in the menu** (`overlay.cpp`: `MouseMove`, `MouseButton`, `MouseWheel`). The window pixel is mapped to the menu's
  1280x720 design space with the same scale and offset `Render` uses, so hit-testing is right at any window size, aspect and
  internal resolution (the overlay is always the client size). Hover selects a row; left click activates it or changes the
  value (left of the value text's middle = previous, right of it = next, on the label = next); on a confirmation panel hover
  selects the button and a click presses it; right click = Back; the wheel over a value changes it, elsewhere it moves the selection.
  The row layout is shared by `Render` and the hit-test (`kX0 ... RowRect`), so they cannot drift apart.
- **Lettering glint** (the game's own menu shine). A leaning band sweeps (eased, about 1 s every 4 s) over the title and, started
  at each new selection, over the selected item. It runs in the overlay pixel shader (`PSOverlay`, constant buffer b2 filled from
  `ui::GlintNow`): inside two text boxes it brightens only bright lettering (luminance or orange), never the panels, strips or
  outlines. Being per pixel on the GPU it is crisp at 4K and costs no GDI+ redraw; the window loop only presents at about 60 Hz
  while the menu is open.
  `HP2_GLINT_FREEZE=<0..1>` (development) stops the sweep at that progress, for screenshots.

## Addendum: an unchanged picture is not presented again
- The GS thread presents once per refresh. While one heavy frame is being drawn (full-screen dust at 8x) the same target is shown several times, and every repeat copied the whole picture and reached `IDXGISwapChain::Present`. With a Present hook the swap chain presents inside the graphics lock, so each repeat that waited for the GPU also stopped the GS thread.
- `gpu::Present` skips the copy when target, draw serial, target epoch, DISPFB, rectangle and scale are those of the last copy. The window thread sends such a refresh to the swap chain only every 250 ms (`present_repeat.h`), or every time in the plans with more than one present per tick (ADR 0038), whose pacing counts them.
- The refresh counters are unchanged; the swap-chain present count now follows the game's pictures. A VRR display gets fewer presents where the game makes fewer pictures. `HP2_PRESENT_REPEAT=1` restores the old behaviour.

## Addendum: small targets
- The game clears GS memory with sprites one 16-bit page wide. Each page became a target of 512 rows: 256 of them were 2 GB at 8x and stayed until a transfer overwrote the pages.
- A 16-bit target one page wide now starts at 64 rows (`GrowTarget` adds more when a draw reaches further; `HP2_TARGET_ROWS` overrides).
- A target one page wide not drawn, sampled or read for 600 refreshes is freed. When GS memory does not hold its picture yet, a read-back is issued and collected in a later refresh (`D3D11_MAP_FLAG_DO_NOT_WAIT`, at most four in flight), stored into GS memory, and only then is the target freed, so nothing waits for the GPU.

## Addendum: automatic resolution (dynres::Guard)
- Step up no longer asks for a GPU frame below 75 % of a frame: the timestamps span idle time and read about a whole frame at any scale, so the chosen scale was rarely reached again. It needs 98 % of the frame rate, GS busy below 80 % and no blocking in Present.
- A step down within 15 s of a step up doubles the calm time of the next step up (20, 40, 80, 160 s); a new race starts from 20 s. After a step up the cooldown is 3 s, so a relapse is seen.
- Three severe seconds directly after a step down step down again without waiting for the 20 s cooldown.
