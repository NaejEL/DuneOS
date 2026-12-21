Status: APPROVED (orchestrator, owner request 2026-12-20)
Blocking questions: none
Priority: 2
Files scope: specs/SPEC-app-data-01-app-data-in-flash-or-sd.md, libdune/src/libdune_share.c, kernel/duneos_kernel/include/duneos/libdune.h, tools/dbt/deploy.py, tools/dbt/flashimg.py, tools/dbt/system.py, tools/dbt/sdtarget.py, tools/dbt/manifest.py, tools/dbt/builder.py, tools/dbt/cli.py, tools/dbt/release.py, tools/dbt/embedded_assets_allow.yaml, tools/dbt/tests/**, tests/host/Makefile, tests/host/.gitignore, tests/host/test_share_path.c, tests/host/stubs/**, apps/user/i2cscope/**, apps/user/test_share/**, profiles/m5stack-core-default/profile.yaml, profiles/cardputer-full/profile.yaml, tests/board/app-data-01.yaml, .github/workflows/ci.yml, docs/dev/**, docs/user/**, docs/adr/**, mkdocs.yml, ROADMAP.md, project/roadmap/**, CHANGELOG.md, CLAUDE.md, .knowledge/**
Depends on: nothing unmerged. BALA-02 (draft) lands after this spec and ships its page through `data:` (Q11).
Delivered when: the verifier approves AC1-AC17, then the board runs AC18 (M5Stack Core, `/dev/ttyUSB0`) and AC19 (CardPuter, USB 3-2) pass before merge. AC20 is a human check batched into the owner's next bench session. It does not block the merge.
Verified: factory-run-20261220-161440

Not in scope: every bspgen-generated file (`sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`), `boards/*/board.yaml` (no sysbin resize, Scope 7), `kernel/**` except the one header listed, `kernel/duneos_kernel/include/duneos/abi.h`, `kernel/duneos_kernel/src/symbols.c`, `third_party/**`, `dependencies.lock`, the icon and wallpaper renderers (`tools/dbt/icons.py`, `_stage_wallpapers`), `profiles/cardputer-release/**`.

# SPEC — APP-DATA-01: one data directory per app, in flash or on the SD, looked up SD first

## Context

**What exists today**
- `duneos.yaml` accepts `data: [{src, dst}]`. `tools/dbt/deploy.py:16-52` (`_deploy_data`) copies `src` onto the SD at `/sd/<dst>`. `src` is a file, a directory or a glob relative to the app.
- The only in-tree user is `apps/user/i2cscope/duneos.yaml:27` (`{src: scenarios, dst: i2cscope}`). Its code hard-codes the path: `apps/user/i2cscope/scenario.c:29` `#define SC_DIR "/sd/i2cscope"`, listed with `opendir` at `:208` and opened at `:311`.
- `docs/dev/sdk/app-manifest.md:134` documents `data` as "copied onto the SD card at `dbt deploy`".
- `manifest.py:94-97` calls the field "dbt-only". However, it is not in `builder.py:188` `DBT_ONLY_FIELDS`, so it is embedded in the `.duneos_manifest` JSON.

**What is missing**
- An app in a profile's `apps_flash` gets no data: `flashimg._stage()` (`flashimg.py:497-606`) stages only `.dap`, `init.yaml`, `/etc` text, the generic icon, `share/themes.bin` and the companion tree. A board with no card (the M5Stack Core, 1 MiB sysbin) cannot ship data at all.
- `sources:` accepts `$SDK/` and `$ROOT/` (`builder.py:119-131`, `_resolve_under` refuses escapes). `data:` does not, so an SDK asset (BALA-02's planned `sdk/net/www/drive_remote.html`) cannot be declared.

**Name and identity**
- **The natural name is taken.** libdune already exports `duneos_data_path()` / `duneos_data_path_lookup()` for writable state in `/data/<app>/` (DATA-01, `libdune/src/libdune_data.c`, `libdune.h:219-257`, host test `tests/host/test_data_path.c`). Its siblings `duneos_config_path("logd", …)` take the app name explicitly. The new read-only asset lookup needs another name.
- **How an app knows its own name.** No runtime query exists:
  - `duneos_slot_info_t` (`libdune.h:136-141`) has names but no pid, so an app cannot find its own slot;
  - the bin argument block (`/tmp/.exec_args`) is not a reliable `argv[0]`;
  - the manifest JSON is a `const char _duneos_manifest[]` in the app image (`builder.py:490-493`), but parsing JSON in a path helper is out of proportion.

  dbt knows the manifest `name` at every compile (`builder.py:377-449`). `libdune.a` is built once and cached per flag set (`builder.py:32-33`), so a per-app define can reach the app's own sources and its per-app `sources:` (SDK units), but not libdune.

**Filesystem layout**
- The flash filesystem mounts at the root, so the image's `share/` is `/share/…`. The SD is `/sd` (CLAUDE.md Key Technical Decisions).
- `/share` already holds shared, system-wide data: `/share/icons/dune/<size>/application.dr`; `/share/themes.bin` (`icons.py:57`).
- `/sd/share` holds `icons/<theme>/<size>/*.dr` and `icons.pack` (ICONS-02), and `wallpapers/*.dr` (`_stage_wallpapers`, `flashimg.py:691`).
- The carousel already resolves icons SD first, then flash (`sdk/ui/ui_carousel.c:250-252`). That is the same search order this spec gives app data.

**Placement**
- ASSETS-01 (ADR 023 addendum; `docs/dev/dbt/system-images.md:30-50`): flash holds what the board needs to boot, images go to the SD, and every card-less path has a fallback.
- `board_facts.has_sd()` (`board_facts.py:162`) defaults to true. `boards/m5stack-core/board.yaml:46` declares `sd_card:`, yet the bench M5 has no card. So "the board has an SD slot" cannot decide where data goes.

**Size gates, sysbin size, deploy manifest**
- `system.check_profile_sysbin()` (`system.py:514-539`) packs the tree `_stage()` produces with the real LittleFS geometry and enforces a 10% block margin.
- CI runs `dbt system size` for every profile (`ci.yml:620-629`). Data staged by `_stage()` is therefore counted with no new arithmetic. `dbt system check` does not pack (it runs without built apps).
- `sysbin_size_kb` already exists in `board.yaml`: a multiple of 4, at least 1024, default 1024 (`duneos-bspgen.py:22-24,1886-1899`; `docs/dev/adding-a-board.md:102`). The Guition uses 3072 (ADR 076).
- The deploy manifest `.dbt-deploy.json` (`sdtarget.py:20,119-181`) records `{size, sha256}` per sent file. It only skips unchanged files: `Target` has no delete primitive, and `_load_entries` drops any key other than size/sha256.
- `MtpBackend.delete()` exists (`mtp_libmtp.py:173`).
- Every SD path goes through `deploy_single()`: `dbt deploy`, `dbt flash sd`, `buildall <path>`, `system deploy` (through `stage_sd_tree`), and `dbt release` (`release.py:543`). Each checks `board_record.mismatches()` before copying anything.

**Streaming rule (owner, 2026-12-20)**
- An ET_REL app's `.rodata` is resident RAM for as long as it runs. An asset is a file read or served in chunks, never compiled into an image.
- No tracked app or SDK source embeds a large asset today. The largest constant tables are small (`apps/system/iconcache/iconcache.c:41`, a one-icon SVG; `sdk/ui/ui_vkbd.c:8`).

**Lessons that apply**
- A test never reads a gitignored artefact (LEG-38, root `conftest.py`). A fixture that fakes an `app.elf` writes the board record (`board_record.write`).
- No test runs `tools/dbt.py` by subprocess. Tests enter through `dbt.cli.main()` with `PYTHONPATH=tools`.
- Tracked content is read from the git index, so commit before measuring.
- A bin reading files needs FS_READ (bit 32, ADR 047; `test_bin_args_need_fs_read.py` precedent).

## Scope

1. **One logical data directory per app: `share/<app>/`.**
   - An app named `<app>` (manifest `name`) owns `share/<app>/`. It is installed either in flash, as `/share/<app>/`, or on the SD, as `/sd/share/<app>/`.
   - The names already used directly under `share/` are reserved, and an app may not take them: `icons`, `wallpapers`, `themes.bin`. They are kept in one set in `tools/dbt/`.
   - Those reserved entries are the system-wide shared data. They keep their own pipelines, because they are rendered per board, theme and size, not copied (Scope 4).
2. **Runtime lookup, in libdune, allocation-free.** A new `libdune/src/libdune_share.c`, declared in `libdune.h` beside the DATA-01 helpers:
   - `int duneos_share_path(const char *app, const char *file, char *out, size_t outsz)`
     - Writes the first of `/sd/share/<app>/<file>` and `/share/<app>/<file>` that exists as a regular file.
     - Returns 0 on success, `-ENOENT` when neither exists, `-EINVAL` for an invalid `app` (not a single component) or `file` (empty, absolute, or holding an empty, `.` or `..` component; `/` separators are allowed), and `-ENAMETOOLONG` when the longer candidate does not fit `outsz`.
     - On any error, `out` is `""`.
     - An SD that is absent, unmounted or failing (`ENODEV`, `EIO`, …) falls through to flash.
   - `int duneos_share_dir(const char *app, int index, char *out, size_t outsz)`
     - Writes the `index`-th directory that exists in that order (0 is the first found), or returns `-ENOENT` past the end.
     - It lets an app list both places, SD names winning.
   - Two macros, usable only when `DUNEOS_APP_NAME` is defined (otherwise a compile error), call these with the app's own name: `DUNEOS_SHARE_PATH(file, out, outsz)` and `DUNEOS_SHARE_DIR(index, out, outsz)`.
     - `dbt build` defines `DUNEOS_APP_NAME` as the manifest name, as a string literal, for the app's own sources and its `sources:` entries.
     - It does not define it for the libdune archive (its cache key is unchanged).
   - No kernel export and no ABI change.
   - An app that calls either function needs FS_READ.
3. **Manifest: `data:` declares the content, dbt decides the place.**
   - Each entry is `{src, dst?}`.
     - `src`: an app-relative path, `$SDK/…` or `$ROOT/…`, resolved with the same rules and escape refusals as `sources:`. It is a file, a directory (its files, recursively, keeping relative paths) or a glob.
     - `dst`: optional, a relative sub-directory under `share/<app>/` (default: the root of that directory).
   - These are refused, and the error names the new meaning: an absolute `dst`, a `dst` starting with `sd/`, or one containing `..`; a `dst` equal to the app's own name (the legacy idiom); two entries producing the same destination file; a `src` that matches nothing.
   - `data` joins `DBT_ONLY_FIELDS` (Q7).
   - i2cscope is migrated in the same change. There is no compatibility mode for the old `dst` meaning (Q4).
4. **Placement, per profile.**
   - An app's data goes where the profile puts the app: `apps_flash` → into the sysbin image at `share/<app>/`; `apps_sd` → `/sd/share/<app>/` (`system deploy`, `release`); `dbt deploy` / `flash sd` / `buildall <path>` of one app → the SD.
   - A new optional profile key `data_on_sd: [<app>, …]` sends the data of the named `apps_flash` apps to the SD instead. This is the ASSETS-01 choice for data the app can run without. `system check` refuses a name not in `apps_flash`, and a profile whose board has `has_sd: false`.
   - When `dbt system deploy --profile P` runs, it removes every SD data file it recorded for an app whose data P now puts in sysbin. A stale SD copy would otherwise shadow the newer flash copy (SD wins).
   - Icons and wallpapers are documented in the same vocabulary ("shared data under `share/`, looked up SD first then flash"). Their pipelines and caches do not change.
5. **Budgets and deploy bookkeeping.**
   - `dbt system size` reports, per app, the data bytes and where they go. The sysbin fit gate (existing packing and 10% margin) includes the staged data and fails when it does not fit. `dbt system build`/`flash` keep refusing an image LittleFS cannot pack.
   - `dbt system check` validates every `data:` declaration of the profile's apps (Scope 3 refusals, reserved names, `data_on_sd`) without needing built apps.
   - The SD deploy manifest records, for each data file, the app that owns it. Redeploying an app removes from the card (Dir and MTP targets) the files it recorded for that app that the new deploy no longer produces, and drops them from the manifest. It never removes a file it did not record, a file outside `share/<app>/`, or another app's files.
   - A deploy refused by the board record copies neither the ELF nor the data.
6. **Streaming rule enforced.**
   - A test reading the index fails when a tracked C source under `apps/**` or `sdk/**` contains any of: (a) a string literal, after adjacent-literal concatenation, of more than 2048 bytes; (b) a brace initializer with more than 1024 integer or character literals; (c) an `#include` of a file whose extension is not `.h`, `.c` or `.inc`; (d) `.incbin`.
   - Exceptions are listed in `tools/dbt/embedded_assets_allow.yaml`, each with a reason. The file starts empty unless today's tree trips the scan; the PR lists every hit.
7. **sysbin size.**
   - The app-author docs explain how a board gets a larger sysbin: `sysbin_size_kb` in `board.yaml`, then bspgen, then a one-time reflash of the partition table; userdata shrinks and keeps at least 1 MiB.
   - No board's sysbin changes in this spec. The PR records `dbt system size` blocks for `m5stack-core-default` and `cardputer-full`, before and after.
8. **Docs and tracking.**
   - `docs/dev/sdk/app-manifest.md`: the `data` row and the new rules.
   - `docs/dev/writing-an-app.md`: a "Shipping data with your app" section (layout, search order, the two functions and macros, FS_READ, the streaming rule, user overrides on the SD).
   - `docs/dev/dbt/system-images.md`: the flash and SD tables gain `share/<app>/`; the profile schema gains `data_on_sd`; how to grow sysbin.
   - `docs/user/sd-card.md` (or the page that describes the card layout): `/sd/share/<app>/`, how to override a shipped file, and that i2cscope scenarios moved from `/sd/i2cscope/` to `/sd/share/i2cscope/`.
   - A new ADR (next free number) "Per-app data directories", with a row in `docs/adr/README.md`. ADR 023 gets a cross-reference.
   - CLAUDE.md: the "Flash-first VFS" Key Technical Decision names `/share/<app>/`; the ADR count lines stay true.
   - ROADMAP row (the phase sections live under `project/roadmap/` since the split), CHANGELOG entry.
   - The CI pytest floor rises by the new test count.
   - No ticket IDs in `docs/`.
9. **Builder rules.**
   - Commit (or `git add`) before any test that reads the index. Never `git commit --amend`. `git submodule update --init` if needed.
   - Scratch worktrees only under `/home/naej/repos/DuneOS.harness-wt/_tmp/wt/`, never `/tmp`. Leave any scratch worktree in place and name it in the hand-back: the orchestrator removes it (an agent's `git worktree remove` is refused by the harness guard and stops the run).
   - New host suites go into `TESTS` before the `all:` rule of `tests/host/Makefile`.
   - Board runs are the orchestrator's.

## Acceptance criteria

### Runtime lookup
- [ ] AC1 — **Lookup contract.** `tests/host/test_share_path.c` (added to `TESTS` before `all:`, passing under `make -C tests/host test`) compiles the shipped `libdune/src/libdune_share.c` against a stubbed `stat()`. It asserts:
  1. Both copies present → the `/sd/share/<app>/<file>` path.
  2. Only flash → `/share/<app>/<file>`.
  3. Neither → `-ENOENT` and `out == ""`.
  4. SD `stat` failing with `ENODEV` and with `EIO` → the flash path.
  5. A directory named `<file>` → not a match.
  6. `file` `"a/b.txt"` accepted. `""`, `"/x"`, `"../x"`, `"a//b"` and `"a/./b"` → `-EINVAL`. `app` `"a/b"`, `"."` and `".."` → `-EINVAL`.
  7. `outsz` one byte short of the longer candidate → `-ENAMETOOLONG`; exactly enough → 0.
  8. `duneos_share_dir` with index 0, 1 and 2 when both directories exist, when only flash exists, and when neither exists.
  9. The stubs provide no `malloc`/`calloc`/`realloc`, and the suite still links.
- [ ] AC2 — **Own name at build time.**
  - A pytest in `tools/dbt/tests/` captures the compile commands of a fixture app named `foo` (with `run` monkeypatched, or an equivalent seam). It asserts: every compile of the app's own `.c` and of each resolved `sources:` entry carries `-DDUNEOS_APP_NAME="foo"` (one string literal); no libdune archive compile carries it; `libdune_build_dir()` returns the same key with and without the app.
  - `DUNEOS_SHARE_PATH` and `DUNEOS_SHARE_DIR` are defined unconditionally in `libdune.h`, expanding to `DUNEOS_APP_NAME`: a guard on a `DUNEOS_*` name no generator emits is flagged by `tools/dbt/magic.py`, and a build that does not define it fails at compile time on the undeclared identifier. `test_share_macros_are_defined_without_an_ifdef_guard` pins it.
- [ ] AC3 — **FS_READ.** `tools/dbt/tests/test_share_needs_fs_read.py`, reading the index, fails for any app whose tracked sources call `duneos_share_path`, `duneos_share_dir`, `DUNEOS_SHARE_PATH` or `DUNEOS_SHARE_DIR` while its manifest `permissions` lacks bit 32. The PR records the negative case.
- [ ] AC4 — **No ABI change.** `git diff origin/main -- kernel/duneos_kernel/include/duneos/abi.h kernel/duneos_kernel/src/symbols.c` is empty. `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for m5stack-cardputer and m5stack-core.

### Manifest and placement
- [ ] AC5 — **Source resolution.** `tools/dbt/tests/test_app_data_manifest.py` builds fixture trees in `tmp_path` and asserts the resolved `(source file → share-relative destination)` list for: an app-relative file, a directory (with a nested sub-directory kept), a glob; `$SDK/x/y.html` and `$ROOT/lib/z.bin`; a `dst: sub/dir`. Each refusal of Scope 3 is a named test case with its error text: absolute `dst`, `sd/` prefix, `..`, `dst` equal to the app name, two entries on one destination, unmatched `src`, `$SDK/../x`.
- [ ] AC6 — **Reserved names.** An app named `icons`, `wallpapers` or `themes.bin` makes `dbt system check` fail with the reason. A test asserts that every entry `_stage()` and `stage_sd_assets()` write directly under `share/` for a fixture profile, other than the per-app directories, is in the reserved set.
- [ ] AC7 — **Flash placement.** A fixture profile has app `alpha` (with `data:`) in `apps_flash`; it uses a fake `app.elf` plus `board_record.write`. `flashimg._stage()` puts the data at `<staging>/share/alpha/…`, byte-identical to the sources. With `alpha` in `data_on_sd`, `_stage()` puts no `share/alpha/`, and `stage_sd_tree()` puts it at `<sd>/share/alpha/…`.
- [ ] AC8 — **SD placement.** With `alpha` in `apps_sd`, `stage_sd_tree()` writes `<sd>/share/alpha/…` and `_stage()` writes nothing for it. `dbt deploy` of `alpha` to a `DirTarget` in `tmp_path` writes `share/alpha/…` and nothing at `<sd>/alpha/` (entered through `dbt.cli.main()`, or `deploy_single`). The SD tree `dbt release` stages for a profile with `alpha` contains `share/alpha/…`.
- [ ] AC9 — **`data_on_sd` checks.** `dbt system check` (through `dbt.cli.main()`) exits non-zero for a `data_on_sd` name not in `apps_flash`, for `data_on_sd` on a board fixture with `has_sd: false`, and for a non-list value. It exits 0 for a valid one. `load_profile` accepts the key (it is in `OPTIONAL_KEYS`).

### Budgets and bookkeeping
- [ ] AC10 — **Size gate counts data.** A fixture board has a small `sysbin` (a `partitions.csv` written in `tmp_path`). With app `alpha`'s data under the margin, `check_profile_sysbin` returns 0. With enough data to cross the 10%-block margin, it returns 1. The `dbt system size` output names `alpha`'s data bytes and its placement (`sysbin` or `sd`). It uses littlefs-python, as `test_sysbin_pack_deterministic.py` does.
- [ ] AC11 — **Stale removal on redeploy.** In `tools/dbt/tests/`, with a `DirTarget` and with the MTP target over a fake backend: deploy `alpha` with data `a.txt`, `b.txt`; place a user file `share/alpha/mine.txt` and a file `share/beta/x.txt` recorded for `beta`; then, in a new `Target` instance (the manifest is reloaded from the card), deploy `alpha` with only `a.txt`. Afterwards `b.txt` is gone from the card and from `.dbt-deploy.json`; `a.txt`, `mine.txt` and `beta/x.txt` remain. With `--force` the result is the same.
- [ ] AC12 — **Flash wins over a stale SD copy.** `alpha` was deployed to SD by a profile with `alpha` in `apps_sd`. Running `system deploy` of a profile with `alpha` in `apps_flash` (not in `data_on_sd`) removes the recorded `share/alpha/` files from the card and keeps any unrecorded file there.
- [ ] AC13 — **Board record covers data.** A deploy of an app whose `build/app.board` names another board, or that has no record, writes neither `apps/<app>.dap` nor `share/<app>/` (extends `test_deploy_board_match.py` or a new test).
- [ ] AC14 — **Every tracked profile passes.** `dbt system check` passes for every profile under `profiles/`. In CI, the "Size gate" step passes for every profile; the PR links the run. The PR records `dbt system size` sysbin blocks for `m5stack-core-default` and `cardputer-full` at the merge base and at the head. `boards/*/board.yaml` is unchanged.

### Migration, streaming, docs
- [ ] AC15 — **i2cscope migrated.** `apps/user/i2cscope/duneos.yaml` declares `data: [{src: scenarios}]`. `git grep -n '/sd/i2cscope' -- apps sdk docs` in the head tree returns nothing except the user-docs migration note. The scenario list reads both directories through `DUNEOS_SHARE_DIR` (or `duneos_share_dir`): SD first, a name present in both listed once (SD wins), the existing `SC_MAX_FILES` cap kept. i2cscope keeps permission bit 32. `python3 tools/dbt.py build` of i2cscope for m5stack-cardputer passes with no warning and no unresolved symbol. The pure list-merge logic, if extracted, has a host test.
- [ ] AC16 — **Streaming check.** `tools/dbt/tests/test_no_embedded_assets.py`, reading the index, applies the four rules of Scope 6 to `apps/**/*.{c,h,inc}` and `sdk/**/*.{c,h,inc}`, skipping entries of `tools/dbt/embedded_assets_allow.yaml`. Each allow entry needs `path` and a non-empty `reason`, and an entry matching no current hit fails the test. Four named cases on synthetic sources in `tmp_path` show each rule fires, and that a 2048-byte literal does not. The PR lists the scan's hits on today's tree and the reason for each allowed one.
- [ ] AC17 — **Docs and gates.** The pages of Scope 8 are updated, and the new ADR plus its README row exist. `test_wiki_is_product_docs.py` passes. CLAUDE.md's "Flash-first VFS" bullet names `/share/<app>/` and `/sd/share/<app>/`, and no line of it still says app data goes to `/sd/<dst>`. `python3 tools/dbt.py test` passes; the CI floor is raised. `python3 tools/dbt.py buildall` passes.

### Board runs (orchestrator, headless)
- [ ] AC18 — **M5Stack Core, data in sysbin, no card** (`/dev/ttyUSB0`).
  - `apps/user/test_share` (permissions 32, `data: [{src: greeting.txt}]`, a bin taking one file name) is in `m5stack-core-default` `apps_flash`. For a name it prints `path: <resolved>` and the file's first line, exit 0. For a missing name it prints `error: -2`, exit 1.
  - `dbt system flash --profile m5stack-core-default`.
  - `tests/board/app-data-01.yaml` (run with `dbt shell script`) then checks: `ls /share/test_share` lists `greeting.txt`; `test_share greeting.txt` prints `path: /share/test_share/greeting.txt` and the shipped line; `test_share nope.txt` prints `error: -2` and exits 1; `klog` shows no alert.
  - The PR holds the transcript.
- [ ] AC19 — **CardPuter, SD install and SD override** (USB 3-2).
  - `cardputer-full` with `test_share` in `apps_flash` and i2cscope in `apps_sd`: `dbt system flash`, then `dbt system deploy` (MTP).
  - The script checks:
    1. `ls /sd/share/i2cscope` lists `bq27220.scn` and `template.scn`;
    2. `test_share greeting.txt` → `path: /share/test_share/greeting.txt`;
    3. `echo override > /sd/share/test_share/greeting.txt`, then `test_share greeting.txt` → `path: /sd/share/test_share/greeting.txt` and `override`;
    4. `rm /sd/share/test_share/greeting.txt`, then step 2's output again;
    5. a second `dbt system deploy` reports the i2cscope data files as skipped, not resent;
    6. `klog` shows no alert.
  - `tools/dbt/tests/test_app_data_board_script.py`, reading the index, fails if `tests/board/app-data-01.yaml` contains `bala`, `motor`, `/dev/dsp`, `tone`, `known.yaml`, `psk` or `passphrase`.
- [ ] AC20 — **Human, batched.** On the CardPuter, i2cscope → Scenarios lists `bq27220` and `template` and runs one, with no I2C device attached: the scenario reports its absence, not a crash. Non-blocking for the merge (Delivered when).

## Out of scope
- Kernel changes, new exports, `DUNEOS_ABI_VERSION`.
- Any change to the icon cache, `icons.pack`, `themes.bin`, wallpapers or `/etc` staging. They are only described in the new vocabulary.
- Writable app state (`/data/<app>/`, DATA-01). It stays separate and outside the search order (Q6).
- Moving or reading the legacy `/sd/i2cscope/` directory (Q5).
- Resizing any board's sysbin (Scope 7). Bspgen-generated files.
- BALA-02's page and HTTP file responses. They are BALA-02's.
- A build-time ELF check of large `.rodata` objects (Q8).
- `profiles/cardputer-release` (it is close to its block margin).

## Risks
- **SD first means a stale SD copy wins.** AC12 covers the profile-switch case. A user who manually copied an old file to `/sd/share/<app>/` still shadows the flash copy, by design (override). The user docs say so.
- **User edits of shipped SD files are overwritten.** For an `apps_sd` app, `/sd/share/<app>/` is both the installed copy and the override place. Redeploying replaces a changed shipped file. Only new names are safe (Q9).
- **Case and name rules differ.** FAT on the SD is case-insensitive and LittleFS in flash is case-sensitive. A data file must not depend on case. Docs recommend lowercase names.
- **sysbin pressure.** Data in `apps_flash` costs blocks on every SD-less board. The M5's 1 MiB is shared with the 30+ apps of `m5stack-core-default`, and AC14 records the head room. `test_share` adds an app and two or three blocks to two shipped profiles (Q10).
- **The libdune cache.** If `DUNEOS_APP_NAME` reached the libdune compile, every app would rebuild libdune and the cache would grow per app. AC2 pins it.
- **Heuristic false positives.** Scope 6 may trip a legitimate table (a font, a help text). The allowlist with reasons is the release valve, and a stale entry fails (AC16).
- **MTP deletion is untested on targets.** `MtpBackend.delete()` has not run on a board (`docs/dev/usb-mtp.md` limits). AC19 step 5 exercises deploy; stale deletion over MTP is covered only by the fake backend unless the orchestrator adds a step.
- **Captured contract.** The helpers allocate nothing and keep no static buffer, so they are safe in any run mode (AC1 point 9).

## Open questions (defaults taken)
- Q1 — How an app learns its own name: (a) a build-time `DUNEOS_APP_NAME` define from dbt; (b) the explicit argument only, like `duneos_config_path`; (c) a new kernel query ("my slot name", ABI bump).
  Default: (a) plus the explicit-name functions (Scope 2). It costs no RAM and no ABI, and it is exactly the manifest name the data is installed under. (c) would add an export for a fact dbt already knows.
- Q2 — Function names and home: `duneos_data_path` is taken by DATA-01 (`/data/<app>/`).
  Default: `duneos_share_path` / `duneos_share_dir` in a new `libdune/src/libdune_share.c`, the DATA-01 sibling pattern. It is linked into every app, and gc-sections drops it when it is unused.
- Q3 — Default placement: (a) follows the app, with `data_on_sd` to move a flash app's data to the SD; (b) SD whenever the board declares an SD slot, with a key to pin data in flash.
  Default: (a). `has_sd()` is true on the M5, which has no card on the bench. A flash app must work with no card (the ASSETS-01 fallback rule), and the sysbin gate makes the flash cost visible.
- Q4 — Backward compatibility of `dst`.
  Default: no compatibility mode. The only in-tree user is migrated, and the legacy idioms (absolute, `sd/`, `dst` equal to the app name) fail with a message naming the new meaning.
- Q5 — Legacy `/sd/i2cscope/`: (a) ignored, with a docs and CHANGELOG note; (b) also listed by i2cscope; (c) moved by dbt.
  Default: (a). It keeps one lookup path, and a user's own `.scn` there is moved by hand once.
- Q6 — Is `/data/<app>/` part of the search order (XDG_DATA_HOME)?
  Default: no. `/data` is writable state with its own helpers. Assets stay read-only: an SD override first, then flash.
- Q7 — Keep `data` in the embedded manifest?
  Default: no, add it to `DBT_ONLY_FIELDS`. `manifest.py` already calls it dbt-only, nothing on the device reads it, and it costs manifest bytes against `MANIFEST_MAX_BYTES`.
- Q8 — Streaming check: a source scan, a build-time ELF scan of `.rodata` objects, or both?
  Default: the source scan of Scope 6 (2048-byte literal, 1024-element initializer, non-header include, `.incbin`) with an allowlist. A build-time ELF check needs a build artefact, which tests may not read, and is left for later.
- Q9 — Overwriting a user-modified shipped file on the SD.
  Default: dbt owns the files it recorded. It overwrites a changed copy on deploy and removes it once it is no longer shipped. It never touches a name it did not record. Docs: put your own files under a new name.
- Q10 — Where `test_share` lives for the board runs: (a) in `m5stack-core-default` and `cardputer-full` `apps_flash`; (b) in new test-only profiles.
  Default: (a). The M5 has no card, so the app must be in flash, and `m5stack-core-default` already ships `hello_world` and `test_fb`. The owner may drop it after the run.
- Q11 — BALA-02's page path.
  Default: this spec lands first. BALA-02 declares `data: [{src: $SDK/net/www/drive_remote.html}]` in bala's manifest, so the page is `/share/bala/drive_remote.html` in the M5's sysbin, found with `DUNEOS_SHARE_PATH`. BALA-02's AC3 is updated to that path by the orchestrator.
- Q12 — Does the M5's 1 MiB sysbin need to grow for BALA-02?
  Default: no. A static page of a few KiB is a handful of 4 KiB blocks. If AC14's figure shows less room than that above the margin, the Builder reports the figure and does not raise `sysbin_size_kb` without an owner decision.
- Q13 — A `src` matching nothing: today a warning.
  Default: an error at `system check` and at staging (Scope 3). A declared asset that is missing is a bug, and a silent warning would ship an app without its data.
