# SPEC — SPEC-profile-groups-01: named app groups ("meta-packages") for image profiles

Status: APPROVED (owner answered Q1, Q2, Q5, Q7, 2026-12-22)
Blocking questions: none
Files scope: tools/dbt/system.py, tools/dbt/profile_groups.py, tools/dbt/flashimg.py, tools/dbt/release.py, tools/dbt/rambudget.py, tools/dbt/ci_matrix.py, tools/dbt/tui.py, tools/dbt/cli.py, tools/dbt/tests/**, profiles/groups/**, profiles/m5stack-core-default/profile.yaml, profiles/m5stack-core-led/profile.yaml, profiles/m5stack-core-netram/profile.yaml, profiles/cardputer-full/profile.yaml, profiles/cardputer-release/profile.yaml, profiles/t-embed-full/profile.yaml, profiles/t-embed-release/profile.yaml, tests/board/profile-groups-m5.yaml, docs/dev/dbt/system-images.md, docs/dev/build-and-flash.md, ROADMAP.md, CHANGELOG.md, .github/workflows/ci.yml
Delivered when: the verifier approves AND the owner (or a headless run he accepts) records, before merge, the M5Stack Core board run of AC13 (the owner first confirms the new M5 partition table, sysbin 0x100000 -> 0x200000, before its first flash; then flash the kernel from this branch, which carries the table, then flash `m5stack-core-default` built from this branch, then `tests/board/profile-groups-m5.yaml` passes on the CP2104 port, `/dev/ttyUSB0` on the bench machine). This is required by the owner rule that a board-affecting PR merges only after its board test. The PR body also records the `dbt system size` figures of AC12 for every changed profile.
Verified: factory-run-20261222-175650

## Context

Analysis read `origin/main` at 37d002c8. The working tree differs from it on 134 files, so every reference below is to `origin/main`. The rgkb index is stale (4 files added, 1 modified, none of them relevant here). No rgkb note covers profiles.

**The profile schema today.** `tools/dbt/system.py:57-59` defines `REQUIRED_KEYS = {name, board}` and `OPTIONAL_KEYS` (description, apps_flash, init_flash, apps_sd, init_sd, data_on_sd). `load_profile()` (`system.py:82-117`) only checks that `apps_flash`, `apps_sd` and `data_on_sd` are lists of something. Every app is one name. Nothing lets you name a set of apps once and reuse it. No "group" or "meta-package" concept exists anywhere in `tools/`, `profiles/`, `docs/` or `specs/`. The only `groups:` keys are in `tools/dbt/posix_profile.yaml` and ADR 082 (pin groups), both unrelated.

**The problem the owner names.** `profiles/m5stack-core-default/profile.yaml` lists 17 of the 37 bins under `apps/system/bin/` (ls cat free klog ps reboot kill stop start services sd gpio i2c battery iw ifconfig ping). It ships none of these: cp, df, du, edit, find, fwupd, grep, head, input, logs, mkdir, mv, restart, rm, sed, sh, shot, tail, touch, usbmode, wc. `m5stack-core-netram` added `rm` by hand for the same reason (its header comment).

**What already exists against forgetting.** Each guard is per profile family and written as a test, not as a profile mechanism:
- `tools/dbt/tests/test_full_profiles_ship_every_bin.py:37-48`: every `*-full` profile ships every `apps/system/bin` entry. It exempts `sh` without PSRAM (ADR 074) and `fwupd` without a companion (ADR 076).
- `tools/dbt/tests/test_release_profiles.py:84-95`: every bin is in `apps_flash` of the two release profiles, minus `FLASH_EXEMPT` (`:21`, `cardputer-release: {shot, edit, sh}`, `t-embed-release: {edit}`). The comment at `:17-18` records "24 free blocks against a 26-block margin" for the CardPuter image with `shot`.
- `system.process_tools_error()` (`system.py:282-292`): a profile with a shell must list ps/kill/stop/services. `recovery_path_error()` (`:246-279`) requires `reboot` on TinyUSB boards.

**Every consumer reads `apps_flash`/`apps_sd` raw.** An expansion has to reach all of them:
- `system.py`: `board_union_profile` `:134-148`, `_check_data` `:218,239`, `process_tools_error` `:285`, `check_profile` `:309-396`, `build_profile` `:407`, `sweep_stale_data` `:488`, `compute_image_sizes` `:638-639`, `data_sizes` `:677`, `report_diff` `:752`.
- `flashimg.py:519` (`_stage`, the sysbin content) and `flashimg.py:629`.
- `release.py:498,584`.
- `rambudget.py:260,315,360,368,379`. `s4_candidates` picks the largest flash bin beside `sh`.
- `manifest.py:354-356` (data placement).
- `cli.py:540,554` (`system deploy`).
- `ci_matrix.py:105-117`. This one parses profile YAML itself for the `build_profiles` election (`n_apps`).
- `tui.py:830-831` (editor state) and `tui.py:1171-1179` (`_build_profile_dict`, the save path). The save path rebuilds the profile from flat lists and keeps only name, board, description, apps_*, init_*. It already drops `network`, `ci_elect` and `data_on_sd` today.
- About 30 tests read the raw YAML lists, for example `test_process_tools.py:60,68`, `test_profile_service_cmds.py:36`, `test_sd_bin_in_profiles.py:50-95`, `test_bala_led_app.py:205` (pins `led.apps_flash == default.apps_flash + [ledbench, leds, bala_leds]`), `test_release_catalogue.py:218`, `test_assets_sd.py:455-495`, `test_requires_keyboard.py:196,220`, `test_bala_board_scripts.py:172`.

**Capability filtering already exists for explicit entries, and it is fatal.** `check_profile` (`system.py:362-367`) calls `capabilities.unavailable()` and fails with "app 'X' cannot run on board 'Y'". Among the bins, only `edit` (`capabilities: [display]`) and `fwupd` (`capabilities: [companion]`) declare capabilities. `sh` needs PSRAM by ADR 074, but that is enforced only by tests and the RAM scenarios (`rambudget.ships_sh`, `:359`), not by its manifest. `usbmode` declares nothing, although it only makes sense on a USB board.

**The fit gate.** `check_sysbin_fit()` / `check_profile_sysbin()` (`system.py:550-598`) pack the exact tree `_stage()` produces. They fail on overflow or when free space drops below `SYSBIN_MARGIN_PERCENT = 10` (`:546`; 26 blocks of a 256-block, 1 MiB sysbin). CI runs `dbt system size` for every profile of each board (`.github/workflows/ci.yml:638-647`). Board sysbin sizes:
- M5 Core (xtensa-esp32, 16 MB flash) and CardPuter: the 1024 KiB default.
- Guition: `sysbin_size_kb: 3072`.

**Measured sizes (indicative only, must be re-measured).** These are the local, gitignored `build/app.elf` sizes in the working tree on 2026-12-22. They come from mixed boards (`app.board` = guition-jc4880p443c, riscv32, or lilygo-t-embed-cc1101, xtensa-esp32s3). None is a plain-ESP32 (M5) build, and `i2c` has no build. They are not a gate input.

| bin | B | bin | B | bin | B |
|---|---|---|---|---|---|
| battery | 2092 | free | 4184 | ls | 8676 |
| cat | 6452 | fwupd | 24908 | mkdir | 6644 |
| cp | 8832 | gpio | 8496 | mv | 3432 |
| df | 7784 | grep | 8496 | ping | 8024 |
| du | 4716 | head | 4420 | ps | 3028 |
| edit | 37384 | i2c | not built | reboot | 3924 |
| find | 5472 | ifconfig | 3824 | restart | 3280 |
| input | 3060 | iw | 15836 | rm | 7516 |
| kill | 6596 | klog | 4988 | sd | 15376 |
| logs | 3564 | sed | 9372 | services | 5412 |
| sh | 59896 | shot | 3840 | start | 6264 |
| stop | 6244 | tail | 4892 | touch | 2912 |
| usbmode | 4108 | wc | 7292 | | |

The bins the M5 lacks, without sh/edit/fwupd, add up to about 99.6 KB. Each file rounds up to 4 KiB blocks, so that is about 33 blocks. Adding `edit` is about 10 more. That is above the 26-block margin by itself, so whether the M5 default fits depends on its current free count, which **no file in the repo records** (searched specs/, project/, ROADMAP.md, CHANGELOG.md, ram_budget.yaml).

Other recorded block figures, all dated:
- `cardputer-release`: 24 free with `shot`, against a 26-block margin (`test_release_profiles.py:17`).
- `cardputer-release`: 0 margin at POSIX-02 (`specs/SPEC-script-04.md:383`).
- The tightest CardPuter profile: 201 used / 55 free (`specs/SPEC-osal-03-picolibc.md:43`).
- ADR 022: 166/167 blocks.

**Owner rules that bound this spec:** no app-specific dbt command and no structural choice without his explicit OK (hence Q1-Q8); flash minimal, non-essential apps on SD (ASSETS-01); board-affecting PRs merge only after the board run.

**Docs.** The schema is documented in `docs/dev/dbt/system-images.md:68-118` (key table at `:100-108`), with the verb table at `:180-195`. No ADR covers profiles or image recipes; Phase 25 is tracked only in `ROADMAP.md`.

## Scope

1. A group definition format and its loader: a name, a one-line description and an ordered list of member app names, stored where Q1 decides.
2. A way for a profile to reference a group in `apps_flash` and in `apps_sd`, spelled as Q2 decides. Optionally the profile can exclude members (Q3).
3. **One** expansion function. Every `dbt system` verb (`list`, `use`, `check`, `build`, `flash`, `deploy`, `size`, `diff`), `dbt release`, the RAM budget, `board_union_profile`, `ci_matrix` and the TUI get the expanded `apps_flash`/`apps_sd` from it. No consumer keeps reading raw lists.
4. Validation in `check`:
   - an unknown group;
   - a group member with no manifest;
   - an exclusion that names a non-member;
   - nesting, if refused (Q4);
   - the capability rule for group members (Q5).

   Errors name the profile, the group and the member.
5. The fit gate reports a group that does not fit and refuses it. Members are never dropped.
6. A first group of the shell's command-line bins (name and content per Q6), with a host test that fails when a bin under `apps/system/bin` is neither in it nor in its named exclusion list.
7. Adoption in the profiles per Q7, at least `m5stack-core-default`.
8. TUI display and save that keep group references (Q8).
9. Docs: `docs/dev/dbt/system-images.md` (schema, expansion, errors), `ROADMAP.md`, `CHANGELOG.md`.

## Acceptance criteria

- [ ] AC1 — **Definition loads.** A pytest under `tools/dbt/tests/` writes a group definition into `tmp_path` at the Q1 location with members `alpha`, `beta`, and monkeypatches the repo root. The loader returns the members in declared order. A definition with a missing name, a non-list member field or a duplicate member makes the loader exit with a message that names the file and the field.
- [ ] AC2 — **Expansion.** The same test file builds a fixture profile whose `apps_flash` is `[x, <ref to g>, y]` with `g = [a, b]`, all with fixture manifests. The expansion function returns `apps_flash == [x, a, b, y]`: author order, group spliced in place. The same holds for a reference inside `apps_sd`. An app named both explicitly and by the group appears once, with no duplicate warning.
- [ ] AC3 — **Every verb sees the expansion.** In one pytest over the fixture profile of AC2, with `_stage` run into `tmp_path`:
  - `system.check_profile` passes and its summary counts the expanded apps;
  - `system.build_profile` targets the members (the builder is monkeypatched to record names);
  - `flashimg._stage` stages `bin/a.dap` and `bin/b.dap`;
  - `compute_image_sizes` lists `a`, `b` in `per_app_flash`;
  - `report_diff` against the same profile written without the group shows `a`, `b` as additions;
  - `board_union_profile` contains the members;
  - `system deploy` (through `dbt.cli.main()`, never `tools/dbt.py`) copies a group referenced from `apps_sd`.
- [ ] AC4 — **No raw reader is left.** A pytest greps the tracked files `tools/dbt/*.py` (git index, not the working tree) and fails on any `profile.get("apps_flash"` / `["apps_flash"]` / `"apps_sd"` read outside the expansion module and an explicit, named allow-list (the expansion function itself, `load_profile`).
- [ ] AC5 — **`ci_matrix` counts members.** `tools/dbt/tests/test_ci_matrix.py` gains a case in which a profile with one group reference of 3 members gets `n_apps == 3 + explicit`. A group reference does not score as one app.
- [ ] AC6 — **Errors are refusals with names.** Fixture cases in which `system.check_profile` returns 1 and prints the profile, the group and the offending name for each of these:
  - an unknown group;
  - a member with no manifest;
  - an exclusion of a non-member (if Q3 adopts exclusions);
  - a nested reference (if Q4 refuses nesting);
  - an `init_flash` entry that names a group member which the profile excludes.
- [ ] AC7 — **A group that does not fit is refused, never trimmed.** A fixture board has a `partitions.csv` written in `tmp_path` with a sysbin too small for the group's built fixture ELFs (fake `app.elf` + `board_record.write`, as `test_assets_sd.py:430` does). Then:
  - `system.check_profile_sysbin` returns 1;
  - the output names the group and gives the overflow or the shortfall against the margin in blocks;
  - the staged tree still holds **every** member (inspected via `_stage` into `tmp_path`);
  - `dbt system flash` through `dbt.cli.main()` exits non-zero before any esptool call (the call is monkeypatched to fail the test if reached).
- [ ] AC8 — **Capability rule.** A fixture member declares `capabilities: [display]` on a fixture board without a display. `check`, `build` and `_stage` behave exactly as Q5 decides. If skipped: one printed line per skipped member, naming the member, the group and the missing capability, and the member is absent from the staged tree. If fatal: `check_profile` returns 1. An explicitly listed app keeps today's hard error either way. The test asserts the printed line, so a skip is never silent.
- [ ] AC9 — **The command-line group cannot forget a bin.** A pytest reads the git index and fails, naming each missing bin, when a directory of `apps/system/bin/` with a `duneos.yaml` is in neither the group of Q6 nor its exclusion list. Each exclusion carries a reason in the same file. Adding a fixture bin to the index of a temporary repo (or the derivation function with a fake listing) makes the test fail.
- [ ] AC10 — **Existing guards work through the expansion.** `test_full_profiles_ship_every_bin.py`, `test_release_profiles.py`, `test_process_tools.py`, `test_profile_service_cmds.py`, `test_sd_bin_in_profiles.py`, `test_bala_led_app.py` and every other test that reads a profile's app lists assert against the expanded lists. The proof: each of them passes, and each fails when a fixture expansion withholds a required app. Exemption tables such as `FLASH_EXEMPT` keep their meaning.
- [ ] AC11 — **Adopting profiles.** `m5stack-core-default` references the group of Q6 and its expanded `apps_flash` contains `rm`, `mkdir`, `wc`, `cp`. Each other profile converted per Q7 has an expanded app set equal to its set at the merge base, unless Q7 decides otherwise. The verifier checks this by expanding the branch profile and comparing it with `git show <merge-base>:profiles/<p>/profile.yaml`. `test_bala_led_app.py:205`'s relation (led = default + 3) still holds on the expanded lists. `python3 tools/dbt.py system check --profile <p>` exits 0 for every profile under `profiles/`.
- [ ] AC12 — **Sizes measured and recorded.**
  - For each profile whose expanded `apps_flash` changes, the PR body records `python3 tools/dbt.py system size --profile <p>` before (merge base) and after: blocks used/total, free and margin. It also records the built ELF size of each added bin for that board's arch, which replaces the indicative table of *Context*.
  - Every changed profile passes `system size`.
  - If the M5 default does not fit with the full group, the PR applies the outcome Q6/Q7 decide (exclusions, SD placement or a raised `sysbin_size_kb` through `board.yaml` + bspgen) and records the figures of the option chosen. It never silently trims the group.
  - CI's "Size gate" step is green for every board.
- [ ] AC13 — **M5 board run.**
  - The owner confirms the new M5 partition table, then `python3 tools/dbt.py flash kernel` from this branch is flashed to the M5 Core first (`system flash` writes only the sysbin, not the table), then `python3 tools/dbt.py system flash --profile m5stack-core-default` succeeds.
  - `python3 tools/dbt.py shell script tests/board/profile-groups-m5.yaml --usb <M5 CP2104 port>` passes, with the log attached to the PR. The script exists in the tree and runs, each with `status: 0`:
    1. `mkdir /tmp/pg`
    2. `cp /init.yaml /tmp/pg/i`
    3. `wc /tmp/pg/i`, expecting a line count
    4. `rm /tmp/pg/i`
    5. `ls /tmp/pg`, expecting no `i`
  - The script then checks the four services of `m5core-01.yaml` in `ps` and a `klog` step with no alert of this boot.
- [ ] AC14 — **TUI keeps the reference.** A pytest drives the profile editor's `_build_profile_dict` (no Textual app needed if it can be instantiated headless, otherwise through its pure helper) on a profile with a group reference. The YAML it would save still holds the reference, not the flattened members, and still holds any exclusion. Group members are shown in the editor's state with their group (Q8).
- [ ] AC15 — **Gates.**
  - `python3 tools/dbt.py test` passes.
  - The pytest count floor in `.github/workflows/ci.yml` is raised by the number of new test cases.
  - `tools/dbt/tests/test_wiki_is_product_docs.py` passes on the updated `docs/dev/dbt/system-images.md`, which documents the definition format, the profile spelling, expansion order, exclusions, the capability rule and the fit refusal.

## Out of scope

- Any new dbt command or verb: groups are consumed by the existing `dbt system` verbs only (owner rule).
- Kernel, loader, ABI, `abi.h`, libdune, the apps' code and manifests: no `DUNEOS_ABI_VERSION` change.
- bspgen-generated files (`sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`) are never hand-edited. A sysbin size change, if Q7 picks it, goes through `board.yaml` + bspgen.
- Groups of `init_flash`/`init_sd` services, and groups of `data_on_sd`.
- The recovery profiles (`cardputer-recovery`, `t-embed-recovery`): minimal by purpose, unchanged unless the owner says otherwise.
- Fixing the TUI's existing loss of `network`/`ci_elect`/`data_on_sd` on save, beyond what AC14 needs for group references (see Risks).
- Shared SDK libraries or any runtime dedup (owner rule: apps stay statically linked).

## Risks

- **A raw reader left behind gives a wrong answer without failing.** About 15 code sites and 30 tests read `apps_flash` directly. With a separate-key spelling (Q2 option c), a forgotten reader sees a valid but incomplete list:
  - the recovery-path or process-tools rule passes or fails wrongly;
  - CI's election miscounts;
  - `release` catalogues a flash app as an SD download.

  AC4 and AC10 exist for this. An inline mapping entry makes unconverted readers crash loudly instead (`set()` of a dict raises `TypeError`).
- **M5 sysbin fit is unknown.** No recorded figure exists. The missing bins are about 33 blocks against a 26-block margin, and the M5 default already carries the launcher, games, bala and test apps. It may not fit, which pushes the Q6/Q7 choice (SD placement is moot on a bench M5 with no card, per `m5stack-core-led` header).
- **CardPuter release is at its margin** (24 free vs 26 with `shot`). Converting it must not change its expanded set (AC11), or it overflows.
- **RAM gate drift.** `rambudget.s4_candidates` adds the largest flash bin beside `sh` to the S4 scenario. A group that puts a bigger bin (`edit`, 37 KB) in flash on a profile that ships `sh` changes a gating RAM scenario. `dbt system size` must stay green on every board, not only for sysbin.
- **Capability skip hides absence.** If Q5 skips members, a user may expect `edit` on a display-less board. Hence the mandatory printed line (AC8). `sh`'s PSRAM need and `usbmode`'s USB need are not manifest capabilities, so the capability rule alone does not keep them off the M5. Q6 must place them.
- **YAML spelling trap.** A plain `@cli-core` list item is a YAML syntax error, because `@` is a reserved indicator. It must be quoted, which is why Q2 offers alternatives.
- **Name collision.** A group named like an app (`sd`, `input`) is ambiguous unless the spelling separates the namespaces.
- **LEG-38 / index-reading tests.** New tests read the git index or regenerate into `tmp_path`. They never read `build/app.elf`, `sdkconfig.board` or `.duneos_profile`. Commit before running the gates (CLAUDE.md "Commit before you measure").
- **Board-affecting change.** The M5 image changes, so the PR must not merge on green CI alone (AC13).

## Open questions

- Q1 — **Where are groups defined?** (blocking: structural choice the owner reserved)
  (a) one file per group under `profiles/groups/<name>.yaml` (the `profiles/*/profile.yaml` glob does not pick it up, but the directory name `groups` becomes unusable as a profile);
  (b) one shared file `profiles/groups.yaml` holding every group;
  (c) membership derived from a directory (`from: apps/system/bin`) with an `except:` list, so a new bin joins automatically.
  Recommended: (a), each group an explicit ordered list, with AC9's test giving (c)'s "cannot forget" guarantee while keeping membership reviewable in one diff.
- Q2 — **How does a profile reference a group?** (blocking: schema choice)
  (a) a mapping item inside the list, `apps_flash: [uart_shell, {group: cli-core}, launcher]`;
  (b) a quoted string item `"@cli-core"`;
  (c) separate keys `groups_flash: [cli-core]` / `groups_sd: [...]`.
  Recommended: (a). Placement follows the list it sits in, author order is kept, it has no YAML quoting trap, its namespace is distinct from app names, and unconverted readers fail loudly.
- Q3 — **Can a profile exclude members of a group?**
  Options: yes, on the reference (`{group: cli-core, exclude: [edit]}`); no, define a smaller group instead.
  Default: yes, on the reference. `check` refuses an exclusion naming a non-member. This is the existing `FLASH_EXEMPT` need (release profiles) expressed in the profile instead of in a test.
- Q4 — **May groups nest?**
  Options: no; yes, with cycle detection.
  Default: no. A member that names a group is refused by `check` (AC6). Nesting can be added later without breaking files.
- Q5 — **A group member that cannot run on the board** (its manifest `capabilities` are unavailable, e.g. `edit` without a display, `fwupd` without a companion):
  (a) skipped for that profile, with one printed line per member in check/build/size/flash;
  (b) a hard error, like an explicit entry, forcing an exclusion;
  (c) per-member conditions in the group file.
  Default: (a) for group-sourced members only, using the same `capabilities.unavailable()` as `check_profile`. Explicit entries keep the hard error. Skipping is visible, so nothing is dropped silently, and one group serves every board.
- Q6 — **Name and content of the first group, and what stays out.**
  Options: one `cli-core` with every bin; `cli-core` (file, text, process and system tools) plus separate groups for heavier or board-specific bins (`edit`, `sh`, `fwupd`, `shot`, `usbmode`, the network bins `iw`/`ifconfig`/`ping`).
  Default: `cli-core` = every `apps/system/bin` bin except `sh` (needs PSRAM, ADR 074), `edit` (display, 37 KB, kept on SD by release policy), `fwupd` (companion) and `usbmode` (USB boards only). Each exclusion has a written reason (AC9), and the network bins stay in, as on every current profile with WiFi.
- Q7 — **Which profiles adopt the group in this spec, and what if the M5 does not fit?**
  Options for adoption: M5 trio only; M5 trio plus a no-change refactor of `cardputer-full`, `t-embed-full`, `cardputer-release`, `t-embed-release`; every profile with a shell.
  Options if the M5 does not fit: exclusions on the M5 reference; members in `apps_sd` (useless without a card on the bench M5); raise `sysbin_size_kb` on the 16 MB M5 through `board.yaml` + bspgen.
  Default: the M5 trio (default, led and netram, to keep `test_bala_led_app`'s relation) plus a no-change refactor of the four full/release profiles (AC11). If the M5 does not fit, raise its `sysbin_size_kb` (16 MB flash, flash-first boot without SD on the bench), with the new partition sizes recorded, rather than dropping tools. The owner confirms before the partition change.
- Q8 — **How does the TUI show and edit groups?**
  Options:
  - (a) members shown individually, tagged with their group, not toggleable; save writes the reference back unchanged;
  - (b) a group shown as one row that toggles as a unit;
  - (c) toggling a member writes an exclusion.
  Default: (a). It is the smallest change that never flattens a group on save (AC14).
- Q9 — **An app that ends up in both `apps_flash` and `apps_sd` after expansion** (for example, a group in one list and an explicit entry in the other):
  Options: refuse in `check`; flash wins with a printed line.
  Default: flash wins, with one printed line. The launcher already lists the flash copy first, and the SD copy wastes nothing at boot.

## Decisions (2026-12-22)

- Q1 (owner): (a) one file per group under `profiles/groups/<name>.yaml`, explicit ordered list, with AC9's test.
- Q2 (owner): (a) a mapping item in the list, `{group: cli-core}`, with `exclude:` on the reference.
- Q3 (default): exclusions allowed on the reference. Q4 (default): no nesting.
- Q5 (owner): (a) a group member whose capability is unavailable is skipped with one printed line per member; explicit entries keep the hard error.
- Q6 (default): `cli-core` = every `apps/system/bin` bin except `sh`, `edit`, `fwupd`, `usbmode`, each with its written reason.
- Q7 (owner): adopt on the M5 trio plus the no-change refactor of the four full/release profiles; if the M5 does not fit, grow its `sysbin_size_kb` through `board.yaml` + bspgen (16 MB flash). The Builder records the old and new partition table in the spec; the orchestrator shows it to the owner before the first M5 flash with the new table.
- Q8 (default): (a) members shown tagged with their group, the reference saved unchanged. Q9 (default): flash wins, one printed line.
- Board run (AC13) is the orchestrator's (M5 `/dev/ttyUSB0`, `--port`). Builders never run git reset/restore/checkout -- <path>/stash/worktree remove; `dependencies.lock` changes during builds: leave it, never commit or restore it.

## Builder record (2026-12-22)

`python3 tools/dbt.py system size`, blocks used of the 4 KiB LittleFS blocks, margin 10% of the partition. Built ELF sizes (B, xtensa-esp32, `apps/system/bin/<n>/build/app.elf`) of the bins the M5 trio gains: cp 5748, df 4768, du 4716, find 5492, grep 8528, head 4416, input 3060, logs 3560, mkdir 3704, mv 3432, restart 3276, rm 4780, sed 9348, shot 3832, tail 4892, touch 2912, wc 4464 (netram already shipped rm).

| profile | before (merge base) | after, 1 MiB sysbin | after, 2 MiB sysbin |
|---|---|---|---|
| m5stack-core-default | 184/256, 72 free | 213/256, 43 free (margin 26) | 213/512, 299 free (margin 52) |
| m5stack-core-led | 221/256, 35 free | 250/256, 6 free: refused | 250/512, 262 free |
| m5stack-core-netram | 190/256, 66 free | 217/256, 39 free | 217/512, 295 free |

`m5stack-core-led` does not fit 1 MiB with the whole group, so per Q7 `boards/m5stack-core/board.yaml` gains `sysbin_size_kb: 2048` (bspgen regenerated). The four full/release profiles expand to exactly their merge-base sets (checked against `git show 158d7188:profiles/<p>/profile.yaml`).

Partition table of `m5stack-core` (16 MB), before and after:

```
name      offset      size           | offset      size
nvs       0x9000      0x6000         | 0x9000      0x6000
phy_init  0xf000      0x1000         | 0xf000      0x1000
factory   0x10000     0x180000       | 0x10000     0x180000
sysbin    0x190000    0x100000       | 0x190000    0x200000
userdata  0x290000    0xd70000       | 0x390000    0xc70000
```

The owner confirms this table before the first M5 flash with it; the kernel flash that carries the new partition table must come with it (`dbt flash kernel`), not `system flash` alone.

## Board run AC13 (orchestrator, 2026-12-22)
Owner confirmed the partition table (sysbin 0x100000 -> 0x200000). M5Stack Core: `dbt flash kernel` from this branch, then `system flash --profile m5stack-core-default`: both OK. `tests/board/profile-groups-m5.yaml`: 9/9 (log `specs/profile-groups-01-m5.log`). The script's step 7 was fixed on the bench: `/tmp` is flat (mkdir is a no-op) so an emptied `/tmp/pg` does not list, and `cat` of a missing file exits 0 today (a deviation the shell-conventions work fixes); the step now checks the error message.
Rerun on the branch merged with origin/main (a6fa91d2 + test fix): `dbt test` pytest 4123 passed; M5 kernel + `m5stack-core-default` flashed; `profile-groups-m5.yaml` 9/9; `smoke.yaml` 8/8 three times.
