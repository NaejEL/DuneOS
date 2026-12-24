# SPEC — STDOUT-BIND-01: bind fd 1 without ever freeing it

Status: APPROVED (orchestrator under the owner's autonomy rule, 2026-12-23; every default taken)
Blocking questions: none
Files scope: kernel/duneos_loader/src/captured_stdout.c, kernel/duneos_loader/include/duneos/loader.h, kernel/duneos_kernel/include/duneos/vfs_dispatch.h, kernel/duneos_kernel/src/api.c, kernel/duneos_kernel/src/symbols.c, tests/host/test_captured_stdout.c, tests/host/test_vfs_fdtable.c, tests/board/stdout-bind-01.yaml, apps/user/posix_suite/fdio/fdio.c, tools/dbt/posix_results.json, docs/dev/posix-conformance.md, docs/dev/kernel-internals.md, docs/adr/016-captured-app-exit.md, docs/adr/062-native-vfs.md, specs/SPEC-linux-04-devices.md, specs/SPEC-stdout-bind-01.md, project/roadmap/board-runs-pending.md, CHANGELOG.md
Depends on: LINUX-04 merged (its spec records the defect; the kernel code concerned is the same on main)
Delivered when: the verifier approves, CI is green, and the headless runs of AC9 and AC10 pass on the CardPuter, T-Embed, M5Stack Core and Guition from kernel + sysbin flashed from the branch, with the results recorded in `project/roadmap/board-runs-pending.md` (LEG-37: no merge before).
Verified: factory-run-20261223-172516

## Context

**Defect.** Seen once: M5Stack Core, smoke 1, 12.5 s after boot, launcher starting. `ps: cannot start (Not supported)`, status 126, klog `stdout: expected fd 1, got 12`. The next command worked.

**Cause (from the code).** `stdout_bind()` (`captured_stdout.c:58-92`) closes fd 1, then opens `/dev/shellpipe` and expects the lowest free fd to be 1. The fd table is shared by every task, so two interleavings break it:
- Another task's `open()` takes fd 1 in the gap. If that fd is long-lived, `s_fd1_closable` is false and every later command gets `-EBUSY`.
- Two shells spawn their first command together. `child_spawn_common` calls the bind with no lock (`supervisor.c:3147`), so the second binder can take fd 1 and the first logs the same line.

The log does not say which one happened.

**What the native VFS gives (ADR 062).**
- `duneos_vfs_fd_dup2()` (`vfs_fdtable.c:117`) detaches the old file and installs the new one in one critical section, so no `open()` can see the fd free. It closes the old file after dropping the lock, and only when its last fd goes.
- It has no caller in the kernel today. The libc has no `dup2` either: a bare `dup2()` in the loader would compile on the host and fail the kernel link.
- fd 1 at the first bind is an ordinary table entry whose backend is the esp_vfs console passthrough. In ESP-IDF v6.0.1 the first console open takes fd 0 for the device, then fd 1 for the `stdin` stream and fd 2 for `stdout`/`stderr`. Replacing fd 1 closes one of two console references and leaves the device open, as today. ADR 016 wrongly says fd 1 is ESP-IDF's stdout.
- Nobody's exit closes the binding. The loader's opens are not tracked, and `duneos_supervisor_track_fd` ignores fds below 3 (`supervisor.c:3620`), so the slot reaper never sees fd 1.

**Direction.** Open `/dev/shellpipe` first, put it on fd 1 with the table's atomic operation, then close the temporary fd (unless the open itself landed on fd 1). Rejected:
- *A mutex around the bind*: it excludes other binders, not other tasks' `open()`.
- *Holding the table lock across close and open*: it is a spinlock, never held across a backend call.
- *A new "open at fd N" helper*: its one gain is needing no spare fd, for a second open path in the dispatch.

**Same pattern elsewhere** (`kernel/`, `apps/system/shell_core`, `sdk/` searched):
- **Real race: `api_dup2` (`api.c:192`) and `duneos_dup2` (`symbols.c:884`).** They `close(newfd)`, then `fcntl(F_DUPFD, newfd)`, which returns the lowest free fd *at or above* `newfd`. If another task takes `newfd` in the gap, the app gets another number. They also close `newfd` before finding out that `fd` is invalid, which POSIX forbids.
- **Not affected:**
  - The stderr binding `err_fd_bind()` (`supervisor.c:2876`) accepts any fd number (see Q2).
  - `shell_open_above_stdio()` checks where it landed and refuses 0-2.
  - `child_stdio_open()` uses `F_DUPFD` from 3 and accepts any number.
  - No close-then-open in `sdk/` depends on the number.

## Scope

1. `stdout_bind()` never leaves fd 1 free, at the first bind or at a rebind, and closes its temporary fd on every path. The "fd 1 is held by another task" and "expected fd 1" refusals go, with the state that served them.
2. An open that fails refuses the run with an errno and one error log. fd 1 keeps what it had, and the next run tries again.
3. `api_dup2` and `duneos_dup2` replace `newfd` atomically and touch nothing when `fd` is not open. Their idle-guard, fd-tracking and SD-ledger bookkeeping stays.
4. Tests, board script and documentation.

## Acceptance criteria

- [ ] AC1 — **The race, on the host.** In `tests/host/test_captured_stdout.c`, an interposed `open()` from "another task" runs before and after each fd call `stdout_bind()` makes, one position per case, and keeps its fd. In every case the run returns `ESP_OK`, fd 1 is `/dev/shellpipe`, the foreign fd is not 1 and still names its file, 50 more runs succeed, and no loader fd is left open. The cases **fail when compiled against the present `captured_stdout.c`**; the PR quotes that output. The present assertions that expect `ESP_ERR_NOT_SUPPORTED` then `ESP_ERR_INVALID_STATE` after a steal (`test_failure_does_not_stick`) encode the defect and are replaced.
- [ ] AC2 — **Second binder.** Same file: a second complete bind interposed at each of those positions leaves both runs `ESP_OK`, fd 1 on `/dev/shellpipe` and no extra fd open.
- [ ] AC3 — **Failed open.** Same file: with the shellpipe open failing (`ENOMEM`) and with the fd table full (`EMFILE`), the first bind is refused with one error log and fd 1 still names the console. The next run succeeds once the cause is gone.
- [ ] AC4 — **Rebind.** Same file: after an app closed fd 1, or replaced it, the next run succeeds with one warning and what fd 1 named is closed exactly once. A healthy run closes nothing (200 runs, as today).
- [ ] AC5 — **Atomicity of the table.** `tests/host/test_vfs_fdtable.c`: while one thread allocates and closes fds in a loop, another replaces an occupied fd 1 at least 10000 times. The first thread never receives fd 1, and closes equal opens. (This passes on the present table; it pins the property AC1 relies on.)
- [ ] AC6 — **App `dup2`.** Neither wrapper contains a `close(newfd)` followed by `F_DUPFD` (read in `api.c` and `symbols.c`). The `fdio_dup` case of the conformance suite also checks that `dup2(-1, open_fd)` returns -1 with `EBADF` and leaves `open_fd` usable; this fails on the present code.
- [ ] AC7 — **Cost.** Resident RAM 0 B: `.data` + `.bss` of `duneos.elf` for the four boards is not larger than on the base commit (`size -A`, figures in the PR). Flash grows by about 0.2 KB (`duneos_vfs_fd_dup2` is 208 B on the ESP32-S3). `symbols.c` has no new `SYM` row, and `DUNEOS_ABI_VERSION` equals the base's.
- [ ] AC8 — **Gates and docs.** `python3 tools/dbt.py flash kernel --build-only` has no new warning for the four boards; `python3 tools/dbt.py buildall` and `python3 tools/dbt.py test` pass. These say what the code now does:
  - the header of `captured_stdout.c` and the return codes in `loader.h`;
  - ADR 016 (SHELL-02 addendum, including which stream fd 1 holds at boot) and ADR 062 (S1 items 3 and 8);
  - `kernel-internals.md` and `CHANGELOG.md`;
  - the "Defect, open" entry of `SPEC-linux-04-devices.md`, closed.
- [ ] AC9 — **First command after boot, headless.** `tests/board/stdout-bind-01.yaml` repeats 10 times: `reboot`, then at once `ps` (status 0), `ps` again (status 0), then a `klog` step with `this_boot: true` and no line matching `stdout: ` or the default alerts. It runs only `ps`, `klog` and `reboot`, never `bala` or a motor node. 0 failures on each of the four boards, plus one `smoke.yaml` pass each.
- [ ] AC10 — **`dup2` on a board.** `posixts_fdio` passes in full on the CardPuter and the T-Embed; the results are recorded with `dbt posix --record` and `dbt posix --check` passes.

## Out of scope

- Per-task fd tables; refusing an app's `close(1)` or `dup2(x, 1)`.
- `shell_open_above_stdio()`, the captured-run API, the stdout and stderr relays, the esp_vfs passthrough.
- New exports, ABI changes, bspgen-generated files.

## Risks

- **The board script is a screen, not proof.** The defect showed once in the M5Stack Core's boots of that round, so 10 clean boots prove little. AC1 is the proof.
- **One spare fd is now needed during the bind.** With all 64 taken, the command is refused with `EMFILE`; closing fd 1 first used to free one. fd 1 stays valid, so the next command recovers.
- **A rebind can displace another task's file.** If an app closed fd 1 and another task's `open()` then took it, the rebind replaces that file, as today (Q3).
- **A narrow window remains after an app's `close(1)`.** Another shell may be parking `/dev/null` on the free fd 1 at that moment. Its later close removes the new binding, and that command's output is lost. The next command rebinds.
- **SD ledger.** `dup2` over a file on `/sd` must keep the open count exact, or `umount` answers `EBUSY` for good.
- **LEG-37.** This changes what every board links and runs on the shell's stack, hence the four-board run.

## Open questions

- Q1 — Fix the app-facing `dup2` here, or in its own change?
  Default: here. It is the same race with the same fix, and one board campaign covers both.
- Q2 — `err_fd_bind()` checks then opens without a lock, so two shells spawning their very first command together can leave one unused `/dev/shellpipe` fd open until reboot. Fix it here?
  Default: no. It is not a close-then-open, it cannot refuse a command, and the loss is one fd per extra simultaneous shell, once. Record it in the CHANGELOG entry's PR.
- Q3 — When fd 1 is found holding another task's file, replace it or refuse the command?
  Default: replace it and log one warning, as today. Refusing would let one stray fd block every command, which is this defect.
- Q4 — Is 10 reboots per board the right count?
  Default: yes, headless; the M5Stack Core does 30, since it is the only board that showed the defect.

## Orchestrator note (2026-12-23)
- Base: factory/linux-04 (PR #304), not yet merged; do not wait for it. AC9 and AC10 are run by the orchestrator: never touch a serial port or a board.
- Never run git reset, git restore, git checkout -- <path>, git stash, git commit --amend, rm -f. Never create or remove a worktree. Never commit `dependencies.lock` or `.duneos_board`.
