# ADR 0022 - Full-screen movies at their known place (16:9)

## Context
At 16:9 the game plays its movies into the front end's 4:3 area (columns 64..447 of the 512-column frame, ADR 0015). The
measuring presenter (`CSBounds`, ADR 0019) found the picture's non-black part and zoomed to it once it had not grown for 45
frames. Three faults showed:
- the EA logo is drawn 6 columns left of its area (white columns 64..441, 442..447 black); the bars and the centring shift
  only arrived after two measurements, so the logo moved at the start;
- the intro's picture only reaches its bottom rows (344 of 444) once the dark opening has faded, so the zoom waited and
  grew; the frames before were shown unzoomed;
- outside the area the movie player leaves junk (streaks, stretched edge colours) with a black separator line at columns 63
  and 447; the box included it, so the zoomed picture showed a blurred strip on the left.

## Decision
The game's two movies are known by the first sector of their AVI on the NTSC-U disc (`moviefit::kMovies`, movie_fit.h; the
runtime logs `avi: sector N video WxH` and passes the sector to `gs::SetFullScreenMovie`):
- **EA logo (1208333, Fullscreen):** shown as it is (no zoom). The side bars and their shift (6 columns right: the logo is
  where the game meant it) are on from the first frame, flat white (the bar colour continues the picture's uniform edge colour
  with no blur or ramp, ADR 0019).
- **Intro (1389270, Letterbox):** the picture, columns 65..445 and rows 60..343 (columns 64 and 446 left out so the linear filter never reaches the separator; the area measured from captures, junk and
  separator excluded), is fitted with its centre on the window's centre and its width on the window's, from the first frame
  to the last (`moviefit::FitBox`). No transition, nothing measured.
- Any other movie (and 4:3 windows) keeps the measuring path, now restricted to the 4:3 area's columns so that the junk can
  not enter the box.

## Consequences
Only the 16:9 picture (aspect 0) uses the table. A different disc release needs its own sectors (the log line shows them).
Side bars "Black" leaves the logo unshifted on black, as before.
