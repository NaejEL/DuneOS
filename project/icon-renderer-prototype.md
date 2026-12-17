# Icon renderer prototype (ICONS-03)

A host-judged prototype of the renderer ICONS-02 will run on the device: a path-only
SVG parser (`tools/iconproto/icon_svg.c`) feeding a trimmed nanosvg rasterizer
(`third_party/nanosvg`, single precision, fill only), drawing style B (dark tile, 2 px
border in the category colour, Material glyph) into RGB565. The harness compiles the
very same C files with the host compiler, so the PNGs are the pixels the panel gets.

Spec: [`specs/SPEC-icons-03-svg-render-prototype.md`](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-icons-03-svg-render-prototype.md).
Nothing here touches the launcher, the carousel, dbt or the SD layout.

## Measured size

`xtensa-esp32s3-elf-gcc -std=c17 -Os -mlongcalls -ffunction-sections -fdata-sections`
(esp-15.2.0_20251204), 2026-12-14:

| object | text | data | bss |
| --- | --- | --- | --- |
| `icon_svg.o` (parser) | 9831 | 0 | 0 |
| `icon_render.o` (tile + glyph placement) | 1416 | 0 | 0 |
| `icon_raster.o` (nanosvg rasterizer) | 2766 | 0 | 0 |
| total | 14013 | 0 | 0 |

The `.text` of the three objects is a little under 14 KB.

The parser refuses (`ICON_E_PATH`) any point more than one viewBox size outside the
viewBox, and a repeated attribute on one element (`ICON_E_ATTR`).

## External symbols

Undefined symbols of the three objects once the symbols they define between them are
removed (`build.py size` prints the full per-object list):

`memcpy memset strchr strlen`

No libm, no `strtoll`, no `pow`, no libgcc helper. `double` is absent:
`-Wdouble-promotion` is on, and `nm` shows none of `__muldf3`, `__adddf3`, `__divdf3`,
`__subdf3`, `__extendsfdf2`, `__truncdfsf2`. Float division and square root are
`icon_math.h` routines, not `__divsf3` / `sqrtf`.

Export status: all four are already exported by `kernel/duneos_kernel/src/symbols.c`
(`SYM("memcpy", ...)` line 283, `memset` 285, `strlen` 287, `strchr` 296), so a `.dap`
built from these sources loads with no new export and no ABI bump. This prototype adds
none.

## RAM peak of one 64 px render

Measured by the harness (`size 64`): arena high-water 6808 B (parse result, edge
buffer, scanline, active-edge pool) plus the 64x64x2 = 8192 B output buffer gives
**15000 B**. 40 px and 32 px renders peak at 6784 B and 6776 B of arena. Peak edge
count 100, peak active edges 12 (pool of 32).

## Running it

All through `tools/iconproto/build.py`, from the repository root:

```text
python3 tools/iconproto/build.py png <output-dir>   # the PNG set; refuses a directory inside the tree
python3 tools/iconproto/build.py test               # parser and pixel suites
python3 tools/iconproto/build.py size               # xtensa object size and undefined symbols
```

`<output-dir>` must be outside the repository (or under the git-ignored `.harness/`):
the PNGs are never committed. It receives:

- `icons/<theme>/<category>_<64|40|32>.png`, plus `_x4` nearest-neighbour copies, for the 8
  categories (games, nfc, radio, system, tools, utilities, wifi, files) under two themes:
  `dark` (the current `ui_theme_default()`) and `sand` (a landing-site palette);
- `sheet_<theme>[_x4].png`, all icons on one sheet;
- `carousel_<tembed|cardputer>_<theme>[_x4].png`, a full 320x170 and a 240x135 carousel.

The two suites also build under `make -C tests/host test` as `test_icon_svg` and
`test_icon_render`.

Glyph paths: Material Design Icons, Apache-2.0, see `tools/iconproto/NOTICE`.
