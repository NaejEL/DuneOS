Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/include/duneos/abi.h, CHANGELOG.md, tools/dbt/release.py, tools/dbt/cli.py, tools/dbt/manifest.py, tools/dbt/builder.py, tools/dbt/qemu.py, tools/dbt/flashimg.py, tools/dbt/tests/test_release*.py, profiles/cardputer-release/profile.yaml, profiles/t-embed-release/profile.yaml, apps/user/*/duneos.yaml, docs/dev/release.md, docs/dev/dbt/overview.md, docs/dev/dbt/system-images.md, docs/dev/abi.md, mkdocs.yml, ROADMAP.md, .github/workflows/ci.yml, .github/workflows/docs.yml, tools/dbt/ci_matrix.py, tools/dbt/tests/test_ci_matrix.py, tools/dbt/system.py, tools/dbt/tests/*.py
Depends on: none
Priority: 2
Delivered when: the owner runs `dbt release` for `cardputer-release` and `t-embed-release`, erases each board and writes the produced merged `.bin` at offset 0x0 with esptool, and both boards boot to the launcher with `DuneOS 0.5.0 (ABI v5)` in klog, with no reboot loop, watchdog or stack-watchpoint report; then copying the catalogue `.dap` files onto an SD card makes them appear in the launcher.
Verified: factory-run-20261213-015906

# SPEC — RELEASE-01: a single version source, a changelog, and `dbt release` (merged flash image, ESP Web Tools manifest, `.dap` catalogue)

## Context

The owner wants novices and "try it without effort" users to flash a minimal CardPuter or T-Embed image from a browser and download `.dap` apps to copy onto an SD card, with no toolchain. Today none of that exists:

- **Version discipline (LEG-23, `ROADMAP.md`, TODO).** No git tag, no `VERSION`, no `CHANGELOG`. The only version is `DUNEOS_VERSION_STRING "0.5.0"` at `kernel/duneos_kernel/include/duneos/abi.h:34`, next to `DUNEOS_ABI_VERSION 5`; `main/main.c:168` prints both at boot. The minor number has followed the ABI (0.3.0 with ABI 3, 0.5.0 with ABI 5). `CMakeLists.txt` sets no `PROJECT_VER`, so the app descriptor version falls back to `git describe`, which `flashimg.warn_if_kernel_is_stale()` (`tools/dbt/flashimg.py:164`) relies on.
- **Full-image install ("Route B", Phase 25.10 in `ROADMAP.md`).** Missing: "the merge into a single distributable `.bin`, a documented one-liner, a release artefact". `dbt system flash` writes only the sysbin LittleFS image (`flashimg.cmd_flashimg`); the kernel is built by `dbt flash kernel` into `build/`. Pure layout logic exists for QEMU: `qemu.parse_flash_args()` and `qemu.compose_flash_image()` (`tools/dbt/qemu.py:661`) read `build/flash_args` into a 0xFF-filled image; `_write_flash_image()` (`:892`) adds sysbin at `flashimg._get_sysbin_offset()`.
- **Partition layout** (bspgen): nvs at 0x9000, factory at 0x10000 (0x180000), sysbin right after (0x100000, 1 MiB), `userdata` for the rest, mounted at `/data` with `format_if_mount_failed = true` (`vfs.c:179`).
- **Apps are built per board**, not just per arch: the builder writes the arch into the embedded manifest (`builder.py:323`) and every `dbt build` regenerates the board's `_board.h`. One `.dap` is valid for one board, so the catalogue is split by board.
- **Manifests have no description field** (`_KNOWN_FIELDS`, `tools/dbt/manifest.py:46-83`).
- **Profiles.** `cardputer-default` has no launcher in flash (home is `g_shell` from SD); `cardputer-full` has the launcher plus coreutils in flash and user apps on SD; `t-embed-gfx` has launcher and user apps in flash with `apps_sd: []` (and currently overflows its sysbin). CI packs only the profile with the most apps per board (`ci_matrix.py:135-145`); every profile goes through `dbt system check`.
- **Pages.** `.github/workflows/docs.yml` publishes MkDocs with `actions/deploy-pages`, each deployment replacing the whole site (shapes RELEASE-02).
- CLAUDE.md lessons: tests never invoke `tools/dbt.py` (use `dbt.cli.main()`); never read gitignored files (`.duneos_board`, `boards/*/idf_target.txt`, `partitions.csv`, `build/`) — the root `conftest.py` enforces it; commit before measuring; raise CI's `FLOOR` by the tests added; docs in the same change.
- Related: SPEC-assets-01-flash-minimal-sd-assets moves images and non-essential apps to SD and fixes the launcher so it lists `/bin` and SD apps together. The release profiles here follow the same flash-minimal rule.

**Split.** This is **RELEASE-01**: version source, changelog, release profiles, the `dbt release` verb (merged image, Web Tools manifest, `.dap` catalogue) and its tests. **RELEASE-02** (follow-up, not drafted): the `v*`-triggered GitHub Actions workflow, the GitHub Release, same-origin publishing on Pages, the web flasher page with `<esp-web-install-button>`, switching `docs/user/flashing.md`, and the first tag `v0.5.0`.

## Scope

1. **Single version source.** `DUNEOS_VERSION_STRING` in `abi.h` stays the only place the literal is written; `dbt release`, the Web Tools manifest and the catalogue index read it from there. Tags are `v<DUNEOS_VERSION_STRING>`. Version rule (owner answer Q1): the minor number equals `DUNEOS_ABI_VERSION`; the patch number counts releases with no ABI change.
2. **`CHANGELOG.md`** at the repo root, with `Unreleased` and `0.5.0` sections.
3. **`docs/dev/release.md`** in the `mkdocs.yml` nav: version rule, cutting a tag, what `dbt release` produces, flashing a merged `.bin` with esptool at offset 0.
4. **Two release profiles**, `cardputer-release` and `t-embed-release` (owner answer Q2): flash-minimal — `apps_flash` holds only the board shell, splash, launcher, the input/battery/log/wifi daemons that board's validated profile already starts, settings, the `wifi` app, `bqinfo`/`bqprov` on the T-Embed, and the `apps/system/bin/*` commands (`reboot`, `usbmode` included); `init_flash` is the matching subset of the board's hardware-validated init (`cardputer-full`, `t-embed-gfx`); no `apps_sd`, no `init_sd`. Every other user app is shipped in the catalogue. Each passes `dbt system check` and packs into its sysbin.
5. **New verb `dbt release --profile <p> [--out <dir>] [--tag <vX.Y.Z>]`**, one profile per run. Builds the kernel and the profile's sysbin, then writes to `<out>/<board>/`: `duneos-<board>-v<version>.bin` (bootloader, partition table, app from `flash_args`, sysbin at its offset, merged from offset 0); `manifest.json` (ESP Web Tools); `apps/<name>.dap` + `apps/index.json` + `apps/index.md`; `SHA256SUMS`.
6. **Optional `description` manifest field**, dbt only, stripped before embedding; every catalogued app gets one.
7. pytest tests with fakes, CI floor raised, docs and LEG-23 row updated.

## Acceptance criteria

- [ ] AC1 — `DUNEOS_VERSION_STRING` is defined once, in `abi.h`; `DUNEOS_ABI_VERSION` unchanged (5). `tools/dbt/tests/test_release_version.py`: (a) the dbt version reader applied to the tracked `abi.h` (from the git index) returns `"0.5.0"`; (b) on fake text with the macro missing or malformed it raises a named error; (c) no tracked file under `tools/`, `.github/`, `profiles/`, nor `CMakeLists.txt` or `mkdocs.yml`, contains that version literal; (d) the version's minor number equals `DUNEOS_ABI_VERSION` read from the same `abi.h` (Q1 rule, so a future ABI bump without a version bump goes red).
- [ ] AC2 — `CHANGELOG.md` has `## [Unreleased]` and `## [<DUNEOS_VERSION_STRING>]` headings; a test in `test_release_version.py` checks it against AC1's version.
- [ ] AC3 — `docs/dev/release.md` exists, is in `mkdocs.yml` `nav:`, states the tag rule, the version↔ABI rule, the `dbt release` command and the esptool command writing the merged `.bin` at 0x0. `mkdocs build --strict` exits 0.
- [ ] AC4 — With `PYTHONPATH=tools`, `dbt.cli.main(["release", "--help"])` exits 0 and mentions `--profile`, `--out`, `--tag` (pytest, never `tools/dbt.py`).
- [ ] AC5 — Tag consistency: `--tag` different from `"v" + DUNEOS_VERSION_STRING`, or no `CHANGELOG.md` heading for the version → non-zero exit naming both values **before any build starts**. pytest on the decision function with injected values, plus a CLI test whose fake build steps fail the test if called.
- [ ] AC6 — Board guard: the profile's board differs from the active board → refuse before building, non-zero (same rule as `dbt qemu`, `qemu.py:925`); never writes `.duneos_board`. pytest on the decision function with injected values; no gitignored file read.
- [ ] AC7 — Merged image, `tools/dbt/tests/test_release_image.py` on `(offset, bytes)` pairs from fake `flash_args` + fake blobs + fake sysbin: (a) starts at offset 0, length = `max(offset + len)` (ends at the end of sysbin, not covering `userdata`); (b) bytes identical to each source part; (c) gaps are 0xFF; (d) overlapping parts raise; (e) a part past the flash size declared in `flash_args` raises. Prefer sharing `qemu.compose_flash_image` over a second implementation.
- [ ] AC8 — Web Tools manifest, `test_release_manifest.py`: `name` names DuneOS and the board; `version` = `DUNEOS_VERSION_STRING`; `new_install_prompt_erase: true`; `builds` has exactly one entry with `chipFamily` from the board's IDF target (`esp32s3` → `"ESP32-S3"`) and `parts` = `[{"path": "duneos-<board>-v<version>.bin", "offset": 0}]` (relative path). An unsupported target is refused with a named error (fake value; `idf_target.txt` never read).
- [ ] AC9 — Output layout: the packaging step on a fake build tree in `tmp_path` (fake `flash_args`, binaries, sysbin, `.dap` files with embedded manifests) produces exactly the `.bin`, `manifest.json`, `apps/index.json`, `apps/index.md`, the catalogue `.dap` files and `SHA256SUMS`; every `SHA256SUMS` line matches the file it names.
- [ ] AC10 — Catalogue selection on fake inputs (`test_release_catalogue.py`): `apps/index.json` lists exactly the apps built for the board, under `apps/user/`, not in the profile's `apps_flash`, not named `test_*` or `qemu_*`. Each entry has `name`, `version`, `description`, `category` (or null), `required_abi_version`, `arch`, `board`, `requires` (verbatim or absent), `file`, `size`, `sha256`; `size`/`sha256` match the file; `index.md` lists the same names.
- [ ] AC11 — `description`: `validate_manifest` accepts a string and rejects a non-string or one longer than a documented limit; it is stripped before embedding in `.duneos_manifest` (as `optional_capabilities` is), so the kernel and ABI see no change; every app catalogued for either release profile has a non-empty `description` in its tracked `duneos.yaml`. pytest; the last check reads the tracked `duneos.yaml` files and both release profiles.
- [ ] AC12 — Release profiles: `profiles/cardputer-release/profile.yaml` (`board: m5stack-cardputer`) and `profiles/t-embed-release/profile.yaml` (`board: lilygo-t-embed-cc1101`) exist; `apps_sd` and `init_sd` empty or absent; `launcher`, `splash`, `settings`, `reboot`, `usbmode` in `apps_flash`; every `apps_flash` entry is under `apps/system/` or one of `splash`, `launcher`, `settings`, `wifi`, `bqinfo`, `bqprov`; every `init_flash` service also appears in the board's `cardputer-full`/`t-embed-gfx` init. pytest on the tracked files, plus `dbt system check --profile <p>` exiting 0 (run by CI's `profile-check`).
- [ ] AC13 — Real run: in the `espressif/idf:v6.0.1` container (or a local ESP-IDF v6.0.1), `dbt release --profile cardputer-release` exits 0 with the CardPuter active, and `t-embed-release` with the T-Embed active; neither hits the sysbin no-fit error. Verified by running both and listing the AC9 files.
- [ ] AC14 — The kernel build passes with no new warning on both boards; kernel C sources are not changed.
- [ ] AC15 — `python -m pytest tools/dbt/tests -q` green after commit; `FLOOR` in `.github/workflows/ci.yml` raised by exactly the tests added, with a one-line comment in the existing style.
- [ ] AC16 — Docs: `docs/dev/dbt/overview.md` verb table has `release`; `docs/dev/dbt/system-images.md` names the two release profiles and their role; ROADMAP's `LEG-23` row points to this spec, says version source and changelog are done and the first tag comes with RELEASE-02; the Phase 25.10 Route B paragraph records the merged `.bin` as delivered by RELEASE-01. `mkdocs build --strict` exits 0.

## Out of scope

- **RELEASE-02:** `.github/workflows/release.yml` on `v*` (one job per board in the `espressif/idf:v6.0.1` container), GitHub Release with assets; publishing `manifest.json` and the `.bin` **same-origin on Pages** (release asset URLs redirect and lack CORS headers; `deploy-pages` replaces the whole site, so `docs.yml` must fetch the latest release assets into `site/`, or the release workflow deploys the site); the web flasher page (pinned `esp-web-tools`, Chromium-only note); switching `docs/user/flashing.md`; tagging `v0.5.0`.
- Route A (SD-only boot) of Phase 25.10.
- Any kernel change (`kernel/` C sources, `main/`, `arch/`), including `PROJECT_VER` (the descriptor keeps `git describe`, which gives `v0.5.0` on a tagged commit).
- `DUNEOS_ABI_VERSION`, `duneos_app_manifest_t`, the embedded manifest contents.
- bspgen and its generated files.
- The existing profiles (`cardputer-default`, `cardputer-full`, `t-embed-gfx`, …) — rebalanced by SPEC-assets-01.
- An M5Burner entry; SETTINGS-03 (`version:` in `board.info`); runtime version exposure.

## Risks

- **No board run at merge time (LEG-37):** the release profiles start a subset of validated services; only the `Delivered when:` run proves boot on hardware.
- **Launcher without SD apps:** until SPEC-assets-01's launcher merge lands, the launcher scans `/bin` only when the SD holds no launchable app — fine for a fresh release, but copying catalogue apps hides flash ones (settings). The hardware run notes it; SPEC-assets-01 fixes it.
- **`.duneos_board` overwritten** in CI or locally: one board per run, never written by `dbt release` (AC6).
- **A `.dap` for one board loaded on another:** board-specific `_board.h`; the catalogue names the board; the loader rejects only an incompatible arch.
- **Leftover `userdata`:** the merged image stops at the end of sysbin; `new_install_prompt_erase` offers a chip erase on fresh installs.
- **Flash parameters in the bootloader header:** ESP Web Tools writes bytes unchanged; the merged image carries the header as the IDF build produced it (8 MB CardPuter / 16 MB T-Embed); only the board run can catch a wrong value.
- **Stale-kernel warning:** setting `PROJECT_VER` from `DUNEOS_VERSION_STRING` would blind `warn_if_kernel_is_stale()` — hence out of scope.
- **Two merge implementations** could drift: share `qemu.compose_flash_image`.
- **Parallel work:** SPEC-assets-01 also edits `flashimg.py`, `cli.py`, `ci.yml` and the profiles; merge `origin/main` before shipping.

## Open questions

- Q1 — How does the version relate to the ABI?
  Default: the minor number follows `DUNEOS_ABI_VERSION`; patch for releases with no ABI change.
  Answer: minor = ABI, patch = release without ABI change (owner, 2026-12-13).
- Q2 — What goes in each release profile?
  Default: copies of `cardputer-full` (without SD part) and `t-embed-gfx`.
  Answer: flash-minimal (essentials, settings, wifi app, bq tools on the T-Embed, bin commands) with every other user app in the catalogue (owner, 2026-12-13).
- Q3 — Which apps go in the catalogue?
  Default: only `apps/user/*`, excluding `test_*`, `qemu_*` and the profile's `apps_flash`.
  Answer: default.
- Q4 — How far does the merged image extend?
  Default: to the end of sysbin (`userdata` kept), with Q5's erase prompt.
  Answer: default.
- Q5 — Set `new_install_prompt_erase` in `manifest.json`?
  Default: yes.
  Answer: default.
- Q6 — Is `description` embedded in the ELF manifest?
  Default: no, dbt only; embedding later is additive (ADR 006).
  Answer: default.
- Q7 — Fixed artefact names: `duneos-<board>-v<version>.bin`, `manifest.json`, `apps/index.json`, `apps/index.md`, `SHA256SUMS`, under `<out>/<board>/` (default `<out>` = `build/release/`)?
  Default: keep these names (the contract RELEASE-02 publishes).
  Answer: default.
