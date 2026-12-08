# Screen placement of the 2D drawing

How the 640x480 virtual screen maps onto the window, what the horizontal and vertical placement codes mean, and how the HUD
text calls use them. VAs are in the patch 1.3 MP executable unless noted; the SP executable has the same code (the placement
pair is 0x440e60 there, the call sites differ). Implemented in `src/ui/scrplace.h`, tests in `tests/test_scrplace.cpp`.

## The registered window

The client registers the window once per video start (0x40fa5d and 0x4022db, both call 0x44bb70) with the window size in pixels, a
safe-area fraction of 1.0 in x and y and a safe-area offset of 0, and once more at 0x4ce881 with another size (the drawing that uses it was not read; the HUD text is drawn with the window
registration). 0x44bb70 turns that into a small table of scales and edges:

- the scene pixel aspect P is the renderer's video setting read at run time (1 for square pixels; iw2view always has 1);
- the 4:3 scale sx = H / (480 * P) (H the window height in pixels); sy = H / 480;
- the fullscreen scales fsx = W / 640 and fsy = H / 480;
- the 4:3 box is 640 * sx pixels wide, its left edge is (W - 640 * sx) / 2 (negative on a 5:4 window);
- the viewable rectangle is the whole window: min (0, 0), max (W, H); with the safe-area fraction 1.0 there is no inset;
- two helper scales: 1 / sx and 1 / sy (used by code 6).

The numbers 1920 x 1080 give sx = sy = 2.25, fsx = 3, a 4:3 box starting at x 240; 1280 x 1024 gives sx = 2.1333 and a box that starts
at x -42.67 (wider than the window).

## The placement codes (0x44be80)

Every placed rectangle (x, y, w, h) in virtual units goes through one routine with a horizontal code and a vertical code
(the cgame loads them into two registers before the call). The result is in window pixels; w and h are scaled with the same
factor as the position, which is how a text scale becomes a pixel scale.

| code | horizontal | x | w | vertical | y | h |
|---|---|---|---|---|---|---|
| 0 | SUBLEFT | x * sx + 4:3 box left | * sx | SUBTOP | y * sy | * sy |
| 1 | LEFT | x * sx + viewable min x (0) | * sx | TOP | y * sy + viewable min y (0) | * sy |
| 2 | CENTER | x * sx + W / 2 | * sx | MIDDLE | y * sy + H / 2 | * sy |
| 3 | RIGHT | x * sx + viewable max x (W) | * sx | BOTTOM | y * sy + viewable max y (H) | * sy |
| 4 | FULLSCREEN | x * fsx | * fsx | FULLSCREEN | y * fsy | * fsy |
| 5 | NOSCALE | x | w | NOSCALE | y | h |
| 6 | TO640 | x / sx | / sx | TO480 | y / sy | / sy |
| 7 | CENTER_SAFEAREA | x * sx + (min x + max x) / 2 | * sx | CENTER_SAFEAREA | y * sy + (min y + max y) / 2 | * sy |

A horizontal code above 7 acts as 0 and a vertical code above 7 as 0. Consequences that matter on a wide window:

- LEFT and RIGHT are the edges of the **window**, not of the 4:3 box; only SUBLEFT is the box edge. Element names with the
  same numbers: a HUD element's `horzalign` is one of `subleft`, `left`, `center`, `right`, `fullscreen`, `noscale`, `alignto640`,
  `center_safearea` (codes 0..7 in that order, name table at 0x5dcab0 area), `vertalign` one of `subtop`, `top`, `middle`,
  `bottom`, `fullscreen`, `noscale`, `alignto480`, `center_safearea`. The HUD element draw (0x4dd8ed) reads the packed alignment
  of the element (horizontal in bits 3..5, vertical in bits 0..2) and calls the same routine, so `left` is the window edge and
  `subleft` the 4:3 box edge. The earlier reading of this port (left = box edge) was a guess.
- SUBTOP and TOP are the same row (no vertical safe-area inset), MIDDLE and BOTTOM follow the window height, which is also what the
  4:3 box does, since sy is the same for both.
- CENTER_SAFEAREA (the scripts' `center_safearea`) is the window centre, there is no safe-area inset on the registered window.
- A 4:3 window (640x480, 1024x768): every code except FULLSCREEN and NOSCALE agrees with SUBLEFT.

## Text calls (0x5322c0)

The cgame draws HUD text through one wrapper with the horizontal code in one register and the vertical code in another:
1. the scale handed in is made into a normalised scale by the renderer's query 0x68a310 (see below);
2. the position and the (scale, scale) pair go through the placement routine above, so the glyph scale on screen is
   scale * 48 / pixel height * sx (and * sy vertically);
3. the placed x and y are rounded to whole pixels: the value plus 2^-30, to the nearest integer (a tie goes up);
4. the renderer's text call (0x68a31c) gets the text, the character limit, the font, the whole-pixel origin, the two scales, the
   colour and the style (3 shadowed, 6 outlined as in the menus).

The origin is the **baseline** of the first row; the renderer's text query for the width (0x68a314: text, character limit, font)
returns the advance of the glyphs in font pixels, colour codes (`^` and a digit) not counted.

## The renderer's text queries

The renderer hands the exe a table of calls; the ones the HUD text uses (VAs of the renderer's function table in the exe):

- 0x68a310 (font, scale): the normalised scale = scale * 48 / font pixel height (the constant 48 is the renderer's);
- 0x68a314 (text, character limit, font): the text width in font pixels;
- 0x68a318 (font): the font's pixel height (the height field of the font asset);
- 0x68a31c: the text draw.

So the height the HUD code works with for a text is `ftol(pixel height * normalised scale)`: the C float to int truncation
(0x57f114), which is scale * 48 cut to a whole number (0.41 gives 19, not 19.68). `ui::textHeightPx` is that rule; the MP
scoreboard's header baselines use it (docs/spec/mp-scoreboard.md).

Font choice by scale (the same code in every text caller): the scale times sy is compared with three dvars, `ui_smallFont`
(default 0.25), `ui_bigFont` (0.4) and `ui_extraBigFont` (0.55): at most the first the small font, below the second the normal
font, below the third the big font, otherwise the extra big font.

## HUD text call sites

| text | VA | horizontal | vertical | position and scale |
|---|---|---|---|---|
| MP game messages (window draw 0x406a20 from 0x4cad60) | 0x4cadec | 1 LEFT | 3 BOTTOM | x 6, y from the compass rect (docs/spec/mp-hud.md), character height 12 |
| SP game messages (window draw from 0x4bf1c0) | | 1 LEFT | 1 TOP | x 6, y 100, character height 12 |
| subtitles (SP, 0x4bf2e0 -> 0x406c60 -> window draw 0x4068e0) | | 1 LEFT | 1 TOP | x cg_subtitlePosX, y cg_subtitlePosY (the window's edge, not the 4:3 box) |
| bold messages (0x4bf210) | | 7 | 1 TOP | x 0, y 180, character height 12 |
| MP centre print (0x4c8360) | 0x4c856d | 7 CENTER_SAFEAREA | 3 BOTTOM | x = -0.5 * row width, y = cg_centerPrintY - rows * row height, scale 9 / 32, row height 1.2 * text height |
| crosshair names (0x4c97c0) | 0x4c99e0 | 0 SUBLEFT | 0 SUBTOP | x cg_drawCrosshairNamesPosX, y cg_drawCrosshairNamesPosY + 16, scale 1/3 |
| CGAME_FOLLOWING and the followed name (0x4cba90) | 0x4cbbbd, 0x4cbc23 | 7 | 1 TOP | x = -0.5 * row width, y 40 and 65, scale 1/3, white |
| scoreboard header and footer (0x4d8fa0, 0x4d90b0, 0x4d9360) | 0x4d9097 | 0 SUBLEFT | 0 SUBTOP | the 4:3 box, see docs/spec/mp-scoreboard.md |

The row width of the centred rows is `ftol(advance * normalised scale)` (truncated), the x is minus half of it, so the row is
centred on the window by the code 7 origin. The centre print's y is a negative offset from the bottom of the window, so the text
sits low on the screen (60 virtual units plus the row height above the bottom for one row at the default, about 16 percent of the height), not at the screen
centre; each following row is one row height lower. A new line feed starts a row, a row has at most 75 characters.

The followed-client texts are not drawn while the killcam shows (the flag at 0x151ad94, set while the snapshot is an archived one,
docs/spec/mp-hud.md "How the client knows it is in a killcam", the same flag that keeps the kill feed and the kill centre print from growing during the killcam).

## The text of a kill-feed line (0x405530)

The line is built in the game-message window's character buffer as: the attacker's text (when there is one), a single space, the icon
as three 16-bit cells (width in 1/32 line heights with the flip flag, height in 1/32 line heights, the material index), a single
space, the victim's text. The two gaps are exactly one space glyph of the row's font, drawn in the default colour (`^7`).

## Not settled here

- The scene pixel aspect P at run time (its source is the renderer's video setting; iw2view is square-pixel, so 1).
- The window registration at 0x4ce881 (another size) and which drawing uses it.
- TODO(spec): the codes of the other HUD text callers (chat 0x4c7760, the mini console 0x4bfa70, the objective
  texts, the weapon and offhand texts); only the ones in the table above were read. The port still places the callers it has not
  checked in the 4:3 box (identical to the real placement on a 4:3 window; on a wide window a caller with code 1 or 3 would sit at the
  window edge).
