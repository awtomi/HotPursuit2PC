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

### Video memory
The stutter log's figure is a sawtooth (climbs about 20 MB a second, drops 300 to 400 MB), so the highest sample depends on
when the drop comes. `tools/route/vram.ps1` works from the stored logs of both runs (old accepted runs stay valid):
- **median of the steady part** (steps of 20 samples or more: dust, race, finish, chase; the first 5 left out): limit
  `vramMedianMB` of the step, else 100 MB, never above the step's `vramMB`;
- **peak**: for those steps the limit is at least 300 MB; for short steps it stays `vramMB`, unchanged;
- **steady growth**: in a step of 120 steady samples or more (in practice `finish`), the medians of its thirds rise one after
  the other by more than 100 MB in all. Needs no baseline. A leak that only shows over longer play is not seen.

### Select Track thumbnail strip
`1-race.txt` and `2-police.txt` take three pictures just after entering Select Track and one once it has settled; their waits
take the same 120 refreshes as before, so the timeline is unchanged. `tools/route/strips.ps1` compares the strip of each
early picture with the settled one **of the same start** (more than 3 % of the box differing is a fault), because the accepted
run has the fault too. A check named in `tools/route/known-faults.json` is printed as `KNOWN FAULT ... not a pass` and counted
in the last line, without an alarm; take the entry out when the fix is in. Missing pictures are an alarm in a live run, and
`NOT CHECKED` for older runs and for replays of recordings that hold none.

Self-test of both checks, no game: `pwsh tests/tools/test-route-tools.ps1`.

## Two-player split screen (separate, optional)
```
pwsh tools/split-test.ps1 [-NoBuild]
```
Its own start and data folder (`tools/route/split.txt`): two players on the car screen, track, race with both cars at full
throttle, pause, resume, end of the game. Pictures of the car screen and of both halves in `.cache\split\<date time>\`;
nothing judges them and no frame time is compared. About 3 to 4 minutes (estimate, not yet run).

A test run ignores real controllers and the keyboard, and the autopilot and `HP2_PRESS` are one pad. Both ports get it, so
today the run **cannot** pause from one side and then the other, choose different cars or steer the cars apart. It also does
not finish or quit the race through the menus (the pause menu's layout in split screen is not recorded).

Missing hook (autotest builds only; needs the per-player input of `native/src/seats.h`, not in older branches): a second
input stream. For one pad plus keyboard it has to (1) report a neutral controller as player 1's, present and used, so that
`seats::Assign` gives port 1 to the pad and port 2 to the keyboard in a two-player game, (2) add script commands for the
keyboard side (for example `press2 <buttons>`, `hold2 ...`) that fill port 2's frame, and (3) keep the pad-side commands on
port 1. Recordings hold one port and would need the second too, or refuse such a run.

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

## Comparing captures and timed runs
Two tools give the two checks a change needs. Neither runs the game.

### Pictures: `tools/compare-captures.ps1`
```
pwsh tools/compare-captures.ps1 -Old <folder> -New <folder> -Expect <pairs> [-Regions regions.json]
                                [-MaxDiff n] [-MaxPercent p] [-MaxBlob px]
```
Takes the `at_<game second>.bmp` frames of two replays of the same recording (`HP2_REPLAY` with `HP2_DUMP_AT`), pairs them by
game time and prints per frame: identical or not, share of differing pixels, largest channel difference, largest connected
difference, the boxes of the differing areas and each named region. Alpha is ignored. `-Expect` (required) is the number of
frames the replay should give. Without limits only identical frames pass. A differing frame gets a picture: old, new,
difference (dim = equal, yellow = differs by 1..8, red = by more), reduced to `-PanelWidth` 1920 per panel (`0` = full size).
`report.txt` and pictures go to `.cache\scratch\compare-captures\<date time>\` (`-Out`). The replay lines of each folder's
`native.log` (build, `replay: OK`) are printed; the same build on both sides is a warning.

`-MaxDiff`, `-MaxPercent` and `-MaxBlob` judge the pixels no region judges; each region has its own limits:
```json
{ "size": [1920, 1080], "regions": [
  { "name": "hud speed", "box": [1590, 720, 1900, 1020], "minLuma": 160, "maxDiff": 3 },
  { "name": "pause panel", "box": [1280, 660, 1900, 960], "maxDiff": 1 } ] }
```
Boxes are in `size` coordinates (scaled to the frame), right and bottom excluded. `minLuma` judges the pixels brighter than
that in the old or the new frame (HUD text over a moving ground); the region's other pixels fall to the outside limits.
A percent limit needs a channel limit. With any tolerance, the largest connected group of pixels differing by more than 8 may
have 16 pixels (`-MaxBlob`, `maxBlob`; frame pixels), so that a cut in a digit does not hide in a small percentage.

| Exit | Meaning |
|---|---|
| 0 | all pairs identical |
| 2 | differences, all within the limits (look at them) |
| 3 | differs |
| 4 | could not compare: unpaired frame, no frames, no `-Expect` or fewer pairs, different sizes, one-colour frame (`-AllowBlank`), unreadable or reduced PNG file, same folder, bad argument or limit |
| 1 | the script did not start (not a pass) |

### Frame times: `tools/compare-runs.ps1`
```
pwsh tools/compare-runs.ps1 -Old <run>,<run> -New <run>,<run> [-Pass "median:p99<=17,median:gpu<=old+0.5"]
```
A run folder holds `native.log`, `frametimes.csv` and `nfshp2-autotest-stutter.log` of a live autopilot run (a route run's
`1-race-*` copies work too; `-Script` picks another start). The window is `begin dust` to `end finish`, the race from the grid
(`-From`, `-To`; `-From race` gives report 49's window). It prints per run: frames over 20, 33 and 50 ms, p99, max, mean GPU ms;
then median and range per build, and every frame over `-SlowMs` (33) with its time after `begin race` and its Present time.
The first frame over 33 ms in the 30 refreshes after `begin race`, if at most 70 ms, is the autopilot's own: listed apart.

**Full-race limits**, on every new run whatever `-Pass` says (not for `-From menu -To menu`): `max<=50`, `over33<=3`.
`-Pass` adds marks `<column><=<limit>` (columns `over20 over33 over50 p99 max gpu`; limit a number, `old`, `old+n`, `old-n`),
for every new run, or with `median:` for their median. A menu window has no default: e.g.
`-From menu -To menu -Pass "over20<=0,p99<=17.5"`.

Exit: 0 all marks met, 2 no verdict (menu window without `-Pass`), 3 a mark failed, 4 could not compare (missing file or step,
repeated step, same folder twice, replay or recording run, frame times not adding up to real time within 5 %, runs whose
window length differs by more than 10 %, autopilot failure, no value for a mark; GPU readings of 0.00 are no value),
1 the script did not start.
