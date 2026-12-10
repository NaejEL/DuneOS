Status: DELIVERED
Blocking questions: none
Files scope: tools/dbt/cli.py, tools/dbt/builder.py, tools/dbt/system.py, tools/dbt/toolchain/__init__.py, tools/dbt/flashimg.py, tools/dbt/qemu.py, tools/dbt/tests/test_build_skip_reporting.py, .github/workflows/ci.yml, specs/SPEC-dbt-build-01-honest-capability-skip.md
Depends on: none
Priority: 2

# SPEC — DBT-BUILD-01: `dbt build` reports a capability skip honestly
## Context
On 2026-12-10, `dbt build` in `apps/user/launcher` printed "Build OK" and produced no `build/app.elf`. The code path, confirmed by reading the source:

1. **Silent board fallback.** `tools/dbt/toolchain/__init__.py:91-97` `get_board_plugin()`: when `.duneos_board` is absent, `board_name = ""` and `board_cfg = {}`. When the file names a board with no YAML, `_read_board_yaml()` (`:38-48`) also returns `{}`. Both cases are silent. cpu/arch then default to esp32s3 / xtensa-esp32s3 (`:100-116`). No real board is selected: the build runs against an empty config with no peripherals.
2. **Capability missing.** `tools/dbt/capabilities.py:232-240` raises `CapabilityMissing("capability 'display' not available on this board (board.yaml missing display.driver)")`. `CapabilityMissing` subclasses `CapabilityNotApplicable` (`:75`). The kernel-served variant is raised at `:242-248`.
3. **Skip reported as success.** `tools/dbt/builder.py:198-206` catches `CapabilityNotApplicable`, deletes any stale `app.elf`, prints `  SKIP <reason>` and **returns `True`**. That is the same value as a real build.
4. **"Build OK" printed.** `tools/dbt/cli.py:98-103` `cmd_build` sees `True` and prints `Build OK → <app_dir>/build/app.elf`, a path that the previous step has just deleted. Exit code 0.

Other callers of `build_single` that read `True` as "an ELF exists":
- `cli.py:228-239` `cmd_buildall`: a skip is counted in `ok_list` ("N/N OK"). With a deploy path, `deploy_single` (`deploy.py:47-51`) then fails with "app.elf not found — was build successful?" and the skipped app is reported as **FAILED**. Buildall exits 1.
- `cli.py:292-298` `cmd_flash_sd`: the skip becomes a failure in the same way.
- `system.py:249-255` `build_profile` (`dbt system build`): a skip is counted as OK and the command exits 0. This is the CI `apps-build` job (`.github/workflows/ci.yml:343-375`). That job always writes `.duneos_board` and runs bspgen first, so the fallback never applies there.
- `flashimg.py:499-500`: build failures only print `[FAIL]`. `qemu.py:1006-1008` exits `EXIT_BUILD` on `False`.
- `tui.py:1744-1757` runs `dbt.py build` as a subprocess and prints "✓ <app> built." when rc is 0.

`tools/dbt/tests/test_ci_matrix.py` asserts only profile discovery (`:34`, `:198-209`). No test asserts build or skip exit semantics. The existing capability tests are in `tools/dbt/tests/test_pure_logic.py:153-170`. Test rules from CLAUDE.md apply: LEG-38 (build what you assert against, in `tmp_path`, never a gitignored artefact), and never invoke `tools/dbt.py` (enter through `dbt.cli.main()` with `PYTHONPATH=tools`).

## Scope
- Tell three build outcomes apart: built, skipped (capability missing or kernel-served), failed. Every caller of `build_single` must act on the right one.
- `dbt build`: when the app is skipped, print `SKIPPED` with the capability and the reason, never `Build OK`, and exit non-zero.
- `dbt buildall`, `dbt flash sd`, `dbt system build`: report skipped apps as a separate count and list. Do not count them as OK or FAILED. Do not try to deploy them. Keep the current exit codes: an exit is non-zero only when an app failed.
- `get_board_plugin()`: print a warning on stderr when `.duneos_board` is absent or empty, or names a board with no board.yaml.

## Acceptance criteria
All tests live in `tools/dbt/tests/test_build_skip_reporting.py`. They enter through `dbt.cli.main()` with `sys.argv` monkeypatched, or call the module functions directly. They must not start a subprocess on `tools/dbt.py`. They must not need a cross-compiler: stub `get_board_plugin` and `find_compiler` with monkeypatch. Every app dir and board YAML they use is created under `tmp_path`.

- [ ] AC1 — For an app under `tmp_path` whose `duneos.yaml` declares `capabilities: [display]`, built against a board config with no `display:`, `dbt build` writes a line containing `SKIPPED` and `display`. No captured output contains `Build OK`. `<app>/build/app.elf` does not exist. The command exits non-zero. Verified by `test_build_skipped_app_reports_skipped_and_exits_nonzero`.
- [ ] AC2 — Same as AC1, but the board declares the capability as kernel-served (monkeypatched `CAPABILITY_MAP` entry with `kernel_served`, same pattern as `test_pure_logic.py:162-170`). The output contains `SKIPPED` and the kernel-served reason, does not contain `Build OK`, and the command exits non-zero. Verified by `test_build_kernel_served_skip_is_not_build_ok`.
- [ ] AC3 — When the app builds successfully (build steps stubbed to produce `build/app.elf`), `dbt build` still prints `Build OK → …app.elf` and exits 0. Verified by `test_build_success_still_reports_build_ok`.
- [ ] AC4 — `dbt buildall` over three tmp apps (one builds, one is skipped, one fails, with `find_apps` monkeypatched) prints a summary line that reports 1 OK, 1 skipped and 1 failed. The skipped app is listed with its missing capability and is not listed as failed. Exit status is non-zero, because of the failure only. Verified by `test_buildall_counts_skips_separately`.
- [ ] AC5 — `dbt buildall` where the only apps are built or skipped exits 0, and its summary does not count the skipped app as OK. Verified by `test_buildall_only_skips_exits_zero`.
- [ ] AC6 — `dbt buildall <path>` with a skipped app copies nothing for that app under `<path>`, prints no `app.elf not found` error, and does not count it as failed. The run exits 0 when nothing failed. Verified by `test_buildall_deploy_does_not_deploy_or_fail_skipped_app`. `cmd_flash_sd` follows the same rule, verified by `test_flash_sd_skipped_app_is_not_a_failure`.
- [ ] AC7 — `system.build_profile()` with one built and one skipped app returns 0, and its summary reports the skip separately from the OK count. Verified by `test_build_profile_skip_keeps_exit_zero`. The CI `apps-build` command at `ci.yml:375` is unchanged.
- [ ] AC8 — `qemu.py` still exits `EXIT_BUILD` when a payload build fails. When a payload is skipped it also exits `EXIT_BUILD`, because the payload has no ELF to run. Verified by `test_qemu_skipped_payload_is_a_build_error`.
- [ ] AC9 — With `DUNEOS_ROOT` monkeypatched to a `tmp_path` that has no `.duneos_board`, `get_board_plugin()` writes a warning to stderr. The warning names `.duneos_board` and says that no board capabilities are available. The function still returns the esp32s3 defaults, as today. Verified by `test_missing_board_file_warns`.
- [ ] AC10 — When `.duneos_board` names a board with no `boards/<name>/board.yaml` and no `boards/<name>.yaml` under that tmp root, the stderr warning names the board. Verified by `test_unknown_board_name_warns`. When the board YAML exists, nothing is written to stderr. Verified by `test_known_board_does_not_warn`.
- [ ] AC11 — `PYTHONPATH=tools python -m pytest tools/dbt/tests -q` passes. The existing tests in `test_pure_logic.py` (including `:153-170`) pass unchanged. The CI `FLOOR` at `ci.yml:66` is raised by the number of tests added. The root `conftest.py` ignored-path guard does not fire.
- [ ] AC12 — `git diff --stat` touches no file outside the Files scope. It does not touch `boards/**`, `apps/**`, `sdk/**`, kernel sources, or `abi.h`.

## Out of scope
- Making a missing `.duneos_board` a hard error, or choosing a default board.
- Changing capability resolution itself (`capabilities.py`), the optional-capabilities logic or `CAPABILITY_MAP`.
- The TUI (`tui.py`): it already reports the non-zero exit of `dbt build` as "Build failed". Making its wording distinguish a skip is left for later.
- `flashimg.py:496-500` staging behaviour, beyond keeping it correct with the new three-way outcome. Making it fail on build errors is a separate decision.
- bspgen-generated files, the kernel, the ABI, and the CI workflow steps other than the `FLOOR` value.

## Risks
- **The return type of `build_single` changes.** Six callers (`cli.py` ×3, `system.py`, `flashimg.py`, `qemu.py`) read it as a bool. If one is missed, a skip turns back into success or into failure. AC4–AC8 cover each of them.
- **Scripts that relied on exit 0 from a skipped single-app build** will now see a non-zero exit. In the repo, only the TUI is affected, and it then says "Build failed", which is more honest but imprecise (see Out of scope).
- **The fallback warning is printed by every command that calls `get_board_plugin()`** (9 call sites). It must go to stderr only, so that no parsed stdout changes.
- **CI semantics.** If `system build` started failing on skips, profiles listing `battery_daemon` on kernel-served (adc_simple) boards would turn red. AC7 pins the exit code at 0.
- LEG-38 / CLI lessons: tests must not read a real `.duneos_board` or `boards/*/sdkconfig.board`, and must not shell out to `tools/dbt.py`.

## Open questions
- Q1 — What exit code should `dbt build` use for a skipped app: (a) 1, same as a failure; (b) a distinct code such as 2, so scripts can tell "not applicable" from "broken"; (c) 0 plus the SKIPPED line.
  Default: (b) a distinct non-zero code, defined as a named constant. The command stays non-zero so the "built" claim is never made, and scripts can still tell a skip from a failure. (c) is rejected because it is the reported bug.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Should `dbt buildall` / `dbt system build` exit non-zero when an app is skipped?
  Default: no. Keep the current semantics (non-zero only on failure). Skips are an intended per-board outcome (`capabilities.py:118-122`), and the CI `apps-build` job depends on this.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Should a missing `.duneos_board` (or an unknown board name) only warn, or refuse to build?
  Default: warn on stderr and keep the defaults. Refusing would change all 9 callers of `get_board_plugin()` and is not requested. Together with AC1, the warning removes the "silent" part.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Should a skip during `buildall <path>` / `flash sd` delete a stale `<name>.dap` already on the target from an earlier board?
  Default: no. Leave the target untouched. Deleting files on an SD card is a new destructive behaviour the need does not ask for.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Should the skip line name the board that lacks the capability (for example "on board 'unknown'")?
  Default: yes, when a board name is known. Otherwise point to the fallback warning. The board name is already available in `board_cfg["board"].get("name")` (`builder.py:181`).
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
```

Key files:
- /home/naej/repos/DuneOS/tools/dbt/builder.py (lines 193-206: the skip returns True)
- /home/naej/repos/DuneOS/tools/dbt/cli.py (lines 92-105 cmd_build, 204-256 cmd_buildall, 273-304 cmd_flash_sd)
- /home/naej/repos/DuneOS/tools/dbt/toolchain/__init__.py (lines 83-118: silent empty board_cfg)
- /home/naej/repos/DuneOS/tools/dbt/capabilities.py (lines 75, 232-248)
- /home/naej/repos/DuneOS/tools/dbt/system.py (lines 231-255, used by the CI apps-build job)
- /home/naej/repos/DuneOS/.github/workflows/ci.yml (lines 343-375 apps-build, 66 FLOOR)

One finding beyond the reported bug: `dbt buildall <path>` and `dbt flash sd` already turn a capability skip into a **FAILED** app (deploy_single cannot find the deleted ELF). In the same run, plain `buildall` counts that skip as OK. The spec fixes both through AC6.
