# ADR 0054 - Even letters: geometric outlines and exact places for the game's text (amends 0027)

## Context
The sharp cut of the font atlases (reports 93, 106, 119) shows what is in them: letters drawn into a few texels each, whose stems,
corners and black outline differ from letter to letter (outline: 0.3 to 0.5 texel standard deviation). The game also cuts both edges
of every letter to whole PS2 columns, so letters are up to 6 % too wide or narrow and the white between them jumps ("Pl ayer 1").
The owner approved new shapes, outline 1.0x and spacing on comparison sheets (report 126).

## Decision
- **Shapes.** Five atlases are renderings of Arial (A483, C45B) and Impact (51EA, 16BD, 9D21): their outlines come from the player's
  installed fonts (GDI `GetGlyphOutlineW`, unhinted), each letter laid over the atlas's by the smallest squared coverage error, one
  baseline a line. The wide italic (1B3F) is no installed font: each letter is fitted to the player's atlas as straight edges with
  rounded corners, the alphabet is brought to one set of heights, stem widths and corner radii, and accents share one shape.
  A rounding over three times longer on one side than on the other is a short straight edge (the feet of R, K and k), and is put back as one
  where the atlas agrees as well with it (to 3 %).
- **Drawing.** `glyph_shape.cpp` turns the outlines into one signed distance texture an atlas (8 samples a texel, 9D21 4). The shader
  (`GlyphShape`) takes the fill's edge at distance 0 and the outline's at the atlas's own median width, one output pixel wide each.
- **Places.** `glyph_space.h` reads the pen back from a line's quads and the font's table in the game's memory (found by its name hash,
  copied, checked; its kerning, keyed by the letter before, is what the game steps by), puts the letters on exact places, corrects pairs more than a fifth off the usual white (at most 0.23 of the
  capital height) and shares the correction over the line, whose width stays. Race clocks and the results table's times sit in slots as wide as the font's widest digit (10 and 12 texels) and keep them, separators get 0.6 of one,
  the last digit stays in place.
- **Nothing is held back.** Letters go into the batch as before; when the line ends, or the batch is drawn, their vertices already in
  the batch are rewritten (`SettleText`). Drawing order, batches and state do not change.
- **The change happens between frames.** A font whose texture is complete is drawn with even letters from the next frame on
  (`texup::FromNextFrame`, also for the sharp fonts and icons): it used to change inside the first letter, between its two triangles,
  and that letter was torn for one frame.
- **Fallback.** Anything missing (font, table, a letter that does not fit, a quad that is not a whole letter, too few output
  pixels a texel, `glyphs::LineShows`: 1.6, less for the fonts with a thick outline, 0.8 for the wide italic; one answer a line) leaves the text as before; in a
  menu the log says why (`old letters:`, once a row). Below 1.9 pixels a texel the outline is up to half a pixel wider, so neighbours' outlines meet. The TM sign keeps its atlas picture. `HP2_GLYPH_SHAPES=0` turns the
  change off, `HP2_GLYPH_SPACING=0` only the places; `HP2_FONT_SHARP=0` and `text_sharp=0` (PlayStation 2 Native Edition) include it.
- **Nothing copyrighted is stored here.** The repository holds numbers only (scales, slants, widths). The fitted italic is kept in the
  player's data folder (`cache\letters.bin`), bound to the atlas by checksum. The launcher makes it as the end of Prepare
  (`hp2-texup --letters`, the same code and the same bytes); without it the game's first start does.

## Cost (measured 2026-12-28, fixed route at 1080p output, five runs with the letters and four with HP2_GLYPH_SHAPES=0)
- Everything is prepared once a run on two lowest-priority threads: 0.17 to 0.23 s an atlas. The italic's fit takes about 15 s, once
  ever, then it is read back (0.1 s). Uploads: one band of 512 KB a refresh.
- A line is worked out once and then looked up by its content. A primitive that is not text pays one comparison.
- The same recorded race: GS set-up 10.83 ms with, 10.85 without; GPU frame the same within 0.2 ms.
- Menus: worst frame 17.1 ms with, 17.0 without. Races with: none over 33 ms in five runs, worst 19.2 ms; without: three over 33 ms in
  one run of four (worst 78.6 ms). Police chases with: one frame of 50.6 ms in one run of five; without: none over 33 ms in four.
  That frame's cause is not known: its log shows the game asleep and waiting for the GS, and a 4.7 ms wait for the graphics lock.
- Video memory: 22 MB for the five distance textures the route shows (8 bits a sample).

If it ever costs too much, these leave the picture as it is: build only during menus and loading; smaller bands; a hardware bilinear
sampler instead of four loads; the finished textures kept on disk; tiles without unused rows.
