# ADR 0019 — Side bars of 4:3 content matched to the picture's edges

- **Status:** Accepted (2026-11-28); revised the same day after the owner's playtest (centring, stable bars)
- **Depends on:** ADR 0015 (widescreen patches), ADR 0013 (presenter)

## Context

With the widescreen patches (ADR 0015) the game draws its 2D front end, loading screens and boot pictures (the EA logo
on white) as 4:3 content in the middle of the 16:9 frame, with black on both sides. Measured on the picture: the content's
columns are not fixed — the EA logo spans GS columns 80–552 of 640, the main menu 80–572 — so the bars cannot be a fixed
1/8 of the width. Full-screen movies are 16:9 letterboxed inside 4:3 frames; the presenter already enlarges their
non-black part to fill the window (`CSBounds`, the movie fit), so their bars never show.

## Decision

A presenter pass (`d3d11_present.cpp`, `DrawBars`), entirely on the GPU, after the picture is drawn:

1. `CSColumns`: the brightest pixel of each GS column of the picture (one sample per GS pixel at any internal resolution).
2. `CSFindBounds`: the first and last column brighter than 12/255. The picture has bars when both bars are at least 3 % of
   its width and the content at least 40 %; a counter of frames in a row with bars is kept on the GPU.
3. `CSEdges` / `CSEdgesFinish`: GS columns 1–4 inside each content edge: their colour range, mean and per-row sums.
4. `PSBars` (only after two frames in a row with bars): a uniform edge (range ≤ 12/255) fills its bar with its mean
   colour (the EA logo's white); otherwise each bar row gets the edge strip's rows blurred more the further out (a
   17-row tent, 2 to 48 GS rows wide) and faded towards the side's mean colour. The content's outermost GS column is
   covered too (often half blended with the black).

Setting **Side bars: Black / Matched edges** (default Matched edges), ini key `side_bars`, in the in-game menu after
Aspect ratio (six languages); `HP2_SIDEBARS=0|1` overrides it for tests. Active with the 16:9 picture and for movies.
Nothing is read back to the CPU and no game state is involved.

## Consequences

- The EA logo shows white edge to edge; menus and loading screens extend their edges (steel strips, rules, the grid's
  colour) softly outward; race pictures fill the width and are never touched.
- A frame with genuinely black outer bands for two refreshes in a row (a fade, a dark scene that is black at both
  sides) is treated as having bars: its edge colours are dark too, so the fill stays dark.
- Cost: four small compute dispatches (one thread per GS pixel, mostly early-outs) and one full-window pixel pass that
  discards outside the bars.

## Revision (2026-11-28, after the owner's playtest)

The owner reported two things: with matched bars the EA logo was not centred, and in the menus the bars were badly placed
and jumped or changed abruptly while moving between menu items. Measured (shots of 960 × 540, bars Black vs Matched):

- **EA logo off-centre.** The logo plays as a full-screen movie. Its picture's white area spans window columns 120–828
  (GS columns 80–552 of 640), and the logo's ring is centred on 468.5 instead of 480. The game draws the front end's picture
  8 GS columns to the left and the 4:3 area cuts off its first columns. With black bars this goes unnoticed; with the white
  filled out to the window's edges the logo is plainly left of the middle.
- **Menu bars.** The main menu's 4:3 area is GS columns 80–560, but the "Main Menu" title strip and the tip bar stick out
  to column 572, and the tip bar slides out to the window's edge while it animates. The bounds (brightest pixel per column)
  followed those elements: the right bar started at 572, its strip was black except on a few rows, and it switched off for a
  moment whenever the tip bar reached the edge (it looked like a race picture).

Changes:

1. **The CPU decides the content's columns** (`side_bars.h`, unit-tested in `test_side_bars`), from CSFindBounds' result
   read back one to three frames later (a staging ring, never waited for):
   - The front end's content is clamped to its 4:3 area (GS columns 1/8–7/8). Elements drawn past it are covered by the
     bars, which carry on their colours. A movie's content is not clamped (a wider movie is never covered).
   - Hysteresis: bars appear after 2 frames; they move outwards after 2 frames (content reaching into them); they move
     inwards only after 45 frames in a row (a highlight that left the edge, a narrower screen). Black or small content (a
     fade, a cut) keeps the bars as they are, and so does content that reaches a side on only some rows (a sliding menu
     element). Only a picture that fills both sides (GS columns at 1–3 % and 97–99 % not black on 30 % of the rows or more:
     a race) turns them off, and such pictures never turn them on.
   - **Centring:** content that fills its area up to one side and stops 2–16 GS columns short of the other was drawn
     shifted. The picture is moved back by the gap (whole window pixels), so the EA logo is centred: ring centre 481 of 960
     (it was 468.5). Menus fill their area and do not move.
2. **Colours are smoothed over frames on the GPU:** each side's mean, how uniform its strip is (now a 0–1 weight between
   the solid colour and the blurred rows, not a switch) and every row's colour move an eighth of the way per frame. When
   the bars first appear they start from that frame's colours. Highlights and screen changes cross-fade in about a quarter
   of a second instead of jumping.

Verified with `tools/native-test.ps1` (other display, 8×): the EA logo is centred with white bars (runs under `.cache\native\test\`: `2026-11-28 143440`; before: `142404`, Black: `142409`). In the main menu, moving the highlight down, down, up, opening a
menu and going back keeps both bars on, with the right bar starting at the 4:3 edge (`143444`; before: `142641`, `143221`
shot 7 with the bars dropping out). Races stay untouched (`143504`).

## Revision (2026-11-29, after the owner's playtest: the stretched edges were too noticeable)

The edge-row stretch (steps 3 and 4 above) is replaced: the content (columns inside its edges, its rows) is averaged into a
48 x 27 float picture, blurred with a 25-tap Gaussian both ways (`PSBarDown`, `PSBarBlurH/V`), eased into the previous frames'
picture (about 10 % per frame; a change above about half the range, such as the EA logo's cut to white, arrives at once;
`PSBarMix`), and `PSBars` shows it mirrored about each content edge, so the colour continues across the seam, desaturated to
75 %, at 75 % brightness at the seam falling to 40 % over a third of the bar, with a trace of noise against banding. No
shapes or streaks remain. `CSEdges` / `CSEdgesFinish` are gone; the setting, its name, modes and the CPU decision logic
(`side_bars.h`) are unchanged. Cost: four 48 x 27 passes (the first takes 64 taps per texel) plus the bar pass.

## Addendum (2026-11-29): flat edge columns are continued as they are

When the content's edge column on a side is (near-)uniform over its whole height (every channel within 8/255 over 16 samples,
a GS pixel and a half inside the edge: the EA screen's white, a movie's black border), `PSBars` fills that side's bar with
exactly the sampled mean colour of the picture itself (`EdgeColour`, picture bound at t4): no blur, no desaturation, no
dimming, no noise, and since it reads the current picture rather than the eased tiny one, no fade or ramp (the EA screen's
white is solid white from the first frame it is on screen). Any other edge keeps the blended bars above. The decision is
per side and per frame.

## Addendum 2 (2026-11-29): front-end anchoring (ADR 0021 addendum 3)
While the GPU renderer has front-end elements anchored to the frame (`gpu::FrontEndAnchored`), the content columns are the band
(1/8..7/8) by definition: the measurement is not used, so anchored strips reaching the frame's edge do not read as a full
picture and turn the bars off. `PSBars` leaves pixels alone where the picture shows something (key: the picture's brightest
channel x 6, saturated) so anchored elements in the bar area stay visible over the bars.
