Status: DELIVERED
Blocking questions: none
Files scope: boards/m5stack-cardputer/board.yaml, boards/lilygo-t-embed-cc1101/board.yaml, tools/dbt/tests/test_bspgen_main_task_stack.py, tools/dbt/tests/test_main_task_stack_floor.py, kernel/duneos_loader/src/loader.c, kernel/duneos_loader/include/duneos/manifest_depth.h, main/main.c, docs/adr/040-config-layering.md, docs/dev/**, ROADMAP.md, CHANGELOG.md, .duneos_board, .duneos_idf, .duneos_port
Depends on: none
Priority: 2

# SPEC — STACK-01: enlarge the CardPuter's main_task stack back above the boot-stack floor

## Context

`main_task` runs the whole boot: the LittleFS mount, the SD mount, the loader scan of every `.dap` and the init.yaml launch. An overflow there does not report itself. It lands in the adjacent heap and corrupts TLSF (LEG-37, CLAUDE.md Hard-Won Lessons). The free margin is published to `/tmp/state/stack` by `publish_boot_stack_mark()` (`main/main.c`), and `free` prints it as `boot stack  peak P  of T  (F free)`.

LEG-05 and LEG-41 recorded the worst measured CardPuter boot at **844 B free** (peak 4276 of 5120, 784 B after the 60 B end-of-stack watchpoint; `loader.c:1347-1362`, `specs/SPEC-leg-41-manifest-json-recursion.md`). That value has been the floor every later change was held to. The board run of 2026-12-13 measured the CardPuter **below** it on every boot: 828 / 812 / 796 / 764 / 748 / 732 B free, with a worst case of **peak 4388 B of 5120, 732 B free**. The T-Embed measured 1512 down to 1240 B free (peak 4392 of 5632), which is above the floor.

The stack size is **per board**, not project-wide. `main_task_stack:` in `board.yaml` becomes `CONFIG_ESP_MAIN_TASK_STACK_SIZE` in the generated `sdkconfig.board`, which overrides `sdkconfig.defaults` (ADR 040; `tools/duneos-bspgen.py:1130-1151`). The values are 4608 on the CardPuter and 5120 on the T-Embed. ESP-IDF adds `TASK_EXTRA_STACK_SIZE` (512 B on this picolibc build), so the real stacks are 5120 and 5632 B. Owner ruling: enlarge main_task.

Floor-derived minimum for the CardPuter is `4388 + 844 − 512 = 4720` B Kconfig. This spec raises `main_task_stack` from 4608 to **5120** (real 5632 B). At the measured peak that leaves 1244 B free, or 1184 B after the watchpoint. The new value is the T-Embed's value, and it is about 400 B above the floor, against a peak that drifted +112 B (4276 → 4388) in three months. The cost is +512 B of internal DRAM on a board with no PSRAM. The relevant internal-RAM gate is `duneos_wifi_init()` (`drv_wifi.c`: `WIFI_INIT_MIN_FREE_INTERNAL` 55 KiB, `WIFI_INIT_MIN_LARGEST_BLOCK` 16 KiB), which refuses with `-ENOMEM` and the klog line `wifi init deferred: internal RAM tight`.

## Scope

- `boards/m5stack-cardputer/board.yaml`: `main_task_stack` from 4608 to 5120. The comment block above it carries the new derivation: the 2026-12-13 measurement, real stack = Kconfig + 512, the watchpoint's 60 B, and the resulting margin.
- One new pytest guarding the floor for every board that declares `main_task_stack`, reading only tracked files.
- Update the existing assertions that pin 4608 and its old derivation tokens.
- Correct every claim that states the CardPuter's *current* main_task stack as 5120 B real / 4608 Kconfig (`loader.c`, `manifest_depth.h`, `docs/dev/adding-a-board.md`, ADR 040, ROADMAP). Grep the tree for the claim, per the "Correct a wrong claim everywhere" lesson. Historical measurement records stay, marked as historical.
- ROADMAP row and CHANGELOG entry.

## Acceptance criteria

- [ ] AC1 — `boards/m5stack-cardputer/board.yaml` declares `main_task_stack: 5120`. Verified by `python -m pytest tools/dbt/tests/test_bspgen_main_task_stack.py -q` with `test_the_cardputer_value_is_the_measured_one` updated to 5120.
- [ ] AC2 — `tools/dbt/tests/test_main_task_stack_floor.py` exists. For every board whose tracked `board.yaml` declares `main_task_stack`, it asserts `main_task_stack + 512 − worst_measured_peak ≥ 844`. The test names its constants: 512 = `TASK_EXTRA_STACK_SIZE`, 844 = LEG-05/LEG-41 floor, peaks 4388 (CardPuter) and 4392 (T-Embed), dated 2026-12-13. A declaring board with no recorded peak fails the test. Verified by `python -m pytest tools/dbt/tests/test_main_task_stack_floor.py -q` passing, and failing when the CardPuter value is set back to 4608 (mutation check reported in the PR).
- [ ] AC3 — The new test opens no gitignored path and does not invoke `tools/dbt.py`. Verified by the root `conftest.py` guard staying green and by `grep -n "dbt.py\|sdkconfig.board" tools/dbt/tests/test_main_task_stack_floor.py` returning nothing.
- [ ] AC4 — The derivation comment above the CardPuter's `main_task_stack` contains `2026-12-13`, `4388`, `5632`, `844` and the post-watchpoint margin. Verified by `test_the_cardputer_value_carries_its_derivation` updated to those tokens.
- [ ] AC5 — `sdkconfig.defaults` does not set `CONFIG_ESP_MAIN_TASK_STACK_SIZE`, and no tracked source other than `boards/*/board.yaml` sets it, except kincony-A16's pre-existing raw `kconfig:` entry. Verified by `git grep -n "CONFIG_ESP_MAIN_TASK_STACK_SIZE=" -- ':!boards/*/sdkconfig.board'`.
- [ ] AC6 — `python -m pytest tools/dbt/tests -q` passes, run after `git add` (commit before measuring).
- [ ] AC7 — After bspgen, `idf.py build` passes with no new warning for every board in `boards/`, the CI board matrix. Verified by the CI build jobs being green.
- [ ] AC8 — `git grep -n "4608"` outside historical measurement records shows no statement that the CardPuter's current main_task stack is 4608 / 5120 real. Verified by the reviewer on the grep output attached to the PR.

## Board run (post-merge)

Owner decision 2026-12-13: this spec merges on green CI. The board run below is done afterwards in a grouped hardware session and recorded in the ROADMAP row, which stays "board run open" until then. It is **not** an acceptance criterion of the build cycle. The verifier reports it as pending, never as failed.

- [ ] MANUAL (post-merge) — Run three cold boots on each board, with an SD card and each board's default profile, then read `free` at the shell. M5Stack CardPuter: every boot shows `of 5632` and ≥ 844 B free, and the expected value is ≥ 1100 B. LilyGO T-Embed CC1101: unchanged at `of 5632`, ≥ 844 B free. Neither board shows a stack-overflow or end-of-stack watchpoint report. On the CardPuter, `wifi` connects to a known AP and klog has no `wifi init deferred: internal RAM tight` line. Record the six figures in the ROADMAP row (LEG-37).

## Out of scope

- `sdkconfig.defaults` stack policy and the six boards on ESP-IDF's default (ADR 040: per-board measurement).
- kincony-A16's raw `kconfig:` value.
- Reducing the boot stack's depth (loader, LittleFS chain).
- The T-Embed value, except comment refresh.
- bspgen-generated files (`sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`) are never hand-edited.
- No ABI change.

## Risks

- +512 B of internal DRAM on the no-PSRAM CardPuter shrinks the app arena and the WiFi bring-up headroom (55 KiB free / 16 KiB largest-block gate). This could turn WiFi into a deterministic `-ENOMEM` deferral. Only the board run shows it.
- The 2026-12-13 peak comes from a few boots under one profile. A deeper path (SD error path, a larger `/bin`) can exceed it. The watchpoint only names overflows that land in the last 32 B.
- Stale build dirs keep 4608. `sdkconfig_check.py` refuses the contradiction, so a full clean is expected.
- The existing tests pin old tokens (3764, 4548, 784). Editing the comment without updating them reddens CI.

## Open questions

- Q1 — Where should the larger value live? The brief says `sdkconfig.defaults` 3584 → 4096, but the CardPuter is already at 4608 per board, and ADR 040 forbids project-wide stack sizing. Options: (a) CardPuter `board.yaml` → 5120; (b) `sdkconfig.defaults`, which would not change the CardPuter at all.
  Default: (a). (b) leaves the measured board unchanged and silently moves six unmeasured boards.
  Answer: (a). (b) leaves the measured board unchanged and silently moves six unmeasured boards. (default applied automatically)
- Q2 — Value: 4864 (real 5376, ~988 B free at the measured peak, +256 B DRAM) or 5120 (real 5632, ~1244 B free, +512 B DRAM)?
  Default: 5120. It matches the T-Embed and leaves about 400 B above the floor against an observed +112 B drift. 4864 would barely clear the floor after the next drift.
  Answer: 5120. It matches the T-Embed and leaves about 400 B above the floor against an observed +112 B drift. 4864 would barely clear the floor after the next drift. (default applied automatically)
- Q3 — Should the floor test also cover boards with no recorded measurement (kincony-A16 raw entry, boards on the default)?
  Default: no. It covers the boards that declare `main_task_stack`. Unmeasured boards have no peak to test against.
  Answer: no. It covers the boards that declare `main_task_stack`. Unmeasured boards have no peak to test against. (default applied automatically)
