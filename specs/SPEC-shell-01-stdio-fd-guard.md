Status: DELIVERED
Blocking questions: none
Files scope: apps/system/shell_core/**, apps/system/usb_shell/usb_shell.c, apps/system/uart_shell/uart_shell.c, apps/system/jtag_shell/jtag_shell.c, kernel/duneos_loader/src/loader.c, kernel/duneos_loader/include/duneos/loader.h, tools/dbt/tests/test_safe_init.py, tests/host/Makefile, tests/host/.gitignore, tests/host/test_shell_fd_guard.c, ROADMAP.md, specs/SPEC-shell-01-stdio-fd-guard.md
Depends on: SPEC-safe-01-recovery-console
Priority: 1

# SPEC — SHELL-01: every shell survives the loader's fd-1 rebind across a restart

## Context

- ESP-IDF fd numbers are global across tasks; `open()` returns the lowest free one.
- The loader frees global fd 1 after every captured run and never puts it back (main 827530d):
  - buffered path: `loader.c:1891` `close(STDOUT_FILENO)`, capture `open` must land on fd 1 (`:1898`); `:1927` closes it, the read-back `open` at `:1929` lands on fd 1, `:1948` `close(rfd)` frees it;
  - stream path (the one shell_core uses, `shell_cmds.c:296`): `:2017` close, `:2018` `open("/dev/shellpipe")`, `:2048` close;
  - comments at `:1886-1889` and `:2014-2016` rely on "the shell does not use fd 1 itself".
- Failure: a shell restarted by `restart: always` (`boards/m5stack-cardputer/init.yaml:7`; T-Embed profiles on the SAFE-01 branch) can get fd 1 from `open()`; the next captured command closes the shell's console fd and the shell goes silent until reboot.
- Exposed (plain `open()`): `usb_shell.c:17`, `uart_shell.c:9`, `g_shell.c:209` (input fd), and any daemon opening a file while fd 1 is free (`sdk/log/dlog.c` opens/closes per write).
- Not exposed: telnet_shell (`telnet_shell.c:77`, lwIP socket fds sit above `LWIP_SOCKET_OFFSET`).
- SAFE-01 (branch `factory/safe-01-recovery-console`) adds `jtag_shell.c` `open_console()`, which parks fds 0-2. A second copy exists on main: `shell_cmds.c:950-968` `open_target()` (comment `:944-949`).
- dup/dup2 is not available: `duneos_dup`/`duneos_dup2` (`symbols.c:125-139`, `api.c:106-120`) are `fcntl(F_DUPFD)`, forwarded to the driver by `esp_vfs_fcntl_r` (`vfs_calls.c:164`); `usb_serial_jtag_fcntl` returns ENOSYS (`usb_serial_jtag_vfs.c:320-335`); devfs (`vfs_dev.c`) and tmpfs (`vfs_tmp.c`) register no `fcntl`.

## Scope

**(A) One shared guard in `apps/system/shell_core`**: a helper opens a path at an fd above 2 and releases its placeholders; it replaces SAFE-01's `open_console()` (moved, not copied) and `open_target()`'s park loop; usb_shell, uart_shell and jtag_shell call it. App-only, no ABI change, host-testable. Protects only shell_core callers.

**(B) Fix the cause in `loader.c`**: after every captured run (both paths, every error return after the first `close(STDOUT_FILENO)`), the loader leaves fd 1 held by its own `/dev/null` placeholder instead of free. Covers every task. Costs: LEG-37 board run; not host-testable without extraction; close/open still not atomic against other tasks (race only narrows; real `dup2` needs Phase 27); loader comments must be corrected.

## Acceptance criteria

1. **AC1 — one guard.** `grep -rn 'open("/dev/null"' apps/system/shell_core apps/system/*_shell` returns only lines inside the shared helper; `jtag_shell.c` has no park loop; `open_target()` calls the helper.
2. **AC2 — transports use it.** `usb_shell.c`, `uart_shell.c`, `jtag_shell.c` contain no bare console `open(` bypassing the helper; each calls it by name.
3. **AC3 — host test of behaviour.** `tests/host/test_shell_fd_guard.c` is in `TESTS` (`tests/host/Makefile`), its binary in `tests/host/.gitignore`; it compiles the shipped helper source against stub `open`/`close` modelling a lowest-free fd table and asserts: (a) fds 0 and 2 taken, 1 free → result > 2, fd 1 free again on return; (b) 0-2 free → result > 2, no placeholder left open; (c) 0-2 taken → result 3, no kept `/dev/null`; (d) target open fails → negative, all placeholders closed; (e) placeholder open fails → target fd or negative, no leak, no infinite loop. Swapping the helper for a plain `open()` makes (a) fail (shown once in the PR description).
4. **AC4 — loader leaves fd 1 occupied (B).** Every return of `duneos_loader_run_captured` and `duneos_loader_run_captured_streamed` after the first `close(STDOUT_FILENO)` leaves fd 1 held by the loader's placeholder; `klog_w` if it does not land on fd 1. Comments at `loader.c:1886-1889`, `:2014-2016` and `shell_cmds.c:944-949` corrected (grep every sibling).
5. **AC5 — builds.** `python3 tools/dbt.py flash kernel --build-only` and `python3 tools/dbt.py buildall` pass with no new warning; `DUNEOS_ABI_VERSION` unchanged; pytest and `python3 tools/dbt.py test` green.
6. **AC6 — CardPuter usb_shell (board-only, LEG-37).** cardputer-default: `ls`, `exit`, wait for restart banner, `ls` lists `/bin`; `ls`, `cat /init.yaml`, `exit`, `ls` again; two more `exit`/`ls` rounds; `ls | grep dap > /tmp/x` then `cat /tmp/x`; no reboot, no "expected fd 1" in `cat /dev/klog`.
7. **AC7 — T-Embed jtag_shell (board-only, LEG-37).** Same sequence on t-embed-default over `/dev/ttyACM0`.
8. **AC8 — crash restart (board-only).** CardPuter: `test_crash`, then `ls` answers.
9. **AC9 — ROADMAP.** A SHELL-01 entry, `[x]` only after AC6-AC8 ran on hardware.

## Out of scope

telnet_shell's socket path; VFS-level `dup`/`dup2` or `fcntl(F_DUPFD)` (Phase 27); ABI; bspgen outputs; SAFE-01's recovery-pin scope; g_shell's input fd (Q3).

## Risks

- LEG-37 stack: B adds code on the captured path (shell's 20 KiB stack), A a frame in `open_target()`; overflows look like heap corruption. AC6-AC8 mandatory before merge.
- fd 0 free: the stream capture lands on fd 0 and fails ("expected fd 1, got 0") — already true today; AC3(b) guards against making it worse.
- Leaked placeholder costs a devfs slot per restart (`DEVFS_MAX_FDS`) — AC3.
- SAFE-01 not merged: AC1 targets what it actually ships.

## Open questions

- Q1 — Direction: A only, B only, or both?
  Default: both. B fixes the cause for every task; A merges two existing copies and is the host-testable part.
  Answer: both, (A) shared guard in shell_core and (B) loader keeps fd 1 occupied (PO, 2026-12-08)
- Q2 — Host-test B by extracting the fd-1 logic from `loader.c` (one more frame, LEG-37)?
  Default: no; AC4 inspection + klog + board runs AC6-AC8.
  Answer: default — no; AC4 inspection + klog + board runs AC6-AC8. (PO, 2026-12-08)
- Q3 — g_shell's `open("/dev/input/event0")` through the helper?
  Default: no if B ships; yes if Q1 = A only.
  Answer: default — no if B ships; yes if Q1 = A only. (PO, 2026-12-08)
- Q4 — Dependency handling?
  Default: built on main after SAFE-01 merges; moves `open_console()` into shell_core, does not touch SAFE-01's branch.
  Answer: default — built on main after SAFE-01 merges; moves `open_console()` into shell_core, does not touch SAFE-01's branch. (PO, 2026-12-08)

## Scope amendments

- 2026-12-08, after verification 1: `kernel/duneos_loader/include/duneos/loader.h` (comment only, required by AC4's "grep every sibling") and `tools/dbt/tests/test_safe_init.py` (its test pinned the park loop AC1 removes) added to Files scope.
