# ADR 0049: a test-only autopilot, never in a release

Status: implemented.

## Context
Fixes have to be proved on whole play paths: menus, races to the finish, dust, police, pause, saving, loading. Timed button
scripts cannot finish a race, and a temporary autopilot (round 2) had to be patched into main.cpp and removed again each time.

## Decision
The runtime can be built with an autopilot (`native/src/autopilot/`, CMake option `HP2_AUTOPILOT`, preset `autotest`).

- It only reads guest memory: the RAM it receives is a const view. It writes nothing there and fakes no result.
- It acts only through the pad: one call in the pad poll (`autopilot::Apply`) adds its buttons and sets the left stick.
  Every change of that input is written to `autopilot-input.csv` in the run's data folder, so that recording and replaying
  inputs can be added at the same place. Replay is not built.
- It runs a script (`HP2_AUTOPILOT=<file>`) keyed on the game's own screen names and race flag, not on timed presses.
- The line it drives is made at run time from the game's memory: the race's route (chunk 0x00034149, which the player's car
  points into) matched onto the track's road slices. No track data is stored in the repository.
- The option is OFF by default and set OFF in the release and dist presets. `test_autopilot_presence` (every preset) fails
  if the executable's content does not agree with the option, and tools/package-release.ps1 refuses an executable that has
  the autopilot's marker or variable name.

## Consequences
- The test executable (`.cache\native\nfshp2-autotest.exe`) is the release build plus the autopilot, with its own log name.
  Frame times are measured on it, not on the shipped bytes.
- It depends on addresses of the NTSC-U executable (screen list, race flags, car body, profile block), as the runtime does.
- It steers for finishing, not winning: it brakes early, knows nothing of traffic, rivals, shortcuts or road blocks, and
  recovers by turning round or reversing.
