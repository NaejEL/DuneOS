# SPEC — SHELL-SPAWN-01: the shell runs every command as a child in its own task and waits for it

Status: APPROVED
Blocking questions: none
Files scope: apps/system/shell_core/shell_cmds.c, apps/system/shell_core/shell_core.c, apps/system/shell_core/shell_fd_guard.c, apps/system/shell_core/shell_*.h, apps/system/jtag_shell/jtag_shell.c, apps/user/test_pthread/test_pthread.c, apps/system/usb_shell/duneos.yaml, apps/system/uart_shell/duneos.yaml, apps/system/jtag_shell/duneos.yaml, apps/system/telnet_shell/duneos.yaml, apps/user/g_shell/duneos.yaml, apps/user/g_shell/g_shell.c, apps/user/test_pthread/duneos.yaml, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/supervisor_policy.c, kernel/duneos_kernel/src/captured_pool.c, kernel/duneos_kernel/src/child_*.c, kernel/duneos_kernel/src/stdout_relay*.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/drivers/drv_shellpipe.c, kernel/duneos_kernel/include/duneos/supervisor.h, kernel/duneos_kernel/include/duneos/supervisor_policy.h, kernel/duneos_kernel/include/duneos/captured_pool.h, kernel/duneos_kernel/include/duneos/child_*.h, kernel/duneos_kernel/include/duneos/stdout_relay*.h, kernel/duneos_kernel/include/duneos/shellpipe.h, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/include/duneos/libdune.h, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_loader/src/loader.c, kernel/duneos_loader/src/captured_stdout.c, kernel/duneos_loader/include/duneos/loader.h, tests/host/test_child_wait.c, tests/host/test_stdout_relay.c, tests/host/test_shell_wait.c, tests/host/test_shellpipe.c, tests/host/test_shell_fd_guard.c, tests/host/test_tmpfs_store.c, tests/host/test_svc_policy.c, tests/host/test_captured_pool.c, tests/host/test_captured_stdout.c, tests/host/Makefile, tests/host/.gitignore, tools/dbt/tests/test_audio_capability.py, tools/dbt/tests/test_sd_admin_source.py, tools/dbt/tests/test_time_sntp.py, tools/dbt/posix_profile.yaml, docs/dev/posix-conformance.md, docs/adr/057-*.md, docs/adr/README.md, docs/adr/016-captured-app-exit.md, docs/adr/029-app-stack-auto-sizing.md, docs/adr/032-captured-output-streaming.md, docs/adr/034-shell-pipelines-redirection.md, docs/adr/037-shell-scripting.md, docs/adr/046-fs-write-at-call-time.md, docs/adr/047-fs-read-and-device-bits-at-call-time.md, docs/adr/055-sd-card-administration.md, docs/dev/kernel-internals.md, docs/dev/kernel-userspace-boundary.md, docs/dev/the-sdk.md, docs/dev/writing-an-app.md, docs/dev/sdk/app-manifest.md, docs/dev/sd-card-admin.md, docs/user/running-apps.md, CHANGELOG.md, ROADMAP.md, CLAUDE.md, specs/SPEC-shell-spawn-01.md, .knowledge/*
Depends on: SHELL-BG-01, PROC-01
Priority: 1
Delivered when: board runs M0–M11 below pass on both the M5Stack CardPuter and the LilyGO T-Embed CC1101 and their values are recorded in this spec's *Measurements* and in ROADMAP §6 (the cycle never runs hardware — LEG-37; the orchestrator runs them over the CDC `usb_shell`).

## Context

**Precondition**: SHELL-BG-01 is not merged (branch `factory/shell-bg-01`). The Builder starts only after it is merged into `main` and this branch is rebased; PROC-01 is on `main` (`ce230243`). This spec builds on SHELL-BG-01's `run_app_path()`/`run_app()` and `run -b` (`shell_cmds.c`), its `drv_shellpipe.c` owner filter (`s_owner` = task that set the sink) and its ADR 032 addendum — and replaces its foreground (captured) path with a spawned one; its Q1(B)/"count-based waiting" risk are what this cycle delivers.

Today (line numbers = `main`): `run_stage` (`apps/system/shell_core/shell_cmds.c:900-926`) → `try_run_bin` (`:262-326`) writes `/tmp/.exec_args`, `duneos_loader_load` in the shell task, then `duneos_loader_run_captured_streamed` (`:312`): the app body runs on the shell's stack behind the `CAPTURED_MIN_STACK` 4096 guard (`kernel/duneos_loader/src/loader.c:1927-1940`, `captured_body` `:1945-1954`). `heap_size > 0` apps are unloaded and re-launched spawned, then the shell busy-polls `running_count` (`:296-308`), losing their stdout and exit code. Pipelines are **serial** (ADR 034 Model A): `run_pipeline` (`:947-1016`) runs each stage to completion into `/tmp/.pipe{0,1}_N`; `$(…)` expands inside `expand_tokenize` before the stage's own command (`:527-545`, `:904`) — **a shell never needs more than one child at a time**. `source` (`cmd_source` `:1241-1268`, 3072 B stack buffer `:1255`) re-enters `run_script` (`stmts[192]`, `:1194-1236`) → `run_stage`: the interpreter recursion stays in the shell task and still costs stack; only the child frames + captured-run frames + app body leave.

Slots are a grow-only list, no fixed count (`kernel/duneos_kernel/include/duneos/supervisor.h:30-34`, `supervisor.c:427-438`; `DUNEOS_MAX_RUNNING_APPS 16` is only a sizing hint — CLAUDE.md "supervisor owns 4 `app_slot_t` entries" is wrong). Cost per new peak concurrency: one `app_slot_t` (permanent); per launch: one mailbox queue (`DUNEOS_MAILBOX_DEPTH` 8 × `duneos_msg_t`, `supervisor.c:1132`) and a stack from the arena or kernel heap (`:1135-1154`); load runs in the caller task (`:1061`). Spawned children today: `heap_size == 0` → general kernel heap, never reclaimed at exit (`app_heap.c:37-42`), whereas a captured run is bounded by the TLSF-02 pool lent to the shell's slot (`supervisor.c:1258-1294`); `slot_heap_free` already returns the pool first at reap (`:659-661`). Every exit logs `klog_e` (`:827`); stop by name returns code 0 and leaves a stopped record (`:1738-1753`); `wait_for_completion` waits on the global running count (`:1639-1645`). Ctrl-C only cancels line editing (`shell_core.c:228`): nothing interrupts a running command. `usb_shell`/`uart_shell` reads time out at 100 ms (`usb_shell.c:8`, `uart_shell.c:3`), `jtag_shell` blocks (`jtag_shell.c:11`); `g_shell` includes `shell_cmds.c` (`apps/user/g_shell/g_shell.c:86`).

dbt auto-sizes bin stacks to `(worst + 3072) × 1.2`, floor 3072 (`tools/dbt/stackusage.py:107-123`); on a recursive call graph it keeps the manifest value, else `DUNEOS_APP_DEFAULT_STACK` 8192 (`supervisor.h:39`). Shells: usb/uart/jtag/g_shell 20480, telnet 12288. On the CardPuter the 20 KiB usb_shell stack spills to the kernel heap (board run 2026-12-15, `supervisor.c:160-164` "app arena could not serve 20480 B"). The captured API is exported (`symbols.c:427-429`, `api.h:178`) and used by the QEMU payload `apps/user/qemu_captured/qemu_captured.c:166`, so it cannot simply be removed.

## Scope

1. **ADR 059** + one-paragraph addenda in ADR 016, 029, 032, 034, 037: the spawn-and-wait model, why ADR 016's rejected "always spawn" alternative is now taken (stack + MEM-01 RAM shortfall), slot analysis above with the measured `sizeof(app_slot_t)`, what becomes of the captured machinery (item 7), the per-bin stack table.
2. **Four new kernel exports** (additive; names are the contract; `duneos_child_spawn_piped` is the owner addition below):
   - `int duneos_child_spawn(const char *path, int *pid)` — starts `path` as the foreground child of the calling slot task, in its own task, stack from its manifest (dbt-computed/override/default), under its own manifest's permissions. 0 or -errno: `-EPERM` caller not a slot task, `-EBUSY` caller already has a live child, loader/launch errors otherwise.
   - `int duneos_child_wait(int pid, int *code, duneos_shell_sink_fn sink, void *ctx, uint32_t timeout_ms)` — calls `sink` **on the caller's task** with the bytes the child wrote to fd 1; returns 0 with `*code` only once the child is fully reaped (task deleted, data pool unloaded, heap/pool returned, fds closed); `-ETIMEDOUT` when `timeout_ms` elapses with the child still running; `-ECHILD` for a pid not the caller's child. Exit wake-up is event-driven, never a `running_count` poll.
   - `int duneos_child_stop(int pid)` — forced stop of the caller's own child (Ctrl-C).
   Declared in `supervisor.h` and `libdune.h`; `duneos_api_t`/`duneos_app_manifest_t` unchanged. `DUNEOS_ABI_VERSION` → 7, `DUNEOS_VERSION_STRING` → `"0.7.0"`.
3. **Child stdout**: fd 1 bound to `/dev/shellpipe` before the child runs (SHELL-02 probe/heal/refuse rules unchanged). SHELL-BG-01's owner filter is extended: writes from the child's task go into a bounded relay (≤ 512 B per child) drained by `duneos_child_wait`; the child blocks while the relay is full and its parent is alive; writes are dropped once the parent is gone; writes from any other task are dropped as today; a read of `/dev/shellpipe` by a stage is answered by the supervisor (bytes, end of stream, or `-errno`). fd 2 stays unrouted (SHELL-BG-01 Q2).
4. **Heap**: `heap_size > 0` → own pool, unchanged. `heap_size == 0` foreground child → borrows the TLSF-02/03 captured pool (reclaimed at reap); if already lent, kernel heap with one `klog_d`. Background (`run -b`) children unchanged.
5. **Supervisor** for foreground children: normal exit logged at debug level (crash/overflow/WDT exits stay `klog_e`); no stopped record left by a stop; exit code 130 after `duneos_child_stop`, 143 after a stop by name (PROC-01 `kill`/`stop`); a live child is stopped when its parent slot is reaped.
6. **Shell** (`shell_core` → all five shells): every `/bin` command, pipeline stage and foreground `run` goes through `duneos_child_spawn` + `duneos_child_wait`; image loaded once per command (no load → unload → launch); `$?` = child code; spawn failure prints `<cmd>: cannot start (<strerror>)`, `$?`=126; not found stays 127. Ctrl-C: while waiting, the serial backends (usb/uart/telnet, jtag where its read returns) watch their console for 0x03 between bounded waits → `duneos_child_stop`, print `^C`; other bytes are kept as type-ahead (Q6). Nesting guard: `source` and `$(…)` nesting are bounded (Q10) — refusal message and `$?`=1 instead of a stack overflow. `run -b`/trailing `&` unchanged.
7. **Captured mode stays in the kernel**: exports, `captured_state.c`, EXIT-01 longjmp, SHELL-02 fd reclaim and the `pthread_create` EPERM rule are unchanged and still exercised by `qemu_captured`; no in-tree shell calls it any more. Removing it is a later cycle (ABI bump).
8. **Stack**: `usb_shell` `stack_size` set to ≤ 12288, target ≤ 10240 (Q8), value justified in ADR 059. `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` stays armed (`sdkconfig.defaults:57`). Other shells per Q7. Every shell's `required_abi_version` → 7.
9. **Docs**: every claim that shell commands run captured in the shell's task is corrected in the same change (CLAUDE.md "Correct a wrong claim everywhere"); `CHANGELOG.md` (`## [0.7.0]`), ROADMAP (SHELL-SPAWN-01 row, §6 pending runs, POSIX-04/05, SCRIPT-04), ADR count 57 → 58.

## Owner additions (2026-12-15)

Decided after the first board evidence; they override *Out of scope* where they overlap.

- **Streaming pipelines.** The stages of a pipeline run together, each in its own task, joined by a bounded buffer (512 B, the stdout relay of item 3), instead of one after the other through `/tmp/.pipe*`. Reason: on the CardPuter with services resident `klog | grep x` failed ("write to redirection target failed (/tmp full?)") because the 16 KiB klog dump does not fit `/tmp` above `CONFIG_DUNEOS_TMPFS_RESERVE_KB` (`test_klog_dump_needs_free_heap`, `tests/host/test_tmpfs_store.c`). A fourth export, `duneos_child_spawn_piped(path, &pid, upstream, pipe_out)`, starts a stage: `pipe_out` sends its stdout to a new buffer, `upstream` makes its `/dev/shellpipe` read the buffer of an earlier stage (end of stream when that stage is reaped; its writes are dropped once the reader is gone). A parent may now have `DUNEOS_CHILD_PER_PARENT` (6) live children (table of 8): `-EBUSY` beyond. The exec-args file becomes per child: `duneos_child_spawn*` renames `/tmp/.exec_args` to `/tmp/.exec_args.<pid>` before the child exists, `duneos_open` serves that name to the child for `/tmp/.exec_args`, the wait unlinks it. A pipeline streams when it has 2 to 4 stages, every stage names a `/bin` command in plain text (no builtin, no `$`/quote in the command word), `<` only on the first stage and `>` only on the last; anything else keeps the serial `/tmp` path. `ABI` v7 therefore adds four exports, not three (AC2).
- **Shell stack.** `usb_shell` `stack_size` 12288 — the spec bound; the target 10240 is not reachable from the frame sums (about 10.4 KiB on the deepest path, ADR 059), M2-M4/M10 measure it and a follow-up lowers it. To get there the pipeline buffers moved from the stack to per-level data-pool workspaces, `source` keeps one static 3 KiB buffer (so does not nest, `SHELL_NEST_SOURCE_MAX` 1) and the `for` word list has a frame of its own.
- **A hung child is killable**: from another shell with `kill <name>` (PROC-01, now 143) or Ctrl-C on a serial console (item 6); `g_shell` and `jtag_shell` rely on the first.

## Acceptance criteria

- [ ] AC1 — `grep -n "duneos_loader_run_captured\|duneos_supervisor_wait_for_completion\|duneos_supervisor_running_count\|duneos_loader_get_captured_exit_code" apps/system/shell_core/*.c apps/system/shell_core/*.h` prints nothing; `grep -n "duneos_child_spawn\|duneos_child_wait\|duneos_child_stop" apps/system/shell_core/shell_cmds.c` finds all three. The string `busy, another shell is running a command` is gone from `shell_cmds.c`.
- [ ] AC2 — `kernel/duneos_kernel/src/symbols.c` gains exactly four `SYM` rows `duneos_child_spawn`, `duneos_child_spawn_piped`, `duneos_child_wait`, `duneos_child_stop`, none removed; `git diff main -- kernel/duneos_kernel/include/duneos/api.h` is empty and `kernel/duneos_kernel/src/api.c` changes only in `api_open`, which serves the per-child args file (board run 2026-12-16: libdune's `open` reaches the kernel through the API table, not the symbol table).
- [ ] AC3 — `abi.h`: `DUNEOS_ABI_VERSION 7`, `"0.7.0"`, a `v7:` history line naming the four exports; `CHANGELOG.md` has `## [Unreleased]` + `## [0.7.0]`; `tools/dbt/tests/test_release_version.py` passes; the three ABI-6-pinned tests (`test_audio_capability.py:70`, `test_sd_admin_source.py:115`, `test_time_sntp.py:30`) still assert what they assert, against 7 or "≥ 6".
- [ ] AC4 — `apps/system/{usb,uart,jtag,telnet}_shell/duneos.yaml` and `apps/user/g_shell/duneos.yaml` declare `required_abi_version: 7`; `usb_shell` `stack_size` ≤ 12288; no comment in them says the shell hosts captured bins (`grep -niE "IN ITS OWN TASK|hosts captured bins|captured bin apps|captured-bin stack guard" apps/system/*/duneos.yaml apps/user/g_shell/duneos.yaml` prints nothing).
- [ ] AC5 — `tests/host/test_child_wait.c` compiles the shipped pure child-record source and asserts: spawn registers; more than `DUNEOS_CHILD_PER_PARENT` live children → `-EBUSY`, a full table → `-EMFILE`; foreign/unknown pid → `-ECHILD`; code delivered once and only after reap; `child_stop` → 130, stop by name → 143; a stopped foreground child leaves no stopped record; a reaped parent marks its child for stop; a stale generation is ignored.
- [ ] AC6 — `tests/host/test_stdout_relay.c`: bytes out in order across wrap-around; capacity ≤ 512 B; write into a full relay with a live reader reports "would block" and loses nothing; with no reader the write is dropped and reports its full length; `pull` returns bytes, then end of stream once the writer is done and the buffer empty, `-EAGAIN` while it still runs.
- [ ] AC7 — `tests/host/test_shellpipe.c` (SHELL-BG-01's) gains cases: writes from the designated child task reach the relay; writes from another task reach the child router (or are dropped and report their full length when none is set); a read goes to the child reader; the inline-sink mode used by the captured API behaves as before.
- [ ] AC8 — `tests/host/test_shell_wait.c` drives the pure shell helpers: 0x03 inside a chunk is detected and the other bytes are kept as type-ahead in order, up to the bound; `source`/`$(…)` nesting beyond the Q10 bounds is refused; spawn error → 126, missing command → 127; a stage is streamable only with a plain command word and the redirections `shell_stream_redirs_ok` allows.
- [ ] AC9 — `tests/host/test_svc_policy.c` asserts the exit-log-level decision (a pure function in `supervisor_policy.c`): a normal exit of a foreground child is not error-level; codes 125/126/127 are.
- [ ] AC10 — Every new test is in `tests/host/Makefile` `TESTS` with its own rule and its binary in `tests/host/.gitignore`; `make -C tests/host test` passes, including the unchanged `test_captured_state`, `test_captured_pool`, `test_captured_stdout`, `test_shell_bg`, `test_shell_run_path`, `test_shell_fd_guard`, `test_shell_redir_policy`, `test_kill_cli`.
- [ ] AC11 — `python3 tools/dbt.py test` exits 0, run after `git add`/commit ("commit before you measure"); no new test reads a gitignored path (LEG-38).
- [ ] AC12 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `m5stack-cardputer` and `lilygo-t-embed-cc1101`; `python3 tools/dbt.py buildall` passes (all five shells and every `apps/system/bin/*`).
- [ ] AC13 — ADR 059 records `sizeof(app_slot_t)` (`xtensa-esp32s3-elf-gdb -batch -ex "p sizeof(app_slot_t)" build/duneos.elf` on the CardPuter build), the per-launch mailbox cost, and a table of every `apps/system/bin/*` stack as `buildall` reports it (computed/override/8192 default, with the reason when recursive).
- [ ] AC14 — Docs corrected in the same change: CLAUDE.md (Phase 20 PARTIAL paragraph, KTD "Multi-app", Hard-Won Lessons on the captured pool / `duneos_exit` / `static char buf[]`, ADR count 57 → 58 in two places); `libdune.h` "Captured app contract" block scoped to callers of `duneos_loader_run_captured*`; `docs/dev/kernel-internals.md` "Captured vs spawned"; `kernel-userspace-boundary.md:114-122`, `the-sdk.md:197-212`, `writing-an-app.md:60,138`, `sdk/app-manifest.md:74-88`, `sd-card-admin.md:185`; `docs/user/running-apps.md` (foreground `run`, Ctrl-C); one-line notes in ADR 046:76, 047:108, 055:76; `posix_profile.yaml:368,370` + regenerated `docs/dev/posix-conformance.md`; `docs/adr/README.md` lists 057; ROADMAP (SHELL-SPAWN-01 row, M0–M11 in §6, line 262 58 ADRs, lines 1369-1370 "foreground child"); `CHANGELOG.md` entry. `grep -rniE "dispatches to CAPTURED|owns 4 \`app_slot_t\`|in the shell's own task|runs captured on the shell's heap" CLAUDE.md docs/dev docs/user apps/user/test_pthread/duneos.yaml kernel/duneos_kernel/include/duneos/libdune.h` prints nothing.
- [ ] AC15 — Board runs M0–M11 pass on both boards (*Delivered when*).

### Board runs (headless over the CDC `usb_shell`)

Profiles: `cardputer-full` on the CardPuter, `t-embed-default` on the T-Embed — same profile before and after. SD: `test_block`, `test_crash`, `test_pthread`, `hello_world` built and deployed to `/sd/apps`. `$S` = `/etc/selftest.sh` on the CardPuter; on the T-Embed copy `boards/m5stack-cardputer/etc/selftest.sh` to `/sd/selftest.sh` over MTP and `$S` = `/sd/selftest.sh`. `ps` prints `used/reserved` for `usb_shell`; `free` prints `INTERNAL free`/`largest`. Never pipe `klog` (SHELL-BG-01 `/tmp` finding): read its whole output and grep on the host. Latency is measured on the host, from sending a line to the next `$ ` prompt:

```python
import serial,time,statistics as st; p=serial.Serial(PORT,115200,timeout=5); d=[]
for _ in range(20):
    p.reset_input_buffer(); t=time.monotonic(); p.write(b"ls /bin\r"); b=b""
    while not b.endswith(b"$ "): b+=p.read(1)
    d.append(time.monotonic()-t)
print(st.median(d))
```

| Run | Commands (typed at `usb_shell`) | Pass |
|---|---|---|
| M0 | M1, M2, M3, M4, M5, M9 on the `main` image (SHELL-BG-01 + PROC-01, before this branch) | baseline recorded |
| M1 | Fresh boot, 10 s idle: `ps`, `free`, `klog` | CardPuter: no `could not serve <usb_shell stack_size> B`; INTERNAL free ≥ M0 + 8192 (CardPuter), ≥ M0 (T-Embed); largest ≥ M0 (CardPuter) |
| M2 | `ls /bin \| grep d`, then `ps` | same lines as M0; usb_shell used ≤ 85 % of reserved |
| M3 | `cat $S \| grep echo \| wc -l`, then `ps` | same number as M0; ≤ 85 % |
| M4 | `source $S`, then `ps` | ends `=== done ===`, no `MISSING` M0 did not have; ≤ 85 % |
| M5 | latency script | median ≤ M0 median + 30 ms |
| M6 | `run test_block`; 2 s; send `\x03`; `echo $?`; `ps` | `^C` then prompt within 1 s; `130`; `test_block` not listed |
| M7 | `kill nosuchapp; echo $?`; `run test_crash; echo $?`; `run test_pthread`; `run hello_world` | `1`; `1` (the app's own `duneos_exit(1)`; 127 was the old captured model, where a crash killed the shell) and prompt back; `SPAWNED mode — thread ran=1`; `Hello from DuneOS!` |
| M8 | `echo "source /tmp/r.sh" > /tmp/r.sh`; `source /tmp/r.sh`; `echo $?` | refusal line, prompt back, `1`, no reboot |
| M9 | `free`; `ls /bin` ×20; `free`; `klog` | INTERNAL free within 1024 B of the first; no `'ls' exited` line |
| M10 | `klog` (full read) | none of `overflow`, `watchpoint`, `Guru`, `code 126`, `stdout:`; CDC session never dropped, banner not re-printed |
| M11 | CardPuter only, recorded not pass/fail: `run -b /bin/wifi_daemon.dap`; 10 s; `stop launcher`; `start launcher`; `ps`; `free` | record whether `launcher` relaunches with `wifi_daemon` up (MEM-01 S3), free and largest |

### Headless commands for the orchestrator (both boards, over the CDC `usb_shell`)

Flash first (`python3 tools/dbt.py system flash`, profile `cardputer-full` on the CardPuter, `t-embed-default` on the T-Embed), then drive the console with one helper, `run(line)`, that writes `line + "\r"` to the port and reads until the next `$ ` prompt (the latency script above is its core). Each line below is one `run(...)`; read `ps` after the one it follows (`ps` prints `used/reserved` for `usb_shell`).

```text
# stack high-water of usb_shell (M2-M4): ps after each
ls /bin | grep d
ps
cat $S | grep echo | wc -l
ps
ls /bin | grep d | grep a | wc -l          # a 4-stage streaming pipeline
ps
source $S
ps
# the streaming proof on the CardPuter with services resident (SHELL-BG-01 failure)
klog | grep wifi                            # prints lines, no "/tmp full?"
echo $?                                     # 0
# idle state (M1, M9)
free
ps
# kill and Ctrl-C (M6, M7)
run test_block        ->  after 2 s send b"\x03"  ->  ^C and the prompt
echo $?                                     # 130
kill nosuchapp ; echo $?                    # 1
run test_crash ; echo $?                    # 1 (test_crash exits 1), prompt back
run test_pthread                            # SPAWNED mode - thread ran=1
run hello_world                             # Hello from DuneOS!
# nesting (M8)
echo "source /tmp/r.sh" > /tmp/r.sh
source /tmp/r.sh ; echo $?                  # "source: nested too deep", 1
# the launch latency script above (M5), 20 runs of `ls /bin`
```

WiFi path, CardPuter on `cardputer-full` only (M11 and the arena result):

```text
free                                        # before
klog                                        # no "app arena could not serve 20480 B"
run -b /bin/wifi_daemon.dap                 # [bg] wifi_daemon
iw scan                                     # answers (the daemon came up)
free                                        # INTERNAL free / largest with WiFi up
stop launcher
start launcher
ps                                          # launcher listed beside wifi_daemon?
free
```

Record in *Measurements*: for each board the `used/reserved` of `usb_shell` after each line above (the real stack high-water, which decides whether 12288 can drop toward 10240), the `free` pairs before and after, the median latency against M0, and the `iw scan` / `launcher` outcome on the CardPuter.

## Measurements

### Board run 2026-12-16 (orchestrator; image = this branch + PR #179; `cardputer-full`, `t-embed-gfx`)

Passed: Ctrl-C (rc 130, both boards), `run hello_world`, no overflow/watchpoint/canary line.

Regressions found, causes and fixes (commits after d366b848):

1. Arguments did not reach any `/bin` command (`ls /bin | grep d` printed grep's usage, `kill nosuchapp` printed its usage). Cause: `duneos_child_spawn*` renames `/tmp/.exec_args` to `/tmp/.exec_args.<pid>` and only the symbol-table `duneos_open` served that name; libdune's `open` goes through `api->fs.open` (`api_open`), so `duneos_bin_args` opened the file that no longer existed. Fix: one pure helper `duneos_child_args_open_path` (`child_table.c`) used by both opens; host test `test_args_file_is_per_child` (`test_child_wait.c`) and `test_shell_spawn_regressions.py` (both opens route through it).
2. `echo "source /tmp/r.sh" > /tmp/r.sh` created nothing. Cause: moving the pipeline buffers into a workspace turned `char out_path[CWD_MAX]` into `char *out_path`, and `resolve_path(..., sizeof(out_path))` then bounded the redirection target to 4 bytes (`/tm`). Fix: the pointer alias is gone, the size is `sizeof(ws->out_path)`; `test_shell_spawn_regressions.py` fails any `sizeof` of a `char *` in `shell_cmds.c`. The nesting refusal of M8 (`source: nested too deep`, `$?` 1) is verified by the board once the file exists.
3. `run test_crash; echo $?` printed 1. Correct: `test_crash` ends with `duneos_exit(1)` and `$?` is the child's code; 127 was the old captured model, where the crash killed the shell (ROADMAP EXIT-01). M7 now expects 1.

RAM, CardPuter, first run: `usb_shell` DATA 9476 (main) to 16880 (+7404: static pipeline workspaces and source buffer), stack 6352-7120 used of 12288, INTERNAL free 52772 against about 56000 on `main`, arena free 6704 (largest 3840) with other apps spilling to the kernel heap. Cause: the 7.4 KiB of buffers were resident `.bss`, which Q8 forbade. Fix: the pipeline workspace is malloc'd while a pipeline runs and the source buffer while a script runs (read through a 192 B stack chunk); stack 11264 B. Expected resident `usb_shell`: DATA about 9.5 KiB (as `main`) + stack 11264 B = about 20.7 KiB against `main`'s 9476 + 20480 = 29956 B, about 9.2 KiB less, and the stack fits the arena. To re-measure: M1, M2-M4 (`ps`), M9. Open: lowering the stack to 10240 needs a board run of a `source` that runs `$(...)`.

Board run 2 (same image + this fix) findings: `ls /bin | wc -l` printed 1 with a `/dev/shellpipe` label, `| grep ba` printed the whole listing, 3- and 4-stage pipelines printed 0. Causes: (a) `ls` printed all entries on one line, so one line was counted and matched; (b) `launch_upstream` appended the input file to the first stage only, so a middle stage read fd 0; (c) the appended `/dev/shellpipe` or scratch path reached the bin as a file operand and was echoed as a label. Fixes: `ls` one entry per line; `shell_stream_stage_input` gives every later stage `/dev/shellpipe`; `duneos_bin_args()` moves a pipe/scratch/`<` input (`DUNEOS_STDIN_MARK` + path) onto fd 0. Host: `tests/host/test_bin_pipeline.c` runs the real ls/grep/wc sources through 1-4 stage pipes and a `<` file.

Board run 3 checklist (both boards, over the CDC shell, `/bin` has about 35 commands):
- B1 `ls /bin` prints one name per line (`ls /bin | wc -l` equals the line count, no file name in the output).
- B2 `ls /bin | wc -l` prints one number (about 35) and nothing else.
- B3 `ls /bin | grep ba` prints only names containing `ba` (`battery.dap`, `battery_pub.dap`).
- B4 `ls /bin | grep ba | wc -l` prints that count (2 or more, not 0).
- B5 `ls /bin | grep a | grep b | wc -l` prints a non-zero count.
- B6 `klog | grep usb_shell` still prints matching lines.
- B7 `echo hi > /tmp/f; wc -l < /tmp/f` prints `1` with no file name; `wc -l /tmp/f` still prints `1 /tmp/f`.
- B8 `ls /bin | head -3` prints three names; `cat /tmp/f | wc -c` prints a number only.
- B9 `ps` shows `usb_shell` stack and `free` as in the first run (no regression).

Board run 4 (image 3b864637 + #179), PASSED except M11. CardPuter `cardputer-full`: `ls /bin | wc -l` 43; `ls /bin | head -n 2` battery.dap, battery_pub.dap; `ls /bin | grep ba` 2 lines, `| wc -l` 2; `ls /bin | grep a | grep b | wc -l` 6; `klog | grep usb_shell` matches; `wc -l < /tmp/w` 2 without label; `cat /tmp/w | wc -l` 2; `kill nosuchapp` rc 1 with its message; hello_world; `test_crash` rc 1; Ctrl-C rc 130; nested `source` refused rc 1; the shell prints normally after pipelines. Leak check: free 56972 to 56392 after the first five four-stage pipelines, flat at 56392 after ten more. `usb_shell` DATA 9756, stack 7120-7152 of 11264 on both boards; idle with the launcher INTERNAL free 59620 (`main` about 55900); the arena is still full (other apps spill to the kernel heap: 4976, 5568, 8192 B). T-Embed `t-embed-default`: kill, hello_world, Ctrl-C OK, INTERNAL free 109731 (the profile has no grep/wc/head). **M11 not met** on `cardputer-full`: `wifi_daemon` loads but "wifi init deferred: internal RAM tight (37000 free, 22528 largest)"; the `known_shortfalls` entries in `ram_budget.yaml` stay.

(Filled from the board runs. Host-side before the runs: `sizeof(app_slot_t)` 560 B; deepest static frame sum of the `usb_shell` interpreter about 10.4 KiB against a 12288 B stack, ADR 059.)

## Out of scope

Removing the captured API/exports; any change to `qemu_captured` or `captured_state.c`; concurrent streaming pipelines (SCRIPT-04); `posix_spawn`/`waitpid` names (POSIX-05); signals (POSIX-04); fd 2 routing; job control; every bspgen-generated file, `boards/*/board.yaml`, `init.yaml`, `profiles/`; `sdkconfig.defaults` (incl. `CONFIG_DUNEOS_CAPTURED_POOL_KB` and the app arena size — the owner refuses to shrink the 64 KiB pool); `run -b`/`&` behaviour beyond shared helpers; moving the child's ELF load off the caller task (Q9); a pid shown in `ps`; any `duneos_slot_info_t`/`duneos_proc_mem_t` change.

## Risks

- LEG-37: exactly this class of change (shallower shell stack, new frames on the CDC/loader path). The interpreter's own depth during `source` is ~7–9 KB before the load chain (frames listed in Context); only M2–M4/M10 prove the value. Merging before them breaks the CLAUDE.md rule (Q13).
- Bins (`find`, `rm -rf`, `du`, `grep`/`sed` regex, `sd`, `ping`, `iw`) moving from 20 KiB to dbt-sized or 8192 B stacks: RESERVE 3072 covers only ~1–2 KiB of hidden ABI depth (ADR 029). Overflow kills only the child (126), but `sd format` mid-write could leave a damaged card; M4/M10 cover most, `sd format` is not board-run.
- Latency: slot reuse + mailbox + stack + task creation + supervisor reap per command; a naive poll-based wait would miss M5.
- Exec pool is LIFO-reclaimed only: interleaved children of two shells can strand exec blocks until both exit (already true with background apps).
- Pool contention: a second concurrent child uses the kernel heap; its leaks there are not reclaimed.
- ABI 7: a rebase onto another ABI-bumping cycle takes the next number; the three pinned tests follow.
- uart/jtag/telnet/g_shell change but are not board-run; `jtag_shell`'s blocking read can delay Ctrl-C.

## Open questions

- Q1 — New ADR or addenda only?
  Default: new ADR 059 + one-paragraph addenda in 016, 029, 032, 034, 037 — it reverses ADR 016's rejected alternative, which deserves its own record.
  Answer: new ADR 059 + one-paragraph addenda in 016, 029, 032, 034, 037 — it reverses ADR 016's rejected alternative, which deserves its own record. (default applied automatically)
- Q2 — Heap of a `heap_size == 0` child: (A) borrow the TLSF pool, (B) fixed-size arena pool per child, (C) kernel heap?
  Default: (A), with (C) when the pool is already lent — keeps today's bounds and reclaim at no extra RAM.
  Answer: (A), with (C) when the pool is already lent — keeps today's bounds and reclaim at no extra RAM. (default applied automatically)
- Q3 — Child stdout relayed and drained on the shell task, or sink called on the child task?
  Default: relayed — a bin's ADR 029 stack cannot see the CDC chain or g_shell's gfx chain.
  Answer: relayed — a bin's ADR 029 stack cannot see the CDC chain or g_shell's gfx chain. (default applied automatically)
- Q4 — Exit codes for a stopped child and a failed spawn?
  Default: 130 Ctrl-C, 143 `kill`/`stop`, 126 spawn failure (POSIX conventions).
  Answer: 130 Ctrl-C, 143 `kill`/`stop`, 126 spawn failure (POSIX conventions). (default applied automatically)
- Q5 — A child whose shell is reaped?
  Default: stopped — an orphan would block on a relay nobody drains.
  Answer: stopped — an orphan would block on a relay nobody drains. (default applied automatically)
- Q6 — Ctrl-C and type-ahead?
  Default: serial backends check for 0x03 between waits of ≤ 100 ms; other bytes kept (up to `LINE_MAX_LEN`) for the next `read_line`; g_shell gets no Ctrl-C (`kill` from another shell still works).
  Answer: serial backends check for 0x03 between waits of ≤ 100 ms; other bytes kept (up to `LINE_MAX_LEN`) for the next `read_line`; g_shell gets no Ctrl-C (`kill` from another shell still works). (default applied automatically)
- Q7 — Which shells shrink their stack?
  Default: only `usb_shell` (the measured one); the other four keep their value with corrected comments, follow-up row in ROADMAP.
  Answer: only `usb_shell` (the measured one); the other four keep their value with corrected comments, follow-up row in ROADMAP. (default applied automatically)
- Q8 — If the interpreter alone exceeds 10 KiB?
  Default: accept up to 12288 and record it; do not move stack buffers into resident `.bss` (no RAM saving).
  Answer: accept up to 12288 and record it; do not move stack buffers into resident `.bss` (no RAM saving). (default applied automatically)
- Q9 — Move the child's ELF load to the supervisor task?
  Default: no — stays in the caller task as `duneos_supervisor_launch` does today; follow-up if Q8's bound is missed.
  Answer: no — stays in the caller task as `duneos_supervisor_launch` does today; follow-up if Q8's bound is missed. (default applied automatically)
- Q10 — Nesting bounds?
  Default: `source` ≤ 2 levels deep, `$(…)` ≤ 2.
  Answer: `source` ≤ 2 levels deep, `$(…)` ≤ 2. (default applied automatically)
- Q11 — Remove captured mode now?
  Default: no — stays exported and QEMU-tested, unused by the shells.
  Answer: no — stays exported and QEMU-tested, unused by the shells. (default applied automatically)
- Q12 — Latency threshold?
  Default: median ≤ baseline + 30 ms.
  Answer: median ≤ baseline + 30 ms. (default applied automatically)
- Q13 — Merge before the board run?
  Default: no — hold the merge until M0–M11 pass (LEG-37; hardware-gated precedent of Phase 27 N3/N4).
  Answer: no — hold the merge until M0–M11 pass (LEG-37; hardware-gated precedent of Phase 27 N3/N4). (default applied automatically)
- Q14 — Two shells running same-named children, `kill` picking one?
  Default: allowed; `kill` stops the first match; documented.
  Answer: allowed; `kill` stops the first match; documented. (default applied automatically)
- Q15 — A child's pthreads relayed?
  Default: no — only the child's main task (SHELL-BG-01 per-task filter); documented.
  Answer: no — only the child's main task (SHELL-BG-01 per-task filter); documented. (default applied automatically)
