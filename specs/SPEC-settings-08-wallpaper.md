Status: APPROVED
Blocking questions: none
Files scope: sdk/ui/**, sdk/image/**, apps/user/launcher/**, apps/user/settings/**, apps/user/*/duneos.yaml, apps/system/*/duneos.yaml, apps/system/bin/*/duneos.yaml, tests/host/**, tools/dbt/flashimg.py, tools/dbt/tests/**, assets/wallpapers/**, .github/workflows/ci.yml, docs/adr/054-persisted-system-preferences.md, docs/adr/README.md, docs/dev/**, docs/user/**, ROADMAP.md, CHANGELOG.md, CLAUDE.md, specs/SPEC-settings-08-wallpaper.md
Depends on: SETTINGS-02 (`duneos_pref_get/set`, `ui_icon_theme()`, ADR 054, merged), SETTINGS-01 (Settings app, merged), ASSETS-01 / ICONS-02 (SD asset staging, `stage_sd_assets`, merged), Phase 24.10 (`GFX_MODE_STREAM`, shipped)
Priority: 2
Delivered when: merged on green CI, plus these board runs on the CardPuter and on the T-Embed, added to ROADMAP §6 "Pending board runs" (the cycle does not run them, LEG-37): (a) with no `wallpaper` pref, the launcher looks the same as before this change; (b) choosing the sample wallpaper in Settings → Wallpaper makes the launcher show it behind the carousel on both the category screen and an app carousel, and the title bar, status bar, labels and icons stay readable under `dune` and under one light theme (`nord-light`); (c) several fast moves on the knob or keys leave no garbage and each repaint finishes (time per notch recorded in the run row); (d) with the file deleted, or no SD at boot, the launcher shows the plain theme background and does not crash; (e) after a reboot the choice is still there; (f) `klog` shows no `alloc`, `ENOMEM`, stack canary or end-of-stack watchpoint across (a)-(e).
Verified: factory-run-20261215-042847

# SPEC — SETTINGS-08: launcher wallpaper

## Context

- **Roadmap.** The item is `ROADMAP.md:1052`: "SETTINGS-08 — wallpaper, streamed by the launcher. Needs 02". §6 item 6 (`ROADMAP.md:2115-2121`) already says wallpapers go to SD under `/sd/share/`.
- **Prefs (SETTINGS-02, ADR 054).**
  - `duneos_pref_get/set` are in `libdune/src/libdune_prefs.c`. The file is `/data/settings/prefs`, made of `key: value` lines.
  - Limits: a value is at most 63 B (`VAL_MAX`) and the whole file at most 1024 B (`PREFS_MAX`, `-EFBIG` past it). An empty value is allowed.
  - Each `get` makes a transient 1025 B `malloc`.
  - The theme pref is read once per process in `sdk/ui/ui_themes.c:42-55` (`resolve_pref`) and saved by `ui_theme_save()` (`:63-70`). That is the pattern to follow.
- **Launcher.**
  - It is `apps/user/launcher/launcher.c` and opens `gfx_open_mode(GFX_MODE_STREAM)` (`:426`).
  - `render_home()` (`:275-290`) repaints in this order on every move: `ui_clear` (full-screen `theme.bg` rect, `sdk/ui/ui.c:101-105`), `ui_statusbar_top`, `ui_carousel_draw`, `ui_statusbar`.
  - Manifest: `heap_size: 8192`, `stack_size: 5552`. That stack is a hand-set floor, because stackusage cannot follow the scan's indirect call (ADR 029, `duneos.yaml:8-12`). The 8192 B launcher pool is a hard limit.
  - Measured `.bss` is 11872 B (ROADMAP §4sexies table).
- **Carousel.** `ui_carousel_draw()` (`sdk/ui/ui_carousel.c:60-96`):
  - It starts with `gfx_rect(area, th->bg)`, which would wipe any wallpaper.
  - Icons are opaque `.dr` blits (`draw_at`, `:22-32`). `.dr` is RGB565 with no alpha (`sdk/image/include/duneos/image.h:6-11`).
  - The label is drawn by `ui_label`, which fills a full-width 8 px band with `bg` (`ui.c:120-125`).
- **Streaming reader.** `duneos_image_blit_dr()` (`sdk/image/libimage.c:103-125`) streams one row at a time: its row buffer is `uint16_t row[480]` on the stack (960 B), with no `malloc`; it rejects width > 480 and never clips; the carousel already calls it from the launcher's draw path, so that frame depth exists today. `lseek` is exported (`symbols.c:238`).
- **Panels.** CardPuter is 240x135 (a full frame is 64,800 B). T-Embed is 320x170 (108,800 B). Neither fits the 8 KiB pool, so the wallpaper must be streamed.
- **Settings.** Code: `apps/user/settings/settings.c`, with the pure model in `settings_model.{c,h}`. The panel enum (`settings_model.h:17-29`) has `SM_THEME` after `SM_DISPLAY`. The Theme panel pattern is `draw_theme`/`theme_intent` (`settings.c:417-437`, `:585-608`). `sm_caps_t.sd_available` already exists. The manifest already has FS_WRITE (`permissions: 869`). `.bss` must stay ≤ 1024 B (SETTINGS-02 AC14).
- **SD staging.** `tools/dbt/flashimg.py:634-679` `stage_sd_assets()` writes the icon cache and converts `boards/<board>/etc/*.png` to `.dr`, with `_board_display_size()` and `img.convert()`. `dbt system deploy` and `dbt release` share it. Nothing stages wallpapers today, and the repo holds no wallpaper art.
- **FAT names.** FAT returns 8.3 names in upper case. Extension checks must be case-insensitive.

## Scope

1. A `wallpaper` system pref. Its value is a file name under `/sd/share/wallpapers/`. sdk/ui resolves it once per process and gets a save entry point beside `ui_theme_save()`.
2. A streamed wallpaper draw for a screen rectangle. It never allocates a frame buffer. When there is no wallpaper, or it is missing or invalid, it falls back to today's `theme.bg` fill.
3. An opt-in background hook in the carousel. Without it, behaviour is unchanged.
4. The launcher draws the wallpaper behind the carousel on both screens. Its bars, labels and icons stay opaque in theme colours.
5. A Wallpaper panel in Settings: "None" plus the `.dr` files found on the SD. The choice is saved.
6. `dbt` stages `assets/wallpapers/*.png` to `<sd>/share/wallpapers/` at the panel size. One original sample is shipped.
7. Gates, docs, an ADR 054 addendum, ROADMAP, CHANGELOG.

## Acceptance criteria

- [ ] **AC1 — Wallpaper pref resolution.** sdk/ui exposes a resolver that turns the `wallpaper` pref into a path. The value is a bare file name, and the path is `/sd/share/wallpapers/<value>`. Verified by the new `tests/host/test_ui_wallpaper.c`, which compiles the shipped sdk/ui source with `duneos_pref_get` stubbed.
  - Resolves: `"dunes.dr"` → `/sd/share/wallpapers/dunes.dr`; `"DUNES.DR"` resolves too (case-insensitive `.dr`).
  - "No wallpaper": `-ENOENT`, `-ENODEV` or `-EIO` from the stub; `""` or `"none"`; a value containing `/` or `..`; a value not ending in `.dr`.
  - The stub is called at most once per process, across repeated calls.
- [ ] **AC2 — Save.** sdk/ui exposes a save entry point. Verified by `test_ui_wallpaper`: a valid name calls `duneos_pref_set("wallpaper", name)` and returns its result; "none" (NULL or `""`) calls `duneos_pref_set("wallpaper", "")`; an invalid name (AC1 rules) returns `-EINVAL` and makes no `duneos_pref_set` call; after a 0 return, the resolver returns the new value without re-reading the pref.
- [ ] **AC3 — Streamed draw.** Verified by `test_ui_wallpaper`, with `open`/`read`/`lseek`/`close`, `gfx_blit`/`gfx_rect` and `malloc` stubbed:
  - Drawing a valid `.dr` into a rectangle issues only `gfx_blit` calls of height 1, each inside the rectangle (clipped).
  - It makes zero `malloc` calls. Its row buffer is at most `GFX_MAX_ROW_PX` pixels.
  - An image smaller than the screen is centred. Pixels of the rectangle it does not cover are filled with `theme.bg`.
  - A missing file, a bad magic or format, a width over the supported maximum, or a short read in the header gives exactly one `gfx_rect(rect, theme.bg)` and no blit.
- [ ] **AC4 — Carousel hook.** `ui_carousel_t` gains an optional background hook. `ui_carousel_init` leaves it unset. Verified by a host test with a recording gfx stub: with the hook unset, the call sequence of `ui_carousel_draw` matches the one before this change, opening with `gfx_rect(area, th->bg)`; with the hook set, that first fill is replaced by one hook call with the carousel's rectangle, the icons are still blitted, and the label is still drawn on `th->bg`.
- [ ] **AC5 — Launcher stays streamed.** A new pytest test, `tools/dbt/tests/test_wallpaper_streamed.py`, checks the tracked sources: `apps/user/launcher/launcher.c` opens gfx only with `GFX_MODE_STREAM`; neither `launcher.c` nor the new sdk/ui wallpaper source calls `duneos_image_load_dr`, `gfx_canvas_new` or `gfx_open(`; the test fails on a launcher it constructs in `tmp_path` that calls `duneos_image_load_dr` (LEG-38).
- [ ] **AC6 — Launcher behaviour.** When AC1 resolves a wallpaper, the launcher draws it behind the carousel on both screens. Otherwise it draws exactly as today. Title and status bars keep `bar_bg`/`bar_fg`, and the "No apps found" screen is unchanged. The pref is read once, at startup, not on every repaint. After a draw error, the launcher logs at most one `DLOGW` and uses the plain background for the rest of the process. Checked in review of `launcher.c`; runtime behaviour in Delivered when (a)-(d).
- [ ] **AC7 — Launcher memory.** `heap_size` stays 8192. `stack_size` is not lowered; if it is raised, the measured reason is in the manifest comment. `launcher.dap` `.bss` grows by at most 128 B over 11872 B on both boards. The new `.text`+`.literal`, `.rodata`, `.data` and `.bss` of `launcher.dap` and `settings.dap` on both boards are recorded in ROADMAP §4sexies, using the SETTINGS-02 convention.
- [ ] **AC8 — Settings model.** Verified by `tests/host/test_settings_model.c`: `SM_WALLPAPER` exists, is titled `"Wallpaper"`, and comes right after `SM_THEME` in menu order; it is visible only when `caps.sd_available`; a pure row-builder turns a list of directory entries into the panel rows — row 0 is `"None"`, then the entries ending in `.dr` (case-insensitive), sorted case-insensitively; entries over 63 B or containing `/` are skipped, and the list is capped at a documented maximum; the active one is marked `"* "` (with an empty pref, the active row is "None"). `sm_save_status` is reused for the save result.
- [ ] **AC9 — Settings behaviour.** Opening the panel lists `/sd/share/wallpapers/` once. VALIDATE calls the AC2 save, then shows the AC8 status text. BACK returns to the list. With the directory missing, only "None" is shown. Checked in review of `settings.c`; runtime behaviour in Delivered when (b). `settings.dap` `.bss` stays ≤ 1024 B on both boards, and its `heap_size` is unchanged.
- [ ] **AC10 — SD staging.** `stage_sd_assets()` converts each `assets/wallpapers/*.png` to `<sd>/share/wallpapers/<stem>.dr`, at exactly the board's panel size: scale to cover, then centre-crop. Verified in `tools/dbt/tests/test_assets_sd.py` with a PNG and a board size it constructs in `tmp_path`: the `.dr` header holds the panel width and height; no wallpaper appears in the sysbin staging tree; the returned count includes the wallpapers. The repository ships exactly one original sample under `assets/wallpapers/`.
- [ ] **AC11 — ABI unchanged.** `git diff origin/main -- kernel/duneos_kernel/src/symbols.c kernel/duneos_kernel/include/duneos/abi.h` is empty, and the `dbt build` symbol check (`tools/dbt/symcheck.py`) passes for every app.
- [ ] **AC12 — Builds.** `python3 tools/dbt.py flash kernel --build-only` passes with no new warning. `python3 tools/dbt.py buildall` passes with `.duneos_board` set to `m5stack-cardputer` (and the T-Embed sizes are taken from a T-Embed build if the machine can make one; otherwise record that it was not measured), with no new warning in the launcher or Settings. Every manifest that lists `$SDK/ui/ui_carousel.c` or `$SDK/ui/ui_themes.c` also lists any new sdk source those files now need.
- [ ] **AC13 — Gates.** `python3 tools/dbt.py test` is green after commit (the tests read the git index). `test_ui_wallpaper` is in `tests/host/Makefile` `TESTS` and in `tests/host/.gitignore`. The count floor in `.github/workflows/ci.yml` is raised by exactly the number of new pytest cases, with its one-line note.
- [ ] **AC14 — Docs, in the same change.** An addendum in `docs/adr/054-persisted-system-preferences.md` covers the `wallpaper` key, its value rule, its path and the fallback. `docs/dev/sdk/ui-toolkit.md` covers the resolver, the save, the streamed draw and the carousel hook. `docs/dev/sdk/graphics.md` adds a note if `libimage` gains an API. `docs/user/the-launcher.md` says where wallpapers live, how to make one (`dbt img convert … --resize WxH`), and where to choose it. `CHANGELOG.md` [Unreleased] has an Added entry. ROADMAP: SETTINGS-08 is `[~]` with a link to this spec; §6 item 6 is updated; §6 "Pending board runs" gets the Delivered-when row for M + T.

## Out of scope

- Kernel, `symbols.c`, `abi.h`, `DUNEOS_ABI_VERSION`, `board.yaml`, and every bspgen-generated file.
- Any full-frame or canvas buffer in the launcher, and any `.dr` format change (alpha, compression, a new header).
- Wallpapers in apps other than the launcher, including Settings, and any preview of the image inside Settings.
- A wallpaper per theme, slideshows, scaling on the device, and PNG decoding on the device.
- Changing the `iconcache` policy, the icon renderer or the theme palettes.
- Shipping wallpapers to flash (`apps_flash`/sysbin).
- `tools/dbt/cli.py`: no new command. Staging rides `dbt system deploy` and `dbt release`.

## Risks

- **Repaint latency.** A full 240x135 wallpaper means reading 64.8 KB from SD and writing it to SPI on every move (108.8 KB on the T-Embed, whose SD shares a bus). Repainting only the carousel rectangle (Q3) and keeping the one-repaint-per-batch rule (`launcher.c:488-512`) limit this. Only the board run measures it.
- **Stack (LEG-37).** The launcher's stack is a hand-set floor. The wallpaper draw must sit no deeper than the existing `draw_at` → `duneos_image_blit_dr` path (960 B row buffer). A second row buffer in a parent frame would overflow silently. Run on both boards before `main`.
- **SD absent or busy.** With no card, after an eject, or in `usb.msc` exclusive mode, every repaint would retry. AC6 latches the fallback after the first failure.
- **Prefs file size.** `theme` and `wallpaper` share a 1024 B file with keys still to come.
- **Readability.** `.dr` has no alpha, so icons stay opaque squares and the label band hides a strip of the image. Only the board run (b) judges this.
- **FAT 8.3 names.** On a card without long names, the sample shows as `DUNE.DR`. The stored value must match what `readdir` returns.
- **Index-reading tests.** Commit before running the gates.

## Open questions

- Q1 — An image whose size differs from the panel: (a) centred and clipped, uncovered area in `theme.bg`; (b) refused, plain fallback; (c) tiled.
  Default: (a). A 240x135 image still shows something on the 320x170 T-Embed, and one SD card can serve both boards.
  Answer: (a). A 240x135 image still shows something on the 320x170 T-Embed, and one SD card can serve both boards. (default applied automatically)
- Q2 — The pref value: (a) a bare file name under `/sd/share/wallpapers/`; (b) a full path.
  Default: (a). It fits the 63 B value limit, cannot point outside the directory, and keeps `/sd` out of prefs.
  Answer: (a). It fits the 63 B value limit, cannot point outside the directory, and keeps `/sd` out of prefs. (default applied automatically)
- Q3 — What a carousel move repaints: (a) the wallpaper inside the carousel rectangle only, full screen on the first paint and on a screen change; (b) the full screen on every move.
  Default: (a). The bars are opaque and repaint themselves, so (a) saves about 40% of the SD reads and SPI writes per notch.
  Answer: (a). The bars are opaque and repaint themselves, so (a) saves about 40% of the SD reads and SPI writes per notch. (default applied automatically)
- Q4 — Sample wallpapers: (a) `dbt` stages `assets/wallpapers/*.png` at the panel size, one original sample shipped; (b) nothing shipped, docs explain `dbt img convert`.
  Default: (a). The board check and new users need one image on the card; staging goes through the existing `stage_sd_assets`, so flash stays minimal.
  Answer: (a). The board check and new users need one image on the card; staging goes through the existing `stage_sd_assets`, so flash stays minimal. (default applied automatically)
- Q5 — The Settings panel without an SD: (a) hidden; (b) shown with only "None".
  Default: (a). The files live on SD, and the launcher already falls back to plain when the card is gone.
  Answer: (a). The files live on SD, and the launcher already falls back to plain when the card is gone. (default applied automatically)
- Q6 — Icons over the wallpaper are opaque squares in the theme background: (a) accept; (b) add transparency.
  Default: (a). Transparency changes the `.dr` format and the icon pipeline (ICONS-02), out of scope.
  Answer: (a). Transparency changes the `.dr` format and the icon pipeline (ICONS-02), out of scope. (default applied automatically)
- Q7 — The carousel label band: (a) keep the full-width `th->bg` band; (b) shrink it to the text width.
  Default: (a). Unchanged code, and it guarantees the label stays readable.
  Answer: (a). Unchanged code, and it guarantees the label stays readable. (default applied automatically)
- Q8 — Design record: (a) an addendum to ADR 054; (b) a new ADR 055.
  Default: (a). No new mechanism beyond a pref key and an SD path, so the CLAUDE.md ADR count does not change.
  Answer: (a). No new mechanism beyond a pref key and an SD path, so the CLAUDE.md ADR count does not change. (default applied automatically)
- Q9 — One wallpaper for every theme, or one per theme: (a) one; (b) per theme.
  Default: (a). That is what the need states; readability comes from the opaque, themed bars, label and icons.
  Answer: (a). That is what the need states; readability comes from the opaque, themed bars, label and icons. (default applied automatically)
- Q10 — The "No apps found" screen: (a) plain, as today; (b) also shows the wallpaper.
  Default: (a). It is a diagnostic screen; leaving it alone keeps the change minimal.
  Answer: (a). It is a diagnostic screen; leaving it alone keeps the change minimal. (default applied automatically)
