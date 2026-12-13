Status: DELIVERED
Blocking questions: none
Files scope: sdk/ui/ui_carousel.c, sdk/ui/include/duneos/ui_carousel.h, apps/user/launcher/launcher.c, apps/user/launcher/launcher_model.c, apps/user/launcher/launcher_model.h, apps/user/splash/splash.c, boards/m5stack-cardputer/etc/splash/config.yaml, boards/lilygo-t-embed-cc1101/etc/splash/config.yaml, profiles/cardputer-default/profile.yaml, profiles/cardputer-full/profile.yaml, profiles/cardputer-net/profile.yaml, profiles/t-embed-default/profile.yaml, profiles/t-embed-gfx/profile.yaml, tools/dbt/flashimg.py, tools/dbt/system.py, tools/dbt/cli.py, tools/dbt/deploy.py, tools/dbt/ci_matrix.py, tools/dbt/tests/*.py, tests/host/*.c, tests/host/Makefile, tests/host/.gitignore, apps/user/launcher/duneos.yaml, .github/workflows/ci.yml, docs/adr/023-app-icon-assets.md, docs/adr/README.md, docs/dev/dbt/system-images.md, docs/dev/sdk/graphics.md, docs/dev/architecture.md, docs/user/*.md, ROADMAP.md, CLAUDE.md, .duneos_board, .duneos_idf, .duneos_port
Depends on: SPEC-sd-01-shared-spi-cs
Priority: 2

# SPEC — ASSETS-01: flash minimal, images and non-essential apps on SD

## Context

ROADMAP, milestone "Finished Xtensa product", item 6 "Flash minimal, assets on SD": `.dr` images and non-essential apps move to SD. Flash keeps only the boot-critical pieces: the board shell, splash, launcher, the input/battery/log/wifi daemons, settings, and the small `bin/` commands (`reboot` and `usbmode` included). Flash must still work on its own with no SD. `t-embed-gfx` must fit its 1 MiB sysbin again, by this rebalancing, not a larger `_SYSBIN_SIZE`. Item 7 (T-Embed SD reliability) is SPEC-sd-01-shared-spi-cs; this spec depends on it.

Facts checked in the tree (origin/main 58082bb):
- Sysbin is a 1 MiB LittleFS image (`tools/duneos-bspgen.py` `_SYSBIN_SIZE = 0x100000`), 4096-byte blocks (`tools/dbt/flashimg.py`), mounted at `/`. SD is optional, at `/sd`.
- `_stage()` (`flashimg.py`) puts images in flash three ways: each `apps_flash` app's `icon.dr` → `/share/icons/<icon>.dr`; `boards/<board>/etc/` → `/etc/` with every PNG converted to a panel-scaled `.dr` (`_convert_etc_pngs`, incl. both boards' `etc/splash/logo.png`, for every profile of the board); `assets/icons/*.png` (`application` + 7 `cat_*`) → 48×48 `.dr` (4616 B each) under `/share/icons` (`_install_default_icons`).
- A 4616 B `.dr` takes at least two 4 KiB blocks; a 320×170 RGB565 logo is ~108 KB (27 blocks). Estimate: ~15 icons cost ~120 KiB of sysbin vs ~69 KB raw.
- The image build is honest (`_create_image()` catches `LFS_ERR_NOSPC`), the other gates are not: `system.compute_image_sizes()`/`report_sizes()` add raw ELF sizes, ignoring icons, `/etc` and block rounding; `system.check_profile()` has no size check; CI `profile-check` runs only `system check`; `apps-build` runs `system size` as a report, not a gate; `build_profiles` picks one profile per board (`ci_matrix.py`), so `t-embed-gfx` is never built or packed in CI.
- Icon lookup `ui_app_icon_path()` (`sdk/ui/ui_carousel.c`): (1) `.dr` next to the `.dap`, (2) `/share/icons/<icon>.dr`, (3) `/share/icons/application.dr`. Category screen builds `/share/icons/cat_<slug>.dr` without an existence check (`apps/user/launcher/launcher.c`). The carousel draws initials when it can't read a `.dr` (SPEC-launcher-02).
- `dbt system deploy` (`tools/dbt/cli.py`) deploys `apps_sd` via `deploy_single()`, which already puts `<name>.dr` next to each SD `.dap` (`tools/dbt/deploy.py`); it returns early when `apps_sd` is empty.
- Splash reads `logo:` from `/etc/splash/config.yaml`; both boards set `logo: /etc/splash/logo.dr`; missing/failed logo → procedural mark (SPLASH-01).
- Loader scan order is `/bin`, `/sd/bin`, `/sd/apps` (`loader.c` `s_scan_dirs`). The launcher differs: it scans `/sd/apps` and `/sd/bin`, and `/bin` only when the SD scan finds no launchable app (`launcher.c`). So a flash app such as settings disappears from the launcher as soon as any SD app exists.
- Profiles conflicting with the owner rule: `cardputer-full` keeps `settings` on SD; `t-embed-gfx` keeps `gfx_demo`, `waves`, `snake`, `tetris`, `wifi`, `wifiscan`, `bqinfo`, `bqprov` in flash with an empty `apps_sd`; `t-embed-default` keeps `hello_world` and `test_exit` in flash.

## Scope

1. **Icon resolution, SD first.** Per-app and category icon lookups try `/sd/share/icons/<name>.dr` before `/share/icons/<name>.dr`. The `.dr` next to the `.dap` stays first. `application.dr` is the generic fallback, SD first then flash. A category with no `.dr` anywhere yields NULL → initials.
2. **Launcher lists flash and SD apps together.** Launchable apps from `/sd/apps`, `/sd/bin` and `/bin` in one list, de-duplicated by display name. `launchable: false` and the display-capability filter still exclude splash, launcher and daemons.
3. **Splash logo on SD.** Both boards' `etc/splash/config.yaml` point `logo:` at `/sd/etc/splash/logo.dr`. Flash holds no logo; no SD → procedural mark.
4. **dbt staging rules.** Sysbin staging puts no `.dr` in flash except `/share/icons/application.dr` and the 7 `/share/icons/cat_<slug>.dr` (owner answer Q2). Per-app icons of `apps_flash` apps and board `etc/` images (PNG→`.dr`) go to the SD tree, written by `dbt system deploy` under `<sd>/share/icons/` and `<sd>/etc/...` (same relative path). `system deploy` writes them even when `apps_sd` is empty. Text files under `etc/` stay in flash.
5. **Honest fit check.** `dbt system size` reports sysbin usage in LittleFS blocks for the exact tree `_stage()` produces, with `_create_image()`'s geometry, and exits non-zero on overflow or below the margin. The CI apps-build job turns it into a gate. Every image profile of a kernel board, `t-embed-gfx` included, gets a block-accurate pack check in CI.
6. **Profile rebalance.** `cardputer-default`, `cardputer-full`, `cardputer-net`, `t-embed-default`, `t-embed-gfx` keep in `apps_flash` only: board shell, splash, launcher, input/battery/log/wifi daemons, settings, the `wifi` app, `bqinfo`/`bqprov` on boards that declare the BQ27220, and `apps/system/bin/*` (owner answers Q6, Q7). Everything else moves to `apps_sd`. Every profile packs with the Q3 margin.
7. **Docs in the same change:** ADR 023 addendum on the search path; `docs/dev/dbt/system-images.md`, `docs/dev/sdk/graphics.md`, `docs/dev/architecture.md`; user docs if they describe the SD layout; ROADMAP item 6 ticked; every CLAUDE.md `/share/icons` mention corrected.

## Acceptance criteria

- [ ] AC1 — **Icon lookup order.** A host test in `tests/host/` (built by its Makefile) with a stubbed file-existence check asserts: (a) adjacent `x.dr` wins; (b) without it, `/sd/share/icons/<icon>.dr` beats `/share/icons/<icon>.dr`; (c) without SD copy, `/share/icons/<icon>.dr`; (d) with neither, `/sd/share/icons/application.dr` then `/share/icons/application.dr`; (e) nothing → false. Mutation check: swapping the SD and flash steps fails the test.
- [ ] AC2 — **Category icons.** A host test asserts the category provider returns the SD path when present, the flash path when only that exists, NULL otherwise.
- [ ] AC3 — **Launcher merge.** A host test of the launcher's discovery logic over a stubbed directory listing: apps in both `/sd/apps` and `/bin` all listed; a display name present in both appears once; no SD (opendir fails) still lists `/bin` apps; `launchable: false` never appears.
- [ ] AC4 — **Splash config.** Both boards' `etc/splash/config.yaml` contain `logo: /sd/etc/splash/logo.dr`; a pytest reads the two tracked files.
- [ ] AC5 — **Flash staging carries no images.** A pytest calls `flashimg._stage()` on a `tmp_path` tree (app with `icon.dr`, board `etc/splash/logo.png` + `config.yaml`, tracked `assets/icons/*.png`) and asserts: no `*.dr` except `share/icons/application.dr` and the 7 `share/icons/cat_<slug>.dr`, no `*.png`, `etc/splash/config.yaml` present. Entry through `dbt` modules with `PYTHONPATH=tools`; no subprocess to `tools/dbt.py`; no gitignored path read.
- [ ] AC6 — **SD deploy writes the assets.** A pytest runs the `system deploy` path against a `tmp_path` SD root and a constructed profile with empty `apps_sd`, and asserts valid `.dr` (magic `0xD12E`) at `<sd>/share/icons/<icon>.dr` for each iconed `apps_flash` app, `<sd>/etc/splash/logo.dr`; and that `<sd>/init.yaml` is still written.
- [ ] AC7 — **Existing test updated, not deleted.** `tools/dbt/tests/test_launcher_category_icons.py` still asserts the 7 category icons are staged in flash and still checks the 7 conversions (magic, 48×48, 4616 B). `pytest tools/dbt/tests -q` passes.
- [ ] AC8 — **Block-accurate size.** A pytest builds a `tmp_path` staging tree whose raw total is below capacity but whose 4096-byte LittleFS packing does not fit: the `dbt system size` check reports overflow and returns non-zero; a tree that packs reports used/total blocks from `_create_image()`'s geometry.
- [ ] AC9 — **Margin enforced.** A pytest asserts non-zero when free space is below the Q3 margin; the constant is defined once and used by both the check and its message.
- [ ] AC10 — **CI gates every image profile.** `.github/workflows/ci.yml` runs the block-accurate check as a failing step for every profile of every board in `kernel_boards`, `t-embed-gfx` included. A pytest asserts the derived matrix covers every such profile in the pack gate.
- [ ] AC11 — **Profiles follow the owner rule.** A pytest reads tracked `profiles/*/profile.yaml`: for the five profiles above, every `apps_flash` entry is an app under `apps/system/` or one of `splash`, `launcher`, `settings`, `wifi`, `bqinfo`, `bqprov`; `settings` is in `apps_flash` of `cardputer-full` and `t-embed-gfx`; `reboot` and `usbmode` are in `apps_flash` of every non-recovery profile with a shell. `dbt system check --profile <p>` passes for all `check_profiles`.
- [ ] AC12 — **t-embed-gfx fits.** With every app built, the AC10 CI step passes for `t-embed-gfx` with packed usage under `1 MiB − margin`; `dbt system flash --profile t-embed-gfx` passes "Creating LittleFS image" without the no-fit message.
- [ ] AC13 — **No kernel or ABI change.** `DUNEOS_ABI_VERSION` unchanged; nothing under `kernel/`, `arch/`, `lib/elf/`, `main/` or any bspgen-generated file touched.
- [ ] AC14 — **Builds.** `buildall` builds `launcher`, `splash`, `settings` with no new warning.
- [ ] AC15 — **Docs in sync.** ADR 023 addendum states the new order; `docs/dev/dbt/system-images.md` documents the SD asset tree and the honest size check; `grep -rn "/share/icons" docs CLAUDE.md ROADMAP.md` has no contradicting statement; ROADMAP item 6's first two boxes ticked, the third only after AC12.
- [ ] AC16 (MANUAL, hardware) — The `Delivered when:` run, both boards, with and without SD; not before SPEC-sd-01-shared-spi-cs has merged.

## Out of scope

The T-Embed SD CS fix (SD-01); any kernel/loader/HAL/VFS change including `s_scan_dirs`; any ABI change; growing `_SYSBIN_SIZE` or any partition; bspgen-generated files and `board.yaml`; recovery profiles and non-graphical boards' profiles beyond passing the new gate; wallpapers (only their future location `/sd/share/...` is fixed here); the `.dr` format, `img.convert()`, the carousel blit/initials code and the procedural mark; slow app loads with SD mounted (backlog); the TUI size bars beyond keeping their tests green.

## Risks

- **Launcher RAM on the CardPuter (no PSRAM):** merging `/sd` and `/bin` scans more manifests and may hit `MAX_APPS`; cap reporting (MAGIC-04) must stay honest; launcher stack/heap must not grow (~50-80 KiB kernel heap free).
- **Boot timing:** splash reads a 108 KB logo from SD; on the T-Embed SD reads are slow and share SPI2 with the display. Fallback to the procedural mark is intended but must not block the `after: splash` handoff.
- **Duplicate apps** in `/bin` (old image) and SD (new deploy): the merge lists one; which runs depends on Q1.
- **Mixed versions:** a stale SD icon for a flash app is not covered by the fallback chain.
- **The fit gate turns red** until the rebalance lands: both in the same PR.
- **CI cost:** packing every profile needs its apps built (`littlefs-python`, `pillow` already pinned in `tools/constraints.txt`).
- **LEG-38 / CLAUDE.md test traps:** tests build their own partitions/ELFs/staging under `tmp_path`, never read `build/` or `boards/*/partitions.csv`, never shell out to `tools/dbt.py`. Commit before measuring.
- **SD-01 dependency:** T-Embed hardware validation is meaningless before the CS fix; moving its games to SD makes daily use depend on it.
- **LEG-37:** launcher and splash change their I/O paths on the boards → two-board run required.

## Open questions

- Q1 — An app with the same display name in `/bin` and on SD: which copy does the launcher list and launch?
  Default: the flash copy, matching the loader's `/bin`-first order and the init rule "flash entry wins".
  Answer: flash copy wins (default).
- Q2 — Which images stay in flash: only `application.dr` (~8 KiB), `application.dr` + the 7 category icons (~64 KiB), or none?
  Default: only `application.dr`; categories fall back to initials without SD.
  Answer: `application.dr` and the 7 category icons stay in flash (owner, 2026-12-13).
- Q3 — Free-space margin for the fit gate: 10 % of the block count, a fixed 64 KiB, or zero?
  Default: 10 % of the block count.
  Answer: 10 % of the block count (default).
- Q4 — SD asset roots: `/sd/share/icons/` + `/sd/etc/<same relative path>`, or everything under `/sd/share/`?
  Default: `/sd/share/icons/` for icons and `/sd/etc/<same relative path as boards/<b>/etc>` for board images (mirrors flash one-to-one).
  Answer: default.
- Q5 — New `assets_sd:` profile key, or derive assets from existing keys?
  Default: derive them (manifest `icon:` of every profile app + `assets/icons/` + `boards/<board>/etc/**/*.png`); no schema change.
  Answer: derive them, no new key (default).
- Q6 — `bqinfo`, `bqprov` (T-Embed BQ27220 tools) and `hello_world`, `test_exit` (`t-embed-default`): SD, or flash as maintenance tools?
  Default: SD.
  Answer: `bqinfo` and `bqprov` stay in flash on boards with the BQ27220; `hello_world` and `test_exit` go to SD (owner, 2026-12-13).
- Q7 — Does the `wifi` app follow `wifi_daemon` into flash, since settings' Network panel hands off to it?
  Default: no, `wifi` goes to SD; settings handles a missing `wifi` like any failed launch.
  Answer: the `wifi` app stays in flash (owner, 2026-12-13).
- Q8 — How does CI pack every profile when `build_profiles` builds one per board?
  Default: build, per kernel board, the union of all its profiles' apps, then pack each profile.
  Answer: default (build the union per board, pack each profile).

## Board run (post-merge)

Owner decision 2026-12-13: this spec merges on green CI; the board run below is done afterwards in a grouped hardware session and recorded in the spec's ROADMAP row, which stays "board run open" until then. It is **not** an acceptance criterion of the build cycle: the verifier does not wait for it and must not fail the cycle for its absence. Criteria above marked hardware or MANUAL are this same run: the verifier reports them as pending, never as failed.

- [ ] MANUAL (post-merge) — on both the M5Stack CardPuter and the LilyGo T-Embed CC1101, each flashed with its graphical profile (cardputer-full, t-embed-gfx) and an SD card prepared by `dbt system deploy`: (a) with the card, splash shows the board logo read from the SD, the launcher shows the per-app and category icons read from the SD, and it lists the SD apps and the flash-resident launchable apps (settings) together; (b) with the card removed, the same image boots to the launcher, splash draws the procedural mark, settings is listed with `application.dr` (or initials) and categories keep their flash icons, and the shell answers `reboot` and `usbmode`.
