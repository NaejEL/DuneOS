# SPEC — SHELL-BG-01: background `run -b`, and foreground `run` output routed to the shell

Status: APPROVED
Blocking questions: none
Files scope: apps/system/shell_core/shell_cmds.c, apps/system/shell_core/shell_bg.h, apps/system/bin/iw/iw.c, kernel/duneos_kernel/src/drivers/drv_shellpipe.c, kernel/duneos_kernel/include/duneos/shellpipe.h, kernel/duneos_loader/src/captured_stdout.c, tests/host/test_shell_bg.c, tests/host/test_shellpipe.c, tests/host/test_captured_stdout.c, tests/host/Makefile, tests/host/.gitignore, docs/user/running-apps.md, docs/dev/kernel-internals.md, docs/adr/032-captured-output-streaming.md, ROADMAP.md, CHANGELOG.md, specs/SPEC-shell-bg-01.md
Depends on: SHELL-02 (fd 1 bound once to `/dev/shellpipe`, shipped)
Priority: 1
Delivered when: board runs B1–B8 below pass over the CDC `usb_shell` on both the M5Stack CardPuter and the LilyGO T-Embed CC1101, and the result is recorded in the SHELL-BG-01 ROADMAP row. The cycle does not run these; the orchestrator does.
Verified: factory-run-20261215-203034

## Context

Two problems came out of the 2026-12-15 board campaign:

1. **`run` always blocks.** `cmd_run` (`apps/system/shell_core/shell_cmds.c:184-203`) calls `duneos_supervisor_launch()` and then `duneos_supervisor_wait_for_completion(count_before)` (`:202`). Starting a daemon such as `wifi_daemon` therefore freezes the shell for good. `iw` still advises exactly that (`apps/system/bin/iw/iw.c:53`: `try: run /bin/wifi_daemon.dap`).

2. **Root cause of the silent `run`.**
   - **How a `/bin` command gets its output.** It goes through `try_run_bin` (`shell_cmds.c:262-326`), called from `run_stage` (`:917-918`). That runs the app **captured**, in the shell's task, via `duneos_loader_run_captured_streamed(app, stream_sink, …)` (`:312`).
   - **The device that output goes through.** `stdout_bind()` binds the **global** fd 1 to `/dev/shellpipe` once (`kernel/duneos_loader/src/captured_stdout.c:8-13`, `:61-91`). `stdout_run_streamed()` sets the sink only for the duration of the captured body (`:129-131`).
   - **What `run` does instead.** `cmd_run` always **spawns** the app (`duneos_supervisor_launch`) and never registers a sink.
   - **Why the output is lost.** ESP-IDF fds are global, so the spawned task's fd 1 is the same `/dev/shellpipe`. `shellpipe_write` (`kernel/duneos_kernel/src/drivers/drv_shellpipe.c:32-37`) forwards a write only when a sink is set, and otherwise drops it while reporting success. So `run hello_world` prints nothing. `try_run_bin` already admits this for spawned apps (`shell_cmds.c:292-294`).
   - **A related flaw: output can leak into another command.** `shellpipe_write` does not check which task is writing. A spawned app that writes while some other captured run holds the sink gets its bytes into **that** run's output. `captured_stdout.c:47-49` acknowledges that "a task other than the shell can write fd 1 while the sink is set". Once background launches exist, this becomes a real leak onto the shell's line.
   - **Two more `cmd_run` defects.** It drops every argument after the app name, because it never calls `write_exec_args` (`:106`). And `$?` is always 0, because `dispatch` returns 0 for `run` (`:839`).

`shell_core` is shared by `usb_shell`, `uart_shell`, `telnet_shell` and `g_shell`, so every one of them gets this change.

## Scope

- **`run -b <app> [args]`:**
  - It uses the same lookup as `run` (`shell_run_resolve`) and launches the app spawned with restart policy "no".
  - It prints one line naming the started app, using the name `stop` accepts, and returns to the prompt without waiting.
  - It passes `[args]` the way a `/bin` command gets them (`/tmp/.exec_args`).
  - Exit status: `$?` is 0 when the app was launched and non-zero when it was not.
- **Trailing `&`:** `<cmd> [args] &` is shorthand for `run -b <cmd> [args]` (limits in Q4).
- **Foreground `run <app> [args]`:**
  - It dispatches exactly like a `/bin` command: captured and streamed to the shell when the manifest has no `heap_size`, spawned otherwise (Q1).
  - It passes the arguments.
  - It sets `$?` to the app's exit code when the app runs captured.
- **No leaking into the shell's line.** `/dev/shellpipe` forwards to the sink only the writes made by the task that holds the current captured run. Writes from any other task are dropped (Q3).
- **The parsing is pure and host-tested.** It covers how `run`'s options are split and whether a trailing `&` is present, and lives in a header that `shell_cmds.c` includes. This is the same pattern as `shell_run_path.h` and `test_shell_run_path.c`.
- **Text and docs:** the `iw` hint and the shell `help` text change. Docs are updated in `docs/user/running-apps.md` (the user's shell page), `docs/dev/kernel-internals.md`, an ADR 032 addendum, `CHANGELOG.md` and `ROADMAP.md`.
- **No ABI change.** `duneos_shellpipe_set_sink` is not exported (it is absent from `symbols.c`), so changing its contract is internal to the kernel.

## Acceptance criteria

- [ ] AC1 — `tests/host/test_shell_bg.c` exists, is listed in `TESTS` in `tests/host/Makefile` with its own rule (same shape as `test_shell_run_path`), its binary is listed in `tests/host/.gitignore`, and `make -C tests/host test_shell_bg && tests/host/test_shell_bg` exits 0. It asserts at least these cases:
  - `run -b wifi_daemon a b` is a background launch of `wifi_daemon` with args `a b`.
  - `run hello_world` is a foreground run.
  - `run -b` with no app is a usage error.
  - `ls /bin &`, `ls /bin&` and `ls /bin  & ` are background runs of `ls /bin`.
  - `a && b` and `a || b` are not background runs.
  - `echo '&'` and `echo "x &"` are not background runs: a quoted `&` stays literal.
  - `a | b &`, `a > f &` and `a & b` are refused, as Q4 specifies.
- [ ] AC2 — The owner filter on `/dev/shellpipe` is host-tested by a test named `test_shellpipe` in `tests/host/Makefile` (a new `tests/host/test_shellpipe.c`, or new cases in `tests/host/test_captured_stdout.c`), and it passes. While a sink is set for task T:
  - a write from T reaches the sink;
  - a write from any other task does not, and still returns its full length;
  - with no sink set, every write is dropped and returns its full length.
- [ ] AC3 — `make -C tests/host test` passes, including the existing `test_captured_stdout`, `test_shell_run_path`, `test_shell_fd_guard` and `test_shell_redir_policy`.
- [ ] AC4 — `python3 tools/dbt.py test` exits 0.
- [ ] AC5 — `python3 tools/dbt.py flash kernel --build-only` succeeds with no new warning in `drv_shellpipe.c`, `captured_stdout.c` or `loader.c`, and `python3 tools/dbt.py buildall` succeeds (all four shells and `iw` included).
- [ ] AC6 — In `shell_cmds.c`, the `-b` and trailing-`&` path never calls `duneos_supervisor_wait_for_completion` or loops on `duneos_supervisor_running_count`. The foreground `run` path, for an app with no `heap_size`, goes through `duneos_loader_run_captured_streamed`, the same call `try_run_bin` makes. Both are checked by reading the code and confirmed by B1/B4.
- [ ] AC7 — The string `try: run /bin/wifi_daemon.dap` no longer appears in `apps/system/bin/iw/iw.c`, and the hint names `run -b` (`grep -n "run -b" apps/system/bin/iw/iw.c` finds it). The `help` output in `cmd_help` lists `run -b <app> [args]` and the trailing `&`.
- [ ] AC8 — No ABI change:
  - `DUNEOS_ABI_VERSION` stays `6` and `DUNEOS_VERSION_STRING` stays `"0.6.0"` in `kernel/duneos_kernel/include/duneos/abi.h`;
  - `git diff main -- kernel/duneos_kernel/src/symbols.c kernel/duneos_kernel/src/api.c kernel/duneos_kernel/include/duneos/api.h` is empty.
- [ ] AC9 — Docs, all in the same change:
  - `docs/user/running-apps.md` ("Launching from the shell") documents:
    - `run -b` and the trailing `&`, and that `stop <name>` ends a background app;
    - that foreground `run` output reaches the shell like a `/bin` command's, and that an app declaring `heap_size` stays silent;
    - that a background app's output is **dropped** (per Q3) and never reaches the shell's line;
    - the argument caveat from Q7.
  - `docs/dev/kernel-internals.md` ("Captured vs spawned") and an addendum to `docs/adr/032-captured-output-streaming.md` state that `/dev/shellpipe` forwards only the writes of the task holding the captured run.
  - `CHANGELOG.md` `[Unreleased]` has a SHELL-BG-01 entry.
  - `ROADMAP.md` has a SHELL-BG-01 row that lists B1–B8 as a pending board run.
- [ ] AC10 — Board runs B1–B8 pass on both boards (see *Delivered when*).

**Board runs** (headless over the CDC `usb_shell`, on the CardPuter and on the T-Embed). Prerequisites: a `dbt system flash` image of this branch on each board, `hello_world.dap` deployed to `/sd/apps`, and `wifi_daemon` **not** started at boot (true in the `*-release`, `cardputer-full` and `t-embed-gfx` profiles).

- B1 — `run -b /bin/wifi_daemon.dap`: within 2 s, one line naming `wifi_daemon` is printed and the prompt returns. `echo $?` prints `0`.
- B2 — `ps` lists `wifi_daemon`. `free` prints its usual report; the orchestrator records the free internal RAM with the daemon running.
- B3 — `iw scan` prints a scan result, not `wifi_daemon not running`.
- B4 — `run hello_world` prints `Hello from DuneOS!` and the prompt returns. `echo $?` prints `0`.
- B5 — With `wifi_daemon` still running in the background, `ls /bin` and `free` each print only their own output.
- B6 — `stop wifi_daemon` succeeds. `ps` no longer lists it. `iw scan` prints the new hint naming `run -b`.
- B7 — `wifi_daemon &` behaves like B1 (and B6 stops it). `run -b /sd/apps/nope.dap` prints an error, the prompt returns, and `echo $?` is non-zero.
- B8 — After B1–B7, `klog` shows no `stdout:` error from the loader, and the board did not reboot (uptime is still increasing).

**Board-run results (2026-12-15, CardPuter, `cardputer-full`, image = this branch + MEM-01; recorded by the orchestrator)**

- `run hello_world` printed `Hello from DuneOS!`.
- `run -b /bin/wifi_daemon.dap` printed `[bg] wifi_daemon` and returned to the prompt at once.
- `ps` then listed `wifi_daemon` (stack 7088/10032).
- `stop launcher` and `start launcher` worked beside it.
- `klog | grep -iE 'launcher|wifi init'` printed `shell: write to redirection target failed (/tmp full?)` and no output. Not a SHELL-BG-01 regression: the pipeline path is unchanged. The pipeline stores the whole 16 KiB klog dump in a `/tmp` scratch file, and `/tmp` may only use the free heap above its 32 KiB reserve (`CONFIG_DUNEOS_TMPFS_RESERVE_KB`, sized so the next stage can still load). With the launcher and `wifi_daemon` resident the CardPuter's free heap is below reserve plus the dump, so the first chunks fail. Pinned by `test_klog_dump_needs_free_heap` (`tests/host/test_tmpfs_store.c`). Workaround: `klog` alone, or fewer resident services.

## Out of scope

- Every bspgen-generated file. `boards/*/board.yaml`, `boards/*/init.yaml` and `profiles/`.
- Any new kernel export, any change to `duneos_api_t` or `abi.h`, and any change to the supervisor's launch, wait or stop API (`supervisor.h`, `supervisor.c`).
- Routing stderr (fd 2) anywhere new (Q2). Job control (`fg`, `bg`, `jobs`, Ctrl-C to a background app). Background pipelines.
- Routing the output of foreground apps that declare `heap_size` (Q1, option B).
- Replacing the busy-poll on the spawned path of `try_run_bin` (`shell_cmds.c:305-306`).
- Any wiring of `/dev/shellpipe` beyond its existing row in `fs_perm.c` and ADR 047.

## Risks

- **Foreground `run` changes meaning.** An app with no `heap_size` started with `run` now runs captured, in the shell's task. That brings the captured contracts with it:
  - `pthread_create` returns `EPERM` (for example `run test_pthread`);
  - memory is bounded by the 8 KiB captured pool on the CardPuter;
  - `busy` is printed when another shell holds the captured run.

  `run wifi_daemon` without `-b` would now run the daemon captured, under the shell slot's name and mailbox, and still block. The docs must point daemons to `-b`.
- **Stack on the CardPuter (LEG-37).** The owner check adds work on every captured write. That path is the deepest one in a captured run on the CardPuter's stack, so it must pass on the board (B4, B5, B8). Host tests cannot catch this.
- **Concurrency of the owner check.** The sink owner must be read safely while another task writes and the run ends. Otherwise a background write can still reach a stale sink, or crash.
- **RAM.** `wifi_daemon` in the background takes a large share of the CardPuter's ~50–80 KiB of free kernel heap. A failed launch must print an error and leave the shell alive (B7).
- **Count-based waiting.** A foreground spawned (`heap_size`) app waits on the global running count, and a background app that exits meanwhile changes that count. Background launches make this existing weakness easier to hit.
- **Argument race.** `/tmp/.exec_args` is one shared file. A command typed right after `run -b app args` can overwrite it before the background app reads it (Q7).
- **Shared code.** `uart_shell`, `telnet_shell` and `g_shell` change too, but only `usb_shell` is board-run.

## Open questions

- Q1 — How does a foreground `run` route output? (A) Dispatch like a `/bin` command: captured and streamed when there is no `heap_size`, spawned and silent otherwise. This needs no ABI change. (B) Keep `run` always spawned, and add a kernel export that routes a given slot's fd-1 writes to the shell's sink while it waits. This bumps ABI to 7 and `0.7.0`, and touches `symbols.c`, `abi.h` and the docs.
  Default: (A). It is literally "exactly like a /bin command", it reuses a path that passed board runs, it needs no ABI bump, and it covers `hello_world` and similar apps. Apps with `heap_size` stay silent, as they already are from `/bin`, and the docs say so.
  Answer: (A). It is literally "exactly like a /bin command", it reuses a path that passed board runs, it needs no ABI bump, and it covers `hello_world` and similar apps. Apps with `heap_size` stay silent, as they already are from `/bin`, and the docs say so. (default applied automatically)
- Q2 — The need says "stdout/stderr". No captured run routes fd 2 today; only fd 1 is bound (`captured_stdout.c`). Should fd 2 be bound as well?
  Default: no, stdout only, the same as `/bin` commands, and documented. Rebinding the global fd 2 would also capture `osal_panic_print`'s stderr output (`osal_pthread.c:589`) into whatever sink is active.
  Answer: no, stdout only, the same as `/bin` commands, and documented. Rebinding the global fd 2 would also capture `osal_panic_print`'s stderr output (`osal_pthread.c:589`) into whatever sink is active. (default applied automatically)
- Q3 — Should background output go to klog or be dropped?
  Default: dropped. That is what `/dev/shellpipe` already does with no sink. Sending it to klog would let a chatty daemon flood the small klog ring and push out the boot and panic lines.
  Answer: dropped. That is what `/dev/shellpipe` already does with no sink. Sending it to klog would let a chatty daemon flood the small klog ring and push out the boot and panic lines. (default applied automatically)
- Q4 — How far should `&` go? (A) Only as the last token of one simple command. (B) Also allow `&` with pipes and redirections.
  Default: (A). `<cmd> [args] &` is the same as `run -b <cmd> [args]`. A `&` combined with `|`, `<` or `>`, or a single `&` in the middle of a line, is refused with an error message and `$?` = 1. `&&` is unchanged, and a quoted `&` stays literal.
  Answer: (A). `<cmd> [args] &` is the same as `run -b <cmd> [args]`. A `&` combined with `|`, `<` or `>`, or a single `&` in the middle of a line, is refused with an error message and `$?` = 1. `&&` is unchanged, and a quoted `&` stays literal. (default applied automatically)
- Q5 — What exactly does `-b` print? The need says "slot/name", but `duneos_supervisor_launch()` returns 0, not a slot index.
  Default: one line `[bg] <manifest name>`, using the name `ps` shows and `stop` accepts. No slot index, because exposing one would need an API change.
  Answer: one line `[bg] <manifest name>`, using the name `ps` shows and `stop` accepts. No slot index, because exposing one would need an API change. (default applied automatically)
- Q6 — What happens on `run -b` of an app whose name is already running (for example a second `wifi_daemon`)?
  Default: refuse with `run: <name> already running` and `$?` = 1. The check is done in the shell through `duneos_supervisor_list_slots`. Two slots with the same name make name-routed IPC (`duneos_send("wifi_daemon")`) and `stop` ambiguous.
  Answer: refuse with `run: <name> already running` and `$?` = 1. The check is done in the shell through `duneos_supervisor_list_slots`. Two slots with the same name make name-routed IPC (`duneos_send("wifi_daemon")`) and `stop` ambiguous. (default applied automatically)
- Q7 — How do arguments reach a background app, given that `/tmp/.exec_args` is shared?
  Default: write them before the launch, as for `/bin` commands. The docs state that a background app must read its arguments at startup and that a command typed immediately afterwards can overwrite them. The board runs launch daemons without arguments.
  Answer: write them before the launch, as for `/bin` commands. The docs state that a background app must read its arguments at startup and that a command typed immediately afterwards can overwrite them. The board runs launch daemons without arguments. (default applied automatically)
