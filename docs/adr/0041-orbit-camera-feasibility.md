# ADR 0041 — Orbit camera (right stick), first-person and field of view: feasibility and design

- **Status:** Partially accepted (2026-12-14): the hook and the orbit transform work for moderate angles (verified on screen up to 45° yaw and 40° pitch);
  larger angles blank the 3D world (see "Open blocker"), so the feature stays off by default and has no menu entry yet
- **Depends on:** ADR 0009 (code package), ADR 0012 (native runtime), ADR 0015 (game patches), ADR 0013 (settings overlay)
- **Owner requirement in play:** native port, no emulator layer (Play! was only the oracle for finding the structure)

## Context

The owner asked for a camera that orbits 360° around the car with the right stick, then a good first-person mode and an adjustable
field of view. Everything below was read from the game program (`hp2recomp disasm`, string cross references) and checked in a
native race with a diagnostic log (`HP2_CAM_LOG=1`), no copyrighted data is stored in the repository.

## Findings

1. **The game has a camera-mover architecture** (C++, EA's `cameramover.cpp`): strings `DriveCameraMover`, `TrackCarCameraMover`,
   `OrbitCarCameraMover`, `BumperCameraMover` (first-person, `CM_BUMPER`), `RearViewMirrorCameraMover`, `UpdateCameraMovers`, and
   the pad events `JOY_EVENT_CAMERA_POV_CHANGE` / `CAMERA_LOOKBACK`. A mover is created by the factory at 0x00176AE8 (mover
   pointer at +200 of the coordinator) with its parameters (distance, angle limits, field of view) in its own record; each mover
   writes a **camera record** every simulation step.
2. **One consumer for every view:** the view set-up 0x0010E638 (called from 0x001070C0, `a0` = view record, view+56 = camera
   record) builds the projection and the frustum from the camera record, and the caller copies the record's matrix into the
   render view. The game has 8 view records (0x002C95B0 + n × 0x80): 1 = the player's drive camera (camera record 0x002C7F60),
   3 = rear-view mirror (record 0x002C8300, near 0.75, far 192), 4–8 = reflection cube faces (0x002D6xxx records, fov 0x75E4).
3. **Camera record layout** (measured in a race, world is Z-up, row-vector convention):

   | offset | content |
   |---|---|
   | +0 … +47 | world→view matrix, 3 rows of 3 floats (columns = right, "down", forward axes in world space) |
   | +48 | its translation row (`-position · M`, w = 1) |
   | +64 | camera position (world) |
   | +80 | forward vector (world) = third column of the matrix |
   | +96 | look-at target (the car, with the mover's offset) |
   | +112 | distance position→target (float) |
   | +124 / +128 | near / far (floats) |
   | +132 | field of view, `u16`, units of 360/65536° (the drive camera's default 0x32DC = 71.5°) |

   The camera record is rewritten by the active mover every step; the view set-up only reads it.
4. **Hookable cleanly.** The translator already had a development entry call (`HP2_TRACE_ENTRIES`, runtime slot 2). It is
   generalised: functions listed in `hp2::patches` (`IsEntryHook`) call the runtime at entry with their address as `raw`, in the native
   package only. The runtime may read and change the guest state (registers, memory) and the function then runs on the changed
   data. One function is hooked: 0x0010E638. No game code word is patched, so 4:3/16:9 (ADR 0015), culling, HUD and the movers
   keep working unchanged.

## Decision

- **Orbit camera = a post-transform of the final camera record** at the view set-up of the player's drive camera, never a
  replacement of the movers: rotate position, forward and the matrix about the look-at target by (yaw, pitch), rewrite the
  translation row, `+64`, `+80`. The movers' own smoothing, collision logic and cutscene/replay cameras stay untouched; with the
  feature off, or the orbit at (0, 0), the hook changes nothing (bit-identical).
- **No feedback:** the runtime remembers what it wrote; when the record still holds exactly that at the next call, the game did
  not rewrite it, and the saved original is restored before the new transform (never accumulates).
- **Input is host-side.** The right stick is read from XInput (the PS2 pad protocol already carries axes 0/1, ignored by the game
  in races); smoothing, clamps and recentring are pure logic in `native/src/camera_orbit.h` (tests: `test_camera_orbit`).
- **Settings:** `hp2native.ini [camera]` (`orbit`, `orbit_invert_y`, `orbit_speed`, `recenter_delay`), the F1 menu and the
  launcher expose them; the default is off until verified on the owner's controller.
- **First person and FOV** use the same hook (the +132 field, with the same restore rule, plus the game's own `BumperCameraMover`
  record for the cockpit view); they are specified here and implemented only after the orbit works at all angles (task order).
- **Hook point:** the orbit is applied at the entry of the per-frame render function 0x00112858 (it runs the visibility passes, calls the
  view set-up once per view, then draws), so the whole frame sees one pose. The view set-up 0x0010E638 stays hooked for the
  diagnostic log only (`HP2_CAM_LOG=1`).

## Consequences

- One generic mechanism (`kEntry hooks`) now lets the runtime act at any function entry of the translated game; the cost is one
  indirect call per hooked function entry (the view set-up runs 8 times per frame).
- The package changes (a hooked entry call), so `hp2code.dll` is regenerated once.
- Only the render view is transformed: game logic that reads the camera (audio listener, culling by distance, rear-view
  mirror camera) sees the orbited pose for the frame; the mirror and the reflection cubes are left alone (other views).
- Limits not solved by this ADR: world geometry the game culls by the original camera (pre-render visibility lists) may pop at
  extreme angles; to be verified on screen and recorded in the report, not hidden.

## Open blocker (measured 2026-12-14)

Test hooks: `HP2_CAM_TEST="yaw,pitch"` (fixed offset, degrees) and `HP2_CAM_STEPS="50:0,0;55:45,0;..."` (script seconds : yaw,pitch;
an optional `m1` / `m2` after a step writes only the matrix / only position+forward). Quick Race, `tools/native-test.ps1 -FastBoot`:

| offset (yaw, pitch) | picture |
|---|---|
| 20°, 0 and 45°, 0 | correct: the car seen from its side/rear, world, sky, HUD intact |
| 0, 40° | correct: the car seen from above |
| 90° | terrain drawn but garbled, the car missing |
| 135°, 180°, 270° | the 3D world, sky and car are not drawn (only the HUD, the rear-view mirror and the lens flare) |
| 180°, matrix rows only | the normal chase picture: the render does not take its orientation from the matrix rows alone |
| 180°, position + forward only | sky only (a half-consistent pose) |

Moving the transform from the view set-up to the render function's entry changed nothing. So the set of things drawn is chosen
from data other than the camera record at these two points: a visibility selection that precedes the render function (per track
section ahead of the car / the mover's own state) and per-object tests (the car is dropped too). The follow-up is to find that
input (hook it earlier, e.g. at the mover update, or widen the selection) and then re-run the table above. Until then an
orbit beyond about ±50° is not usable; nothing in this ADR is verified for the first-person view or the field of view.
