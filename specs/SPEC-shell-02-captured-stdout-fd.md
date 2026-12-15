Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_loader/**, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/captured_*.c, kernel/duneos_kernel/src/vfs_dev.c, kernel/duneos_kernel/src/vfs_tmp.c, kernel/duneos_kernel/src/drivers/drv_shellpipe.c, kernel/duneos_kernel/include/duneos/**, kernel/duneos_kernel/CMakeLists.txt, apps/system/shell_core/**, apps/system/usb_shell/usb_shell.c, apps/system/uart_shell/uart_shell.c, apps/system/jtag_shell/jtag_shell.c, apps/user/g_shell/**, apps/user/qemu_captured/**, tests/host/**, tools/dbt/tests/**, docs/**, ROADMAP.md, CHANGELOG.md, CLAUDE.md, specs/SPEC-shell-02-captured-stdout-fd.md, .duneos_board, .duneos_idf, .duneos_port, .github/workflows/ci.yml
Depends on: none
Priority: 1

# SPEC — SHELL-02: captured stdout keeps working, run after run and restart after restart

## Context

Hardware, main b063bef, 2026-12-13 (logs `m_pipe3.log`, `m_pipe4.log`, `t_pipeT4.log`):

- **T (T-Embed, jtag_shell, PSRAM, no captured pool):** each `exit` logs `'jtag_shell' leaked 1 fd(s) — reclaimed`. After 4 restarts, `cat /board.info | wc -c` still prints 393, but that `wc` run ends with `[W][duneos/loader] stdout placeholder: expected fd 1, got -1`. From then on, every captured run logs the same warning, `ls /bin > /tmp/y` writes 0 bytes, and every pipe is empty, `klog | grep -c placeholder` included (it prints 0).
- **M (CardPuter, usb_shell, no PSRAM, 8 KiB pool):** fresh boot. Nine captured runs work, then the tenth, the `wc` of `cat /bin/ls.dap | wc -c`, prints 9668 and logs the same warning. Every later pipe or redirect is empty. After `exit`, usb_shell restarts, and the next external command (`free`) hangs the shell for good.

What the code proves (file:line on main):

1. **The fd-1 failure is permanent.** After each run the loader closes fd 1 (`loader.c:1960`, `:2043`), then `hold_stdout()` (`loader.c:1876-1883`) reopens `/dev/null` and expects it on fd 1. If that open fails, the function logs once (without errno) and leaves fd 1 free. Nothing ever puts fd 1 back. The next run's `close(STDOUT_FILENO)` (`:1932`, `:2017`) fails silently, and the same failure repeats on every later run. This matches the one warning per run that both logs show from then on.
2. **A free fd 1 is handed to shell fds.** `shell_open_above_stdio()` (`shell_fd_guard.c:25-29`) stops parking at the first failed `/dev/null` open, then returns whatever `open()` gives, fd 1 included. SHELL-01's AC3(e) allowed exactly that.
   - **Empty redirect/pipe:** `open_target()` (`shell_cmds.c:922-928`) then puts `/tmp/y` or the pipe scratch file on fd 1. The captured run closes it (`loader.c:2017`) and binds `/dev/shellpipe` there. `file_sink` (`shell_cmds.c:242-249`) then writes to fd 1, which is shellpipe → re-entry, and the write is dropped by `s_in_sink`. The file stays empty. This matches "0 bytes" exactly.
   - **The M hang:** after `exit`, the restarted usb_shell opens its console (`usb_shell.c:17`) on fd 1. The next captured command (`free`) closes the shell's own console at `loader.c:2017`.
3. **Why `open("/dev/null")` fails is not identifiable from the logs**, because `loader.c:1881` drops errno. Candidates, none confirmed:
   - (H1) A fixed pool gets used up, one run at a time: devfs `DEVFS_MAX_FDS` 32 (`vfs_dev.c:32`), tmpfs `TMPFS_MAX_FDS` 16 (`vfs_tmp.c:25`), or the ESP-IDF global fd table. Any fd a captured bin opens is tracked on the **shell's** slot and is only reclaimed when the shell exits (`supervisor.c:1754-1758`, `:825-830`), so a bin that does not close an fd keeps it for the shell's whole lifetime.
   - (H2) Another task's `open()` takes global fd 1 in the window between `loader.c:2043` and `:1878`. SHELL-01 already listed this as a risk: close then open is not atomic.
4. **The "leaked 1 fd" on every `exit` is the shell's console fd, not a wrong fd.** The `exit` builtin calls `duneos_exit(0)` inside `shell_run` (`shell_cmds.c:831`), so it skips `close(fd)` at `jtag_shell.c:25` / `usb_shell.c:22`. The reclaim (`supervisor.c:826-829`) only touches tracked fds ≥ 3. The code does not support the "reclaim closes the wrong fd" theory.
5. **The code does not support the captured-pool theory for bug 2.**
   - `cat`/`wc` allocate nothing (stack buffers, `cat.c`, `wc.c`).
   - The sink's tmpfs growth is a kernel `realloc` (`vfs_tmp.c:191`), and the lent pool is only reached through the app API `malloc`.
   - T fails the same way with no pool at all: on its 8th run, after 393 bytes. M failed on its 10th run.
   - The size is probably a coincidence, but it is still checked (AC6, board run).

## Scope

- Captured-run stdout no longer depends on an `open()` succeeding and landing on fd 1 after every run: once fd 1 is bound to the capture destination, no captured path closes it again (Q1).
- `shell_open_above_stdio()` never returns fd 0, 1 or 2.
- Fds opened during a captured run are reclaimed when that run ends (Q2).
- `exit` closes the shell's console fd (Q3).
- Every remaining fd-1 diagnostic carries errno.
- Host model tests replay both hardware sequences.
- Docs (ADR 016 / ADR 034 addendum, `docs/dev/`), ROADMAP SHELL-02 row, CHANGELOG.

## Acceptance criteria

- [ ] AC1 — **Cause recorded.** The PR description gives the errno and which pool failed (devfs / tmpfs / global table / race), measured once on the unfixed tree with a temporary instrumented build, or states that it could not be measured and why. `hold_stdout()` or its replacement logs errno: `grep -n 'expected fd 1' kernel/duneos_loader/src/*.c` shows every such `klog_w`/`klog_e` with an errno argument.
- [ ] AC2 — **fd 1 is never left free by a captured path.** `tests/host/test_captured_stdout.c` (in `TESTS` of `tests/host/Makefile`, binary in `tests/host/.gitignore`) compiles the shipped fd-1 binding source against stubs modelling a lowest-free global fd table with configurable devfs/tmpfs capacities and injectable open failures. It asserts:
  - (a) after 200 consecutive runs, fd 1 is occupied after every run and the occupied-fd count is the same after run 1 and after run 200;
  - (b) a `/dev/null` or shellpipe open failure injected on run k does not affect run k+1 (its output reaches the sink);
  - (c) both the buffered and streamed paths, including their early error returns, satisfy (a).
- [ ] AC3 — **Sequence T on host.** In the same suite, a scenario replays: 4 × (open shell console through `shell_open_above_stdio`, then a `cat | wc` pair of runs, then shell exit with supervisor reclaim of the slot's tracked fds), then `ls /bin > /tmp/y` (redirect target opened through the guard, one captured run). It asserts:
  - the console fd and every redirect or scratch fd are > 2;
  - the redirect target receives every byte the run wrote;
  - no run closes a fd it did not bind.
- [ ] AC4 — **Sequence M on host.** A scenario replays 10 captured runs, the 10th writing 9668 bytes through `file_sink` into a tmpfs-modelled scratch file, then one more pipe, then a shell restart, then one more run. It asserts:
  - every pipe delivers its full byte count (9668 and 366);
  - after the restart, the console fd is > 2 and is still open after the next run.
- [ ] AC5 — **Guard never returns 0-2.** `tests/host/test_shell_fd_guard.c` gains a case: `/dev/null` cannot be opened and fds 0-2 are free → the result is negative or > 2, never 0, 1 or 2, and no fd is leaked. SHELL-01's case (e) is updated to match. Reverting `shell_fd_guard.c` to main makes the new case fail (shown once in the PR description).
- [ ] AC6 — **Per-run fd reclaim (Q2).** A host test (existing `test_captured_state` or the new suite) asserts that an fd a captured app opens and does not close is closed when the run ends, by normal return and by the `duneos_exit` longjmp alike, and that the shell's own fds opened before the run survive. 20 leaking runs leave the occupied-fd count unchanged.
- [ ] AC7 — **exit closes the console (Q3).** In the AC3 host scenario, the 4 exits report 0 leaked fds.
- [ ] AC8 — **Gates.**
  - `make -C tests/host test`, `python -m pytest tools/dbt/tests -q` and `python tools/dbt.py test` are green.
  - `python tools/dbt.py flash kernel --build-only` passes with no new warning for cardputer and t-embed.
  - `python tools/dbt.py buildall` is clean.
  - `dbt qemu` (`qemu_captured`, which uses the buffered path) is green.
  - `DUNEOS_ABI_VERSION` is unchanged unless an exported symbol or ABI struct changes, in which case it is bumped and documented.
- [ ] AC9 — **Docs.** ADR 016 or ADR 034 gets an addendum stating the new fd-1 model. The comments at `loader.c:1873-1875`, `:1928-1931`, `:2014-2016`, `shell_fd_guard.c:1-15` and `shell_cmds.c:919-920` are corrected, and grep finds no sibling still describing the per-run `/dev/null` placeholder. ROADMAP has a SHELL-02 row ("board run open" until the board run below passes), and CHANGELOG has an entry.

## Board run (post-merge)

Owner decision 2026-12-13: this spec merges on green CI; the board run below is done afterwards in a grouped hardware session and recorded in the spec's ROADMAP row, which stays "board run open" until then. It is **not** an acceptance criterion of the build cycle: the verifier does not wait for it and must not fail the cycle for its absence.

- [ ] MANUAL (post-merge) — On **T** (t-embed-default, jtag_shell over `/dev/ttyACM0`) and **M** (cardputer-default, usb_shell), both flashed from the merged tree (bspgen re-run, full clean between boards; LEG-37):
  - (1) T: 4 × (`exit`, wait for the banner, `cat /board.info | wc -c` prints the file size), then `ls /bin > /tmp/y` and `wc -c /tmp/y` prints > 0.
  - (2) M, fresh boot: `cat /board.info | wc -c` ×2, `klog | wc -c`, `cat /bin/ls.dap | wc -c` prints 9668, then `cat /board.info | wc -c` prints the file size, then `exit`, then `free` answers.
  - (3) On both boards: 20 `exit` restarts, each followed by `ls | wc -c` printing > 0.
  - (4) On both boards: a 64 KiB pipe (`cat <file of ≥ 65536 B> | wc -c` prints its size).
  - (5) On both boards: `klog | grep -c placeholder` prints 0, and so does `klog | grep -c 'expected fd 1'`.
  - (6) On both boards: no hang, no reboot, no stack-overflow or end-of-stack watchpoint report.

  Results go in the PR and the SHELL-02 ROADMAP row.

## Out of scope

- Real `dup`/`dup2`/`fcntl(F_DUPFD)` in the VFS (Phase 27).
- Filtering fd-1 writes from tasks other than the captured one (Q4).
- telnet_shell sockets.
- bspgen-generated files.
- The TLSF-02 pool sizing.
- Not in scope: `grep` truncates lines at 256 chars and lacks `-E` / `\|` alternation (separate finding).

## Risks

- **LEG-37:** this changes the captured path, which runs on the shell's 20 KiB stack. An overflow shows up as heap corruption, never as a stack report, so the board run is the only proof.
- Binding fd 1 permanently changes where non-captured writes to fd 1 go between runs. On T, check that the ESP-IDF console output seen today (`E (…) duneos/supervisor` lines on the serial port) is not lost.
- Per-run fd reclaim must not close fds the shell opened before the run (scratch or redirect targets the sink writes to), or every redirect breaks.
- `qemu_captured` and `api.c:201` use the buffered path and its `out_buf` / `out_len` contract: it must keep working.
- If AC1 shows H2 (a race with another task), a permanent fd 1 is the only fix. A retry would only narrow the window.

## Open questions

- Q1 — How fd 1 stops being freed:
  - (a) fd 1 is bound once to `/dev/shellpipe`, which already drops writes when no sink is set (`drv_shellpipe.c:5-8`). Captured runs only switch the sink, and the buffered path uses a buffer-collecting sink.
  - (b) Keep close/reopen but retry and repair fd 1 at the start of each run.
  - (c) Both.

  Default: (a). It removes the reliance on lowest-free fd allocation and fixes H1 and H2 alike; (b) leaves the H2 race.
  Answer: (a). It removes the reliance on lowest-free fd allocation and fixes H1 and H2 alike; (b) leaves the H2 race. (default applied automatically)
- Q1b — When is fd 1 bound under (a): at boot, or on the first captured run?

  Default: on the first captured run, so the T-Embed console behaves as today until a command is run.
  Answer: on the first captured run, so the T-Embed console behaves as today until a command is run. (default applied automatically)
- Q2 — Should a captured run's fds be reclaimed when the run ends (as TLSF-02 does for memory)?

  Default: yes. Tracking them on the shell's slot until it exits is H1's leak path, and the captured-app contract ("close what you open") is not enforced today.
  Answer: yes. Tracking them on the shell's slot until it exits is H1's leak path, and the captured-app contract ("close what you open") is not enforced today. (default applied automatically)
- Q3 — Should `exit` close the shell's console before `duneos_exit` (silencing "leaked 1 fd")?

  Default: yes. The fix is in shell_core, and the reclaim stays as a safety net.
  Answer: yes. The fix is in shell_core, and the reclaim stays as a safety net. (default applied automatically)
- Q4 — Should writes to fd 1 from tasks other than the captured one be dropped during a run?

  Default: no. Behaviour stays unchanged, out of scope.
  Answer: no. Behaviour stays unchanged, out of scope. (default applied automatically)

## Roadmap record

Moved from `ROADMAP.md`, where the entry keeps its first sentences. Nothing was removed.

### SHELL-02 — captured stdout keeps working, run after run and restart after restart

Full ROADMAP text:

- [x] **SHELL-02 — captured stdout keeps working, run after run and restart after restart** (`specs/SPEC-shell-02-captured-stdout-fd.md`). Hardware found SHELL-01's per-run close/`/dev/null` reopen of fd 1 failing for good after a few runs (T: after 4 restarts, M: on the 10th run), which emptied every pipe and redirect and hung `usb_shell` after `exit`. Code delivered: fd 1 bound once to `/dev/shellpipe` on the first captured run and not closed by a healthy run (`kernel/duneos_loader/src/captured_stdout.c`; the buffered path collects through a locked sink; each run probes fd 1 with `DUNEOS_SHELLPIPE_IOC_PROBE` and rebinds if an app closed or replaced it, never closing an fd 1 another task holds), fds a captured run leaves open closed at `captured_leave` (`duneos_captured_fd_snapshot`/`_leaked`), `shell_open_above_stdio()` refuses fd 0-2, `exit` closes the console; host-tested by `tests/host/test_captured_stdout.c` (both hardware sequences), `test_shell_fd_guard.c`, `test_captured_state.c`. Cause of the original open failure not measured (no board in the build cycle; the fix does not depend on it). **Board run 2026-12-14 (main `fc8c2e7`): pipes, redirects and `exit` pass on both boards.** The >= 64 KiB pipe criterion passes on the T-Embed; on the CardPuter it is replaced by the owner's ruling (2026-12-14): on a no-PSRAM board a pipe is capped by free RAM (~17 KB on the CardPuter with the 32 KiB `/tmp` reserve) and the overflow is reported; streaming pipes are SCRIPT-04.

