Status: PROPOSED
Blocking questions: Q1
Files scope: sdk/ui/**, sdk/app/**, sdk/display/**, apps/user/launcher/**, apps/system/iconcache/**, apps/**/duneos.yaml, apps/**/icon.svg, assets/icons/**, third_party/nanosvg/**, tools/dbt/**, tools/iconproto/**, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/include/duneos/abi.h, tests/host/**, profiles/**, docs/**, ROADMAP.md, CHANGELOG.md, CLAUDE.md
Depends on: SPEC-icons-03-svg-render-prototype
Priority: 1

# SPEC — ICONS-02: SVG icons rendered once per size and theme, cached on the SD card

## Context

The owner made these decisions on 2026-12-14.
- **Normal mode: quality images on the SD card.**
  - Each icon exists at every size the launcher displays and for every theme, as `/sd/share/icons/<theme>/<size>/<name>.dr`.
  - The launcher blits them 1:1, with no scaling and no computation.
- **Source of an icon:** a restricted SVG carried in the app's manifest (`icon_svg`).
  - It is a path-only subset, at most 2 KB and at most 8 shapes.
  - Fills are theme roles, never RGB, so icons follow the system theme (ROADMAP "System-wide theme").
- **Who renders:**
  - dbt renders the cache at build time for the boards and themes it knows, on the host, with the same C code as the device;
  - on the device, a separate one-shot bin `iconcache` renders what is missing (an app added later, a new theme), then exits and frees its RAM.
  - The launcher never contains the renderer.
- **Style "B":** dark tile, 2 px border in the category colour, Material glyph in the same colour. Category colours belong to the theme.
- **Fallback when no image exists and none can be rendered:** the generic `application` icon. The launcher does not draw icons procedurally.
- **Fixed carousel sizes per board,** for example 64/40/32 on the T-Embed, so every displayed size has a prerendered image. dbt derives them from the panel size and records them in the board facts.

ICONS-03 is the host prototype of the renderer. **This spec stays BLOCKED until the owner validates its PNGs (Q1).**

## Tooling note for the builder (headless run)

Create and edit files with the Write and Edit tools only. The headless allow list denies shell heredocs (`cat > f <<EOF`), `mkdir`, `find` and compound shell commands. Write creates missing directories. Search with Glob/Grep. Build and test only through `python3 tools/dbt.py …` and `make -C tests/host …`. Never run `git restore`, `git checkout --`, `git reset` or `git rm`.

## Scope

1. **Manifest `icon_svg`** (or an `icon.svg` file next to `duneos.yaml`, embedded into the manifest by dbt):
   - dbt validates it with the ICONS-03 parser and refuses an over-size or out-of-subset icon with the error code naming the element;
   - document the field (ADR 023 addendum, `docs/dev/sdk/app-manifest.md`).
2. **Category icons** are owned by the launcher: SVG sources in `apps/user/launcher/`. The `application` fallback icon is OS-owned, in `assets/icons/application.svg`.
3. **dbt renders the cache** for every theme × displayed size of the target board. `system deploy` and `dbt release` both write it:
   - into `share/icons/<theme>/<size>/` of the SD tree;
   - staged first, then copied — RELEASE-04 owns the staging.
4. **`apps/system/iconcache`** (bin):
   - It scans `/bin`, `/sd/bin` and `/sd/apps`, and renders every missing `<theme>/<size>/<name>.dr` from the manifests.
   - It writes atomically: a temp file, then rename.
   - It runs one icon at a time, with a bounded arena.
   - The launcher starts it in the background when it detects a miss, and shows the generic icon until the file appears.
   - It refuses to write while the USB host owns the SD card (USB-04).
5. **The carousel blits 1:1.** Remove `blit_scaled`'s nearest-neighbour path. Each slot uses the prerendered file of its exact size.
6. **Theme.** The palette's category colours and roles come from `ui_theme_t`. Changing the theme switches the icon directory; an empty directory triggers `iconcache`.
7. **Remove the old pipeline:**
   - 48 px `ICON_SIZE` conversion of `icon.png` (`builder.py`);
   - `_install_default_icons` PNG→`.dr` (`flashimg.py`);
   - `/share/icons/cat_*.dr` in flash.

   Flash keeps only `application.dr` at each size of the board, per ASSETS-01 "flash minimal".
8. **Migrate every app with an `icon:` field** to a Material-based `icon_svg`. Each source is listed in a NOTICE.

## Acceptance criteria

1. Pytests:
   - the manifest validation accepts the Material sources and refuses the bad cases;
   - dbt renders the expected `<theme>/<size>/<name>.dr` set for each board (regenerated into `tmp_path`), byte-identical to the ICONS-03 host renderer's output.
2. A host test of `iconcache`'s scan and miss detection, with a fake filesystem.
3. A host test of the carousel slot sizes per board, and a check that no code path scales an icon.
4. The ABI is bumped if `ui_*` or exported symbols change.
5. `flash kernel --build-only` passes for the CardPuter and the T-Embed, and `buildall`, `dbt test` and `make -C tests/host test` are green.
6. The flash sysbin of every profile fits, with the new sizes reported.
7. The ROADMAP §6 row lists the visual check on both boards.

## Open questions

- Q1 — Does the owner validate the ICONS-03 PNGs: the style, the sizes, and both themes?
  BLOCKING. Default: none — this spec does not run before that answer.
- Q2 — Should `iconcache` run at boot or only on a launcher miss?
  Default: only on a launcher miss, plus once after a theme change.

Delivered when: merged on green CI; visual board check listed in ROADMAP §6.
