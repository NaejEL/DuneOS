Status: DELIVERED
Blocking questions: none
Files scope: tools/dbt/tui.py, tools/dbt/tests/test_tui_build_status.py, tools/dbt/cli.py, tools/dbt/constants.py, specs/SPEC-tui-01-build-skip-status.md, .github/workflows/ci.yml
Depends on: SPEC-dbt-build-01-honest-capability-skip
Priority: 2

# SPEC — TUI-01: the dbt TUI reports a capability skip as skipped, not "Build failed"
(All line pointers below are from the worktree `/home/naej/repos/DuneOS.harness-wt/dbt-build-01-honest-capability-skip`, which holds the merged DBT-BUILD-01 code. The local `main` checkout is behind it.)

## Goal
When the TUI's "Build App" action runs, it shows one of three outcomes: built, skipped (a missing capability, shown in amber with no error modal) or failed. "Build All" and "Deploy SD" keep their current behaviour.

## Context
- `tools/dbt/cli.py:43-45` defines `EXIT_SKIPPED = 2` ("not zero (nothing was built), not 1 (nothing is broken)"). In `cmd_build`, `cli.py:117-119` prints `SKIPPED — no app.elf produced: <reason>` and exits 2, and `cli.py:120-121` exits 1 on a real failure.
- `cmd_buildall` (`cli.py:201-263`) and `cmd_flash_sd` (`cli.py:280-319`) exit 1 only when `fail_list` is non-empty. Skipped apps are listed (`_print_skipped`, `cli.py:48`) and the exit code is 0.
- In `tools/dbt/tui.py:1744-1757`, `_worker_build_single` runs `[sys.executable, dbt.py, "build"]` with `cwd=app_dir` and treats any `rc != 0` as failure: `_err("Build failed", "Check the log for compiler errors.")`. That message is wrong for a skip.
- `tui.py:1718-1731` (`_worker_build_all`) and `tui.py:1770-1788` (`_worker_flash_sd`) test only `rc != 0`. Because of the exit codes above, that is already correct for skips.
- Precedent to follow: `gate_status(rc)` at `tui.py:1218-1229` is a pure module-level function mapping rc to `(label, colour)`. It paints exit 3 ("a gate could not run") amber `#d29922` instead of red `#f85149`, and success is `#3fb950`. `tools/dbt/tests/test_tui_tests_menu.py` tests it headlessly by importing `dbt.tui` and using `inspect.getsource` on `DbtApp` workers. `test_tui_sdkconfig_guard.py` uses a `FakeApp` with a `call_from_thread` stub.
- CI installs `textual` for the dbt suite on purpose (`.github/workflows/ci.yml:41-47`: a missing import is a collection error that aborts the whole run). So a new test may `from dbt import tui` the same way the existing TUI tests do.
- CLAUDE.md lessons that apply here: a test must not invoke `tools/dbt.py`, since it bootstraps a venv from PyPI; enter through modules with `PYTHONPATH=tools`. A test must not read gitignored artefacts, which the root `conftest.py` enforces. Commit before running the gates.
- `specs/SPEC-dbt-build-01-honest-capability-skip.md` lists this TUI wording as out of scope and "left for later", which is what this spec picks up.

## Acceptance criteria
- [ ] AC1 — `tools/dbt/tui.py` exposes a pure module-level function, analogous to `gate_status`, that maps a single-app `dbt build` exit code to `(label, colour)`. A new test `tools/dbt/tests/test_tui_build_status.py` asserts all three cases:
  - rc 0 gives a "built" label in `#3fb950`.
  - rc equal to `dbt.cli.EXIT_SKIPPED` gives a label containing "skipped" (case-insensitive) in amber `#d29922`, and that label does not contain "fail".
  - rc 1 gives a label containing "fail" in `#f85149`.
- [ ] AC2 — The skip mapping comes from `EXIT_SKIPPED`, not a separate literal. The test asserts that `build_status(cli.EXIT_SKIPPED)` returns the skipped outcome. It also checks, via `inspect.getsource` of the mapping function or the worker, that the source names `EXIT_SKIPPED` and does not compare `rc` against a bare `2`.
- [ ] AC3 — `DbtApp._worker_build_single` uses that mapping. A source-inspection test asserts that the worker calls the mapping function, and that the string `"Build failed"` is not emitted for the skip branch: the error modal `_err` is reached only when the mapped outcome is a failure.
- [ ] AC4 — The skip path posts no error modal. A test drives the decision logic with a `FakeApp` that records `call_from_thread` calls, as in `test_tui_sdkconfig_guard.py`, and asserts the following. A `_worker_build_single` that cannot be driven headlessly (it is a `@work` thread) does not satisfy this AC as written; it is then met by a test on whatever plain helper the worker delegates to.
  - rc 2 gives one `_log` call carrying the amber colour and the app name, and zero `_err` calls.
  - rc 1 gives one `_err` call.
  - rc 0 gives one `_log` in green.
- [ ] AC5 — "Build All" and "Deploy SD" are unchanged. A source-inspection test asserts that `_worker_build_all` and `_worker_flash_sd` still branch on `rc != 0` (`_err` on non-zero, success log on 0). `git diff` of those two methods is empty.
- [ ] AC6 — No test in `tools/dbt/tests/` invokes `tools/dbt.py`, `dbt.py` or a subprocess of the CLI. `grep -n "dbt.py\|subprocess" tools/dbt/tests/test_tui_build_status.py` finds no call site, string constants used for argv comparison excepted.
- [ ] AC7 — `python -m pytest tools/dbt/tests -q` passes, run after `git add`/commit per CLAUDE.md, with the new tests collected and not skipped. This holds with `textual` installed as in CI. No `importorskip` is added that would turn the new tests into silent skips.

## Out of scope
- The exit-code semantics of `dbt build`, `buildall` and `flash sd` in `cli.py`, apart from relocating the `EXIT_SKIPPED` constant if Q2 says so.
- Surfacing per-app skip counts for Build All or Deploy SD in the TUI (see Q1).
- Other TUI workers: kernel, sysbin, gates, bspgen.
- Kernel, HAL, apps, boards, ABI, and bspgen-generated files.

## Risks
- Import cycle: `cli.py:525` imports `.tui` lazily, so a top-level `from .cli import EXIT_SKIPPED` in `tui.py` works today. It does pull in all of `cli`'s imports (qemu, testing, img...), and it would break if `cli` ever imports `tui` at module top.
- `rc == 2` can also come from argparse usage errors (argparse exits 2). With the fixed argv the TUI uses this should not happen, but if it does, a mis-invocation would be shown as a skip.
- Cancelling with `x` SIGTERMs the child, which gives a negative rc on POSIX or 1 on Windows. `_worker_build_single` has no `_cancelled` check, unlike sysbin (`tui.py:1609-1612`). A cancel will therefore still show as a failure; that is existing behaviour and is not changed here.
- Source-inspection tests are brittle against renames. That is accepted, because it is the established pattern in `test_tui_tests_menu.py`.

## Open questions
- Q1 — Build All and Deploy SD exit 0 when some apps were skipped, so the TUI prints "✓ All apps built." even when some were skipped. Should the TUI say so, for example by parsing the `N SKIPPED` summary line? Options: (a) leave as is; (b) parse stdout for `SKIPPED` and add an amber note.
  Default: (a). The need says to keep the buildall / flash sd semantics, and the CLI output already streamed into the log lists the skipped apps.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Where should `EXIT_SKIPPED` live so `tui.py` can use it without importing `cli`? Options: (a) `from .cli import EXIT_SKIPPED` in `tui.py`; (b) move it to `tools/dbt/constants.py` and re-export it from `cli`.
  Default: (b). `tui.py` already imports `.constants` (`tui.py:30`), and `cli.EXIT_SKIPPED` stays valid for DBT-BUILD-01's tests.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Exact wording of the skip line. Options: "⊘ <app> skipped — not applicable to this board" or "<app> SKIPPED (missing capability) — see log".
  Default: "<app> skipped — not applicable to this board (see log)", in amber `#d29922`. This matches the CLI's "not applicable to this board" wording (`cli.py:48`) and `gate_status`'s amber.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Should the skip also raise a non-error notification (a toast) in addition to the log line? Options: (a) log line only; (b) log plus `notify(severity="warning")`.
  Default: (a). This mirrors `gate_status`'s exit-3 handling, which only logs.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
