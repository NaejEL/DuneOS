Status: DELIVERED
Blocking questions: none
Files scope: sdk/ui/**, sdk/app/**, sdk/display/**, apps/user/launcher/**, apps/user/drview/**, apps/user/settings/**, apps/user/wifiscan/**, apps/system/iconcache/**, apps/**/duneos.yaml, apps/**/icon.svg, apps/**/icon.png, tools/duneos-bspgen.py, mkdocs.yml, assets/icons/**, third_party/nanosvg/**, tools/dbt/**, tools/iconproto/**, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/include/duneos/abi.h, tests/host/**, profiles/**, docs/**, ROADMAP.md, CHANGELOG.md, CLAUDE.md, NOTICE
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

ICONS-03 is the host prototype of the renderer. The owner validated its PNGs on 2026-12-15 (style B, sizes, rendering): see Q1.

## Themes (owner decision 2026-12-15)

Eleven themes, each a `ui_theme_t` in `sdk/ui` and a `<theme>` directory of the icon cache. Every theme is prerendered by dbt (about 13.4 KB per icon for 64+40+32 px RGB565, so about 376 KB of SD per theme and board for 28 icons, about 4.1 MB for all eleven).

- **`dune`**, the **default** at first boot. Brand palette: navy `#0E131F` (background), orange `#FBA847` → `#D4471A`, sand/cream `#FFF1CC` → `#FAD98A`. Its 8 category colours are **varied warm hues**: distinct from one another (orange, sand, amber, terracotta, plus a few muted cool hues), all reading as orange/sand/navy, each at least 3:1 against the tile.
- **The owner's landing-site palettes** (`landing_page/site/assets/css/styles.css`), dark and light each: `tokyo-night`, `dracula`, `nord`, `rose-pine`, `catppuccin` × `-dark` / `-light`. Base roles, verbatim:

| theme | bg | panel | fg | fg-muted | accent | line | vif |
|---|---|---|---|---|---|---|---|
| tokyo-night-dark | #16161e | #1a1b26 | #c0caf5 | #8b93ba | #7aa2f7 | #2a2e42 | #f7768e |
| tokyo-night-light | #e1e2e7 | #d8d9df | #343b58 | #565a6e | #2a54c0 | #bcbec9 | #8c1f4f |
| dracula-dark | #21222c | #282a36 | #f8f8f2 | #a9aed0 | #bd93f9 | #3b3d4d | #ff79c6 |
| dracula-light | #fffbeb | #f6f0d8 | #2a2823 | #5f5940 | #5a3fc0 | #ddd6bd | #a3144d |
| nord-dark | #2e3440 | #3b4252 | #d8dee9 | #a9b4c6 | #88c0d0 | #4c566a | #c9a3c4 |
| nord-light | #eceff4 | #e5e9f0 | #3b4252 | #4c566a | #2f5f88 | #d0d6e0 | #94357f |
| rose-pine-dark | #191724 | #1f1d2e | #e0def4 | #a9a4c9 | #c4a7e7 | #302c48 | #eb6f92 |
| rose-pine-light | #faf4ed | #f2e9e1 | #575279 | #68647a | #7a4d94 | #dfd6cd | #a03a58 |
| catppuccin-dark | #181825 | #1e1e2e | #cdd6f4 | #a6adc8 | #cba6f7 | #313244 | #f38ba8 |
| catppuccin-light | #eff1f5 | #e6e9ef | #4c4f69 | #5c5f77 | #7c2fd4 | #ccd0da | #a02a45 |

  Category colours of these ten come from each editor theme's own published accent set (Tokyo Night / Tokyo Night Day, Dracula, Nord Aurora+Frost, Rosé Pine / Dawn, Catppuccin Mocha / Latte), darkened where needed to reach 3:1 against the tile.
- **Light themes:** style B keeps its structure (tile, 2 px category-colour border, category-colour glyph), with the tile taken from the theme's `panel`, so the tile is light. The owner has not seen this variant yet: the ICONS-03 harness (`tools/iconproto`) renders all eleven themes (its placeholder `sand` theme is replaced by these), and its PNGs are handed to the owner after merge.
- The system-wide theme preference itself (persisted choice, settings UI) stays SETTINGS-02; this spec only ships the eleven palettes, the default, and the per-theme cache.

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
  Default: yes (the owner's answer below).
  Answer: yes (the owner's answer below). (default applied automatically)
  Answer (owner, 2026-12-15): yes for the style and the sizes. Themes: the eleven of "Themes" above, `dune` by default.
- Q2 — Should `iconcache` run at boot or only on a launcher miss?
  Default: only on a launcher miss, plus once after a theme change.
  Answer: only on a launcher miss, plus once after a theme change. (default applied automatically)

Delivered when: merged on green CI; visual board check listed in ROADMAP §6; the owner has the eleven-theme PNG set of `tools/iconproto` to judge.

## Amendment (ICONS-04)

ICONS-02 shipped each `apps/user/<app>/icon.svg` as a byte-identical copy of a category glyph, so
the launcher showed the category icon for every app. Missing criterion:

- No app icon equals a category icon or another app's icon. Enforced by
  `tools/dbt/tests/test_app_icon_glyphs.py`.

See [`SPEC-icons-04-app-glyphs.md`](SPEC-icons-04-app-glyphs.md).
