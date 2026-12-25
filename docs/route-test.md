# The route test

One command drives a fixed route through the native game and compares it with the last accepted run:

```
pwsh tools/route-test.ps1                                  # build the test exe, run, compare
pwsh tools/route-test.ps1 -NoBuild -Accept                 # make this run the baseline
pwsh tools/route-test.ps1 -Run "<run folder>" [-Accept]    # compare or accept an earlier run, no game
pwsh tools/route-test.ps1 -Reparse "<run folder>"          # work out an earlier run again from its logs, no game
pwsh tools/route-test.ps1 -Calibrate "<run1>,...,<run5>"   # write tools/route-tolerances.json from runs of one build
```

It needs the user's own disc image, a generated package (`hp2code.dll`) and an HD texture pack (`-Textures <folder>`, default
`.cache\finalcheck\textures`). The window opens on a 1080p computer monitor (`tools/test-env.ps1`; `-Display` to choose);
no input is taken from the PC. About 14 to 19 minutes (the police may take over four minutes to arrest). Do not use the PC's GPU for anything else during a run.

## What it does
Settings: 8x, 60 FPS, real time (no turbo), automatic resolution off, HD textures on, cutscenes skipped. The test executable
is the release build plus the test-only autopilot (ADR 0049), preset `autotest`. One new data folder under `.cache\test-data`,
three starts of the game:

| Start | Script (`tools/route/`) | Steps |
|---|---|---|
| 1 | `1-race.txt` | menu, dust (throttle held with right lock from the grid of track 11), race (45 s), pause and resume, finish (to the results), save |
| 2 | `2-police.txt` | chase (Hot Pursuit, track 11, 45 s), arrest (stand 30 s, drive 30 s, and so on until arrested; then until the race goes on) |
| 3 | `3-load.txt` | load: restart on the same folder and check the progress |

The load check (`tools/route/check-progress.ps1`): a save is the game's profile block (70880 bytes at guest 0x2FC050) as it
is. After the restart the block in memory must equal the card file, and that file must differ from a new player's profile.

## Results
`.cache\route\<date time>_<commit>[-dirty]\` (git-ignored): one `<step>.json` (pass or fail with the reason; frames, median,
p99, max, frames over 20 and 33 ms, video memory in MB as the stutter log reports it, error lines of the log), `summary.json`,
the logs, frame times, the autopilot's input log and pictures. Pictures are taken between steps, never inside a timed one.

A step fails if it did not run to its end, if the log has an error inside it (or outside all steps), if the game exited with an
error, if the window was on another monitor, or if its own check failed (pause menu shown; race ended on the results; save
written; police car in the race; arrest without the race ending; progress loaded). The loss of the PC's sound output, which the runtime reopens, is only noted.

`!` in the table marks a number worse than the baseline by more than the tolerance in `tools/route-tolerances.json`
(1.5 times the range measured over at least five runs of one build, with a floor per number). Better is never an alarm.
The longest frame is shown but not judged: single stalls of 100 to 500 ms come and go between runs of one build. The arrest
step is timed over its last 8 s (the camera and what follows); the time the police take before that is chance. `-Reparse`
works out an earlier run again from its logs.
Exit code 1 on any alarm or failed step.

## Recordings (ADR 0050)
```
pwsh tools/route-test.ps1 -Record .cache\route\rec1     # a normal live run that also records its three starts
pwsh tools/route-test.ps1 -Replay .cache\route\rec1     # the same input again, every state check must be equal
```
The live autopilot run stays the default. A recording or replay run uses the virtual clock, so its frame times are
not the live run's (slower frames, ADR 0050); compare a replay with another replay of the same recording (`-Against`), not with the accepted baseline.
A step fails if the replay does not end with all checks equal, and the script then ends with the replay's exit code (ADR
0050): 20 mismatch, 21 refused, 22 ended early, 23 nothing compared, 24 not recorded. `-Record` needs a folder without
recordings; a replay needs the exe of this commit and a current `hp2code.dll`. `-Require state` lets a difference of a RAM
hash pass (another render scale, the HD filter); the game state must still be equal.

## Limits
- The driving differs from run to run (rivals, traffic, crashes), so the `finish` step in particular has wide tolerances:
  small slowdowns there do not show. `menu`, `dust`, `race`, `pause` and `load` are steadier.
- One track, two cars' worth of play. Nothing here judges the picture or the sound.
- After the baseline machine, driver, monitor or texture pack changes, calibrate and accept again.
