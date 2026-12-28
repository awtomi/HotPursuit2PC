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
- **Drawing.** `glyph_shape.cpp` turns the outlines into one signed distance texture an atlas (8 samples a texel, 9D21 4). The shader
  (`GlyphShape`) takes the fill's edge at distance 0 and the outline's at the atlas's own median width, one output pixel wide each.
- **Places.** `glyph_space.h` reads the pen back from a line's quads and the font's table in the game's memory (found by its name hash,
  copied, checked; its kerning, keyed by the letter before, is what the game steps by), puts the letters on exact places, corrects pairs more than a fifth off the usual white (at most 0.23 of the
  capital height) and shares the correction over the line, whose width stays. Race clocks keep ten-texel slots, separators get six,
  the last digit stays in place.
- **Nothing is held back.** Letters go into the batch as before; when the line ends, or the batch is drawn, their vertices already in
  the batch are rewritten (`SettleText`). Drawing order, batches and state do not change.
- **Fallback.** Anything missing (font, table, a letter that does not fit, a quad that is not a whole letter, below about 1.6 output
  pixels a texel, that is 1x and 2x) leaves the text as before. The TM sign keeps its atlas picture. `HP2_GLYPH_SHAPES=0` turns the
  change off, `HP2_GLYPH_SPACING=0` only the places; `HP2_FONT_SHARP=0` and `text_sharp=0` (PlayStation 2 Native Edition) include it.
- **Nothing copyrighted is stored here.** The repository holds numbers only (scales, slants, widths). The fitted italic is kept in the
  player's data folder (`cache\letters.bin`), bound to the atlas by checksum. The launcher makes it as the end of Prepare
  (`hp2-texup --letters`, the same code and the same bytes); without it the game's first start does.

## Cost by design (not yet measured)
- Everything is prepared once a run on two lowest-priority threads. The italic's fit is minutes long, once ever, then read back.
- Uploads: one band of 512 KB a refresh.
- A frame: a line is worked out once and then looked up by its content. A primitive that is not text pays one comparison.
- The shader reads 4 bytes a pixel instead of the cut's 16 texels plus the sample it replaced.
- Memory: the distance textures, estimated 25 to 50 MB in all if every font is seen.

If it still costs too much, these leave the picture as it is: build only during menus and loading; smaller bands; a hardware bilinear
sampler instead of four loads; the finished textures kept on disk; tiles without unused rows.

## Open
Not built or run when written. The C++ fit of the italic is a port of the prototype behind the approved sheets and must be compared
with them.
