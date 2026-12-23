# Fonts

GFX font headers used by the retro screen, copied from
[Adafruit-GFX-Library](https://github.com/adafruit/Adafruit-GFX-Library) `src/Fonts`.
They are generated from GNU FreeFont (GPL with the font embedding exception, which allows
embedding the fonts in firmware). The `#include <Adafruit_GFX.h>` line was replaced with
`Arduino_GFX_Library.h`, which defines the same `GFXfont` / `GFXglyph` types.

## Montserrat (music screen)
`Montserrat_*.h` are generated from [Montserrat](https://github.com/JulietaUla/Montserrat)
(SIL Open Font License 1.1, see `Montserrat_OFL.txt`, which allows embedding in firmware) with
`tools/gfxfont.py`. The names give the weight and pixel size, for example `Montserrat_Bold_36`.
To make another size: `python3 tools/gfxfont.py Montserrat-Bold.ttf 40 Montserrat_Bold_40 firmware/src/fonts/Montserrat_Bold_40.h`
(needs Pillow). Glyphs are ASCII only and drawn without anti-aliasing.
