Status: DELIVERED
Blocking questions: none
Files scope: apps/user/splash/splash.c, apps/user/splash/duneos.yaml, tests/host/test_splash_geom.c, tests/host/*.c, tests/host/Makefile, tests/host/.gitignore
Depends on: none
Priority: 3

# SPEC — SPLASH-01: procedural boot splash redrawn to evoke the new duneos-mark

## Context

DuneOS ships a finalised brand logo, the **duneos-mark**: a bold letter **D** whose bowl encloses a
**rising sun** over stylised **dune waves** threaded with **PCB traces**, in a warm orange vertical
gradient (lighter top `#FBA847` → deeper `#E85C26`, body gradient in the SVG runs to `#D4471A`) with a
lighter cream/yellow sun (`#FFE9A6` → `#FBC255`). Masters: `brand/duneos-mark.svg`,
`brand/duneos-mark-pcb.svg`. Deployed as PNG at `docs/assets/logo.png` and per board at
`boards/<board>/etc/splash/logo.png`.

The boot splash app `apps/user/splash/splash.c` blits an image when `/etc/splash/config.yaml` names a
loadable `.dr` logo (`have_logo` path, lines 145-155) and otherwise calls `draw_procedural(ctx, w, h)`
(lines 103-124, 157). The procedural fallback currently draws generic "desert sand + three dune
silhouettes + DuneOS wordmark" in a brown→tan gradient (`fill_gradient(..., 60,40,20, 220,150,65)`);
it does **not** resemble the new mark. This spec redraws `draw_procedural` so a no-image boot still
reads as the brand.

Verified facts that bound the work:

- Splash opens in `GFX_MODE_STREAM` (`splash.c:128`): no back-buffer, `gfx_pixel` is one SPI
  transaction per pixel (slow); row composition + `gfx_blit`, or `gfx_rect`, are the cheap
  primitives. `fill_gradient` already demonstrates the row-blit pattern with a `uint16_t row[320]`
  stack buffer.
- **Real primitive set** (`sdk/display/include/duneos/gfx.h`): `gfx_fill`, `gfx_pixel`, `gfx_rect`,
  `gfx_text`, `gfx_blit`, `gfx_get_info`, plus `GFX_RGB`/colour macros and `gfx_canvas_*`.
  **`gfx_line` does not exist. `gfx_hline`/`gfx_vline` do not exist either** — they appear only in a
  stale comment at `gfx.h:77`; do not call them. `GFX_MAX_ROW_PX` is 320 — size any per-row buffer
  with that, not with one board's width (documented crash at `gfx.h:50-53`).
- Panels in scope: CardPuter 240×135 (no PSRAM), T-Embed 320×170 (PSRAM). The procedural path must
  centre and scale on both from `gfx_get_info` dimensions.
- The procedural path runs only when the configured logo is absent or fails to load. Both boards
  currently ship a `logo.dr` via `logo.png` + `dbt system flash`, so on a normal flashed board the
  image path wins. The procedural path is the fallback for boards/images that lack the asset; it must
  be exercised deliberately for the visual check (see Q3/AC6).
- Budget: `apps/user/splash/duneos.yaml` declares `heap_size: 16384`, STREAM mode,
  `permissions: 549` (GPIO|SPI|FS_READ|FB), `capabilities: [display]`. This spec must not raise the
  heap budget or add permissions/capabilities.
- A host-testable geometry model has precedent (`tools/dbt/tests/test_launcher_category_icons.py` is
  Python; `draw_procedural` is C — a host geometry test here would be a C host-gcc test of a pure
  geometry helper, see Q3).

## Scope

- Rewrite `draw_procedural` in `apps/user/splash/splash.c` so it renders a recognisable, lightweight
  evocation of the duneos-mark — the **D silhouette + rising sun + dune waves** in the **orange
  gradient palette** — using libgfx primitives only, centred and scaled from the `w`/`h` passed in, on
  both panels, within the existing STREAM-mode memory/time budget.
- Any minimal helper the redraw needs (e.g. a pure function computing the mark's bounding box / anchor
  origin / scale from panel dimensions) may be added in the same file or a small companion unit,
  provided it adds no new dependency and stays within the splash app.
- `fill_gradient` may be reused or adjusted for the orange palette; the title `gfx_text` wordmark may
  be kept, restyled, or dropped as the redraw requires.

## Acceptance criteria

- [ ] AC1 — `draw_procedural` draws the three mark elements (a D-shaped silhouette, a sun disc inside
  its bowl, and dune waves) in the orange brand palette, using only primitives declared in
  `sdk/display/include/duneos/gfx.h`. Verification: `grep` of the function body shows no call to
  `gfx_line`, `gfx_hline`, or `gfx_vline`; every draw call resolves to a declared symbol (confirmed by
  the clean build in AC3).
- [ ] AC2 — The gradient/palette evokes the mark's warm orange body (top ≈`#FBA847`, bottom
  ≈`#E85C26`) with a lighter cream/yellow sun (≈`#FFE9A6`→`#FBC255`); the old brown desert constants
  (`60,40,20`→`220,150,65` and dune `50,30,15`) are gone. Verification: `grep` confirms the new RGB
  literals are present and the listed old ones absent.
- [ ] AC3 — Clean build, no new warning: `idf.py build` and `python tools/dbt.py buildall` both
  succeed; `apps/user/splash` builds to a `.dap` with `heap_size` unchanged at 16384 and
  `permissions`/`capabilities` unchanged. Verification: build logs clean; `git diff
  apps/user/splash/duneos.yaml` shows no change to those keys.
- [ ] AC4 — Per-row stack buffers inside `draw_procedural` and any helper are sized with
  `GFX_MAX_ROW_PX` (320), never a single board's width. Verification: code inspection / `grep`; no
  `[240]`-sized row buffer introduced.
- [ ] AC5 — `dbt qemu` boot smoke: the splash app loads and runs to `duneos_exit(0)` without
  crash/abort in the QEMU boot path. Verification: `python tools/dbt.py test --qemu` (or `dbt qemu`)
  completes the boot sequence with splash present and no panic in klog.
- [ ] AC6 — **LEG-37 two-board visual check** (this change alters what renders at boot, so it runs on
  both physical panels before merge): with the image path disabled so the procedural fallback runs,
  CardPuter (240×135) and T-Embed (320×170) each display the mark **centred**, in the **orange
  palette**, with **no clipping** off any edge and the sun inside the D bowl on both aspect ratios.
  Verification: a photo/description per board on the PR; recorded as a board-run waiver per the
  merge-on-green policy only if hardware is unavailable at merge time.

## Out of scope

- The image/logo path (`have_logo` branch, `duneos_image_*`) — do not change how an image splash is
  chosen, loaded or blitted.
- Brand master SVGs/PNGs and the `.dr` conversion pipeline (`dbt system flash`, `tools/dbt/img.py`).
- `sdk/display/gfx.c`/`gfx.h` and any new primitive (no `gfx_line` implementation, no API addition).
- `boards/<board>/etc/splash/config.yaml`, `init.yaml`, bspgen-generated files.
- Kernel, HAL, ABI: userspace app drawing change only — no `DUNEOS_ABI_VERSION` bump.

## Risks

- STREAM-mode cost: too many `gfx_pixel` calls (D outline / PCB traces pixel-by-pixel) = one SPI
  transaction per pixel and a visibly slow splash. Favour `gfx_rect`/row-blit; the two-board check
  (AC6) is where a slow draw surfaces.
- Aspect-ratio clipping: 240×135 (1.78:1) vs 320×170 (1.88:1); geometry must derive from `w`/`h`.
- Palette on RGB565: brand hex quantises; the orange gradient and cream sun must stay distinguishable
  after `GFX_RGB` packing (banding acceptable, muddy/greyed output not).
- LEG-37 class: boot-time rendering can't be validated by host/QEMU alone (QEMU bounded to
  loader/VFS/boot, ADR 039) — AC6 is mandatory before claiming done.

## Open questions (non-blocking, defaults apply)

- Q1 — Fidelity vs cost: full PCB-trace detail, or a clean D + sun + dune-waves silhouette?
  Default: clean D-silhouette + sun disc + dune waves, **no PCB traces** (STREAM mode makes fine line
  detail expensive and PCB traces read poorly at 240×135; the three primary shapes carry recognition
  at low cost).
- Q2 — Gradient / fixed colour count: smooth per-row gradient like `fill_gradient`, or a small fixed
  set of flat bands?
  Default: reuse the per-row vertical gradient (`fill_gradient` pattern) for the D body top→bottom and
  a single lighter flat colour for the sun.
- Q3 — Host geometry unit test, or two-board visual check only?
  Default: factor the centring/scaling math into a pure helper and add a **host gcc test** asserting
  the mark's bounding box stays fully inside and centred for both 240×135 and 320×170; AC6 remains the
  authority on appearance. If factoring proves disproportionate for a ~20-line draw, drop to AC6-only
  and note it on the PR.
