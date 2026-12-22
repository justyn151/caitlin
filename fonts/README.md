# Fonts

`PxPlus_IBM_VGA_8x16.ttf`, `PxPlus_IBM_EGA_8x14.ttf`, `PxPlus_IBM_XGA-AI_12x20.ttf` and
`Px437_IBM_XGA-AI_12x23.ttf` are from **The Ultimate Oldschool PC Font Pack** by VileR
(https://int10h.org/oldschool-pc-fonts/), licensed under CC BY-SA 4.0 (see `LICENSE.TXT`).

cedit embeds them as bitmaps in `src/font_data.c`, generated with `make fonts`
(`tools/fontbake.c`). The 12x23 font only has the 256 code page 437 characters; the
others come from the 12x20 font, which has the same design.
