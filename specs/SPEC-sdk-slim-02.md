# SPEC — SDK-SLIM-02: fewer resident bytes for the 8x8 font and the theme table

Status: APPROVED (owner, 2026-12-18) — every open-question default taken
Blocking questions: none
Files scope: sdk/display/**, sdk/ui/**, apps/user/settings/**, apps/system/iconcache/**, apps/user/launcher/**, apps/user/drview/**, tools/dbt/flashimg.py, tools/dbt/icons.py, tools/dbt/tests/**, tests/host/**, docs/adr/022-app-elf-section-optimization.md, docs/adr/054-persisted-system-preferences.md, docs/dev/sdk/ui-toolkit.md, docs/dev/sdk/graphics.md, docs/dev/dbt/system-images.md, docs/dev/architecture.md, .github/workflows/ci.yml, ROADMAP.md, CHANGELOG.md
Depends on: SDK-SLIM-01 (merged, PR #226)
Delivered when: the LEG-37 board run (AC12) passes on the CardPuter and on the T-Embed. Every app that links `gfx.c` or `ui_themes.c` changes its bytes.

## Context

Everything below was read from `origin/main` (140cd52e). The rgkb index is fresh, but the local `main` (19681f79) is behind and does not have SDK-SLIM-01 yet.

- **Where the bytes are.** Both tables are `.rodata`. The Xtensa app link script (`tools/dbt/toolchain/app_gc_xtensa.ld`) folds `.rodata` into the app's data pool, not into the exec pool (`loader.c` `data_pool`; `rambudget.read_app` counts `.rodata*/.data*/.bss*` as `data`). So the saving is on the **data** side:
  - CardPuter: internal RAM (kernel heap).
  - T-Embed: PSRAM (`CONFIG_SPIRAM`, `OSAL_MEM_EXTERNAL`).
  - Any reader or unpacking code added to make the saving is **exec** (the 64 KiB IRAM exec pool on the CardPuter). A lever is only worth it if its net (exec + data) is negative.
- **Font.** `sdk/display/include/duneos/font8x8.h` defines `static const uint8_t font8x8_basic[96][8]`, which is 768 B, **in a header**. Two files include it:
  - `gfx.c:2`, used by `gfx_text` at `:308`;
  - `gfx_alpha.c:14`, used by `gfx_text_over` at `:107`.
  - Each translation unit therefore gets its own copy. The T-Embed launcher links both files with `gfx_alpha.c` active, so it carries the font **twice** (1536 B). The CardPuter launcher compiles `gfx_alpha.c` out (`UI_NO_PIXEL_CACHES`).
  - Measured (SDK-SLIM-01, as you supplied it): about 11520 B in total across the apps of `cardputer-full`, i.e. 15 x 768.
  - Contents, computed from the table:
    - glyphs 0x20 (space) and 0x7F (DEL) are all zero;
    - row 7 is non-zero for only 8 glyphs (`, ; _ g j p q y`);
    - bit 7 is used by only 2 glyphs (`*`, `_`);
    - zlib -9 gives 435 B, but needs a decompressor and a 768 B buffer, so it is not viable.
  - The table is close to incompressible at low cost.
  - Behaviour today: any byte outside 32..127 renders as `?` (`gfx.c:307`, `gfx_alpha.c:105`). `docs/dev/sdk/graphics.md:180` documents this.
  - `tools/dbt/tests/test_single_font8x8.py` pins "exactly one tracked file defines `font8x8_basic`, the SDK header".
- **Themes.** `sdk/ui/ui_themes.c:20` holds `static const ui_theme_def_t k_themes[UI_THEME_COUNT]`, expanded from the X-macro `ui_themes_table.h`.
  - Each row is 76 B (a name pointer plus 7 + 1 + 1 + 8 colours as `uint32_t 0xRRGGBB`, `bar_pct`, padding), so 11 rows are 836 B. The 11 names add 152 B. Total 988 B per app.
  - Measured (SDK-SLIM-01, as you supplied it): about 10868 B in total, i.e. 11 x 988 in `cardputer-full`.
  - 15 manifests link `ui_themes.c`: iconcache, audio_player, drview, files, g_shell, i2cscope, launcher, settings, snake, subghz_replay, test_requires_psram, tetris, waves, wifi, wifiscan.
  - What the device reads from the table:
    - every app: `ui.c:76` → `ui_theme_from_def`, which reads `bg, fg, accent, panel, line, bar, bar_pct, shadow` of the **active** theme only;
    - `settings` enumerates the whole table (`settings_model.c:123-138`, `settings.c:899`);
    - `iconcache` reads `bg, panel, fg, accent, cat[]` of a theme named by its job (`iconcache.c:164-185`);
    - `fg_muted` and `vif` are read by no device code, only by PC tools (`tools/dbt/icons.py`, `tools/iconproto`).
  - The active theme is the `theme` pref (ADR 054). Every app that links `ui.c` already declares FS_READ (checked: all 15 manifests), so reading one more file needs no permission change.
- **Owner rules that apply.** No shared or resident SDK library, no kernel export of SDK code, no XIP, `-Os` stays, apps stay statically linked. Visible changes are allowed if stated precisely. SDK-SLIM-01's method holds: pinning tests are committed before a restructuring, and a change is kept only when measured.
- **Options evaluated** (per app, figures from the code; Δ = resident change):

| Lever | Data Δ | Exec Δ (est.) | Visible change | Retained |
| --- | --- | --- | --- | --- |
| F-A one font definition (external linkage, one TU) | −768 B on every app that reaches both `gfx_text` and `gfx_text_over` (T-Embed launcher) | 0 | none | yes |
| F-B rows 0-6 stored for 0x21..0x7E (94 x 7 = 658 B) + row 7 of the 8 descender glyphs; space and DEL drawn blank | −80 to −100 B | +20..+40 B | none (pixel-identical) | yes, only if measured net ≤ −48 B on the launcher |
| F-C per-app opt-in range 0x20..0x5F (512 B), lowercase folded to uppercase, the rest `?` | −256 B per opting app | ~+10 B | every in-tree app shows lowercase (e.g. snake "Game Over", tetris "Paused") | no (Q5) |
| 7-column bit packing (plus F-B) | about −90 B more | +30..+60 B, 2 exception glyphs | none | no: marginal, exec cost |
| Font in a file, read at run time / font in flash via XIP / in the kernel | 0 (same bytes on the heap) / owner bans XIP and kernel export | — | — | no |
| T1 compact linked table (base roles in RGB565, `cat[]` split so only iconcache keeps it) | about −616 B | ≈0 | none | no (Q1 alternative) |
| T2 theme file on flash; each app reads only the active record | about −950 B (988 minus a ≤ 40 B name buffer) | +60..+128 B | themes can be added without rebuilding apps; navy palette if the file is unreadable | **yes** |
| T3 only the active theme linked at build time | — | — | impossible: the theme is a run-time pref | no |

## Scope

1. **F-A.** `font8x8_basic` is defined once, with external linkage, in one `.c` file of `sdk/display/`. No header defines it any more. `gfx.c` and `gfx_alpha.c` share that one definition.
2. **F-B.** The packed glyph storage is retained only under the measured rule of AC4. Rendering must stay pixel-identical for all 256 byte values, through both `gfx_text` and `gfx_text_over`.
3. **T2.** The theme palettes leave the apps:
   - **The file.** `dbt` generates a theme file from `sdk/ui/include/duneos/ui_themes_table.h`, which stays the single source shared with `icons.py` and `tools/iconproto`. The file is staged at `/share/themes.bin` in every sysbin image built for a board that declares a display (next to `render_flash_icons`). Its records keep the table's order, and it carries a format/version header.
   - **Every app.** `sdk/ui` reads only the record of the active theme, and only when it needs it. No table of themes is compiled into any app. The theme read path allocates no heap memory.
   - **settings.** It lists the themes in file order; the count comes from the file, not from a constant.
   - **iconcache.** It reads the record of the theme it is rendering.
   - **API.** The public API in `ui_themes.h` changes as Q7 sets out. Every in-tree caller (ui.c, settings, settings_model, iconcache, drview) and every host test is migrated.
4. **Behaviour stated for T2.** Under the default answers, nothing changes except:
   - **(a)** A theme added to `ui_themes_table.h` reaches every app after `dbt system build`/`flash`, with no app rebuild.
   - **(b)** If `/share/themes.bin` is absent, unreadable or of an unknown version:
     - `ui_create()` uses `ui_theme_default()` (the navy palette);
     - `ui_icon_theme()` returns `"dune"`;
     - `ui_theme_save()` returns `-ENOENT`;
     - settings lists no theme.
   - **(c)** A `theme` pref naming a theme absent from the file resolves to `dune`, as today.
5. **Documentation.**
   - ADR 054 addendum: the theme file contract, its fallbacks and how to add a theme.
   - ADR 022 addendum: the font levers and the before/after figures table, with rejected options and their numbers.
   - `docs/dev/sdk/ui-toolkit.md`, `docs/dev/sdk/graphics.md` (only if a sentence becomes false), `docs/dev/dbt/system-images.md` (a new row for `/share/themes.bin`), `docs/dev/architecture.md:93` (the flash contents sentence).
   - `ROADMAP.md`, `CHANGELOG.md`.

## Acceptance criteria

- [ ] **AC1 — Pinning tests come first.** A host test renders every byte value 0..255 through `gfx_text` and through `gfx_text_over` (shadow on), into a canvas. It compares against a reference built from the 768 B table as it is on 140cd52e. It is committed **before** the font change and passes on both sides of it. `make -C tests/host test` is green.
- [ ] **AC2 — One font definition.** `tools/dbt/tests/test_single_font8x8.py` (updated) asserts:
  - exactly one tracked `.c` file under `sdk/display/` defines the font table;
  - no tracked `.h` file defines it;
  - no definition is `static`.
  - `pytest tools/dbt/tests/test_single_font8x8.py` passes.
- [ ] **AC3 — T-Embed launcher pays the font once.** With the T-Embed board selected, the launcher's `data` figure (from `tools/dbt/rambudget.read_app`, the figure `dbt system size` sums) drops by ≥ 760 B against 140cd52e from F-A alone. Recorded in the ADR 022 addendum.
- [ ] **AC4 — F-B only if it pays.** F-B ships only if, on the CardPuter launcher, the font object is ≤ 680 B and launcher exec + data drops by ≥ 48 B against the F-A-only build. Otherwise F-B is reverted and the ADR 022 addendum records the measured figures as rejected. Either outcome satisfies this AC as long as AC1 stays green.
- [ ] **AC5 — No theme table in any app.**
  - A pytest under `tools/dbt/tests/` asserts that no tracked file under `sdk/` or `apps/` includes `ui_themes_table.h`; only `tools/` may.
  - For each app of `cardputer-full` and `t-embed-full` that links `$SDK/ui/ui_themes.c`, `data` drops by ≥ 900 B and `exec` grows by ≤ 128 B against 140cd52e (read_app figures, recorded per app in the ADR 022 addendum).
- [ ] **AC6 — Totals.**
  - `cardputer-full`: the sum of exec + data over all its apps drops by ≥ 8000 B against 140cd52e. Its S1 exec need grows by ≤ 128 B (37508 B → ≤ 37636 B per SDK-SLIM-01's figure; re-measured at the base).
  - `dbt system size` passes for the six profiles that passed it at 140cd52e.
  - Before/after figures go in the ADR 022 addendum with build hashes.
- [ ] **AC7 — The theme file generator.** A pytest regenerates the theme file into `tmp_path` from `ui_themes_table.h` (never reading a gitignored artefact, LEG-38). It asserts:
  - 11 records, names in table order, `dune` first;
  - each record's colours equal the table's row;
  - the header's version field equals the reader's constant.
  - A second run is byte-identical.
- [ ] **AC8 — Staging.**
  - A pytest asserts that the sysbin staging of a board with a display contains `/share/themes.bin`, and that a board without a display does not.
  - `cardputer-release` grows by ≤ 1 LittleFS block of 4 KiB against 140cd52e (the `dbt system size` flash figure).
- [ ] **AC9 — The device reader, host tests.**
  - Migrated from `test_ui_icon_path.c`, `test_ui_theme_pref.c`, `test_settings_model.c`: the same assertions as today, against a theme file the test writes itself. Examples: the `nord-light` pref gives `ui_theme_from_def` of nord-light; an unknown pref gives `dune`; settings lists the 11 names in order and marks the active one.
  - New cases:
    - **(a)** A file with a 12th theme appended: settings lists 12, and `ui_create()` with that pref applies the 12th theme's palette (proves "added without rebuilding apps").
    - **(b)** A missing file and a file with a wrong version: `ui_create()` gives `ui_theme_default()`, `ui_icon_theme()` gives `"dune"`, `ui_theme_save("dune")` gives `-ENOENT`.
    - **(c)** The theme read path makes zero `malloc` calls (counted through the host test's allocator hook).
- [ ] **AC10 — No ABI change.** `git diff 140cd52e -- kernel/duneos_kernel/include/duneos/abi.h kernel/duneos_kernel/src/symbols.c` is empty. Every dbt post-link gate (TLS, imports/symcheck, relocation types) passes for every app that builds for the CardPuter.
- [ ] **AC11 — Gates.**
  - `python3 tools/dbt.py test` is green.
  - `python3 tools/dbt.py buildall` is green.
  - `python3 tools/dbt.py flash kernel --build-only` is green with no new warning.
  - The CI pytest floor in `.github/workflows/ci.yml` rises by the number of tests added.
  - `tools/dbt/tests/test_wiki_is_product_docs.py` passes.
- [ ] **AC12 — LEG-37 board run** (CardPuter and T-Embed, end-of-stack watchpoint armed). On each board:
  - three cold boots to the launcher, with no end-of-stack report and no watchdog reboot;
  - in settings, choose `nord-light`, reboot: the launcher, settings, files, wifi, snake and tetris all start in nord-light, and the icons come from `/sd/share/icons/nord-light/`;
  - set back to `dune`;
  - a string with `, ; _ g j p q y *` looks unchanged (e.g. a file of that name listed by files, or the status line);
  - T-Embed: the launcher's labels over the wallpaper (`gfx_text_over`) look unchanged;
  - CardPuter: settings still starts beside the launcher and WiFi;
  - `run test_crash` returns to the prompt.
  - Recorded in `ROADMAP.md` §6.

## Out of scope

- Kernel, loader, `abi.h`, `symbols.c`, the export table. No SDK code or data moves into the kernel or into a shared library; no XIP.
- bspgen-generated files and `boards/*/ram_budget.yaml`. Its measured figures change only after a board run, and not in this spec.
- F-C (an opt-in reduced glyph range), a smaller or different font, glyphs outside 32..127.
- Theme files on `/sd` or `/data`, user-editable text theme files, a theme editor.
- `ui_theme_default()`'s palette, the icon cache layout, `tools/iconproto`, and the contents of `ui_themes_table.h` (no theme is added or changed).
- RISC-V app builds (not measured, link unchanged per the ADR 022 addendum).

## Risks

- **Exec traded for data.** On the CardPuter the reader code lands in the exec pool, the scarcest region, while the saving lands in internal heap. The AC5/AC6 bounds cap this. Settings fitting beside launcher + WiFi (19992 B against a 20312 B extent) must still hold.
- **Stack (LEG-37).** A record read on the `ui_create()` path adds a frame. The launcher's stack is pinned at 5552 B because `stackusage.py` cannot see the scan path (ADR 029). The board run with the watchpoint is the only real check.
- **Image/app skew.** An app built after this change, run on an older sysbin (no `/share/themes.bin`), shows the navy palette. This is stated, not silent. `dbt system deploy` alone does not fix it; `dbt system flash` does.
- **Launcher heap.** The launcher's 6144 B pool is near full on the CardPuter. A heap allocation on the theme path would push icons out of the grid; AC9(c) guards against it.
- **Font repacking.** Repacking can shift a pixel (descenders, `*`/`_` bit 7). AC1, committed first, guards against it.
- **Test discipline.** Host tests that used the compiled table must construct their own file. Reading a dbt-generated file would trip the root `conftest.py` (LEG-38).
- **API change.** `ui_theme_def_at`/`_find` change for out-of-tree apps. There is no ABI impact, because the SDK is statically linked, but the change must appear in `CHANGELOG.md`.

## Decided questions (owner took every default, 2026-12-18)

- Q1 — Theme mechanism: T2 (a run-time file, about −950 B data / +≤128 B exec per app, themes addable without rebuilding apps) or T1 (a compact linked table, about −616 B, no run-time dependency, no visible change)?
  Default: T2. Larger net saving, and it is the lever you named. T1 stays recorded in the ADR as the fallback.
- Q2 — Where the theme file lives: flash `/share/themes.bin` only, or also an `/sd/share/themes.bin` override, or `/data`?
  Default: flash only. The launcher needs its palette at boot without an SD card (flash-minimal rule: boot-critical with a no-SD fallback). `/data` is user state, not shipped content.
- Q3 — File format: a fixed-record binary with a version header, generated by dbt, or a human-editable text file?
  Default: binary. Smaller parsing code in every app (exec is the scarcer pool), and `ui_themes_table.h` stays the one place to edit.
- Q4 — Fallback when the file is unreadable: `ui_theme_default()` (navy, 0 B), or a compiled-in `dune` record (about +48 B data per app)?
  Default: `ui_theme_default()` with icon theme `"dune"`. It only happens on a broken or stale image, and the bytes are what this spec cuts.
- Q5 — Deliver F-C (an opt-in glyph range 0x20..0x5F, lowercase drawn as uppercase, the rest `?`, −256 B per opting app)?
  Default: no. Every in-tree candidate shows lowercase text, so each opt-in would visibly change its text for about 256 B. The ADR 022 addendum records it as evaluated.
- Q6 — Which images carry `/share/themes.bin`: every image of a board that declares a display, or only images whose apps link `ui_themes.c`?
  Default: every image of a board that declares a display. SD-installed apps need the file in flash too, and it costs ≤ 1 block (AC8).
- Q7 — Shape of the public API.
  Default:
  - `int ui_theme_def_at(int index, ui_theme_def_t *out)` and `int ui_theme_def_find(const char *name, ui_theme_def_t *out)`, returning 0 / -errno (`-ENOENT` past the end or for an unknown name or missing file; ADR 001 style);
  - `int ui_theme_count(void)` replaces `UI_THEME_COUNT`;
  - `ui_theme_def_t.name` becomes an inline `char[UI_THEME_NAME_MAX]` (32, matching `THEME_NAME_MAX`);
  - colour fields keep their `0xRRGGBB` meaning;
  - `UI_THEME_DEFAULT` and `ui_theme_from_def` are unchanged.
- Q8 — Does the file carry `fg_muted` and `vif` (unused on the device)?
  Default: yes, every column of the table. It costs about 66 B of flash and no RAM, since only the active record is read, and it keeps the file a faithful copy of the source.
