# ADR 0019 — Side bars of 4:3 content matched to the picture's edges

- **Status:** Accepted (2026-11-28)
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
