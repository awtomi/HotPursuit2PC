# ADR 0043: Wide-alpha GPU targets

## Context
GPU targets store alpha as `a / 128` saturated in RGBA8_UNORM (0x80 = 1.0), which is what DEST_ALPHA blending needs. The BUSTED
security-camera effect writes a 0..255 luma into the alpha byte of a page and samples that page as PSMT8H (psm 0x1B; index = bits
24..31) through a grey CLUT ramp. Every alpha above 0x80 collapsed to 0x80, a flat index and a black picture (log:
`colortex-clut psm=1B`, a==0x80 for 228820 of 262144 samples).

## Decision
- Per-target flag `wideAlpha` (default false: behaviour bit-identical to before). `gpu::MarkWideAlpha` sets it when a draw samples the
  target's memory as psm 0x1B / 0x13 / 0x14 (path GpuTexture -> ReadColor -> StoreTargetColor). It persists for the target's life and
  logs `target-wide-alpha: page=%u fbw=%u` under HP2_BUSTED_LOG. 16-bit targets are never marked.
- Wide targets: the pixel shader writes `a / 255` (cbuffer `wide.x`; part of the batch key through `Consts`), `TargetTexel` reads
  `raw.a * 255` when the sampled target is wide (`wide.y`), and the colour read-back packs alpha as `* 255` (`ColorRead::wide`),
  stored unchanged by `colorpack::Pack`. `colorpack::AlphaStored/AlphaRaw` mirror the encoding for the unit tests.
- Blends using destination alpha (DEST_ALPHA / INV_DEST_ALPHA) on a wide target cannot use the fixed-function factor (it would read
  0x80 as 0.5): they are approximated with Ad = 1 (ONE / ZERO) and counted with a Note.
- When the flag flips, the target's cached read-back is dropped so it is read again; the first frame may still show saturated alpha.
  No conversion pass.

## Consequences (as first decided; the revision below replaces the trigger, the lifetime and the conversion)
- Only targets that are read as indexed formats change; every other target keeps the a / 128 behaviour.
- Draws with Ad blending into a wide target lose exact Ad scaling (acceptable for the effect target, which is not blended with Ad).
- Disable: environment `HP2_WIDE_ALPHA=0` (the flag is never set).

## Regression finding (2026-12-17 run, "flicker on road/cars, BUSTED, before PRESS START")
- Log: 485 `target-wide-alpha` lines, 483 for page=352 (clk 382..1348), 1 for page 0 (clk 2121), 1 for page 128 (clk 5610). The flag is
  set once per Target object, so 483 marks mean the page-352 target object was a new one each time: log shows 398 `target-new page=352`
  and 1019 `target-life: drop page=352 ... targets dropped by uploads`. The scene target is dropped by uploads and recreated nearly
  every refresh; a draw sampling pages 352.. as psm 0x14 (tbp=11265) re-marked each fresh object, so the scene target itself ran wide
  (alpha a/255, Ad blends approximated as 1), which is the probable cause of the flicker on ordinary blended content.
- Fix: `MarkWideAlpha` skips the page-352 scene target; only long-lived BUSTED camera pages (0 / 128) are marked. `HP2_WIDE_ALPHA=0` still
  disables. Not proven in game (no run was made); a settling diagnostic is the absence of `target-wide-alpha: page=352` lines.

## Revision (2026-12-23): the road flicker
### Finding
- A 512x512 PSMT4 texture near the end of GS memory (TBP 15986) wraps onto pages 0..3, so it "covered" a race frame buffer and
  marked it wide for good. Every `Cs*Ad + Cd` layer (the road's gravel) was then drawn with Ad = 1 on that buffer: pale.
  With one of the two buffers marked, pale and right refreshes alternated.
- Proven in game: consecutive refreshes of one road patch had luma 67 / 105 / 66 / 104 with the marks active; with
  `HP2_WIDE_ALPHA=0` they were steady.

### Decision
- A target blends with its real alpha; the wide encoding lasts only while a PSMT8H read uses it.
- Only PSMT8H (0x1B) marks. PSMT8 / PSMT4 reads are still read back, but change nothing about the target.
- A change of encoding converts the pixels the target holds (one full-target pass, alpha only; `SetAlphaRange`), in both
  directions. Narrowing saturates above 0x80. Counted in the perf line: `alpha-range conversions` (0 in a normal race).
- A blend with Ad on a wide target converts it back, unless the last PSMT8H read was at most 30 refreshes ago
  (`kIndexedHold`); within that time Ad is still approximated as 1, as before. Without the hold the camera effect would lose
  its luma between the draw that writes it and the read, every refresh.
- The page-352 exception stays.

### Consequences
- Driving after a BUSTED scene blends correctly again about half a second after the last read.
- While the effect runs, Ad blends into its targets are still approximate. Whether the BUSTED picture itself is right is a
  separate, open question; no arrest was checked with this change.
- Wrapped-around pages still count as covered by a target (needless colour read-backs); not changed.
