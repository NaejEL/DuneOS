Status: DELIVERED
Blocking questions: none
Files scope: apps/user/launcher/**, sdk/app/libappmeta.c, sdk/app/include/duneos/appmeta.h, apps/user/*/duneos.yaml, tools/dbt/manifest.py, tools/dbt/tests/**, tests/host/Makefile, tests/host/test_launcher_model.c, tests/host/test_appmeta.c, ROADMAP.md, specs/SPEC-launch-01-launcher-categories.md, .github/workflows/ci.yml
Depends on: SPEC-req-01-manifest-requires, SPEC-req-02-keyboard-marker, SPEC-input-03a-browsing-apps-intents
Priority: 2

# SPEC — LAUNCH-01: launcher app categories (category screen, then the app carousel)
## Context
- ROADMAP.md §6bis.6 (`ROADMAP.md:1408-1411`) asks for "a launcher category, per-tool capture storage on SD, and the UI to browse and replay captures". This spec covers only the launcher-category part. It also says the item "Depends on LAUNCH-01 (the manifest `launchable` flag) landing first". That flag is done (`ROADMAP.md:907-930`), so the dependency sentence is out of date. §6ter's "App families" table (`ROADMAP.md:1574-1587`) already sorts the collection into families: Sub-GHz, NFC, WiFi, bus/hardware tools, IR, BLE, GPS, audio, utilities and games.
- Launcher today (`apps/user/launcher/launcher.c`):
  - one flat coverflow carousel (`ui_carousel`) over at most `MAX_APPS` = 32 entries, kept in static arrays `s_names[32][32]`, `s_paths[32][288]` and `s_icon_names[32][32]` (`:48-62`)
  - the scan filters on `has_display` and `launchable` (`:133-134`), and the list stays in readdir order (no sort)
  - SD dirs are scanned first and flash `/bin` only as a fallback (`:85-86`, `:168-181`)
  - the highlighted app's name is stored in `/tmp/.launcher_sel` across a handoff (ADR 031, `:219-240`)
  - BACK on the home screen is a no-op (`:429`)
  - its manifest has `heap_size: 8192` (spawned mode), and dbt computes its stack (ADR 029)
- Navigation already goes through intents: `ui_carousel_intent` (`sdk/ui/ui_carousel.c:137-149`) maps PREV/NEXT/ALT_*/VALIDATE/BACK. `sdk/ui/include/duneos/ui.h` also offers `ui_list_*`.
- Manifest pipeline:
  - `tools/dbt/manifest.py` holds `_KNOWN_FIELDS` and `validate_manifest`. Unknown keys only warn.
  - `builder.py:319-328` embeds the whole dict as JSON in `.duneos_manifest`. ADR 006 means older readers ignore unknown fields.
  - `sdk/app/libappmeta.c` is a flat `strstr` scanner (`json_str`, `json_bool`) that fills `appmeta_t` (`appmeta.h`: name, icon, has_display, launchable, req_*). `appmeta_t` is an SDK struct, not a kernel ABI struct.
  - Host suites: `tests/host/test_appmeta.c`, and `tools/dbt/tests/test_pure_logic.py` (launchable cases at `:74-92`).
- Host tests: `tests/host/Makefile` has a `TESTS` list run by `make -C tests/host test` in CI (`.github/workflows/ci.yml:23`). The pytest count floor is `FLOOR=1004` (`ci.yml:75`) and is raised with each test addition.
- rgkb note n-16eff3ed4250: `appmeta_read()` peak transient heap is about 864 B against the launcher's 8 KiB pool. Anything added to the scan must not raise it noticeably.
- Launcher-visible user apps today (display capability, `launchable` not false): drview, files, gfx_demo, g_shell, i2cscope, nfc_read, radar, settings, snake, subghz_scan, test_requires_psram, tetris, waves, wifi, wifiscan.
- Profiles: `profiles/t-embed-gfx/profile.yaml` puts the GUI apps in flash `/bin`. `profiles/cardputer-contest/profile.yaml` puts them in `apps_sd`. No profile change is needed for categories.

## Scope
1. **Manifest field `category`.** An optional string holding one token from a fixed set:
   - `radio` → "Radio"
   - `nfc` → "NFC"
   - `wifi` → "WiFi"
   - `tools` → "Tools"
   - `games` → "Games"
   - `utilities` → "Utilities"
   - `system` → "System"

   Apps with no category, or with a token the launcher does not know, land in the default category `other` → "Other".
2. **dbt validation.** `category` is a known field. If present, it must be a string from the token set; otherwise dbt fails the build the same way it does for a non-boolean `launchable`.
3. **libappmeta.** `appmeta_read` exposes the category. The value is empty or default when the field is absent.
4. **A pure launcher model**, with no gfx, fd or ESP-IDF dependency, covering:
   - grouping the scanned apps by category
   - category order: the fixed order of item 1, with `other` last; categories with no app are hidden
   - order within a category: app name, case-insensitive, ties kept in scan order
   - the screen/selection state driven by intents
5. **Launcher UI.**
   - Home is a category screen. VALIDATE opens that category's app carousel.
   - In the carousel, BACK returns to the category screen with the same category focused. BACK on the category screen stays a no-op.
   - PREV/NEXT (and ALT_*) move on both screens. On the T-Embed that is the wheel; on the CardPuter, the keyboard through the same intents.
   - The REQ-01/REQ-02 "Run anyway?" prompt and the keyboard badge keep working inside the carousel.
   - After a launched app exits, the launcher reopens in the carousel of that app's category with the app focused (ADR 031 persistence).
   - The statusbar position hint and the MAGIC-04 `+` cap marker stay.
6. **Tag every launcher-visible app under `apps/user/`** (list in Context) with a category. Default mapping, see Q3:
   - `radio`: subghz_scan
   - `nfc`: nfc_read
   - `wifi`: wifi, wifiscan
   - `tools`: i2cscope, waves, radar
   - `games`: snake, tetris
   - `utilities`: files, drview
   - `system`: settings, g_shell, gfx_demo, test_requires_psram
7. **ROADMAP.md.** Update §6bis.6: the launcher-category part is code-complete with its board run open, and the stale "depends on the launchable flag landing first" sentence is corrected. Raise the CI pytest floor by the number of pytest cases added.

## Acceptance criteria
- [ ] AC1 — `tools/dbt/manifest.py` lists `category` in `_KNOWN_FIELDS`, and `validate_manifest` behaves as follows:
  - accepts each of the 7 tokens
  - accepts an absent `category`
  - exits with an error whose message contains `category` for a non-string (e.g. `3`, `true`, `["games"]`) and for an unknown string (e.g. `"game"`)
  - does not print the "unrecognised field" warning for `category`

  Verified by new parametrised cases in `tools/dbt/tests/test_pure_logic.py`, run with `python -m pytest tools/dbt/tests -q`.
- [ ] AC2 — `tests/host/test_appmeta.c` gains cases, built against the shipped `sdk/app/libappmeta.c`:
  - a manifest with `"category":"games"` yields the `games` category
  - an absent field yields the default
  - an unknown token (`"category":"zzz"`) yields the default
  - a `"category"` key that is not a string value yields the default

  Existing name/icon/launchable/requires assertions keep passing. Verified by `make -C tests/host test` exiting 0.
- [ ] AC3 — A new host suite `tests/host/test_launcher_model.c` is listed in `TESTS` in `tests/host/Makefile`. It compiles the shipped launcher model source from `apps/user/launcher/` with `-Wall -Wextra -Werror` and no SDK display/input `.c`. It asserts on constructed app lists:
  - (a) apps are grouped by category
  - (b) non-empty categories come out in the order radio, nfc, wifi, tools, games, utilities, system, other, and an empty category is absent
  - (c) within a category, names are sorted case-insensitively ("snake" before "Tetris"), and equal names keep scan order
  - (d) untagged and unknown-token apps fall into `other`
  - (e) 32 apps (`MAX_APPS`) across all 8 categories are handled without overflow
  - (f) zero apps yields zero categories

  Verified by `make -C tests/host test_launcher_model && ./tests/host/test_launcher_model` exiting 0.
- [ ] AC4 — The same suite drives the navigation state with `duneos_intent_t` values:
  - On the category screen, NEXT/ALT_NEXT and PREV/ALT_PREV move the focus with wrap-around, VALIDATE enters the focused category with the first app focused, and BACK changes nothing.
  - In a carousel, BACK returns to the category screen with the category it came from focused.
  - Given an app name, as read back from the selection file, the model yields that app's category and index. An unknown name yields the category screen with the first category focused.

  Verified as in AC3.
- [ ] AC5 — Every `apps/user/*/duneos.yaml` whose `capabilities` contains `display` and whose `launchable` is not `false` declares a `category` from the token set. A new pytest case enumerates the manifests from the git index (no gitignored path, per the root `conftest.py`) and fails naming any untagged app. Verified by `python -m pytest tools/dbt/tests -q`.
- [ ] AC6 — `.github/workflows/ci.yml` `FLOOR` is raised by exactly the number of unconditional pytest cases this change adds, with a one-line comment in the existing style. Verified by diff inspection, and by the CI host-tests job passing.
- [ ] AC7 — Launcher memory stays frugal on the CardPuter. With `m5stack-cardputer` selected:
  - `apps/user/launcher/duneos.yaml` keeps `heap_size: 8192`
  - `.bss` + `.data` reported by `python tools/dbt.py info` for the launcher grow by at most 256 B compared with origin/main at branch point
  - the dbt-computed `stack_size` embedded in the launcher manifest grows by at most 128 B

  The Builder records both before/after figures in the PR description.
- [ ] AC8 — `idf.py build` passes with no new warning. `python tools/dbt.py buildall` builds the launcher and every tagged app for `m5stack-cardputer` and for `lilygo-t-embed-cc1101` with no new warning. Run from PowerShell on Windows. Verified by the build logs.
- [ ] AC9 — No kernel file and no `abi.h` changes (`git diff --stat origin/main -- kernel/ arch/ main/` is empty), and `DUNEOS_ABI_VERSION` is unchanged.
- [ ] AC10 — `ROADMAP.md` §6bis.6 states that launcher categories are code-complete with the board runs AC11/AC12 open, links this spec, and no longer says the item waits on the `launchable` flag. Per-tool capture storage and the capture browse/replay UI stay listed as open. Verified by reading `ROADMAP.md` §6bis.
- [ ] AC11 — Post-merge board run (LEG-37), CardPuter, `cardputer-contest` profile with its SD apps:
  - boot reaches the category screen showing Tools, Games, Utilities, WiFi and System in that order
  - arrows and Enter open Games, and the carousel shows snake then tetris
  - Esc returns to the category screen with Games focused
  - launching tetris and quitting returns to the Games carousel with tetris focused
  - launching `test_requires_psram`, if deployed, still shows "Run anyway?"
  - no reboot and no stack-overflow report in `klog`
- [ ] AC12 — Post-merge board run, T-Embed, `t-embed-gfx` profile:
  - the wheel moves on the category screen and in each carousel
  - a press enters a category, and the BACK intent returns to the category screen
  - launching wifiscan and exiting returns to the WiFi carousel with wifiscan focused
  - no reboot and no stack-overflow report

## Out of scope
- Per-tool capture storage on SD and the capture browse/replay UI (the rest of §6bis.6).
- Category icons as new assets. Changes to `ui_carousel`'s public API, unless strictly needed and backward compatible.
- Changing the SD-first / flash-fallback scan order (§4quinquies follow-on). Raising `MAX_APPS`.
- Tagging `apps/system/**` or non-display / `launchable: false` apps under `apps/user/` (allowed, not required).
- Kernel, loader, ABI, `boards/**` and every bspgen-generated file. Profiles (`profiles/**`).
- dbt TUI or `dbt system` display of categories.

## Risks
- **Stack (LEG-37).** Adding a category field to `appmeta_t`, or a sort or grouping buffer on the stack, enlarges frames on the `appmeta_read`/draw paths of a launcher whose stack is computed to the worst case (ADR 029, the `noinline` split at `launcher.c:264-267`). AC7 bounds this, and AC11/AC12 must run on both boards.
- **DRAM on the CardPuter.** No PSRAM and an 8 KiB per-app pool. Duplicating the 9 KiB `s_paths` table for a "per-category" view would blow the budget. Grouping must index the existing arrays. AC7's 256 B ceiling enforces this.
- **strstr parsing.** `json_str` matches the first `"category":` anywhere in the manifest JSON. A future nested key with the same name would be misread. AC2 covers a non-string value only.
- **Selection persistence.** `/tmp/.launcher_sel` holds a name. An app renamed or removed between runs must fall back cleanly (AC4) rather than open an empty carousel.
- **Stale builds.** A `.dap` built before this change carries no category and lands in "Other". That is expected, but it can look like a regression during the board run if the SD holds old builds.
- **ID reuse.** "LAUNCH-01" already names the `launchable` flag in ROADMAP §4quinquies and in code comments (`launcher.c:80`, `manifest.py:72`). This can confuse reviewers (see Q1).

## Open questions
- Q1 — The ID LAUNCH-01 is already used for the `launchable` flag (ROADMAP §4quinquies). Options: (a) keep LAUNCH-01 as directed and say "launcher categories" in every new comment and ROADMAP line; (b) renumber to LAUNCH-02.
  Default: (a). The caller fixed the spec file name. New text always says "LAUNCH-01 (categories)" so it cannot be mistaken for the flag.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Name and placement of the default category. Options: (a) a separate "Other", always last and shown only when non-empty; (b) fold untagged apps into "Utilities".
  Default: (a). It keeps the need's seven categories intact, and makes untagged or third-party apps visible instead of mislabelled.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Category of apps the need does not classify: gfx_demo (display self-test, no input), radar (LD2450 sensor on Grove), waves (VCD viewer), g_shell, test_requires_psram.
  Default: the mapping in Scope item 6. gfx_demo and test_requires_psram are diagnostics → `system`. radar and waves are bus/sensor tools → `tools`. g_shell → `system`.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Token set and labels. Options: (a) the seven lowercase tokens with labels Radio/NFC/WiFi/Tools/Games/Utilities/System; (b) compound labels such as "Radio/Sub-GHz" and "Tools/Bus".
  Default: (a). Short labels fit the 240×135 CardPuter panel. "Radio" also covers later IR/nRF24 tools without renaming.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — How dbt treats an unknown category token. Options: (a) build error; (b) warning only.
  Default: (a), consistent with `launchable` type checking and catching typos at build time. The launcher still maps unknown tokens to "Other" (AC2), so a future token does not break older launchers.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — Whether to skip the category screen when only one category is non-empty. Options: (a) always show it; (b) skip it.
  Default: (a). One navigation model on every board and profile, and fewer model states to test.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q7 — How the category screen is rendered. Options: (a) reuse `ui_carousel` with no icon (placeholder initial); (b) `ui_list`; (c) new category icons.
  Default: (a) or (b) at the Builder's choice, with no new assets. Either is intent-driven and already linked or available in libui. Icons are out of scope.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q8 — Whether the new manifest field needs an ADR. Options: (a) none, since ADR 006 already covers additive manifest fields, and the field is documented in `manifest.py`'s `_KNOWN_FIELDS` comment and in ROADMAP; (b) a short ADR.
  Default: (a). Like `icon` and `launchable`, it is a UI hint with no kernel or ABI effect.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q9 — Whether non-launcher-visible apps (bqinfo, tests, CLI tools) must be tagged. Options: (a) not required; (b) tag every `apps/user` manifest.
  Default: (a). They never reach the launcher, so a tag would be unverifiable noise. AC5 checks only launcher-visible apps.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).

Notes for the caller:
- Code was read from `/tmp/claude-1000/s/321556320967/scratchpad/wt-main` at origin/main `0c22be1`. The rgkb index was fresh, and note n-16eff3ed4250 was used for the appmeta heap figure.
- The most relevant files:
  - `/tmp/claude-1000/s/321556320967/scratchpad/wt-main/apps/user/launcher/launcher.c`
  - `/tmp/claude-1000/s/321556320967/scratchpad/wt-main/sdk/app/libappmeta.c`
  - `/tmp/claude-1000/s/321556320967/scratchpad/wt-main/sdk/app/include/duneos/appmeta.h`
  - `/tmp/claude-1000/s/321556320967/scratchpad/wt-main/sdk/ui/include/duneos/ui_carousel.h`
  - `/tmp/claude-1000/s/321556320967/scratchpad/wt-main/tools/dbt/manifest.py`
  - `/tmp/claude-1000/s/321556320967/scratchpad/wt-main/tests/host/Makefile`
  - `/tmp/claude-1000/s/321556320967/scratchpad/wt-main/.github/workflows/ci.yml`
  - `/tmp/claude-1000/s/321556320967/scratchpad/wt-main/ROADMAP.md`
