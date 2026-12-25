# 0053 - Sharpening after scaling, in window pixels, with a HUD/text mask

Status: accepted, 2026-12-25. Code unbuilt and unmeasured when written.

## Context
The present pass sharpened inside `PSFrame`, comparing each pixel with neighbours one **source** pixel away. At 8x on 1080p
that is under half a window pixel, at 3x over one: the same setting meant different things at each internal resolution, and
it cost 5 times the downscale taps. It also sharpened the game's HUD, text, menus and movies.

## Decision
- A second pass (`PSSharpen`) after scaling: five window pixels, contrast-adaptive weight
  `k = strength * sqrt(saturate(min(lo, 1 - hi) / max(hi, 1/255)))`, `out = (c - k*(n+s+w+e)) / (1 - 4k)`. Own code from the
  published idea; no download. Strengths Low 0.08, Medium 0.125, High 0.18 (start values, to be picked from captures).
  Scan lines move to this pass when it runs.
- `sharpen=0`: no extra target, pass or mask collection. Keys, range and names of the setting are unchanged.
- HUD and text are excluded by a mask, not by colour: the renderer marks them with an unused SCISSOR bit (31) and draws
  their final boxes, clipped by their scissor, into a 128 x 112 grid (`hud_mask.h`) that travels with the presented picture.
  Boxes over a quarter of the frame (fades, dimming, letterbox) do not count.
- No sharpening on menu screens (the game's screen name, or a menu panel), during any film and the 120 presents after it
  (its last picture stays up while the game fades it out; own count, `hudmask::FilmHold`, side bars or not), or with the software
  renderer (no mask). Any failed resource skips the pass; the picture is still shown.

## Consequences
- One window-sized BGRA8 target and a 14 KB upload per present while sharpening is on; the present-pass GPU timer covers it.
- Scenery behind translucent HUD panels stays unsharpened. Text drawn outside the HUD and glyph rules is sharpened.
- The first two pictures after a menu screen or after turning the setting on are not sharpened.
- After a film, a screen that would be sharpened stays unsharpened for those 120 presents.
- At 1x and 2x on a large window one game pixel covers several window pixels, so the effect is weak there.
- FXAA is unchanged (SMAA needs a download that was not approved).
