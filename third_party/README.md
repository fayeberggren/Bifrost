# Embedded dependencies

Bifröst compiles these libraries into its executable. FreeType is downloaded during configuration from a pinned, checksum-verified archive. The other sources are stored in this directory and are unchanged apart from normalized line endings and trailing blank lines.

| Library | Pinned version | License | Purpose |
| --- | --- | --- | --- |
| [FreeType](https://gitlab.freedesktop.org/freetype/freetype) | `VER-2-14-3` (`0a0221a1347e2f1e07c395263540026e9a0aa7c7`) | FreeType License | Font loading and glyph rendering |
| [stb](https://github.com/nothings/stb) | `2c980bb59875b0d32144a71867fbdebb2f77cd20` | MIT or public domain | PNG decoding through `stb_image.h` |
| [NanoSVG](https://github.com/memononen/nanosvg) | `239e102ec2c691f2902e20ace2ed36ee4a35cfe6` | zlib | SVG parsing and rasterization |

The installation places the applicable license texts under `share/doc/bifrost/licenses`.
