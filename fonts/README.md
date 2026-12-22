# Fonts

- `PxPlus_IBM_XGA-AI_12x20.ttf` is from **The Ultimate Oldschool PC Font Pack** by VileR
  (https://int10h.org/oldschool-pc-fonts/), licensed under CC BY-SA 4.0 (see `LICENSE.TXT`).
- `terminus/*.bdf` are from **Terminus Font** 4.49.1 by Dimitar Toshkov Zhekov
  (https://terminus-font.sourceforge.net), licensed under the SIL Open Font License 1.1
  (see `terminus/OFL.TXT`).

cedit embeds them as bitmaps in `src/font_data.c`, generated with `make fonts`
(`tools/fontbake.c`).
