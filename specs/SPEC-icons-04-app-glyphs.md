# SPEC — ICONS-04: a distinct icon glyph for every app

Status: APPROVED
Blocking questions: none
Files scope: apps/user/audio_player/icon.svg, apps/user/drview/icon.svg, apps/user/files/icon.svg, apps/user/g_shell/icon.svg, apps/user/gfx_demo/icon.svg, apps/user/i2cscope/icon.svg, apps/user/ir_read/icon.svg, apps/user/ir_remote/icon.svg, apps/user/nfc_read/icon.svg, apps/user/radar/icon.svg, apps/user/settings/icon.svg, apps/user/snake/icon.svg, apps/user/subghz_replay/icon.svg, apps/user/subghz_scan/icon.svg, apps/user/tetris/icon.svg, apps/user/tone/icon.svg, apps/user/tvbgone/icon.svg, apps/user/waves/icon.svg, apps/user/wifi/icon.svg, apps/user/wifiscan/icon.svg, NOTICE, tools/iconproto/NOTICE, tools/dbt/tests/test_app_icon_glyphs.py, specs/SPEC-icons-02-svg-icon-cache.md, specs/SPEC-icons-04-app-glyphs.md, CHANGELOG.md, ROADMAP.md, .knowledge/**
Depends on: none
Priority: 1
Delivered when: board run — after dbt system deploy the launcher shows each app's own icon on the CardPuter and the T-Embed
Verified: factory-run-20261216-174847

## Context

The owner ran the board on 2026-12-16 and reported that every app shows the same icon as its category. The cause is in ICONS-02 (commit `c448476a`). It created each `apps/user/<app>/icon.svg` as a byte-identical copy of a glyph. Measured with `md5sum` on this tree:

| Shared glyph | Apps |
|---|---|
| `cat_radio.svg` | ir_read, ir_remote, subghz_replay, subghz_scan, tvbgone |
| `cat_tools.svg` | i2cscope, radar, tone, waves |
| `cat_utilities.svg` | audio_player, settings |
| `cat_system.svg` | g_shell, gfx_demo |
| `cat_wifi.svg` | wifi, wifiscan |
| `cat_games.svg` | snake, tetris |
| `cat_nfc.svg` | nfc_read |
| `folder` glyph (not a category file) | files, drview |
| `assets/icons/application.svg` (generic icon) | splash (`launchable: false`) |

What exists today:
- **Tracked icon sources.** `git ls-files 'apps/*icon.svg'` gives 21 files, all under `apps/user/`. No manifest under `apps/` has an inline `icon_svg:` field. `apps/system/execbench` and `apps/system/iconcache` only list `icon_svg.c` as a source. `nfc_bridge` and `test_requires_psram` have a category but no icon.
- **Glyph source.** The glyphs are not Google "Material Symbols". `NOTICE` (lines 53-60) and `tools/iconproto/NOTICE` both credit **Material Design Icons by Pictogrammers (MDI)**, Apache-2.0, "used unmodified apart from the fill role".
  - The category glyphs are MDI `radio-tower`, `nfc`, `wifi`, `wrench`, `gamepad-variant`, `tune` and `chip`. `folder` is the eighth glyph of the prototype.
  - The path data was pasted inline into each SVG. No MDI copy is vendored in the repo, and no fetch script exists.
- **Format of every source.** Each file is one line: `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><path fill="cat" d="…"/></svg>`.
- **Validator.** `tools/dbt/icons.py` `validate_icon_svg()` checks three things:
  - the icon is at most 2048 bytes (`ICON_SVG_MAX_BYTES`);
  - it is ASCII;
  - it passes `iconrender validate`, built from `tools/iconproto/icon_svg.c`. That parser allows paths only, at most 8 shapes (`ICON_SVG_MAX_SHAPES`), 24 subpaths and 1280 coordinates, and needs a viewBox. Fill roles are `fg`, `accent`, `tile`, `border` and `cat`; an RGB fill is refused with `ICON_E_RGB_FILL`.
  - The renderer draws the style-B tile and border itself. The glyph fill `cat` takes the colour of the manifest `category`.
- **Existing test.** `tools/dbt/tests/test_launcher_category_icons.py::test_every_material_source_is_accepted` validates every `apps/**/icon.svg` from the working tree. It asserts at least 20 files.
  - Tests that read the git index use `git ls-files -s` + `git cat-file blob`, as in `test_devfs_rows.py:32-33` and `test_enomem_logged.py:40-41`. LEG-38 requires this.
- **Carousel sizes.** `board_facts.icon_sizes_for_height` gives 56/36/28 on the CardPuter (height 135) and 64/40/32 on the T-Embed (height 170).
- **Host renderers.**
  - `tools/iconproto/build.py png <dir>` renders only the 8 glyphs compiled into `icon_data.h`, at fixed sizes 64/40/32. It cannot render app SVGs and has no CardPuter sizes.
  - `dbt.icons.render_images()` renders any SVG into `.dr` files with the device's own code.
- **Cache names.** The SD cache is keyed on the manifest `icon` name (`share/icons/<theme>/<size>/<name>.dr`). The names do not change here.

## Scope

1. **New glyphs.** Replace the `icon.svg` of the apps below with an MDI glyph that fits what the app does. Keep the same one-line form: one or more `<path fill="cat" …/>` elements in a 24×24 viewBox, path data unmodified from MDI. Starting table:

   | App (category) | MDI glyph | Fallback if missing |
   |---|---|---|
   | snake (games) | `snake` | `gamepad-round` |
   | tetris (games) | `toy-brick` | `puzzle` |
   | ir_read (radio) | `remote` | `led-on` |
   | ir_remote (radio) | `remote-tv` | `remote-tv-off` |
   | tvbgone (radio) | `television-off` | `television-classic-off` |
   | subghz_scan (radio) | `antenna` | `radio-handheld` |
   | subghz_replay (radio) | `broadcast` | `access-point` |
   | nfc_read (nfc) | `nfc-search-variant` | `nfc-tap` |
   | wifi (wifi) | `wifi-cog` | `wifi-settings` |
   | wifiscan (wifi) | `wifi-refresh` | `access-point-network` |
   | i2cscope (tools) | `serial-port` | `expansion-card-variant` |
   | radar (tools) | `radar` | — |
   | tone (tools) | `music-note` | `music` |
   | waves (tools) | `sine-wave` | `waveform` |
   | g_shell (system) | `console` | `console-line` |
   | gfx_demo (system) | `palette` | `palette-outline` |
   | settings (system) | `cog` | `cog-outline` |
   | audio_player (utilities) | `play-circle` | `play-circle-outline` |
   | drview (utilities) | `image` | `image-outline` |
   | files (utilities) | `folder` (unchanged) | — |

   - None of these is a category glyph (`radio-tower`, `nfc`, `wifi`, `wrench`, `gamepad-variant`, `tune`, `chip`).
   - No two entries are the same.
   - `splash` keeps its file (Q4).
2. **NOTICE.** `tools/iconproto/NOTICE` lists each app together with the MDI glyph name it uses. The root `NOTICE` keeps its current entry, which already covers `apps/user/*/icon.svg`.
3. **New pytest** `tools/dbt/tests/test_app_icon_glyphs.py`. It reads from the git index:
   - every tracked `apps/**/icon.svg`;
   - every `apps/user/launcher/icons/cat_*.svg`.

   It fails when an app icon matches a category glyph, or when two apps share a glyph. A module-level allowlist of deliberate shares exists and is empty.
4. **ICONS-02 spec amendment.** Add a short "Amendment (ICONS-04)" section to `specs/SPEC-icons-02-svg-icon-cache.md`. It holds the missing criterion and points to `specs/SPEC-icons-04-app-glyphs.md`.
5. **Contact sheet.** Render every app icon at 56/36/28 and 64/40/32 into an untracked directory under `.harness/tmp/`. Give its path in the PR body.
6. **CHANGELOG and ROADMAP.**
   - Add a `CHANGELOG.md` entry under `[Unreleased]`.
   - In `ROADMAP.md`, fix the ICONS-02 checkbox and add an ICONS-04 entry.
   - Add an ICONS-04 row to the §6 "Pending board runs" table.

## Acceptance criteria

- [ ] AC1 — Each of the 19 changed files in the Files scope is a single line matching this regex:
  ```
  ^<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">(<path fill="cat" d="[^"]+"/>){1,8}</svg>$
  ```
  The changed files are every `apps/user/*/icon.svg` in the Files scope except `files`.
  Verified by the new pytest and by `test_launcher_category_icons.py::test_every_material_source_is_accepted`, both passing.
- [ ] AC2 — No `apps/**/icon.svg` in the index equals a `cat_*.svg`. The comparison is on the ordered tuple of `d` attributes, after whitespace normalisation, so a reformatted copy also counts as equal. Verified by `pytest tools/dbt/tests/test_app_icon_glyphs.py`.
- [ ] AC3 — No two `apps/**/icon.svg` in the index share the same `d` tuple, apart from pairs listed in the module allowlist. The allowlist is an empty literal. Verified by the same file. `splash` is compared like any other app.
- [ ] AC4 — The new test proves it can fail. A parametrised case feeds the check function a synthetic mapping (path → SVG text) that holds an app equal to a category and two apps equal to each other. It asserts that the error message names both offending paths. `pytest -k synthetic` passes.
- [ ] AC5 — The new test reads only the index (`git ls-files -s` + `git cat-file blob`). It opens no working-tree path under `apps/`, which `grep -n "open(\|read_text" tools/dbt/tests/test_app_icon_glyphs.py` confirms (no hit). It does not invoke `tools/dbt.py`.
- [ ] AC6 — `tools/iconproto/NOTICE` has one line per app in AC1 plus `files`. Each line has the form `apps/user/<app>/icon.svg  <mdi-name>`, and the name matches the glyph actually used. The Apache-2.0 and "unmodified apart from the fill role" statements are still there. Checked by reading the file.
- [ ] AC7 — `specs/SPEC-icons-02-svg-icon-cache.md` ends with an "Amendment (ICONS-04)" section. It contains a criterion like "no app icon equals a category icon or another app's icon" and a link to `SPEC-icons-04-app-glyphs.md`. Its `Status:` line is unchanged.
- [ ] AC8 — ROADMAP changes:
  - the ICONS-02 line reads `- [~] **ICONS-02` instead of `- [ ]` (code merged in `c448476a`, board check pending), and still says the board visual check is pending;
  - an ICONS-04 entry exists, marked `[~]`, with board run pending;
  - the §6 table has an ICONS-04 row: "after `dbt system deploy`, each launchable app shows its own glyph on M and T".
  Checked with `grep -n "ICONS-0[24]" ROADMAP.md`.
- [ ] AC9 — `CHANGELOG.md` `[Unreleased]` has an ICONS-04 entry. It says that an SD cache deployed before this change keeps the old glyphs until `dbt system deploy` is run again.
- [ ] AC10 — The PR body gives the absolute path of a contact sheet (PNG) under `.harness/tmp/`. The sheet shows the 20 launchable app icons at 56/36/28 and 64/40/32, in the `dune` theme and one light theme. `git status --porcelain` lists no file under `.harness/`.
- [ ] AC11 — `git diff --stat main...HEAD` touches only paths in the Files scope. In particular, it changes no file under `tools/iconproto/*.c`, `tools/dbt/*.py`, `sdk/`, `kernel/`, any `duneos.yaml`, or `abi.h`.
- [ ] AC12 — `python3 tools/dbt.py test` and `python3 tools/dbt.py buildall` exit 0. `buildall` embeds and validates every `icon.svg`.
- [ ] AC13 — The Builder's work is new commits on `factory/icons-04`, made before the gates run (no `--amend`). `git log main..HEAD` shows them.

## Out of scope

- The category glyphs (`apps/user/launcher/icons/cat_*.svg`) and `assets/icons/application.svg`.
- The renderer, the validator, `dbt.icons`, `iconcache` and the launcher.
- Manifests: the `icon` names and categories do not change.
- The `icon.png` files left in app directories (Q7).
- Any tool change for the contact sheet (Q6).
- The ABI, kernel code and bspgen-generated files.
- Merging. The orchestrator opens the PR and stops for the board run.

## Risks

- **No network for the Builder.** No local MDI copy exists. Path data must come from the official MDI source, never be redrawn by hand (Q2).
- **Licence.** The repo credits MDI as Apache-2.0. The Builder checks the licence the source states for each new glyph. If it differs, the Builder stops and reports it.
- **Small sizes.** At 28 px (CardPuter, third slot), fine details may blur: `sine-wave`, `serial-port`, `broadcast`. The contact sheet exists for this owner check, and the fallback column gives alternatives.
- **Old caches on SD cards.** The `<name>.dr` file names do not change. A card deployed before this change keeps the old glyphs, because `iconcache` renders only missing files. Only `dbt system deploy` refreshes them. Before the board run, check that `dbt system deploy` overwrites existing `.dr` files.
- **Glyph size limits.** A glyph near 2 KB or above 24 subpaths is refused by the validator. The fallback glyph is then used.

## Open questions

- Q1 — The need says "Material Symbols (Google)", but ICONS-02 actually uses Material Design Icons by Pictogrammers. Options: (a) stay with MDI, same source and same NOTICE; (b) switch these 20 apps to Google Material Symbols, with new NOTICE entries and two styles mixed with the categories.
  Default: (a). The need asks for "the same source and NOTICE practice as ICONS-02". Its example names (`wifi_find`, `tv_off`, `settings_remote`) map to the MDI equivalents in the table.
  Answer: (a). The need asks for "the same source and NOTICE practice as ICONS-02". Its example names (`wifi_find`, `tv_off`, `settings_remote`) map to the MDI equivalents in the table. (default applied automatically)
- Q2 — Where does the path data come from if the Builder has no network?
  Default: take the SVG from the official MDI source (the `@mdi/svg` package or the `Templarian/MaterialDesign` repository) and copy the `d` attribute unchanged. If neither is reachable, the Builder stops with BLOCKED and lists the missing glyphs. It never invents path data.
  Answer: take the SVG from the official MDI source (the `@mdi/svg` package or the `Templarian/MaterialDesign` repository) and copy the `d` attribute unchanged. If neither is reachable, the Builder stops with BLOCKED and lists the missing glyphs. It never invents path data. (default applied automatically)
- Q3 — The owner may prefer other glyphs than the table in Scope 1.
  Default: the table, with the fallback column used only if a name is missing or too big. The owner judges from the contact sheet before the board run.
  Answer: the table, with the fallback column used only if a name is missing or too big. The owner judges from the contact sheet before the board run. (default applied automatically)
- Q4 — `splash` is a copy of the generic `application` icon. It has `launchable: false` and does not appear in the carousel.
  Default: leave it as is. It does not break the check, which compares app with category and app with app, not app with generic icon.
  Answer: leave it as is. It does not break the check, which compares app with category and app with app, not app with generic icon. (default applied automatically)
- Q5 — The need's list leaves out `files` and `drview`, which share the `folder` glyph.
  Default: `files` keeps `folder` and `drview` gets `image`. Otherwise AC3 would fail.
  Answer: `files` keeps `folder` and `drview` gets `image`. Otherwise AC3 would fail. (default applied automatically)
- Q6 — The `tools/iconproto` PNG harness cannot render app SVGs or the CardPuter sizes. How should the contact sheet be made?
  Default: an untracked script under `.harness/tmp/` that calls `dbt.icons.render_images()` and converts the `.dr` files to PNG. No tracked tool changes.
  Answer: an untracked script under `.harness/tmp/` that calls `dbt.icons.render_images()` and converts the `.dr` files to PNG. No tracked tool changes. (default applied automatically)
- Q7 — Should the `apps/user/*/icon.png` files left over from the old pipeline be removed?
  Default: no, they are out of scope (a separate cleanup).
  Answer: no, they are out of scope (a separate cleanup). (default applied automatically)
- Q8 — The need puts `settings` in utilities, but its manifest says `category: system`. The glyph colour follows the manifest.
  Default: no manifest change. `settings` is checked against `cat_system` like any other category.
  Answer: no manifest change. `settings` is checked against `cat_system` like any other category. (default applied automatically)
- Q9 — Which themes go on the contact sheet?
  Default: `dune` and `catppuccin-light` (one dark, one light), at both boards' sizes.
  Answer: `dune` and `catppuccin-light` (one dark, one light), at both boards' sizes. (default applied automatically)
