Status: APPROVED
Blocking questions: none
Files scope: apps/system/shell_core/shell_cmds.c, apps/system/shell_core/shell_exec_args.h, apps/system/bin/kill/kill_cli.c, apps/system/bin/kill/kill_cli.h, apps/system/bin/kill/kill.c, apps/system/bin/stop/stop.c, apps/system/bin/start/start.c, apps/system/bin/restart/restart.c, kernel/duneos_kernel/include/duneos/tmpfs_store.h, kernel/duneos_kernel/include/duneos/bin_args.h, kernel/duneos_kernel/src/vfs_tmp.c, kernel/duneos_kernel/Kconfig, tests/host/Makefile, tests/host/.gitignore, tests/host/test_shell_exec_args.c, tests/host/test_tmpfs_store.c, tests/host/test_tmpfs_control.c, tests/host/test_kill_cli.c, tests/host/test_bin_noargs.c, tests/host/bin_host_main.c, tests/host/stubs/**, tools/dbt/tests/test_shell_spawn_regressions.py, tools/dbt/tests/test_shell_args_01.py, docs/adr/059-shell-spawn-and-wait.md, docs/adr/034-shell-pipelines-redirection.md, docs/user/running-apps.md, docs/dev/kernel-internals.md, docs/dev/the-sdk.md, docs/dev/writing-an-app.md, CHANGELOG.md, ROADMAP.md, specs/SPEC-shell-args-01.md
Depends on: none
Priority: 1
Delivered when: the verifier approves AND the owner records a CardPuter board run (`cardputer-full`, this branch's kernel and sysbin): bring the radio up with `wifi`, or fill `/tmp` until `echo x > /tmp/f` prints `shell: write to redirection target failed (/tmp full?)`; then `ps` lists the apps, `kill <app>` stops it, `start <app>` starts it again, and `ls /` lists entries without `ls: warn: exec_args missing`; plus a T-Embed smoke run (`ls /`, `kill <app>`, `start <app>` behave as before), because the kernel `/tmp` code changes on both boards (LEG-37). Also, CardPuter with WiFi up (`run -b /bin/wifi_daemon.dap`, `iw scan` lists networks; board data 2026-12-16: 27136 B internal free, below the 32 KiB reserve, above the 10 KiB the exemption needs): `stop launcher`, `start launcher`, `kill wifi_daemon` and `ls /bin | grep w` all work.
Verified: factory-run-20261216-115212

# SPEC — SHELL-ARGS-01: never run a bin without its arguments

## Context

- The shell writes the exec-args file in `write_exec_args()` (`apps/system/shell_core/shell_cmds.c:109-128`). It ignores the result of every `write()` and of `close()`. When `open()` fails it removes the file and returns `void`.
- Three paths call it and launch anyway:
  - `run_app_path()` (`:293`): foreground bins, `run <app>`, the stages of a serial pipeline, the last stage of a streaming pipeline, and every command a `source` script runs.
  - `run_background()` (`:369`): `run -b` and `cmd &`.
  - `launch_upstream()` (`:1096`): the upstream stages of a streaming pipeline.
- `duneos_child_spawn_piped()` (`kernel/duneos_kernel/src/supervisor.c:2109-2111`) renames `/tmp/.exec_args` to `/tmp/.exec_args.<pid>` and ignores the result of `rename()`. A missing file reaches the child as "no file".
- `duneos_bin_args_raw()` (`kernel/duneos_kernel/include/duneos/bin_args.h:42-83`) returns 0 when the file is missing. When present, the shell always writes `argv[0]`, so argc ≥ 1. **argc == 0 means "the file was never received".**
- `kill_cli_run()` (`apps/system/bin/kill/kill_cli.c:31-35`), `stop.c`, `start.c` and `restart.c` treat argc < 2 as a usage error. `stop`, `start` and `restart` also exit with status 0.
- `/tmp` lives in heap chunks of 2 KiB (`tmpfs_store.h:30`). `tmpfs_chunk_new()` (`:52-62`) refuses a chunk while `free_bytes() < sizeof(chunk) + reserve`; `free_bytes` is `osal_mem_info(OSAL_MEM_EXTERNAL).total_free` (`vfs_tmp.c:60-72`), internal RAM on the CardPuter; the reserve is `CONFIG_DUNEOS_TMPFS_RESERVE_KB`, 32 KiB by default (`Kconfig:329-352`).
- Board run 2026-12-16: 18640 B free on the CardPuter, below 32 KiB + 2 KiB, so **every** `/tmp` write failed, exec args included, while loading `kill` still worked.
- Other limits: inode table of 16 files (`vfs_tmp.c:26`, ENOSPC). `rename` allocates nothing (`vfs_tmp.c:305-319`). On the host `osal_mem_info` reports zeros (`osal_pthread.c:37`).
- `SHELL_EXIT_NOEXEC` = 126, "found but would not start" (`apps/system/shell_core/shell_wait.h:11`). A streaming pipeline already stops its started stages on that status (`shell_cmds.c:1166-1177`, `:1227`).
- `ps` and `services` read no exec args.

## Scope

### Design decision (item 2): reserve exemption for control files, no ABI change

- **Arguments in the child record in kernel memory**: needs a new export (spawn taking an argv blob, ABI 7 → 8), a second path for `run -b`, and a rebuild of all 33 bins against a new `bin_args.h`. Intercepting writes to `/tmp/.exec_args` in `duneos_open` would be an invisible VFS special case. Rejected: larger, and only rebuilt bins benefit.
- **Chosen: a /tmp exemption for the shell's control files.** A file named exactly `.exec_args` or `.exec_args.<decimal digits>` may take its **first** chunk below the reserve, provided the heap keeps at least **`TMPFS_CONTROL_FLOOR` = 8 KiB** after the allocation (the Kconfig minimum of the reserve). Any further chunk of a control file, and every data file, keeps the current rule. An exec-args file is a few hundred bytes, fits in one chunk (2040 B of data), so a crisis costs 2 KiB per live child and never drops free memory below 8 KiB. No ABI change; every existing bin benefits without a rebuild.
- In addition (item 1), every writer checks its result and refuses to launch. When the exemption cannot help (heap below the floor, inode table full) the command is refused cleanly. **Exit status of a refusal: 126 (`SHELL_EXIT_NOEXEC`).**

### Work requested

1. Checked writer: writing exec args returns 0 or -errno; every `write()` and the `close()` are checked; on any failure the partial file is removed. The logic lives in a pure header `apps/system/shell_core/shell_exec_args.h`, compiled by a host test (the `shell_wait.h` pattern).
2. The three call sites (`run_app_path`, `run_background`, `launch_upstream`) launch nothing when the writer fails; they print one line and return 126:
   - `<cmd>: cannot pass arguments (/tmp full, <N> B free) — command not run` for ENOSPC;
   - `<cmd>: cannot pass arguments (<strerror>) — command not run` otherwise.
   `<cmd>` is `argv[0]` as typed; `<N>` from an already-exported symbol (Q3).
3. The control-file exemption in `tmpfs_store.h` + `vfs_tmp.c`. The Kconfig help of `DUNEOS_TMPFS_RESERVE_KB` is corrected (it says any write below the reserve fails).
4. `kill`, `stop`, `start`, `restart`: argc == 0 → `<cmd>: no arguments received — command not run`, non-zero exit, no supervisor call. argc == 1 still prints the usage.
5. Documentation: `## Addendum — SHELL-ARGS-01 (2026-12)` in ADR 059 (refusal, 126, control names, floor, rejected option); one cross-reference line in ADR 034's TMPFS section; `docs/user/running-apps.md`; the `docs/dev` pages that describe exec args or the reserve; an `Unreleased / Fixed` entry in `CHANGELOG.md`; **one short** line in `ROADMAP.md`; the convention comment in `bin_args.h` (argc 0 = file not received; fix stale lines 8-11 about `duneos_loader_run`/captured mode).
6. Process: the Builder commits its work as **new** commits before running the gates (the tests read the git index) and never amends.

### Test plan

Host C: `test_shell_exec_args`, `test_tmpfs_store` (extended), `test_tmpfs_control` (shipped `vfs_tmp.c`), `test_kill_cli` (extended), `test_bin_noargs` (stop/start/restart as host processes with a stub). Pytest: `test_shell_args_01.py` (structure read from the index). Then the full gates.

## Acceptance criteria

- [ ] AC1 — `apps/system/shell_core/shell_exec_args.h` exists. `tests/host/test_shell_exec_args.c` passes under `make -C tests/host test` and covers: (a) success, content byte-identical to the current format `cwd\nargc\nargv[i]\n…`; (b) `open` fails with ENOSPC → `-ENOSPC`, no file remains; (c) a short `write` on any line (first, argc line, an argv) → error, file removed; (d) `close` fails → error. I/O is injected, no real `/tmp`.
- [ ] AC2 — The same test checks the refusal formatter: `cmd="kill"`, `errno=ENOSPC`, `free=18640` → exactly `kill: cannot pass arguments (/tmp full, 18640 B free) — command not run`; `EMFILE` → `kill: cannot pass arguments (<strerror(EMFILE)>) — command not run`; returned status == `SHELL_EXIT_NOEXEC` (126).
- [ ] AC3 — `tools/dbt/tests/test_shell_args_01.py` reads `shell_cmds.c` **from the index** and checks: (a) every call to the writer uses its result; (b) in `run_app_path`, `run_background` and `launch_upstream` the writer is called before `duneos_child_spawn_piped` / `duneos_supervisor_launch` and a failure returns before that call; (c) no `write(` into the exec-args fd ignores its return value; (d) `DUNEOS_ABI_VERSION` in `abi.h` and the `SYM(`/`SYM_P(` rows of `symbols.c` are unchanged versus `main` (git diff against the merge base accepted).
- [ ] AC4 — `tests/host/test_tmpfs_store.c`, fake heap: (a) free = reserve − 1 and ≥ 2048 + 8192: a 300 B write into a control file succeeds, the same into a data file fails with `ENOSPC`; (b) same condition, a control file growing past its first chunk gets no second chunk (short write then `ENOSPC`); (c) free < 2048 + 8192: the control write fails with `ENOSPC`; (d) free ≥ reserve + 2048: data and control behave as before (existing tests unchanged and green).
- [ ] AC5 — Name predicate: control = `.exec_args`, `.exec_args.1`, `.exec_args.12345`; not control = `.exec_args.`, `.exec_args.1a`, `.exec_argsx`, `exec_args`, `.pipe0_0`, `x.exec_args`.
- [ ] AC6 — `tests/host/test_tmpfs_control.c` compiles the **shipped** `vfs_tmp.c` (host stubs as in `test_tmpfs_readdir`, simulated free heap). With free between the floor and the reserve: `open("/.exec_args", O_WRONLY|O_CREAT|O_TRUNC)` + 64 B write succeeds, `rename` to `/.exec_args.7` keeps and reads back the 64 B; a 64 B write into `/data` fails with `ENOSPC`. Listed in `TESTS` of `tests/host/Makefile`, binary in `tests/host/.gitignore`.
- [ ] AC7 — `tests/host/test_kill_cli.c`: `kill_cli_run(0, argv, …)` says exactly `kill: no arguments received — command not run`, returns `KILL_EXIT_FAIL`, never calls `stop`; `kill_cli_run(1, {"kill"}, …)` still says `KILL_CLI_USAGE`.
- [ ] AC8 — `tests/host/test_bin_noargs.c` runs `stop.c`, `start.c`, `restart.c` as host processes (the `bin_ls` pattern, `DUNEOS_EXEC_ARGS_PATH` at a missing file): output is `<cmd>: no arguments received — command not run`, exit non-zero, the supervisor stub records no call. With a file holding only `argv[0]`, each still prints its usage.
- [ ] AC9 — `kernel/duneos_kernel/Kconfig`: the help of `DUNEOS_TMPFS_RESERVE_KB` names the control-file exemption and the 8 KiB floor; name, default and range unchanged.
- [ ] AC10 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for the current board (`.duneos_board`).
- [ ] AC11 — `python3 tools/dbt.py buildall` passes: the shells, `kill`, `stop`, `start`, `restart` build; symcheck finds no unresolved import; the computed `usb_shell` stack does not exceed its manifest value.
- [ ] AC12 — `make -C tests/host test` and `python3 tools/dbt.py test` are green, measured after the commit.
- [ ] AC13 — Docs: ADR 059 has `## Addendum — SHELL-ARGS-01` naming 126, the two control names, the 8 KiB floor and the rejected kernel-memory option; `docs/user/running-apps.md` gives the refusal message and states that `kill`/`stop`/`start`/`ps` keep working when `/tmp` is full for data; `CHANGELOG.md` `[Unreleased]` has a `SHELL-ARGS-01` entry under `### Fixed`; `ROADMAP.md` gains exactly one line containing `SHELL-ARGS-01` and stays ≤ 262144 B.
- [ ] AC14 — `bin_args.h`: the convention comment states argc 0 means "file not received"; no behaviour change in `duneos_bin_args*` (existing `test_bin_pipeline` still green).

## Out of scope

- The ABI: `abi.h`, `symbols.c` (no new export), `libdune.h`, `duneos_api_t`.
- The kernel's `duneos_child_spawn_piped()` / `rename` (Q5). The launcher and other spawners.
- bspgen-generated files, `boards/*/board.yaml`, the default value of `CONFIG_DUNEOS_TMPFS_RESERVE_KB`.
- Inode table size (16), `TMPFS_CHUNK_BYTES`, serial-pipeline and redirection semantics (`shell_redir_policy.h`).
- `ls` keeps its existing warning; `ps` and `services` read no arguments.
- Truncation of arguments beyond `DUNEOS_EXEC_ARGS_BUF_SIZE` (512 B).
- Board runs (see `Delivered when`).

## Risks

- **Margin for loading the bin**: with an 8 KiB floor a bin may still fail to load after its args were written; the shell then prints the existing `cannot start (ENOMEM)` line (visible, not silent). The board run tells whether `kill` passes at ~16 KB free.
- **Exempt memory adds up**: up to `DUNEOS_CHILD_MAX` (8) per-child files plus the staging file, 2 KiB each — bounded by the floor.
- **Shell stack** (`usb_shell`, ADR 059): the checked writer and message must not deepen the `source` → `$(...)` path; keep the message buffer out of line or reuse an existing one.
- **LEG-37**: the kernel linked by both boards changes (`vfs_tmp.c`) — hence the board run.
- **LEG-38 / commit before you measure**: pytest reads the index; no test reads `build-*/` or `sdkconfig.board`.
- **Correct a wrong claim everywhere**: "a write below the reserve fails" appears in Kconfig, ADR 034 and `docs/user/running-apps.md` — grep and fix every hit.
- **ROADMAP.md** has ~142 B of headroom: keep the line short (trim elsewhere in your own prose if needed).
- **`test_magic_literals.py`** scans `kernel/`: name the 8192 constant with a macro.

## Open questions

- Q1 — Value of the floor kept for the exemption: 8 KiB, 16 KiB, or a new Kconfig option.
  Default: 8 KiB, a named constant in `tmpfs_store.h`, no new Kconfig option; the board run tells whether to raise it.
  Answer: 8 KiB, a named constant in `tmpfs_store.h`, no new Kconfig option; the board run tells whether to raise it. (default applied automatically)
- Q2 — Exit status of a shell refusal: 126 (`SHELL_EXIT_NOEXEC`), 1, or a new code.
  Default: 126 — already "found but would not start", and the streaming pipeline already stops its stages on it.
  Answer: 126 — already "found but would not start", and the streaming pipeline already stops its stages on it. (default applied automatically)
- Q3 — Source of `<N> B free`: `duneos_meminfo()`, `esp_get_free_heap_size()` (both exported), or no number.
  Default: `esp_get_free_heap_size()` — exported, no permission bit, no struct on the shell stack.
  Answer: `esp_get_free_heap_size()` — exported, no permission bit, no struct on the shell stack. (default applied automatically)
- Q4 — Serial pipeline: when a stage is refused, do later stages run or does the pipeline stop?
  Default: current rule unchanged (only a sink failure stops a serial pipeline); the streaming pipeline already stops on 126.
  Answer: current rule unchanged (only a sink failure stops a serial pipeline); the streaming pipeline already stops on 126. (default applied automatically)
- Q5 — Should the kernel refuse a `duneos_child_spawn*` whose `rename` fails?
  Default: no — spawners without arguments legitimately have no file; the refusal belongs to the writer.
  Answer: no — spawners without arguments legitimately have no file; the refusal belongs to the writer. (default applied automatically)
- Q6 — Exit status of `stop`/`start`/`restart` on their other errors (today 0).
  Default: only the new "no arguments received" path exits non-zero (1); fixing the other codes is a separate change.
  Answer: only the new "no arguments received" path exits non-zero (1); fixing the other codes is a separate change. (default applied automatically)
- Q7 — Reserve an inode for control files when the 16 `/tmp` entries are taken.
  Default: no — that case gets the refusal (`ENOSPC`, "/tmp full").
  Answer: no — that case gets the refusal (`ENOSPC`, "/tmp full"). (default applied automatically)

## Board run (orchestrator, 2026-12-16)

Image: this branch + main + RAM-02 (#187).

- CardPuter `cardputer-full`, WiFi up (`wifi_daemon` running, `iw scan` lists networks; internal free 27028 B, largest block 12288 B, below the 32 KiB `/tmp` reserve):
  - `stop launcher` prints `stop: 'launcher' stopped`; `start launcher` starts it again.
  - `ls /bin | grep w` lists `iw.dap wc.dap wifi.dap wifi_daemon.dap`.
  - `kill nosuchapp` prints `kill: no running app 'nosuchapp' (see ps)`.
  - `ls /sd` lists; `cp` to `/sd` and to `/data` works; `$?` is 0.
  - Before this PR, on the same RAM-02 image, `stop launcher` and `start launcher` printed their usage and `cp` printed `cp: usage`.
- T-Embed `t-embed-release`, same combined image: `iw scan`, `cp` and `execbench flash` with arguments all work; 3 boots, no alert.
- Not forced on the board: the refusal path (arguments not written, command not run, message printed). It is covered by the host tests only.
