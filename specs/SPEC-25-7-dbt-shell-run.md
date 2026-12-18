# SPEC — Headless board shell (`dbt shell`) and board-checked deploy

Status: APPROVED (owner delegated defaults, 2026-12-18)
Blocking questions: none
Files scope: tools/dbt/shell.py, tools/dbt/serial_ports.py, tools/dbt/board_reset.py, tools/dbt/cli.py, tools/dbt/deploy.py, tools/dbt/builder.py, tools/dbt/flashimg.py, tools/dbt/system.py, tools/dbt/tests/test_shell_*.py, tools/dbt/tests/test_deploy_board_match.py, tools/dbt/tests/test_serial_ports.py, tools/dbt/tests/test_board_reset.py, tests/board/**, docs/dev/dbt/overview.md, docs/dev/dbt/testing.md, docs/dev/build-and-flash.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md
Delivered when: the host gates are green, and `dbt shell script tests/board/smoke.yaml` has passed on the CardPuter and on the T-Embed, each selected by `--usb` while both boards are plugged in, with that run recorded in `ROADMAP.md` §6 "Pending board runs". Under the 2026-12-13 policy the board run may follow the merge.

## Context

ROADMAP item 25.7 ("Headless board shell", owner 2026-12-14) asks for a non-interactive `dbt shell run "<cmd>"`. It prints the command's output and exits with a status. It shares the port resolver of `dbt flash` (DBT-FLASH-01/02), handles board quirks inside dbt (prompt wait, end of output found through a sentinel echo), and lets the owner and the headless agents test a board with dbt alone.

The 2026-12-18 board runs were driven by scratch scripts. Their proven behaviour is what this spec turns into dbt commands:
- **One command** (`bt/sh.py`, `c18/s.sh`). Open the tty at 115200 baud, reset the input buffer, send `\r\n`, wait 0.3 s, drain, send `<cmd>\r\n`, read for a fixed number of seconds. The output is then cleaned: `\r` turned into newlines, `\x1b[K` removed, prompt lines (`[<cwd>]$ `, built in `shell_core.c` `build_prompt`) and blank lines dropped.
- **Exit status**: a second call `echo $?`, keeping the last line matching `^-?[0-9]+$`. The status can be negative.
- **Board selection by USB path** (`3-2`, `3-4`). The tty is found under `/sys/bus/usb/devices/<path>:1.0/tty`. After a reboot the scripts wait for it to come back (up to 60 s), then wait another 15–18 s.
- **Reboot and download**: `reboot` / `reboot download` typed at the shell, then the 1200-baud touch (`c18/touch2400.py`, `br18/flash3.sh`). This already exists as `tools/dbt/board_reset.py` (`recover`, `cmd_reboot`), and it follows the board by USB location (`_same_port`).
- **Fetch klog**: the `klog` command. `c18/cur.sh` keeps only the part after the last `ring kept from previous boot` line (emitted by `kernel/duneos_kernel/src/klog.c:67`). The output is then grepped for `backtrace|canary|watchpoint|guru|panic|abort|corrupt|starved|liveness|stack overflow|task watchdog`, and `alloc failed` is counted.
- **Ctrl-C**: `c18/ctrlc2.py` and `br18/lines.py` (`^C`) interrupt a running command and then read `$?`.
- **Multi-step runs**: `br18/common.sh`, `boots.sh`, `c18/full.sh`, `proc.sh`. Each runs N boots, `ps`, `free`, `run test_crash` and its status, then checks klog for alerts.

Existing code to build on:
- `tools/dbt/serial_ports.py`: `PortRecord.location`, `usb_port_path()`, `resolve_port()`, `.duneos_port` / `DUNEOS_PORT`, and the ambiguity refusals.
- `tools/dbt/board_reset.py`: the `Seams` injection pattern, `SHELL_RATE=115200`, touch rates 1200/2400.
- `tools/dbt/screenshot.py`: another shell driver, with `_send` / `_await_match` over an injectable serial factory.

Every DuneOS board reports the same USB serial number (`board_reset._same_port` comment). With two boards attached, the USB path is therefore the only stable selector.

**The deploy trap found on 2026-12-18.** `cmd_system_deploy` (`tools/dbt/cli.py`) calls `deploy_single(app_dir, stage, …, board=profile["board"])`. `deploy_single` (`tools/dbt/deploy.py`) copies `<app>/build/app.elf` without checking which board it was built for: `board` only feeds the `requires` warning. App build dirs are shared across boards (`br18/deploy.sh` had to run `buildall` first for that reason). So `dbt system deploy --profile X` can put on X's card an app built for another board.

`build_single` (`tools/dbt/builder.py`) does not record the board in a way tied to the ELF:
- It rewrites `build/_board.h` (`DUNEOS_BOARD_NAME`) before compiling.
- A failed build can leave an older `app.elf` in place.
- Only a capability skip deletes `app.elf`.

Conventions that apply:
- Tests enter through `dbt.cli.main()`, never `tools/dbt.py`.
- The root `conftest.py` fails a test that opens a gitignored path. `.duneos_port` and `.duneos_board` are gitignored.
- No board in CI.
- The wiki is product documentation, with no ticket IDs (`test_wiki_is_product_docs.py`).

## Scope

1. A `dbt shell` command family over the board's serial shell:
   - `dbt shell run "<cmd>"`: runs one command, prints its cleaned output, reports the board's `$?`, and exits with a status derived from it.
   - `dbt shell wait`: blocks until the shell prompt answers.
   - `dbt shell klog`: prints the klog dump, optionally only the current boot (`--this-boot`), optionally written to a file.
   - `dbt shell script <file.yaml>`: runs a checked-in multi-step board run with expectations, and prints one PASS/FAIL line per step and a summary.
2. Board selection shared by the `dbt shell` family and `dbt reboot`: `--port <device>`, a new `--usb <bus-path>` (for example `3-2`), or else the existing resolution (`.duneos_port`, `DUNEOS_PORT`, auto-detection), with the existing ambiguity refusals.
3. `dbt reboot` (plain and `--download`) accepts `--usb`. A plain reboot can optionally wait until the shell prompt answers again (`--wait-prompt`).
4. A checked-in board-run script format, a directory that holds such scripts (`tests/board/`), and one script there (`smoke.yaml`).
5. Deploy and sysbin staging refuse an app whose built ELF was produced for a board other than the target's.
6. Documentation of the new commands and the deploy rule. ROADMAP 25.7 is updated.

## Acceptance criteria

Every test below lives under `tools/dbt/tests/`. It drives dbt through `dbt.cli.main([...])` (with `PYTHONPATH=tools`) or the module's public functions, and replaces the serial port with an in-memory fake through an injectable seam. Each test passes:
- without a board;
- without `pyserial` being importable;
- without reading or writing `.duneos_port` / `.duneos_board` (port and board files are redirected to `tmp_path`).

All of them run in `python3 tools/dbt.py test`.

### `dbt shell run`

- [ ] AC1 — `dbt shell run` exists and is wired in.
  - `cli.main(["shell", "run", "--help"])` exits 0.
  - Its help names `--port`, `--usb`, `--timeout` and `--interrupt-after`.
  - `cli.main(["shell", "--help"])` lists `run`, `wait`, `klog` and `script`.
  - Verified by `test_shell_cli.py`.
- [ ] AC2 — Output and status.
  - Setup: a fake shell that echoes each typed line, prints `hello\r\nworld\r\n`, sets status 0, and redraws the prompt `[/]$ ` with `\r\x1b[K`.
  - `shell run "echo hello"` writes exactly `hello\nworld\n` to stdout. That output carries no prompt, no echoed command, no sentinel text, no `\r` and no `\x1b[K`.
  - It reports the status (`[exit 0]` on stderr) and exits 0.
  - Verified by `test_shell_run.py::test_output_and_status_zero`.
- [ ] AC3 — Non-zero statuses map to the process exit code as follows:
  - a board status in `1..123` exits with that value;
  - a board status of `0` exits 0;
  - a board status outside `0..123` (negative, or ≥ 124) exits 1 and still prints the real value (`[exit -12]`).
  - Verified by `test_shell_run.py::test_status_mapping`, which runs statuses 3, 200 and -12.
- [ ] AC4 — The sentinel is not fooled.
  - If the echoed command line itself contains the sentinel's text, that echo does not end the read.
  - If the command's output contains a line that looks like a status line from another invocation, the true status is still read.
  - The sentinel carries a value unique to each invocation (two consecutive runs send different sentinels).
  - Verified by `test_shell_run.py::test_sentinel_echo_and_spoof`.
- [ ] AC5 — Timeout.
  - When the fake shell never prints the sentinel, `shell run --timeout 2` (on a fake clock) behaves as follows:
    - prints the output received so far;
    - sends one Ctrl-C (`\x03`);
    - prints a message naming the timeout;
    - exits 124.
  - When the prompt never appears at all, the exit is 124 and the message says no shell prompt answered on the device it names. The run does not hang.
  - Verified by `test_shell_run.py::test_timeout_interrupts` and `::test_no_prompt`.
- [ ] AC6 — Interrupt.
  - `shell run "run poll_smoke" --interrupt-after 18` sends `\x03` after 18 s (fake clock), then reads and reports the status the shell gives after the interrupt.
  - A command that leaves the shell in a continuation prompt (a SCRIPT-01 multi-line block, for example `for i in 1 2`) is answered with a Ctrl-C and a non-zero exit with a message saying the command opened an unterminated block.
  - Verified by `test_shell_run.py::test_interrupt_after` and `::test_unterminated_block`.
- [ ] AC7 — Prompt wait before sending.
  - The command is written only after a prompt has been seen.
  - With a fake that first emits boot noise for 5 s (fake clock) and only then a prompt, nothing but the wake-up newline is written before the prompt.
  - The same holds when the resolved port is a USB-Serial-JTAG device (`303a:1001`), which resets when opened.
  - Verified by `test_shell_run.py::test_waits_for_prompt`.
- [ ] AC8 — Input limits.
  - A command longer than the shell's line limit (255 bytes, `LINE_MAX_LEN 256` in `apps/system/shell_core/shell_core.c`) or containing a newline is refused with exit 125 before the port is opened (the fake serial factory is never called).
  - Verified by `test_shell_run.py::test_rejects_long_or_multiline`.
- [ ] AC9 — Baud rate. Every serial port the `dbt shell` family opens is opened at 115200 baud, never 1200 or 2400 (the kernel's touch rates).
  - Verified by `test_shell_run.py::test_shell_rate`.

### Board selection

- [ ] AC10 — Selection rules (`serial_ports.py`).
  - `--usb 3-2` picks the attached DuneOS record whose `usb_port_path(location)` is `3-2`, even with a second DuneOS board on `3-4`.
  - `--usb` naming a path with no attached Espressif device exits 125 with a message that names the path and lists the attached boards with their USB paths.
  - `--usb` together with `--port` is refused by argument parsing.
  - With neither option, the existing resolution applies (`.duneos_port`, then `DUNEOS_PORT`, then auto-detection), and two DuneOS CDC boards produce the existing ambiguity refusal. That refusal text now also suggests `--usb <path>` for each listed board.
  - Verified by `test_serial_ports.py::test_resolve_by_usb_path*` and `test_shell_run.py::test_ambiguous_boards_refused`.
- [ ] AC11 — Port follows the board. When the tty name of the board on `--usb 3-2` changes between two listings (re-enumeration), `shell wait --usb 3-2` opens the new tty name and does not fail on the old one.
  - Verified by `test_shell_run.py::test_usb_path_follows_reenumeration`.

### Deploy refuses foreign builds

- [ ] AC12 — Board record.
  - After a successful `build_single` for board B, the app's build output records B, and the record is bound to that `app.elf`.
  - A build for B that fails after compilation started does not leave an `app.elf` that is recorded as B. Either `app.elf` is absent, or it is still recorded as its original board.
  - Verified by `test_deploy_board_match.py::test_record_written_with_elf` and `::test_failed_build_not_recorded`. They use a fake toolchain or the builder's recording helper, with no real compiler.
- [ ] AC13 — System deploy check.
  - `cli.main(["system", "deploy", "--profile", P, "--to", <tmp dir>])`, where P's board is B and at least one app in `apps_sd` has an `app.elf` recorded for board A ≠ B (or has no record at all), exits non-zero before anything is written.
  - The target directory stays empty: no `.dap`, no `init.yaml`, no assets.
  - The message lists every mismatched app with the board its ELF was built for and the board the profile targets, and names the command that rebuilds them for B.
  - With every app recorded for B, the same call deploys as before and exits 0.
  - Verified by `test_deploy_board_match.py::test_system_deploy_refuses_foreign` and `::test_system_deploy_matching_ok`.
- [ ] AC14 — Single-app deploy. `dbt deploy` run in an app whose ELF is recorded for a board other than the active one (`.duneos_board`, redirected in the test) exits non-zero without writing, and names both boards.
  - Verified by `test_deploy_board_match.py::test_single_deploy_refuses_foreign`.
- [ ] AC15 — Sysbin staging. Sysbin staging (`flashimg._stage`, reached by `dbt system build` / `system flash --no-build`) refuses an `app.elf` recorded for another board with the same message, so `--no-build` cannot ship a foreign app into the image.
  - Verified by `test_deploy_board_match.py::test_sysbin_stage_refuses_foreign`.

### `dbt shell klog`

- [ ] AC16 — klog output.
  - Setup: a fake `klog` answer with two `--- ring kept from previous boot ---` marker lines.
  - `shell klog` prints the whole dump.
  - `shell klog --this-boot` prints only the lines after the last marker.
  - `--out F` writes that text to F and prints nothing else on stdout.
  - Verified by `test_shell_klog.py`.

### `dbt shell script`

- [ ] AC17 — Format and validation.
  - `dbt shell script --check <file>` validates a script without opening any port: exit 0 when valid, non-zero naming the step index and field when not.
  - Step kinds:
    - `wait_prompt` (timeout);
    - `run` (command, timeout, interrupt_after, `status`: an integer, `nonzero` or `any`; `expect`: list of regexes that must each match a line; `expect_not`: list of regexes that must match no line);
    - `reboot` (plain only; waits for the prompt again);
    - `klog` (`this_boot`, `save` file name, `alerts: none`, `alerts_pattern` override);
    - `sleep` (seconds);
    - `repeat` (count, steps).
  - Unknown keys and unknown step kinds are errors.
  - Verified by `test_shell_script.py::test_schema_*`.
- [ ] AC18 — Execution and report.
  - Against a fake board, `dbt shell script` prints one line per executed step, `PASS` or `FAIL` plus the step's index and command, and on a FAIL the first unmatched expectation or the unexpected status. It ends with a summary `N passed, M failed`.
  - It exits 0 only when every step passed.
  - It continues after a failed step unless `--fail-fast` is given.
  - A port lost mid-run, or not found again after a `reboot` step within its budget, ends the run with exit 125.
  - Verified by `test_shell_script.py::test_report_and_exit`, `::test_fail_fast`, `::test_port_lost`.
- [ ] AC19 — Default alerts pattern.
  - The default `alerts: none` pattern matches each of `backtrace`, `canary`, `watchpoint`, `guru`, `panic`, `abort`, `corrupt`, `starved`, `liveness`, `stack overflow`, `task watchdog` (case-insensitive).
  - A `klog` step with `alerts: none` fails when one of those words appears after the last boot marker, and passes when one appears only before it.
  - Verified by `test_shell_script.py::test_klog_alerts`.
- [ ] AC20 — `--log` file. `--log <file>` writes the full raw transcript of every step (command, cleaned output, status) to the file. Saved klog files go next to it.
  - Verified by `test_shell_script.py::test_log_and_saves`, using `tmp_path`.
- [ ] AC21 — Checked-in scripts.
  - `tests/board/smoke.yaml` exists, is tracked, and contains: a `wait_prompt` step; a `run` of a command present in every profile's shell, expecting status 0; a `klog` step with `alerts: none`; a `reboot`; and a second `klog` with `this_boot: true` and `alerts: none`.
  - `test_shell_script.py::test_checked_in_scripts_valid` validates every tracked `tests/board/*.yaml`, listed via `git ls-files` and read from the index.

### `dbt reboot`

- [ ] AC22 — `--usb` and `--wait-prompt`.
  - `cli.main(["reboot", "--usb", "3-4"])` and `cli.main(["reboot", "--download", "--usb", "3-4"])` reach the board on `3-4`, ignoring a second DuneOS board on `3-2`: the fake serial factory is opened only on 3-4's tty.
  - `reboot --wait-prompt` returns only after the prompt answers on the re-enumerated port, and exits 124 if it does not answer within its budget.
  - The existing `test_board_reset.py` tests still pass.
  - Verified by `test_board_reset.py::test_reboot_by_usb*`.

### Documentation and gates

- [ ] AC23 — Documentation.
  - `docs/dev/dbt/overview.md` documents `dbt shell run/wait/klog/script`, `--usb`, the exit-code table of AC3/AC5/AC8, and the deploy board rule.
  - `docs/dev/dbt/testing.md` documents the script format and `tests/board/`.
  - `ROADMAP.md` 25.7 is marked delivered on the host (`[~]`), with its board run listed in §6.
  - `CHANGELOG.md` has an entry.
  - `test_wiki_is_product_docs.py` passes.
- [ ] AC24 — Gates. `python3 tools/dbt.py test` passes. No kernel, HAL, libdune or app source changes, so `DUNEOS_ABI_VERSION` is unchanged (`git diff` of `kernel/`, `arch/`, `libdune/`, `apps/`, `sdk/` is empty).

## Out of scope

- Any kernel, shell (`apps/system/*_shell`, `shell_core`), libdune, SDK or ABI change. The shell is driven as it is today.
- An interactive console. `dbt monitor` does not exist today; only `dbt flash kernel --monitor` does. Creating or renaming it is not part of this spec.
- Flashing by USB path (`dbt flash kernel` / `dbt system flash` gaining `--usb`). The `flash2.sh` flow stays out of scope (see Q8).
- MTP or SD transfers from scripts (`mtp_put.py`), screenshots from scripts, and TCP peers (`sockpeer.py`).
- `reboot --download` as a script step (it leaves the board in ROM).
- The TUI (`tools/dbt/tui.py`).
- bspgen-generated files (`boards/*/board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`) and `board.yaml` files.
- Running any board script in CI.

## Risks

- **Two readers on one tty steal alternating bytes** (Hard-Won Lesson). Two `dbt shell` processes on the same board, or `dbt shell` beside an open terminal, corrupt each other's output and status (see Q5).
- **Prompt detection.** The prompt is `[<cwd>]$ ` and changes with `cd`. A command whose output ends in `]$ ` could be taken for a prompt. The sentinel, not the prompt, must end a `run`.
- **Shell history.** The shell keeps 8 history entries (`HISTORY_DEPTH 8`). Sentinel lines enter it and push out the user's entries. This is harmless for headless runs, but visible to someone who then opens a terminal.
- **Boards without `usb_shell`.** A board whose profile has no `usb_shell` never shows a prompt. dbt must time out with a clear message (AC5), never hang. The same applies to a board stuck in a liveness reboot loop.
- **Re-enumeration timing.** After a reboot the CDC comes back with a new tty name and devnum. The scripts needed 6 s + up to 120 s + 18 s. Budgets that are too short give false FAILs; budgets that are too long slow every run.
- **Deploy false positives.** If the board record is derived from `_board.h` instead of being tied to the ELF, a failed rebuild passes the check with a foreign ELF (AC12 covers it). Existing build dirs have no record, so every app must be rebuilt once after this lands (Q10).
- **`.duneos_port` and `.duneos_board` are gitignored.** A test that reads them is failed by the root `conftest.py`. The `_PORT_FILE` and board-file lookups must be redirectable.
- **pyserial in CI.** A test that imports `serial` at collection time reddens a run without pyserial, the way the `dbt.tui` → `textual` import failure once left 202 tests unrun. Imports must stay lazy, as in `board_reset._open_serial`.
- **No RAM or ABI impact on the device**: the change is host-side only.

## Open questions

- Q1 — Exit-code mapping for board statuses outside `0..123`, including negative ones (`^-?[0-9]+$` is seen on the board). Options: (a) exit 1 and print the real value; (b) exit `status & 0xFF`; (c) always exit 0 and print the status.
  Default: (a), as in AC3. It keeps 124 (timeout) and 125 (dbt-side error) unambiguous, like `timeout(1)`.
- Q2 — Where the status is printed. Options: (a) `[exit N]` on stderr; (b) last line of stdout; (c) only through the exit code.
  Default: (a). stdout stays the board's output, ready to pipe into `grep`.
- Q3 — Default `--timeout` for `shell run`. Options: 10 s, 30 s, 60 s.
  Default: 30 s. The scratch scripts used 3–42 s per command, and the sentinel ends fast commands early anyway.
- Q4 — Default prompt-wait budget (`wait_prompt`, and the wait before each `run`). Options: 10 s, 60 s, 120 s.
  Default: 60 s. The board runs waited about 18–30 s after the tty reappeared.
- Q5 — Guard against two concurrent sessions on one board. Options: (a) a per-device lock that makes a second `dbt shell` exit 125 with a message; (b) no guard, documented.
  Default: (a). It is the known byte-stealing trap.
- Q6 — Script location and format. Options: (a) YAML under `tests/board/`; (b) YAML under `boards/<board>/runs/`; (c) Python scripts.
  Default: (a). It is board-independent, declarative, and can be validated by a test without a board. A board-specific script can still live there under a board-named file.
- Q7 — Behaviour after a failed step. Options: (a) continue and report everything; (b) stop at the first failure.
  Default: (a), with `--fail-fast` for (b). A board run gathers many observations per flash.
- Q8 — Should `--usb` also be accepted by `dbt flash kernel` and `dbt system flash`, which are the same resolver?
  Default: no, not in this spec. Only the `dbt shell` family and `dbt reboot` get it. Add it to the flash commands as a follow-up once the selection logic exists.
- Q9 — Deploy on a board mismatch. Options: (a) refuse and name the rebuild command; (b) rebuild the mismatched apps automatically; (c) refuse unless `--build` is passed.
  Default: (a). Deploy needs no toolchain today, and a silent rebuild hides the trap.
- Q10 — An `app.elf` with no board record (built before this change).
  Default: refuse it as "unknown board, rebuild", like a mismatch. Accepting it would leave the trap open for every existing build dir.
- Q11 — Should the same refusal apply to sysbin staging (`system build` / `system flash --no-build`) as well as SD deploy?
  Default: yes (AC15). `--no-build` staging copies the same shared `build/app.elf` and has the same trap. `dbt release` builds per board and is not changed.
- Q12 — Should `repeat` be a step kind? Without it, the 3-boot loop of `boots.sh` has to be written out in full.
  Default: yes, with a positive integer `count` and nested `steps`. Nested `repeat` is allowed.
- Q13 — Content of `tests/board/smoke.yaml`. It cannot depend on apps that profiles do not ship (for example `test_crash`, which was deployed separately as an extra app).
  Default: only built-in shell and bin commands present in every profile (`echo`, `free`, `ps`, `klog`, `reboot`). Richer runs (test_crash, WiFi) come as later scripts.
- Q14 — The ROADMAP item says "`dbt monitor` stays the interactive console", but no such command exists.
  Default: leave it out of scope and correct the ROADMAP wording to `dbt flash kernel --monitor` in the same change.
