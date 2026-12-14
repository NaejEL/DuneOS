Status: DELIVERED
Blocking questions: none
Files scope: tools/iconproto/**, third_party/nanosvg/**, tests/host/Makefile, tests/host/.gitignore, mkdocs.yml, NOTICE, docs/dev/**, ROADMAP.md, CHANGELOG.md
Depends on: none
Priority: 1

# SPEC — ICONS-03: prototype of the on-device SVG icon renderer, judged on host

## Context

The launcher icons are ugly on the T-Embed (320x170) and the CardPuter (240x135). Two things degrade them:
- dbt downsamples 64 px sources to 48 px with LANCZOS (`tools/dbt/builder.py:72`, `img.py:65`);
- the carousel then rescales them with nearest-neighbour (`sdk/ui/ui_carousel.c` `blit_scaled`).

On 2026-12-14 the owner decided on the following, for ICONS-02:
- each app carries a **restricted SVG** in its manifest;
- the icons are **rendered once per displayed size and per theme** and cached on the SD card;
- the launcher then only blits ready-made `.dr` files.

The visual style chosen is "B": dark tile, a 2 px border in the category colour, and a Material Design glyph in the same colour.

Sizes measured on 2026-12-14 with `xtensa-esp32s3-elf-gcc -Os`:
- nanosvg complete (XML/CSS parser + rasterizer) is 33 KB of its own code, plus `sinf`/`cosf`/`tanf`/`acosf`/`atan2f`/`sqrtf`/`fmodf`/`pow`/`strtoll` (not exported by the kernel) and soft-float double. That is rejected.
- `nanosvgrast` alone is 11 KB.

Material icons are a single `<path d="…">` on a 24 px grid. So a minimal parser of the path `d` attribute feeding the nanosvg rasterizer is the candidate.

The owner has been shown several Python simulations that did not match what the device would draw. **This prototype must use the exact C code the device will run**, so the owner judges real pixels before ICONS-02 is written.

## Tooling note for the builder (headless run)

Create and edit files with the Write and Edit tools only. The headless allow list denies shell heredocs (`cat > f <<EOF`), `mkdir`, `find` and compound shell commands. Write creates missing directories. Search with Glob/Grep. Build and test only through `python3 tools/dbt.py …` and `make -C tests/host …` (add a `make -C tools/iconproto` target if needed). Never run `git restore`, `git checkout --`, `git reset` or `git rm`.

## Scope

1. **Vendor nanosvg's rasterizer** under `third_party/nanosvg/`: `nanosvgrast.h` plus the `NSVGimage`/`NSVGshape`/`NSVGpath` structs it needs. Licence zlib; keep the licence file and record the upstream commit.
   - Single precision only: no `double`, no `pow`/`atan2f`/`acosf`. Patch where needed and list every patch in a README.
   - Drop the stroke rasterizer if it is not needed for filled glyphs.
2. **A path-only parser**, `icon_svg.c` / `icon_svg.h` (pure C17, no heap beyond one bounded arena passed in by the caller):
   - It accepts a document of at most **2 KB**, made of a `viewBox`, at most **8** `<path>` (`d` + optional `fill` role) and `<circle>` / `<rect>` elements.
   - It handles the M m L l H h V v C c S s Q q T t A a Z z commands, with arcs converted to cubics in float.
   - Fills are **theme roles** (`fg`, `accent`, `tile`, `border`, `cat`), never RGB.
   - Anything else is refused with an error code naming the offending element.
3. **Renderer API.** `icon_render(svg, size_px, const icon_palette_t *pal, uint16_t *rgb565_out)` draws, at exactly `size_px`:
   - the B tile (background, rounded tile, 2 px border on whole pixels);
   - the glyph, placed on a whole multiple of its 24-unit grid where the size allows it (48 in a 64 tile, 24 in a 40 or 32 tile), anti-aliased against the tile colour.

   The output is RGB565, as on the panel.
4. **Host harness** `tools/iconproto/`. It compiles the renderer with the host compiler and writes PNGs:
   - (a) the 8 category icons (games, nfc, radio, system, tools, utilities, wifi, files — Material `gamepad-variant`, `nfc`, `radio-tower`, `chip`, `wrench`, `tune`, `wifi`, `folder`, Apache-2.0, recorded in a NOTICE) at 64/40/32, under 2 themes (the current dark theme and one landing-site palette);
   - (b) a full 320x170 T-Embed carousel and a 240x135 CardPuter carousel, at 1:1 and ×4 nearest-neighbour.

   The PNGs are written to an output directory given on the command line, never committed.
5. **Size measurement.** `xtensa-esp32s3-elf-gcc -Os -mlongcalls` object size of parser + rasterizer, and the list of external symbols. Each must be either already exported by `symbols.c` or listed as needing an export.
6. **Doc:** a short `docs/dev/icon-renderer-prototype.md` with the measured size, the external symbols, the RAM peak of one 64 px render, and how to run the harness.

## Acceptance criteria

1. The harness builds and runs on Linux with the host gcc and writes the PNGs of Scope 4.
2. Host tests of the parser:
   - every Material path used above parses;
   - each command letter has a case;
   - an over-size document, a 9th path, an unknown element and an RGB fill are each refused with their error code.
3. Pixel tests on known shapes (a square path, a circle) check that:
   - straight edges on whole pixels produce no intermediate colour;
   - the border is exactly 2 px of the border role colour.
4. The xtensa object size is reported in the doc, along with the full undefined-symbol list. There is no `double` arithmetic (`nm` shows no `__muldf3`/`__adddf3`/`__divdf3`).
5. The RAM peak of one 64 px render is measured (arena high-water mark plus the output buffer) and reported.
6. `python3 tools/dbt.py test` and `make -C tests/host test` stay green.

## Out of scope

Any change to the launcher, the carousel, dbt's icon pipeline, manifests or the SD layout. That is ICONS-02, written only after the owner validates the PNGs of this prototype.

## Open questions

- Q1 — Use nanosvg's rasterizer or write a scanline rasterizer from scratch.
  Default: nanosvg's rasterizer (11 KB, proven), trimmed.
  Answer: nanosvg's rasterizer (11 KB, proven), trimmed. (default applied automatically)

Delivered when: merged on green CI; the owner has the PNG set to judge.
