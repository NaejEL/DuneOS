# ADR 066 — Processes without fork: spawn, wait, pids

**Status:** Proposed · 2026-12-17 — accepted once the `test_spawn` board run passes on the CardPuter and the T-Embed (AC13).

## Context

DuneOS has no MMU, so no `fork()`, and the foreground-child primitive of [059](059-shell-spawn-and-wait.md) was the shell's alone: a pid existed only for a shell child, `waitpid` and `posix_spawn` were absent, and an app ended only through `duneos_exit` or by returning. The fd table is one global space ([062](062-native-vfs.md), decision 1), so a child's standard streams cannot be changed by moving descriptors.

## Decision

- **A pid for every launch.** One counter in the child table gives a pid to a foreground child, a service, a `run -b` app and a restarted instance alike (a relaunch is a new pid). Pid 1 names the boot context and is never an app's; it is the parent an orphan has. `getpid()` is the app's own, a thread of the app answers the same; `getppid()` is the spawning app's pid, or 1.
- **`posix_spawn` and `posix_spawnp` are the foreground-child primitive.** One export, `duneos_spawn`, takes the argument block, the environment and the file actions in a single request; libdune holds the `posix_spawn_file_actions_t` and `posix_spawnattr_t` objects as plain storage. The caller must be an app's main task (a thread, or a captured run, gets `EPERM`). `EAGAIN` for the sixth live child of a caller or a full table. `posix_spawnp` looks in `/bin`, `/sd/bin`, `/sd/apps` for `NAME.dap`, as `run` does. Launching lends no authority: the child runs under its own manifest and the caller is not checked.
- **Arguments** reach the child in the format of the shell's args file, written by the kernel to `/tmp/.exec_args.<pid>` before the child runs and unlinked when it opens it, at the latest at the reap, so the parent needs no filesystem permission and a concurrent `run -b` cannot take the file. Working directory `/sd`, 511 bytes in all (`E2BIG`), no line break inside an entry (`EINVAL`).
- **Environment.** An `envp` replaces the child's environment, a NULL one passes the parent's on (both bounded to 512 bytes as in [064](064-signals-are-stop-requests.md)).
- **Standard streams are routes, not descriptors.** A file action targets fd 0, 1 or 2 only (`EBADF` otherwise) and sets where that stream goes for the child's task; no entry of the global table changes. `addopen` is opened for the child under the child's manifest (a child without `FS_WRITE` gets `EACCES` and nothing launches); `adddup2` copies a descriptor the parent holds; `addclose` makes reads return 0 and writes fail with `EBADF`. The kernel's `read` and `write` wrappers ask the route before they touch fds 0 to 2. Descriptors a file action opened are closed when the child is reaped.
- **A child's default stdout** goes where its parent's goes, continuously: through the parent's own relay or file, up to the nearest ancestor a shell drains. It no longer waits for the parent to be inside a wait, so a parent that sleeps does not deadlock a talkative child. A parent that is no foreground child drops it, as before. Each child holds a reference on the block it routes into, so the block outlives a late write.
- **`waitpid(pid | -1, &status, 0 | WNOHANG)` and `wait`** reap the caller's children, the status once. They are safe points: a delivered signal ends the call with `EINTR`. An exited child that is never waited for keeps its table record until its parent is reaped.
- **The status** is PicoLibc's encoding. The call decides from how the child ended, never from the number: an app's own `exit(c)`, `duneos_exit(c)` or return from `app_main` is `WIFEXITED` with `c & 0xff`, including 125 to 143 when the app passes them; a stop request (Ctrl-C, stop by name, `kill`) and a kernel's end (CPU exception, stack overflow, app watchdog) are `WIFSIGNALED`. The exit message says how the app ended (`duneos_end_t`), which reaches the child record for this. Since 2026-12-27 the number is Linux's, 128 + the signal, and `$?` shows it: a bad memory access, a jump to nowhere or a stack overflow 139 (SIGSEGV), an illegal instruction 132, a division by zero 136, a failed assert of a system library 134, the app watchdog 137. 126 and 127 only mean "would not start" and "not found". On RISC-V the CPU exception handler does not exist, so a crash there still ends the board.
- **`exit`, `_exit` and `_Exit`** are libdune onto `duneos_exit`; there is no `atexit` list or stdio to flush.
- The four `duneos_child_*` calls keep their signatures and behaviour; the shells are not migrated. A child whose parent is reaped is still stopped.

## Consequences

- ABI stays 10 (series bump); `getpid`, `getppid`, `waitpid` and `duneos_spawn` are plain `SYM` rows, no permission bit. No struct changes.
- Each child costs a slot, a mailbox, a stack and a task ([059](059-shell-spawn-and-wait.md)): on the CardPuter RAM can refuse a spawn with `ENOMEM` before the sixth.
- The fd table is still global; file actions above fd 2, a per-app table, `fork`, `exec` and process groups are out. Attribute flags other than 0 are refused at spawn.
- A new launch path with new tasks and stacks: LEG-37 applies, the board run is required.

## Addendum - the shell's `&` (SHELL-RUN-01)

`cmd &` is `duneos_spawn` without a wait: the child belongs to the shell that read the line, counts against `DUNEOS_CHILD_PER_PARENT`, and is collected by `waitpid` from `wait` or at the next prompt. `$!` is its pid. `posix_spawnp` looks the name up in the caller's `PATH`, else `/bin:/sd/bin:/sd/apps`.

## Addendum 2026-12-25: Ctrl-C and the terminal

The child table answers a role for a task: owner, foreground (the owner's non-background running children and what they started), job, or foreign (a child of another shell). The terminal reads it to decide who may read the console and whom Ctrl-C stops ([ADR 087](087-terminal-line-discipline.md)).
