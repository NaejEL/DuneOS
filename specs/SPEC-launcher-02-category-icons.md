Status: APPROVED
Blocking questions: none
Files scope: assets/icons/cat_*.png, apps/user/launcher/launcher.c, apps/user/launcher/launcher_model.c, tests/host/test_launcher_model.c, tests/host/Makefile, tools/dbt/tests/*.py
Depends on: #73 app-icons (merged)
Priority: medium (UX: category screen shows placeholder initials today)

# SPEC-launcher-02 — Per-category icons on the launcher category screen

## Context
The launcher's category screen (`apps/user/launcher/launcher.c:220-234` `sync_view()`) draws placeholder initials because it passes a NULL icon provider to the shared coverflow carousel; the app-screen branch (`:229-230`) passes `launcher_icon` and gets real icons. The app-icon pipeline is complete and proven on the CardPuter: `assets/icons/*.png` (git-tracked) and per-app `icon.png` are converted to 48×48 RGB565 `.dr` (8-byte header, magic `0xD12E`, 4616 bytes) by `tools/dbt/img.py` `convert()`, staged into the image under `/share/icons` by `tools/dbt/flashimg.py` `_install_default_icons()` (`:555-577`, called `:510`), and loaded/blitted at runtime by the carousel (`sdk/ui/ui_carousel.c:36-51` `draw_at()`), which ALREADY falls back to placeholder initials on a NULL icon_fn or an unreadable `.dr`. Seven 64×64 category PNGs in the project art style already exist at `/tmp/claude-1000/s/321556320967/scratchpad/icons/cat/<slug>.png` for slugs radio, wifi, nfc, tools, utilities, system, games — matching the canonical category token set in `tools/dbt/manifest.py:88` `_CATEGORIES` and `sdk/app/libappmeta.c:189-198` `k_cat_tokens[]`. Category enum: `sdk/app/include/duneos/appmeta.h:27-37` (OTHER=0, RADIO=1, NFC=2, WIFI=3, TOOLS=4, GAMES=5, UTILITIES=6, SYSTEM=7, COUNT=8).

The infrastructure is already in place — this is "stop passing NULL on the category screen" + "drop 7 PNGs into assets/icons/", not new plumbing. No ABI bump; kernel untouched; no dbt code change for staging.

## Scope
- Add the 7 category PNGs to the repo under `assets/icons/` as `cat_<slug>.png` (copied/renamed from the off-repo files; the `_preview_cats.png` is excluded). They are auto-converted to `/share/icons/cat_<slug>.dr` by the existing `_install_default_icons()`.
- In `launcher.c`, add a `category_icon(int idx, void *ctx)` provider that maps carousel item idx → `s_lm.cat_id[idx]` → slug → `/share/icons/cat_<slug>.dr`, returns that path if the category has an asset, else NULL. Pass it in the CATS branch of `sync_view()` (`:225`) in place of the current NULL. Leave the app-screen branch unchanged.
- The category→slug table in `launcher.c` must stay in sync with `manifest.py` `_CATEGORIES` / `libappmeta.c` `k_cat_tokens[]`; tie it with a `_Static_assert` on `APPMETA_CAT_COUNT` and a comment citing both sources.
- Keep OTHER and any missing-asset category rendering initials (non-breaking, guaranteed by the carousel's existing fallback).

## Decisions (open questions resolved with planner defaults)
- Q1 → flat `assets/icons/cat_<slug>.png` → `/share/icons/cat_<slug>.dr` (reuses the existing glob, zero dbt change, namespaces away from per-app icon names).
- Q2 → a small static category→slug table in `launcher.c` with a `_Static_assert` and a comment citing `manifest.py`/`libappmeta.c` (avoids an SDK API addition; matches existing label duplication in `launcher_model.c`; covered by the mapping test).

## Acceptance criteria
- [ ] AC1 — The 7 files `assets/icons/cat_radio.png cat_nfc.png cat_wifi.png cat_tools.png cat_games.png cat_utilities.png cat_system.png` exist and are git-tracked (`git ls-files assets/icons/cat_*.png` lists exactly 7). `_preview_cats.png` is not added.
- [ ] AC2 — A pytest in `tools/dbt/tests/` runs `img.convert()` (entering via `dbt` modules with `PYTHONPATH=tools`, NOT shelling `tools/dbt.py`) on each of the 7 `assets/icons/cat_*.png` into `tmp_path` and asserts each output is a valid `.dr`: header magic `0xD12E`, width 48, height 48, fmt 0, total size 4616 bytes.
- [ ] AC3 — A pytest invokes `flashimg._install_default_icons(<tmp staging>)` via the `dbt` modules and asserts `<staging>/share/icons/cat_<slug>.dr` exists for all 7 slugs, reading only the tracked `assets/icons/` source (never a gitignored staging artefact).
- [ ] AC4 — A host C test (extend `tests/host/test_launcher_model.c`, built by `tests/host/Makefile`) exercises the launcher category→filename mapping: for each of RADIO/NFC/WIFI/TOOLS/GAMES/UTILITIES/SYSTEM it yields `cat_<slug>` whose slug equals the matching `_CATEGORIES`/`k_cat_tokens[]` entry; for `APPMETA_CAT_OTHER` and any out-of-range value it yields no icon name (→ initials). A `_Static_assert` ties the launcher table length to `APPMETA_CAT_COUNT`.
- [ ] AC5 — In `launcher.c` `sync_view()`, the category-screen branch passes a non-NULL icon provider (app-screen branch unchanged); the provider returns NULL for a category whose `.dr` is absent. Verified by a host unit test of the provider logic (miss → NULL) or the AC4 mapping test plus code review that the NULL path reaches the carousel.
- [ ] AC6 — Non-breaking: with the 7 PNGs absent, no `cat_*.dr` is staged and the category code path is unchanged (carousel draws initials). Verified by an AC3-style pytest with a filtered/empty source asserting no `cat_*.dr` staged and no error.
- [ ] AC7 — `DUNEOS_ABI_VERSION` in `kernel/duneos_kernel/include/duneos/abi.h` is unchanged (value 4) and `git diff --stat` touches no file under `kernel/` or `arch/`. The launcher app builds clean.
- [ ] AC8 (MANUAL — hardware/screenshot) — On the CardPuter, the category screen shows the correct distinct icon per category and initials for any category lacking an asset; navigation and launch unchanged.

## Out of scope
- Any kernel/HAL/loader/ABI change (no `DUNEOS_ABI_VERSION` bump).
- bspgen-generated files, board YAML, profiles, init.yaml.
- Designing or restyling the icons (the 7 PNGs are delivered).
- Changing the carousel widget load/blit/fallback logic or the app-icon path (`ui_app_icon_path`).
- Adding an OTHER/generic category icon.

## Risks
- Slug drift vs `manifest.py` `_CATEGORIES` / `libappmeta.c` `k_cat_tokens[]` — mitigated by AC4 + `_Static_assert` on `APPMETA_CAT_COUNT`.
- Memory on no-PSRAM CardPuter: each icon is a transient 4608 B malloc in `duneos_image_load_dr`, freed in `draw_at` before the next — one resident at a time, matching the existing app-icon path; no new peak.
- Test hygiene (CLAUDE.md LEG-38): staging pytest must assert against what it builds into `tmp_path` and read only tracked `assets/icons/`, never a gitignored staging artefact; enter via `dbt.*` modules with `PYTHONPATH=tools`, not shell `tools/dbt.py`.
- Icon-name collision: the `cat_` prefix + `_install_default_icons`'s no-overwrite rule makes a per-app icon win; acceptable and unlikely.
