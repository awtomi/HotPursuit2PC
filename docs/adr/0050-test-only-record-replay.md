# ADR 0050: test-only recording and replay with a virtual clock

Status: implemented.

## Context
To compare an old and a new build over the same race, a run must be repeatable. Feeding the same pad input again is not
enough. Measured with two replays of one recording on the PC's clock: all of RAM differed from the 2nd refresh, the game's
random generator (seed at 0x00332068) from the 3rd, the race's loop counter by the 16th, and by the end the cars.
The causes are all the PC's time reaching the guest:
- the COP0 Count register and the EE timers came from the host clock; the game seeds its generator with
  `Count + 0x12345678` (0x0012EE58) and measures each loop's time step with Count (0x001A33F0);
- the refresh interrupt was delivered when the host clock said so, at whatever point the guest had reached;
- streamed sound (end of a song or phrase, position) and effect voices (playing, position) were reported from the PC's
  sound output, into guest memory.

## Decision
`native/src/autopilot/` (same CMake option as the autopilot, ADR 0049, so never in a release):
- `HP2_RECORD=<file>` records, `HP2_REPLAY=<file>` replays. Both switch on a **virtual clock** (`replay.h`, `Clock`):
  time grows with the translated code's loop cycles (plus 16 per scheduler step and 64 per timer or Count read) and jumps to
  the next refresh when the guest is idle (all threads waiting, or an idle loop). A refresh is delivered when that time
  reaches its boundary, after waiting for the real time of the refresh, so the game runs at normal speed.
- The sun test's depth read-back is waited for (`HP2_DEPTH_READ_WAIT=1`, set by the runtime): the player's build hands the game
  the newest copy the GPU has finished, one to a few frames old by the GPU's speed, which reaches guest memory. Found by a
  RAM comparison: with everything else in place, replays still differed in the glare's drawing data at the race start.
- Sound progress comes from game time: streams use the existing no-sound-device arithmetic, effect voices `voice_clock.h`.
  What is heard is unchanged.
- The clock of a recording is the refresh (the pad is written once per refresh, and with the virtual clock the refresh is a
  fixed point of guest execution). The file holds the pad at every change, the state every 30 refreshes
  (`HP2_CHECK_EVERY`), the autopilot's step marks, pictures and dumps, the build id and settings, the last refresh, and a
  checksum of all of that; a changed or cut file is refused, as is a check without state values or an end before the last
  check. Format `HP2REC 2`. `HP2REC 1` (checksum without the end number) still loads, with the line
  `old format: end not protected`: older builds write only that, and old-against-new comparisons record with the old build.
  A changed end cannot make such a file pass (too low: refused or a shorter tail of pad input; too high: ended early).
- State compared: loop counter, simulated time, race time, loop time, the three generator seeds, the player's position,
  velocity and axis, the 12 car positions, the screen name. `HP2_RAMHASH=1` while recording adds a hash of all of RAM.
  The first mismatch is logged with refresh, loop counter and the values' names, and a state mismatch stops the run
  (`HP2_REPLAY_KEEP=1`: goes on, and logs the first mismatch of each further value). A difference of the RAM hash alone does
  not stop it: the verdict reports state and RAM apart.
- What must be equal: everything recorded (default), or the state alone (`HP2_REPLAY_REQUIRE=state`, `route-test.ps1
  -Require state`), for builds or settings whose RAM differs for a known harmless reason (depth read-back of the sun glare).
- Exit code: 0 only for a passed replay; 20 mismatch, 21 refused (file, settings, build), 22 ended early, 23 nothing
  compared, 24 a recording that was not written.
  `native-test.ps1` and `route-test.ps1` pass it on.
- A pass is only about what was tested: the scripts refuse a replay when `hp2code.dll` is older than `recomp/`, or when the
  exe does not name the tree's commit (`-dirty` trees share a name, so a fix is judged from a committed tree only).
- "Everything recorded" must include a RAM hash in every check (`route-test.ps1 -Record` writes them), else the replay is
  refused: the state values alone miss real differences.
- A recording is never written over an existing file, and a failed write is reported, so no run can leave an older
  recording in place to pass against.
- Nothing is written into guest memory beyond what the runtime writes anyway; the seed is not set, since the virtual Count
  already fixes it.
- Test-only, everything that is made deterministic: Count and timers, refresh delivery, streamed sound progress, effect voice
  progress, the depth read-back. `HP2_LOCKSTEP=0` leaves the PC's clock (only to measure the difference).

## Using it
```
# record (with or without the autopilot; a person can play too: add the real input, without HP2_NO_INPUT)
HP2_RECORD=<file.hp2rec>   with the nfshp2-autotest.exe of preset autotest
# replay, on a new data folder, same HP2_FPS
HP2_REPLAY=<file.hp2rec>
```
The log ends with `replay: OK: game state equal in N of N checks ...` or `replay: FAILED (...)`. The autotest exe names its
own commit (`-dirty` with changed tracked files), looked up at every build (`tools/build-id.cmake`).
For an old-against-new comparison, record with the old build and replay with the new one: frames at the same refresh show the
same moment as long as the checks stay equal. A build that changes game behaviour (as seen by the guest) diverges, and the
log says where.

## Consequences
- A recorded or replayed run is not timed exactly like a player's run: the guest sees ideal refresh intervals (the step is
  always 1/60 at 60 FPS), so the 0.5 % race clock gain of ADR 0015 runs and timing-dependent bugs do not appear in it.
- A recording is bound to the game code package and to the guest-visible behaviour of the build that made it; a change in the
  runtime that alters what the guest sees (disc, card, pad, scheduling) ends equality.
- Effect voices end by the sample's length, not by the mixer's envelope.
- Frame times of a recorded or replayed run are worse than a player's: waiting for the depth read-back alone gave the dust
  stretch 96 frames over 20 ms (8x) against 5 without it in a live run; a replay showed about 210. Compare a replay with a
  replay of the same recording only. A read-back with a fixed delay in refreshes would be deterministic without the wait
  (not built).
- At another render scale all state values stay equal, but a hash of all of RAM does not: the depth values the game reads
  back depend on the scale (they reach only the sun glare's drawing data).
