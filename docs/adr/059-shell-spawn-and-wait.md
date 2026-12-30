# ADR 059 — The shell spawns its commands: foreground children, streaming pipelines

**Status:** Proposed · 2026-12-15 — accepted once SHELL-SPAWN-01's board runs (ROADMAP §6) are recorded.

## Context

A shell ran every `/bin` command *captured* ([016](016-captured-app-exit.md)): `app_main()` was called as a plain function on the shell's own stack, behind a loader guard, with a `setjmp` checkpoint for `duneos_exit`. That forced three things.

- **The shell's stack held everything at once**: the interpreter, the loader's run chain, the app body, the VFS-to-CDC write chain. `usb_shell` carried 20 KiB ([029](029-app-stack-auto-sizing.md)). On the CardPuter the app arena's largest free block is 16 KiB, so that stack spilled to the kernel heap for good (`app arena could not serve 20480 B`), the main reason WiFi cannot start beside the resident services (42-44 KB free against the 55 KiB floor).
- **Pipelines were serial** ([034](034-shell-pipelines-redirection.md), Model A): each stage ran to the end into `/tmp/.pipe*`. On the CardPuter `klog | grep x` failed, because the 16 KiB klog dump does not fit `/tmp` above `CONFIG_DUNEOS_TMPFS_RESERVE_KB` (`test_klog_dump_needs_free_heap`).
- **Nothing could interrupt a command**: Ctrl-C only cancelled line editing; a hung child froze the shell, and `kill` from another shell (PROC-01) was the only way out.

ADR 016 rejected "always spawn" for lack of stack and RAM. The measurements above reverse that.

## Decision

**Every command is a foreground child of the shell, in its own task.** Four exports (additive, `DUNEOS_ABI_VERSION` 7, `"0.7.0"`):

- `duneos_child_spawn_piped(path, &pid, upstream, pipe_out)` and `duneos_child_spawn(path, &pid)` (the same without a pipe): the child's task and slot, its stack from its manifest (dbt-computed, an override, or the 8192 B default), its own permissions. `fd 1` is bound to `/dev/shellpipe` first (SHELL-02 probe, heal or refuse). `-EPERM` for a caller that is not a slot task, `-EBUSY` beyond `DUNEOS_CHILD_PER_PARENT` (6) live children, `-EMFILE` when the table (8) is full.
- `duneos_child_wait(pid, &code, sink, ctx, timeout_ms)`: calls `sink` on the caller's task with what the child wrote, and returns 0 with the code only once the child is fully reaped (task deleted, data pool unloaded, heap or pool returned, fds closed). It sleeps on a semaphore the child's writes and its reap give: no polling of the running count. `-ETIMEDOUT` lets the shell watch the console between waits.
- `duneos_child_stop(pid)`: a forced stop of the caller's own child (Ctrl-C), code 130. A stop by name (`kill`, `stop`) gives 143 and leaves no stopped record; a child whose parent slot is reaped is stopped.

**Child stdout**: a write to `/dev/shellpipe` by the child's task is relayed through a bounded buffer (512 B, `stdout_relay.c`) that `duneos_child_wait` drains; the child blocks while it is full and its parent lives, and is dropped once the parent is gone. A pthread of the child has no slot and is dropped. `fd 2` stays unrouted.

**Streaming pipelines.** A pipeline of two to four stages, each a plain `/bin` command (decided on the raw text, before any expansion can run something), with `<` only on the first and `>` only on the last stage, runs its stages together. Each upstream stage is spawned with `pipe_out`: its stdout fills a pipe buffer instead of its parent's relay. Every later stage, a middle one included, is spawned with `upstream` and the shell appends `/dev/shellpipe` as its input file (`shell_stream_stage_input`; board run 2 found a middle stage reading fd 0 for want of it). `duneos_bin_args()` opens that argument, a serial `/tmp/.pipe*` scratch, or a `<` file (`DUNEOS_STDIN_MARK` + path) on a descriptor of its own (`STDIN_FILENO` names it in a bin; never `dup2` onto fd 0, the fd table is global and another stage or the shell reads it: board run 3 lost the data of every stage but one that way) and drops it from `argv`, so a bin reads stdin and prints no file name; `ls` lists one entry per line so line tools see entries. Reading it: a read of that device by the stage's task is served from the buffer (`child_stdin_read`), blocking until a byte or the end of the stream, which comes when the writer is reaped. Once the reader is reaped the writer's output is dropped. The shell waits for the last stage, then reaps the others. Anything else (a builtin stage, a command word with `$` or quotes, a redirection in the middle, more than four stages) keeps the serial `/tmp` path. `&`, `jobs`, `wait` and subshells came with SCRIPT-04 (addendum below). An endless producer whose reader exited runs until Ctrl-C (no SIGPIPE).

**Exec args per child.** `/tmp/.exec_args` was one file; concurrent stages would overwrite it. `duneos_child_spawn*` renames it to `/tmp/.exec_args.<pid>` before the child exists, `duneos_open` serves that name when a foreground child opens `/tmp/.exec_args`. Since 2026-12-27 that open also unlinks it, so a running child holds no file and no chunk of `/tmp`; the supervisor unlinks what a child never read, at its reap.

**Heap.** `heap_size > 0`: its own pool. `heap_size == 0`: the captured pool when it is free (bounded, reclaimed at reap), the kernel heap otherwise (a second concurrent stage; its leaks are not reclaimed).

**Captured mode stays in the kernel**, exported and exercised by `qemu_captured`; no in-tree shell calls it. Removing it is a later cycle (an ABI bump).

**The shell's stack.** `usb_shell` drops from 20480 to **11264 B**, which fits the arena. What remains on it is the interpreter alone: `run_script`, `ctrl_exec`, `run_stmt_str`, `run_andor` (the pipeline included, 1440 B), then `source` once and `$(...)` twice. Frame sizes (`-fstack-usage`) on the deepest path, a `source` of a script that runs `$(...)` whose command runs: shell_run 592 + 3 x (run_script 816 + ctrl_exec 80 + run_stmt_str 288, the last level's expansion 80+880+330 instead, plus run_andor 1440) + cmd_source 288 + run_app_path 352 + the wait and write chain (about 1.2 KB, estimated) is about 10.4 KiB. Four changes made it fit: the pipeline's big buffers (`scratch` 512, `cmd` 256, `out_path` 256) are malloc'd for the duration of one pipeline run, not kept in `.bss` (the first board run measured 7.4 KiB of permanent data from static workspaces and a static source buffer, which pushed other apps out of the arena and left the board with less free RAM than `main`), `source` reads the script through a 192 B stack chunk into a malloc'd 3 KiB buffer freed when the script ends (`read` refuses a heap destination outside the slot's bounds, a stack chunk is inside), and `source` does not nest (`SHELL_NEST_SOURCE_MAX` 1), the `for` word list has a frame of its own, and the redirection-name expansion temporaries are out of line. Board run 2026-12-16 measured a high-water mark of 7120 B after pipelines, `source` and Ctrl-C, but not the `source`-runs-`$(...)` path the 10.4 KiB sum is for, so the stack stops at 11264 B (above the sum) until a board run of that path allows 10240. `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` stays armed. `uart_shell`, `jtag_shell`, `telnet_shell` and `g_shell` keep their stacks (their interpreter is the same; they are not board-run).

**Ctrl-C.** While waiting, the serial shells (usb, uart, telnet) read their console between waits of 100 ms; 0x03 stops the child and the whole pipeline, prints `^C`, `$?` is 130; other bytes are kept (256 B) as type-ahead for the next line. `jtag_shell` blocks in `read` and has no Ctrl-C; `g_shell` has none either: `kill <name>` from another shell stops a hung child.

## Slots and cost

The slot list is grow-only with no fixed count (`supervisor.h`; `DUNEOS_MAX_RUNNING_APPS` 16 is a sizing hint). `sizeof(app_slot_t)` is **560 B** (`xtensa-esp32s3-elf-gdb -batch -ex "p sizeof(app_slot_t)" build/duneos.elf` on the T-Embed build; the CardPuter kernel build was not made in this cycle). A new peak concurrency costs one slot permanently; each launch costs one mailbox queue (`DUNEOS_MAILBOX_DEPTH` 8 x `duneos_msg_t`) and a stack from the arena or the kernel heap. The ELF load stays on the caller's task, as `duneos_supervisor_launch` does.

## Bin stacks (as `buildall` reports them, 2026-12-15)

Computed = `(worst + 3072) x 1.2`, floor 3072 (ADR 029); a recursive call graph keeps the 8192 B default. No `apps/system/bin/*` manifest overrides it.

| Bin | Stack (B) | Bin | Stack (B) |
| --- | --- | --- | --- |
| battery | 4032 | mkdir | 5856 |
| cat | 5712 | mv | 6176 |
| cp | 8192 (recursion: copy_tree) | ping | 5248 |
| df | 5440 | ps | 5568 |
| du | 8192 (recursion: du_tree) | reboot | 4608 |
| find | 8192 (recursion: walk) | restart | 4672 |
| free | 4016 | rm | 8192 (recursion: rm_tree) |
| gpio | 4704 | sd | 6016 |
| grep | 8192 (recursion: match_here) | sed | 8192 (recursion: match_here) |
| head | 6096 | services | 5504 |
| ifconfig | 4160 | start, stop | 4672 |
| input | 3968 | tail | 10368 |
| iw | 9056 | touch | 5360 |
| kill | 4672 | usbmode | 4656 |
| klog | 4080 | wc | 6272 |
| logs | 5328 | ls | 5952 |

These bins ran on a 20 KiB shell stack; they now run on theirs, with ADR 029's reserve of 3072 B for the hidden ABI depth. Overflow kills only the child (139).

## Consequences

- The shell and each command have their own stack; a crash in a command no longer takes the shell's frames with it.
- Launch costs a slot, a mailbox, a stack and a task per command: M5 bounds it (median at most 30 ms over the captured path).
- `klog | grep x` works in a few KiB on the CardPuter; the serial path stays for the cases above.
- The ABI grows by four exports; nothing is removed. `duneos_api_t` and `duneos_app_manifest_t` are unchanged.
- LEG-37 applies: the change moves a stack and adds tasks on the CDC path, so it is not merged before M0-M11 pass on both boards.

## Alternatives

- **Keep captured and only enlarge `/tmp` or the pool**: leaves the arena spill and the unkillable command.
- **A pipe device with its own node (`/dev/pipeN`)**: needs a `dev_node_perm()` row, a table entry and a test for a node no app opens by name; reading `/dev/shellpipe`, already exempt, needs none.
- **The shell shuttles bytes between stages**: a blocking write into a full pipe and a blocking read of the next relay deadlock one task; direct stage-to-stage buffers do not.
- **Remove captured mode now**: an ABI bump for no gain in this cycle.

## Addendum — SHELL-ARGS-01 (2026-12)

Board run 2026-12-16 (CardPuter, 18640 B free): `/tmp` refused every write, the exec-args file included. `write_exec_args()` ignored the result, the child found no file and read argc 0, so `ls` warned `exec_args missing` and `kill`, `stop`, `start` printed a usage.

- **Refusal.** The shell writes the file through a checked writer (`shell_exec_args.h`: every `write()` and the `close()` are checked, a partial file is removed). If it fails, nothing is launched: `<cmd>: cannot pass arguments (/tmp full, <N> B free) — command not run` for ENOSPC, `(<strerror>)` otherwise. The status is **126** (`SHELL_EXIT_NOEXEC`); a streaming pipeline already stops its stages on it. This covers `run_app_path`, `run_background` and `launch_upstream`.
- **Control files.** `/tmp/.exec_args` and `/tmp/.exec_args.<decimal digits>` may take their **first** 2 KiB chunk below `CONFIG_DUNEOS_TMPFS_RESERVE_KB`, provided the heap keeps `TMPFS_CONTROL_FLOOR` = **8 KiB** after the allocation. A second chunk and every data file keep the reserve rule. No ABI change.
- **argc 0.** The shell always writes argv[0], so argc 0 means the file never arrived. `kill`, `stop`, `start` and `restart` print `<cmd>: no arguments received — command not run`, exit 1 and call no supervisor function.
- **Rejected: arguments in kernel memory.** A spawn taking an argv blob (ABI 7 to 8), a second path for `run -b`, and all 33 bins rebuilt against a new `bin_args.h`. Larger, and only rebuilt bins would benefit.
- **Risk.** With 8 KiB left, a bin may still fail to load after its arguments were written: the shell then prints `cannot start (ENOMEM)`, visibly.


## Addendum — POSIX-04 (environment and exit codes)

A child spawned with `duneos_child_spawn_piped` receives a snapshot of the parent's `environ` (512 B bound, `E2BIG`). A child ended by a signal reports 128 plus its number: 130, 143, 137 (`kill`), 134 (`abort`). `kill` reaches only the caller's own children.


## Addendum - SCRIPT-04 (jobs and `/bin/sh`, 2026-12-18)

The interpreter runs in `/bin/sh` ([074](074-script-interpreter-is-a-bin.md)), one foreground child of the resident shell: the shell starts it with `duneos_child_spawn_piped`, waits for it in the same loop as any command, and Ctrl-C stops it with `duneos_child_stop` (`$?` 130). `sh` is then a parent in its own right (`DUNEOS_CHILD_MAX` 8 holds `sh` plus the 6 children of `DUNEOS_CHILD_PER_PARENT`).

A job is the same set of children a foreground pipeline spawns, kept in a small heap table instead of being waited for: `cmd &` returns after the spawn, and every later wait `sh` does (a foreground command, `wait`) polls each live job stage with `duneos_child_wait(pid, ..., 0)`, which drains the relay into the console and reaps an ended child. A job's output is therefore shown only while `sh` waits, and `sh` waits for every job before it exits. Jobs share `sh`'s `DUNEOS_CHILD_PER_PARENT` budget of 6 with a foreground pipeline: three jobs plus four stages is 7, so the limit is three jobs and a fourth foreground stage can still see `-EBUSY`. A job is stopped with `sh` when its slot is reaped. `sh` borrows the 8 KiB captured pool, so its children's allocations fall to the kernel heap while it runs. Until SHELL-RUN-01 the runner's own trailing `&` on one simple command was the detached launch of `run -b`; it is now a job of the shell that read it (addendum below).


## Addendum - the exit log of a relaying child, and what a `kill` leaves behind (2026-12-19)

Exit codes 125, 126 and 127 were the kernel's own kill codes (WDT, stack overflow, CPU exception; since 2026-12-27 they are 128 + the signal, [066](066-processes-without-fork.md)) and were logged at error level for every foreground child. `sh` also ends with 127 when the last command of a line it was handed is not found, and the operator has already read `command not found` on the terminal: a host that probes the CDC port with a line the resident shell hands to `sh` (an `AT...&...` modem probe) put a `'sh' exited (code 127)` error in the log with nothing wrong. The supervisor now passes whether it ended the task itself (`crashed`): a child ended by the kernel with those codes stays an error, a child that chose them logs a warning (`duneos_supervisor_exit_log_level`, `tests/host/test_svc_policy.c`). A mistyped command is still reported at the prompt, and no line is filtered before it reaches `sh`.

`kill <app>` is `stop_by_name`: a stopped background app leaves its slot as the record `start <name>` relaunches from, and `slot_alloc` never reuses it. Killing three different apps therefore keeps three `app_slot_t` (560 B each, plus the heap block header and the peak of concurrent commands), which is what the `services` consumer of `free` showed after `run -b` and `kill` of `infrared`, `ir_remote` and `ir_read` (+1836 B). It is bounded by the number of distinct names and does not grow when the same app is started again. `run -b` loads the image once to read its manifest name and unloads it before the real launch, so the log shows two loads of the same app at the same address with no stop between them.

## Addendum - `run` removed; a background app is a job (SHELL-RUN-01)

`run` and `run -b` no longer exist. A command line `NAME` is a foreground child as before; `NAME &` is a child the shell keeps in its job table (3 entries, about 1.3 KB while one exists) and reaps at the next prompt, reporting `[1]+  Done ...`. `start-stop-daemon -S -b` keeps the detached, supervisor-owned launch that `run -b` used to be. The `run -b` two-load remark above no longer applies to jobs.

## Addendum 2026-12-25: Ctrl-C and the terminal

Ctrl-C no longer depends on the shell polling its console between waits: on a serial shell the kernel takes the key from the line, stops the foreground pipeline and answers the shell's `duneos_child_wait_err` with `-EINTR` once ([ADR 087](087-terminal-line-discipline.md)). The shell prints `^C` once, sets `$?` to 130 and ends the list, loop or script that command was in. The bounded wait stays the 100 ms the terminal is examined at.

The kernel can only stop the programs that run when it takes the key. The shell covers the rest: told of the key, it stops the child it waits for and the other stages (one may have been started since), it looks for the key again before each program it starts, each further command of a list and each pass of a loop, and `$?` is 130 even when the last program had ended by itself. That look is a wait on pid 0 with a non-zero timeout: the terminal is examined first and no child has that pid, so it returns at once. A shell that watches its own console (USB, telnet) has no such look, its read waits up to 100 ms, and does it once a second in a loop. `sh` is a stopped program like any other and ends at its next safe point, one per command and per pass.
