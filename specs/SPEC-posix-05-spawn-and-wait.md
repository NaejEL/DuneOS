Status: APPROVED (owner, 2026-12-17: defaults)
Blocking questions: none
Files scope: kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/child_*.c, kernel/duneos_kernel/src/stdout_relay.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/drivers/drv_shellpipe.c, kernel/duneos_kernel/include/duneos/*.h, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_loader/src/loader.c, libdune/src/**, tests/host/**, tools/dbt/posix_profile.yaml, tools/dbt/posix_probe.json, tools/dbt/tests/**, apps/user/test_spawn/**, docs/dev/**, docs/adr/**, ROADMAP.md, CHANGELOG.md, CLAUDE.md
Depends on: SHELL-SPAWN-01 (ADR 059, host gates delivered), SHELL-ARGS-01 (delivered), POSIX-01 (delivered). Not on POSIX-04 (see Q9).
Delivered when: the `test_spawn` board run (AC13) passes on the CardPuter and the T-Embed (LEG-37: new launch path, new tasks and stacks).

# SPEC — POSIX-05: processes the nommu way (posix_spawn, waitpid, getpid)

## Context

Measured on origin/main @ ebea5a5c (ABI 9, `abi.h:55-56`).

- **What the inventory says.** The EXT-SPAWN summary row is 0 provided, 0 partial, 23 absent (`docs/dev/posix-conformance.md:48`). Every `posix_spawn*`, `waitpid` and `getpid` row reads `undefined` (`:791-813`). In the profile, EXT-SPAWN is `spawn.h` + `waitpid` + `getpid` (`tools/dbt/posix_profile.yaml:309-323`). `getppid` and `wait` are not listed. In PSE51, `exit`, `_exit` and `_Exit` are absent too (`posix-conformance.md:103, 329, 86`). Today an app ends only through `duneos_exit` (`libdune/src/libdune_sys.c:39`) or by returning from `app_main`, which counts as exit 0 (`supervisor.c:577-580`).
- **The headers already exist for apps.** The probe records `posix_spawn` as declared by `spawn.h`, `waitpid` by `sys/wait.h` and `getpid` by `unistd.h`, all compiling and only unresolved (`tools/dbt/posix_probe.json`). In PicoLibc, `posix_spawnattr_t` and `posix_spawn_file_actions_t` are pointers to opaque structs, so the implementation owns their layout. `pid_t` is `int`, and the status encoding is `WIFEXITED(w) = ((w)&0xff)==0`, `WEXITSTATUS = ((w)>>8)&0xff`, `WTERMSIG = (w)&0x7f`, `WNOHANG = 1` (toolchain `picolibc/include/spawn.h`, `sys/_wait.h`, `sys/_types.h`).
- **The nommu spawn primitive already exists** (ADR 059, ABI 7):
  - `duneos_child_spawn_piped(path, &pid, upstream, pipe_out)` starts a foreground child in its own task and slot, with its own stack and manifest (`supervisor.c:2211-2273`). `duneos_child_spawn` is the same without a pipe (`:2275-2278`).
  - `duneos_child_wait(pid, &code, sink, ctx, timeout_ms)` drains the child's stdout into `sink` and returns once the child is fully reaped (`:2280-2320`). `duneos_child_stop` forces a stop with code 130 (`:2322-2350`).
  - All four are SYM rows with no permission bit (`symbols.c:488-491`). `duneos_supervisor_launch` is also SYM, non-blocking, and returns no id (`symbols.c:470-471`, `supervisor.h:123-125`).
- **pids today.**
  - Only foreground children have one. It comes from a counter in the child table: `next_pid` starts at 1 and wraps at `INT_MAX` (`child_table.c:11, 37-38`).
  - The table holds `DUNEOS_CHILD_MAX` 8 records, and a parent may have at most `DUNEOS_CHILD_PER_PARENT` 6 (`child_table.h:19-20`).
  - A child is named by its slot and generation because "a relaunch reuses the slot" (`child_table.h:15-16`). A slot index is therefore not a usable pid.
  - `duneos_slot_info_t` carries no id (`supervisor.h:263-268`).
  - The parent is identified by its **task**. A caller that is not a slot task (a pthread, for instance) gets `-EPERM` (`supervisor.c:2215`).
- **Exit codes today.**
  - An app's own code goes through `duneos_exit` → `duneos_supervisor_app_exited` (`supervisor.c:1949-1990`).
  - Forced ends carry fixed codes: `DUNEOS_EXIT_WDT` 125, `DUNEOS_EXIT_STACK_OVF` 126, `DUNEOS_EXIT_CRASHED` 127 (`supervisor.h:44-46`); Ctrl-C 130 and stop by name 143 (`child_table.h:21-22`).
  - The exit message has a `forced` flag (`supervisor.c:1971-1976, 710, 829`), but `duneos_child_finish` receives only the integer code (`supervisor.c:1179-1180`, `child_table.h:83-88`). A parent therefore cannot tell `duneos_exit(127)` from a crash.
- **The fd table is global, not per app.**
  - ADR 062 decision 1: "One global fd space, 0 to 63 … shared by every task. … A per-task or per-slot table is a later decision" (`docs/adr/062-native-vfs.md:19`).
  - ADR 059 forbids `dup2` onto fd 0 for this reason ("the fd table is global and another stage or the shell reads it", `059-shell-spawn-and-wait.md:25`).
  - A child's stdout is redirected per task instead:
    - fd 1 is globally `/dev/shellpipe`;
    - a write from a foreground child's task is relayed to its parent through a 512 B buffer (`drv_shellpipe.c:64-75`, `stdout_relay.h:16`);
    - a write from any other task is dropped (`drv_shellpipe.c:8-10`).
  - A pipeline stage reads its input through the same device, served per task (`supervisor.c:2150-2170`). fd 2 is not redirected (`059:23`).
  - The relay is drained only inside `duneos_child_wait` (`supervisor.c:2299`). A child blocks when the buffer is full while its parent lives (`059:23`).
- **Arguments today.**
  - The parent writes `/tmp/.exec_args`: cwd on line 1, argc on line 2, one argv entry per line after that (`bin_args.h:15-24`).
  - `duneos_child_spawn_piped` renames it to `/tmp/.exec_args.<pid>` before the child exists (`supervisor.c:2253-2255`). `duneos_open` serves that name when the child opens `/tmp/.exec_args` (`symbols.c:156-157`), and the wait unlinks it (`supervisor.c:2307-2309`).
  - The child-side buffer is `DUNEOS_EXEC_ARGS_BUF_SIZE` 512 B (`bin_args.h:39`).
  - Writing the file needs FS_WRITE, because a write-mode open needs it (`fs_perm.c:113-123`). An app spawning through the file would therefore need FS_WRITE.
  - The file is one global name. `run -b` writes it and calls `duneos_supervisor_launch` with no rename (`apps/system/shell_core/shell_cmds.c:377-407`), so two concurrent writers can take each other's file.
  - SHELL-ARGS-01 kept the file and rejected "arguments in kernel memory" for its own scope (ABI bump, rebuilding 33 bins) (`059:88`).
- **Permissions.** "Launching lends no authority: each callee runs under its own manifest, and the caller is not checked" (CLAUDE.md, Key Technical Decisions). No spawn export carries a permission bit (`symbols.c:470-491`).
- **SCRIPT-04** ("Concurrency without `fork()`", `ROADMAP.md:1121-1126`) shares this design (`ROADMAP.md:1137, 1148`). `cmd &`, `jobs` and `wait` need a non-blocking wait over pids. Background `run -b`/`&` exists today without a pid (SHELL-BG-01, `ROADMAP.md:255`).

## Scope

1. A pid for every app launch. `getpid()` and `getppid()`.
2. `posix_spawn` and `posix_spawnp`, built on the foreground-child primitive (the uClinux `vfork`+`exec` model).
3. The file-action functions `init`/`destroy`/`addopen`/`adddup2`/`addclose`, with targets limited to fds 0, 1 and 2 (Q5).
4. The `posix_spawnattr_*` functions as storage, with only flags 0 accepted at spawn (Q14).
5. `waitpid` (pid > 0 and pid -1, options 0 and `WNOHANG`) and `wait` (Q11), returning status in PicoLibc's `<sys/wait.h>` encoding.
6. Exit status plumbing:
   - `exit`, `_exit` and `_Exit` reach `duneos_exit` (Q10);
   - an app's own code and a forced end are reported differently (Q7).
7. Passing argv from `posix_spawn` to the child (Q3) and the envp position (Q9).
8. The inventory rows, an ADR, docs, and one additive ABI bump.

### Decided (the what, not the how)

- **No fd-table mutation.** A file action sets where the **child's** stdin, stdout or stderr goes, per child. This is the same per-task routing `/dev/shellpipe` already does. Neither the parent's fds nor the global table entries 0 to 2 change. Any fd the kernel opens for a child's file action is closed when the child is reaped.
- **Default streams (Q4).** A child spawned with no action on fd 1 sends its output where its parent's fd-1 output goes (if the parent is itself a foreground child, its relay; otherwise dropped, as today). This output flows whether or not the parent is inside `waitpid`. fd 2 keeps today's global behaviour, unless an action targets it. A child with no action on fd 0 reads what it reads today.
- **The shell's path is unchanged.** `duneos_child_spawn`, `duneos_child_spawn_piped`, `duneos_child_wait` and `duneos_child_stop` keep their signatures and behaviour. The shells are not migrated in this spec.
- **Relation to SCRIPT-04.** This spec provides what SCRIPT-04 consumes: one pid space shared by the shell's children and `posix_spawn`'s, one status encoding, and a non-blocking wait over pids (`WNOHANG`, pid -1). `cmd &`, `jobs`, `wait` and `( … )` in `shell_core` remain SCRIPT-04's work.
- **Return conventions.** `posix_spawn*` and the file-action and attr functions return an error number (POSIX). `waitpid`/`wait` return -1 with `errno` set. Kernel primitives keep 0 / -errno (ADR 001).

## Acceptance criteria

- [ ] AC1 — **ABI and exports.**
  - Every new kernel entry point this spec adds is a `SYM(...)` row of `symbols.c` with no permission bit: launching lends no authority.
  - `DUNEOS_ABI_VERSION` increases by exactly one (10 if this spec lands before POSIX-06, otherwise the next free value), with a history line in `abi.h`.
  - `DUNEOS_VERSION_STRING`'s minor number equals it.
  - The `git diff` of the definitions of `duneos_api_t` (`api.h`), `duneos_app_manifest_t` (`abi.h`) and `duneos_slot_info_t` (`supervisor.h`) is empty.
  - The four `duneos_child_*` prototypes are unchanged.
  - A pytest (`tools/dbt/tests/test_spawn_exports.py`) parses `symbols.c` from the git index and asserts the new rows exist with no `SYM_P`.
- [ ] AC2 — **Inventory.**
  - `tools/dbt/posix_profile.yaml` gains `getppid` (`unistd.h`) and `wait` (`sys/wait.h`) under EXT-SPAWN (Q11).
  - After `dbt posix --probe` (where the toolchain exists) and `dbt posix`, the EXT-SPAWN summary row of `docs/dev/posix-conformance.md` reads **Absent 0**.
  - The `exit`, `_exit` and `_Exit` rows read `provided` (Q10).
  - Every EXT-SPAWN row read `partial` carries a limitation text that names its restriction (target fds 0 to 2, envp ignored, attr flags refused).
  - `tools/dbt/tests/test_posix_inventory.py` and `dbt posix --check` pass.
- [ ] AC3 — **Status encoding**, host test `tests/host/test_spawn_status.c`. Using the encoding of PicoLibc's `sys/_wait.h`:
  - a child that ends by `duneos_exit(c)`, `exit(c)` or a return from `app_main` (c = 0) gives `WIFEXITED` with `WEXITSTATUS == c & 0xff`, including c = 125, 126, 127, 130 and 143 when the app passes them itself;
  - a forced end gives `WIFSIGNALED` with the signal Q7 settles — Ctrl-C stop, stop by name, CPU exception, stack overflow, app watchdog;
  - the test drives the shipped pure code with a code and a forced flag.
- [ ] AC4 — **waitpid semantics**, host test (`tests/host/test_child_wait.c`, extended, compiling the shipped `child_table.c` and the shipped wait logic):
  - `WNOHANG` on a running child returns 0;
  - on a reaped child it returns the pid and its status once; a second call returns -1/`ECHILD`;
  - pid -1 returns some reaped child of the caller, and -1/`ECHILD` when the caller has none;
  - a pid of another parent gives -1/`ECHILD`;
  - pid 0 or pid < -1 gives -1/`EINVAL`;
  - options other than 0 and `WNOHANG` give -1/`EINVAL`;
  - a NULL status pointer is accepted;
  - `wait(&s)` behaves as `waitpid(-1, &s, 0)`.
- [ ] AC5 — **pid space**, host test:
  - every launch (foreground child, `posix_spawn`, `duneos_supervisor_launch`, init) gets a pid from one counter;
  - no two live apps share a pid;
  - a relaunched service gets a new pid;
  - pid 1 is never given to an app (Q1, Q2);
  - `getpid()` in a child equals the pid its parent received;
  - `getppid()` in it equals the parent's `getpid()`;
  - `getppid()` is 1 for an app with no spawning parent and for a child whose parent is gone;
  - a pthread of an app (created through the API table) returns its app's pid.
- [ ] AC6 — **Arguments** (Q3 default b), host test `tests/host/test_spawn_args.c`:
  - the argv serialiser's output, parsed by the shipped `duneos_bin_args_raw` (`bin_args.h:48`), gives back the same argc and argv, and the cwd Q3 settles;
  - an argv whose serialised form exceeds `DUNEOS_EXEC_ARGS_BUF_SIZE` makes `posix_spawn` return `E2BIG` and launch nothing;
  - an argv entry containing `\n` returns `EINVAL`;
  - the spawning parent needs no FS bit: the kernel writes `/tmp/.exec_args.<pid>` itself, before the child runs, and the reap unlinks it.
- [ ] AC7 — **File actions**, host test `tests/host/test_spawn_actions.c` on the pure resolver:
  - `addopen`, `adddup2` and `addclose` accept target fds 0, 1 and 2, and return `EBADF` for any other target (Q5);
  - actions apply in order, so `addopen(1, f)` then `adddup2(1, 2)` sends both streams to `f`;
  - `addclose(t)` makes the child's reads of `t` return 0 (end of file) and its writes return -1/`EBADF`;
  - an `addopen` path is decided with the **child's** manifest bits (Q6): a child without FS_WRITE gets `posix_spawn` → `EACCES` for a write-mode `addopen`, and nothing is launched;
  - `adddup2(src, t)` with a `src` the parent does not hold gives `EBADF`.
- [ ] AC8 — **Refusals.**
  - `posix_spawn` returns `EAGAIN` when the caller already has `DUNEOS_CHILD_PER_PARENT` live children or the child table is full.
  - It returns `ENOENT` for a missing path, `EINVAL` for attr flags other than 0 (Q14), and `EPERM` when the caller is not an app's main task (Q8) or runs captured (ADR 016, the QEMU payload).
  - A refusal launches nothing and leaks no record, no args file and no fd.
  - Verified by host tests on the pure decision and the refusal paths.
- [ ] AC9 — **posix_spawnp.**
  - A name without `/` is searched as `run` does: `/bin`, then `/sd/bin`, then `/sd/apps`, with the `.dap` suffix (`shell_cmds.c:69-70, 286-288`, `loader.c:2044`).
  - A name containing `/` is used as a path.
  - Host test on the pure resolver with a fake existence check.
- [ ] AC10 — **No shell regression.**
  - `tests/host/test_child_wait.c`, `test_shell_wait.c`, `test_shellpipe.c`, `test_stdout_relay.c` and `tools/dbt/tests/test_shell_spawn_regressions.py` pass unchanged or extended (no assertion removed).
  - The shell's `$?` values for Ctrl-C (130), stop by name (143), stack overflow (126) and not found (127) are unchanged.
- [ ] AC11 — **Builds.**
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning on `m5stack-cardputer` and `lilygo-t-embed-cc1101`.
  - `python3 tools/dbt.py buildall` passes.
  - `python3 tools/dbt.py test` is green.
  - `symcheck` reports no unresolved name for `apps/user/test_spawn`.
- [ ] AC12 — **Docs**, in the same change, with no internal IDs in `docs/`:
  - a new ADR (064, or the next free number) "Processes without fork: spawn, wait, pids" (Q13);
  - `docs/dev/writing-an-app.md` (or the SDK page that covers processes) describes `posix_spawn`/`waitpid` and their limits;
  - `docs/dev/abi.md` lists the new exports;
  - `ROADMAP.md` POSIX-05 moves to `[~]` with a row in §6 "Pending board runs";
  - `CHANGELOG.md` gets an entry;
  - CLAUDE.md's ADR count follows;
  - `tools/dbt/tests/test_wiki_is_product_docs.py` passes.
- [ ] AC13 — **Board run** (CardPuter and T-Embed, release profile plus `test_spawn`, over `usb_shell`). `run test_spawn` prints `ok` on every line and ends `test_spawn: <N> checks, 0 failed` with exit 0. Its checks include:
  - it spawns itself in child mode with argv `["test_spawn","child","7"]`, and `waitpid` gives `WIFEXITED`, `WEXITSTATUS == 7`;
  - `WNOHANG` returns 0 while the child sleeps 500 ms;
  - `waitpid(-1)` reaps it;
  - the child's printed `getpid`/`getppid` match the parent's view;
  - a line the child writes to fd 1 appears on the console while the parent sits in `nanosleep`, not in `waitpid` (Q4);
  - `adddup2` of a `/tmp` file onto fd 1 puts the child's output in that file;
  - `addopen(0, file, O_RDONLY)` gives the child that file as stdin;
  - a child-mode crash gives `WIFSIGNALED`, and a child-mode `exit(127)` gives `WIFEXITED` 127;
  - `posix_spawnp("test_spawn", …)` finds the app;
  - a 600 B argv gives `E2BIG`;
  - an unchanged `/bin/ls` spawned with fd 1 on a `/tmp` file writes a non-empty listing (existing bins need no rebuild).
  
  Afterwards:
  - `ls /tmp` shows no `.exec_args.*` file;
  - `ps` shows only the resident services;
  - `free` is within 1 KiB of its value before the run;
  - the launcher still starts.

## Out of scope

- `fork`, `vfork` and the `exec` family (`posix-conformance.md:55-61`).
- A per-app or per-task fd table (ADR 062 decision 1 leaves it as a later decision).
- File-action targets above fd 2.
- Migrating `shell_core` to `posix_spawn`. `cmd &`, `jobs`, `wait` and subshells (SCRIPT-04).
- Environment variables, `environ`, signals, `kill`, `sigaction` (POSIX-04). Process groups and sessions; `POSIX_SPAWN_SETPGROUP`, `SETSIG*` and `SETSCHED*` behaviour.
- Adding a pid to `duneos_slot_info_t` or to `ps` output (an ABI struct change).
- `atexit`, `abort` and stdio flushing at exit.
- Removing captured mode (ADR 059:31).
- bspgen-generated files, `sdkconfig.defaults`, and any board's `init.yaml`.

## Risks

- **LEG-37.** A new launch path on the app side, new kernel bookkeeping on every launch (pids), and a child that may outlive its parent's wait. Stacks and RAM must be measured on both boards before merge. `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` stays armed.
- **RAM per child on the CardPuter.** Each child costs a slot (560 B, permanent at a new peak), a mailbox, a stack and a task (ADR 059:39). An app spawning several children competes with the resident services for the about 25 KB free. `EAGAIN` at 6 or 8 children is the bound.
- **Relay deadlock.** If stdout output is still drained only inside `waitpid`, a child writing more than 512 B blocks while its parent waits for something else. AC13's "while the parent sleeps" check exists for this.
- **`/tmp` under low heap.** The kernel-written args file uses the `.exec_args.<digits>` name, which SHELL-ARGS-01's 8 KiB control floor admits (`059:86`). Below it, `posix_spawn` must fail visibly (`ENOMEM`/`ENOSPC`), never launch with argc 0.
- **The `run -b` race stays.** The shell's background path still writes the global `/tmp/.exec_args` (`shell_cmds.c:398-400`). A concurrent `posix_spawn` must not consume it, so the kernel-written file is per pid from the start.
- **Global stdin.** A child with no fd-0 action that reads the console competes with the shell that reads it between waits (CLAUDE.md, "Two tasks reading the same fd steal alternating bytes").
- **Status ambiguity.** Telling an app's own `exit(127)` from a crash needs the `forced` flag to reach the child record (`supervisor.c:1179-1180` passes the code only). Without it, AC3 cannot pass.
- **ABI ordering with POSIX-06.** Both specs add exports. Whichever lands second takes the next value. Neither may reuse the other's number.

## Open questions

- Q1 — What `getpid` returns: (a) the slot index (reused across relaunches, `child_table.h:15-16`); (b) a per-launch pid from one counter for every app; (c) a pid for foreground children only, and an error for services.
  Default: (b). It extends the child table's counter (`child_table.c:37-38`) to every launch, so `waitpid` never confuses two instances of one slot.
- Q2 — `getppid` for an app started by init, by `run -b` or by `duneos_supervisor_launch`, and for an orphan: (a) 1, a pid reserved for the boot context and never given to an app; (b) 0.
  Default: (a). It matches the POSIX expectation that an orphan is adopted by pid 1.
- Q3 — How argv reaches the child:
  - (a) libdune writes `/tmp/.exec_args` in the parent, then calls `duneos_child_spawn` (no new kernel entry, but the parent needs FS_WRITE and the global-file race stays);
  - (b) the spawn primitive takes argv, and the kernel writes `/tmp/.exec_args.<pid>` in today's format (child side and all bins unchanged);
  - (c) argv in kernel memory through a new API (all bins rebuilt).
  
  The cwd line: (i) `/sd`, the fallback `duneos_bin_args_raw` already uses (`bin_args.h:52`); (ii) `/`.
  Default: (b) with (i). It removes the FS_WRITE prerequisite and the race at the cost of one additive export, and it is not what SHELL-ARGS-01 rejected (a new child-side format).
- Q4 — Where a child's fd-1 output goes when it has no action on fd 1: (a) the parent's relay, drained only in `waitpid` (today's shell model); (b) the parent's own fd-1 route, continuously; (c) dropped.
  Default: (b). POSIX inherits stdout, and (a) deadlocks a parent that waits late.
- Q5 — File-action targets: (a) fds 0 to 2 only, as per-child stream routes; (b) any fd, which needs a per-slot fd table (ADR 062 "later decision").
  Default: (a). `adddup2`/`addopen` with another target return `EBADF`, recorded as the row's limitation.
- Q6 — Whose permission an `addopen` uses: (a) the child's manifest; (b) the parent's.
  Default: (a). The open is done for the child and launching lends no authority. `adddup2` of an fd the parent already holds is allowed: the parent passed its own check when it opened it, as shell redirection does today.
- Q7 — Status of a forced end:
  - (a) `WIFSIGNALED` with SIGINT for a Ctrl-C stop, SIGTERM for a stop by name, SIGSEGV for a CPU exception or a stack overflow, SIGKILL for the app watchdog;
  - (b) `WIFEXITED` with today's codes 125 to 143.
  
  Default: (a), decided from the `forced` flag and the stop code, never from the value. The shell's `$?` keeps today's numbers.
- Q8 — Spawning from a pthread of an app: (a) refused with `EPERM`, as today (`supervisor.c:2215`); (b) allowed, with children owned by the app.
  Default: (a). It is the smaller change on a LEG-37 path. Record it as a limitation.
- Q9 — envp before POSIX-04: (a) accepted and ignored, with the row partial; (b) a non-empty envp refused with `ENOTSUP`.
  Default: (a). POSIX-04 makes it effective later without an API change.
- Q10 — Add `exit`, `_exit`, `_Exit` (libdune, onto `duneos_exit`, no `atexit`)?
  Default: yes. They are the exit-status entry points `WEXITSTATUS` reports, and they cost no ABI.
- Q11 — Add `getppid` and `wait` to the EXT-SPAWN profile?
  Default: yes. Both are asked for, or trivially derived from `waitpid`.
- Q12 — A child whose parent is reaped: (a) stopped, as today (ADR 059:21); (b) survives, re-parented to pid 1.
  Default: (a). SCRIPT-04 revisits this for `&`.
- Q13 — Where the decision is recorded: (a) a new ADR; (b) an addendum to ADR 059.
  Default: (a). It adds pids, a status encoding and app-facing POSIX semantics beyond the shell.
- Q14 — `posix_spawnattr_*`: (a) all 18 provided as storage, with any flag other than 0 refused at spawn (`EINVAL`); (b) only init/destroy/get/setflags.
  Default: (a). It closes every EXT-SPAWN row, partial where the flag has no effect.
