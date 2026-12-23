# SPEC — WDT-LS-01: a shell loop of spawned bins must not starve IDLE0

Status: APPROVED (orchestrator 2026-12-23, every default kept; Q5 default: branch from origin/main, reproduce on main and on the MAIN-FIX-02 build)
Blocking questions: none
Depends on: MAIN-FIX-02 (`origin/factory/main-fix-02`, not merged at 4545f527; the bench build was that branch merged with origin/main, ABI 17). See Q5.
Files scope: kernel/duneos_kernel/src/**, kernel/duneos_kernel/include/duneos/**, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_loader/src/**, apps/system/shell_core/**, apps/system/bin/ls/**, apps/system/bin/cat/**, tests/board/wdt-ls-01*.yaml, tests/host/**, tools/dbt/tests/test_wdt_ls_01.py, .github/workflows/ci.yml, docs/adr/060-stop-is-a-request.md, docs/dev/**, ROADMAP.md, project/roadmap/board-runs-pending.md, project/legacy-audit.md, docs/adr/050-osal-boundary.md, .knowledge/**, specs/SPEC-wdt-ls-01.md
Delivered when: the verifier approves; `tests/board/wdt-ls-01.yaml` passes on the T-Embed (USB 3-4) and `tests/board/wdt-ls-01-cardputer.yaml` on the CardPuter (USB 3-2) on the fixed build; and the orchestrator has done the LEG-37 boots (`tests/board/smoke.yaml` × 3 cold boots per board, no `previous reset:`, boot-stack margin ≥ 844 B). All results go into the delivery record of this spec.
Verified: factory-run-20261223-052947

## Context

**Bench finding, 2026-12-23**
- Board and build: LilyGO T-Embed, ESP32-S3 with PSRAM, profile `t-embed-default`, `usb_shell`; build = `factory/main-fix-02` merged with origin/main, ABI 17 (`abi.h:127`).
- Command: `for n in 01 … 30; do echo "L$n <80 B>"; ls /bin > /dev/null; done`.
- Result: the board reset on the task watchdog after about 7 s. The next boot printed `previous reset: task watchdog — starved: IDLE0; CPU 0: 'ls' prio 2`.
- Three iterations pass.
- The same finding is recorded, uninvestigated, in `specs/SPEC-main-fix-02.md:208` and `:216` on `origin/factory/main-fix-02`.

**Facts from origin/main**
- **Watchdog settings.** `sdkconfig.defaults:25-31` sets a 5 s timeout (`CONFIG_ESP_TASK_WDT_TIMEOUT_S=5`), watches IDLE0 and IDLE1, and panics on timeout (BRICK-01: the panic is the recovery path). The interrupt watchdog is on at `:36`.
- **Everything runs on core 0, above IDLE.**
  - Apps run at priority 2 (`supervisor.h:43` `DUNEOS_APP_TASK_PRIORITY 2`), pinned to core 0 (`supervisor.c:1862-1864`).
  - The supervisor runs at priority 3, core 0 (`supervisor.c:1553-1555`; the comment at `:1545` says all DuneOS tasks run on core 0).
  - IDLE0 is priority 0, so it runs only when every core-0 task is blocked.
- **The spawn runs in the shell's task.** `child_spawn_common` (`supervisor.c:2961`) loads the image through `launch_policy_keeping` (`:3041`).
- **The wait blocks.** The shell then calls `duneos_child_wait` in bounded waits of 100 ms (`shell_cmds.c:80` `CHILD_POLL_MS`, loop at `shell_cmds.c:515-547`). That call blocks on `x->wake` (`supervisor.c:3107`). The child is ready meanwhile, so IDLE0 still does not run.
- **The exit path does not block either.** The exiting app queues a message and suspends itself (`supervisor.c:1-16`, `:2624`). The supervisor reaps it at priority 3 (`:1144` onwards).
- **What `ls` does.** `ls /bin` calls `opendir`, then a `readdir` loop with one `stat()` per entry, even without `-l` (`apps/system/bin/ls/ls.c:54`, `:66`, `:74`).
- **Flash reads are synchronous.** LittleFS reads go `vfs_lfs.c:75-79` `dev_read` → `hal_flash.c:31` `esp_partition_read`. No flash read yields.
- **`/dev/null` returns at once.** `drv_null.c` `null_write` returns `len`.
- **CDC transmit.** On origin/main `cdc_write` never blocks (`drv_usb_cdc.c:177-188`). On MAIN-FIX-02 it waits with `vTaskDelay(1)` only while the 512 B FIFO is full (`cdc_tx.c`, `tx_yield`).
- **The available yields cannot feed IDLE0.** `osal_task_yield` is `taskYIELD()` (`osal.h:246`). `duneos_task_yield` (`task.c:39-42`) and the exported `sched_yield` (`symbols.c:993`) behave the same way. None of them lets a lower-priority task run.
- **The shell sleeps only at its prompt.** `read_line` calls `usleep(1000)` (`shell_core.c:239-251`). A `for` loop body runs on without any sleep (`shell_cmds.c:2750`). A `for` takes at most 32 words (`shell_cmds.c:2573` `FOR_WORDS_MAX`).
- **The pattern is already known.** ADR 060 (`docs/adr/060-stop-is-a-request.md:12`) names it: "a priority-2 loop with no wait on core 0 starves IDLE0". The reset record comes from `osal_freertos.c:656` `esp_task_wdt_isr_user_handler`.
- **Board-script limits.** `dbt shell script` accepts one line of at most `LINE_LIMIT` 255 B minus the sentinel (`tools/dbt/shell.py:30`, `:46`, `check_command` at `:90`). Step kinds are listed at `shell.py:429-437`: `run` takes `interrupt_after` and `expect_not`; `repeat` exists.

**Candidate mechanisms (for the diagnosis step)**
- **H1, most likely.** No task on core 0 blocks for one tick across many iterations. The loop is expand → spawn and load (shell task) → `ls` running readdir/stat over LittleFS (`ls` task) → exit → reap (supervisor) → wake (shell). Each step is CPU-bound or blocks only while another core-0 task is ready. About 20 or more iterations of about 250 ms make 5 s without IDLE0. Three iterations do not.
- **H2.** The cost of each iteration grows with the iteration count, because something builds up per spawn: `/tmp` exec-args files, child records, heap fragmentation slowing the load or forcing a fallback, LittleFS cache behaviour.
- **H3.** One `ls` stops making progress in some state, for example `readdir` never returning NULL. This is unlikely since 3 iterations pass, but it is not ruled out.
- **H4, H5, H6: ruled out by reading, to confirm by measurement.**
  - H4: the `/dev/null` write path spins.
  - H5: the stdout relay or redirect spins. Its waits are blocking `osal_sem_take(…, 100)` at `supervisor.c:2771`, `:2863`, `:3216`.
  - H6: the shell's wait spins.
- **Corollary of H1.** One child that runs file or device I/O for more than 5 s without blocking is predicted to starve IDLE0 the same way, for example `cat /dev/zero > /dev/null`.

## Scope

**1. Reproduction and diagnosis, before any fix.**
- Add `tests/board/wdt-ls-01.yaml`. It runs the 30-iteration loop, the 200-iteration variant and the long single command (AC1). On the unfixed build it must go red on the T-Embed.
- Measure how long each iteration takes on the T-Embed, before the fix. Use host-side arrival times of the `L$n` lines, or kernel-side timestamps.
- Write which of H1–H6 holds, with the evidence, in a "Diagnosis" section of this spec.
- Where the mechanism can run on a host, add a host test that shows it (AC3).

**2. The fix.**
- While the system has work to do on core 0, IDLE0 runs at least once well within the 5 s watchdog period. This must hold for a chain of spawned commands and for a single long command that makes kernel I/O calls.
- The watchdog stays exactly as strict as today.

**3. Docs.**
- An addendum to ADR 060 saying where IDLE0 is now guaranteed to run, and what is still a fault (a spin with no system call).
- A product-level note in `docs/dev/` if an app-visible behaviour changes.
- `ROADMAP.md` and `project/roadmap/board-runs-pending.md` rows.

**Cycle rules for the Builder**
- Never run `git reset`, `git restore`, `git checkout -- <path>`, `git stash`, `git worktree add` or `git worktree remove`, or `git commit --amend`.
- Never commit or restore `dependencies.lock`.
- Every cycle is `--no-ship`.
- Commit before running tests that read the git index.
- `docs/` is product documentation: no ticket IDs, phases or board runs there.
- No builds or worktrees under `/tmp`.

## Acceptance criteria

- [ ] AC1 — `tests/board/wdt-ls-01.yaml` exists and parses with `dbt shell script`'s parser. A pytest `tools/dbt/tests/test_wdt_ls_01.py` loads it through the `tools/dbt/shell.py` parser (entered via `dbt.cli`/module import, never by running `tools/dbt.py`) and asserts every `run` command passes `check_command`. The script contains, in this order:
  - (a) the 30-iteration loop `for n in 01 … 30; do echo "L$n <payload>"; ls /bin > /dev/null; done`, status 0, expecting the `L01` and `L30` lines. The payload is 80 B if the line fits the limit, otherwise the longest that fits; the delivery record states which.
  - (b) a 200-iteration variant of `ls /bin > /dev/null` (nested `for`, within `FOR_WORDS_MAX` and the line limit), status 0.
  - (c) a single long command, `cat /dev/zero > /dev/null` with `interrupt_after` ≥ 8 s, status 130, or another single child that makes kernel I/O calls without blocking for at least 8 s, named in the script.
  - (d) a `run` of `klog` with `expect_not: ['previous reset']`.
- [ ] AC2 — The delivery record shows that, on the unfixed build, `dbt shell script tests/board/wdt-ls-01.yaml --usb 3-4` fails on the T-Embed at step (a), (b) or (c), and that the next boot's klog has a `previous reset: task watchdog` line. It also gives the measured duration of each iteration, and states whether the unfixed CardPuter (3-2) reproduces.
- [ ] AC3 — The diagnosis is in this spec: which of H1–H6 holds, with the numbers from AC2. A host test under `tests/host/` (built by `make -C tests/host test`) compiles the shipped kernel unit that decides when the system must give IDLE0 the CPU. Using a fake clock it shows:
  - no work sequence without a block runs past the chosen bound without that unit asking for a block of at least one tick;
  - a sequence that already blocks within the bound is never asked to block again.
- [ ] AC4 — On the fixed build, `dbt shell script tests/board/wdt-ls-01.yaml --usb 3-4` (T-Embed) and `dbt shell script tests/board/wdt-ls-01-cardputer.yaml --usb 3-2` (CardPuter) pass end to end. Steps (a), (b) and (c) return their expected status, and the final `klog` has no `previous reset:` line. Both logs are attached to the delivery record.
- [ ] AC5 — The watchdog is not weakened.
  - `git diff origin/main -- sdkconfig.defaults` shows lines 25-36 (task and interrupt watchdog) unchanged, and no `boards/*/board.yaml` or profile changes a watchdog setting.
  - The change adds no call to `esp_task_wdt_reset`, `esp_task_wdt_delete`, `esp_task_wdt_reconfigure` or `esp_task_wdt_add` under `kernel/`, `arch/` or `platform/` (checked by `git grep` on the delivered tree).
  - No task priority, core pinning or `DUNEOS_APP_TASK_PRIORITY` changes.
- [ ] AC6 — Anything that hands the CPU to IDLE0 blocks the calling task for at least one tick. `taskYIELD`, `osal_task_yield` or `sched_yield` alone does not count. Checked by review of the diff, and by the AC3 host test asserting a block of at least one tick.
- [ ] AC7 — The software WDT and BRICK-01 behave as before. ADR 060's addendum states that an app that spins with no system call is still killed by its `wdt_timeout_ms` (`test_hardening` state 4, code 125) or else resets the board on the task watchdog. No code path the change touches feeds IDLE0's watchdog on its behalf.
- [ ] AC8 — Build and gates are clean.
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `m5stack-cardputer` and `lilygo-t-embed-cc1101`.
  - `python3 tools/dbt.py buildall` passes.
  - `python3 tools/dbt.py test` passes, with the CI pytest floor in `.github/workflows/ci.yml` raised by the number of new cases.
- [ ] AC9 — ABI: `DUNEOS_ABI_VERSION` (`abi.h:127`) is unchanged, unless the exported symbol table or `duneos_api_t` changes. In that case it is bumped and the docs say so in the same change.
- [ ] AC10 — Docs: the ADR 060 addendum exists, and `tools/dbt/tests/test_wiki_is_product_docs.py` passes.
- [ ] AC11 — LEG-37, run by the orchestrator: `tests/board/smoke.yaml` × 3 cold boots on the CardPuter (USB 3-2) and on the T-Embed (USB 3-4) on the fixed build. Each boot shows no `previous reset:`, klog alerts none, and a boot-stack margin ≥ 844 B. Recorded in the delivery record.

## Out of scope

- Raising the task-watchdog timeout, unsubscribing IDLE0, changing priorities or core pinning (ADR 004), or moving apps to core 1.
- Making a spin with no system call survive: it remains a fault (BRICK-01).
- Changing `sched_yield` / `duneos_task_yield` semantics (Q3).
- Optimising `ls` (for example dropping the per-entry `stat`), unless the diagnosis shows `ls` itself is the defect (Q4).
- bspgen-generated files (`sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`), `dependencies.lock`, and the CDC transmit policy delivered by MAIN-FIX-02.

## Risks

- **Throughput.** A block forced too often slows every I/O-heavy command and the shell's loops. Too seldom, and the watchdog still fires under a heavier load or on a slower board.
- **Locks.** A block taken while holding a driver lock, the LittleFS mutex or an SD/USB I/O section (`duneos_supervisor_io_enter`, `liveness_guard`) lengthens other tasks' waits. It could also trip a liveness budget or a stop's grace period (ADR 060). The forced block must sit where no lock is held.
- **A watchdog weakened by accident.** Anything that feeds IDLE0's watchdog without IDLE0 really running would hide real hangs. BRICK-01 depends on the panic.
- **H2 may be real.** If the per-iteration cost grows, a yield only postpones the failure: the 200-iteration run would eventually fail or exhaust RAM. The diagnosis must rule it out or fix the build-up too.
- **LEG-37.** An extra call frame on the boot or LittleFS path (`lfs_bd_crc`) has already overflowed the 3584 B `main_task` stack once. Hence the board boots with the stack margin check.
- **RAM.** The CardPuter has no PSRAM and about 50-80 KiB of heap. The fix must not allocate per call.
- **Context.** Any idle hook or timestamp must stay safe in interrupt context. No heap in IRAM paths (RAM-02).
- **Flaky board runs.** `cat /dev/zero` with `interrupt_after` relies on the stop being forced after `DUNEOS_STOP_GRACE_MS`, since `cat` reaches no safe point. A grace longer than the watchdog margin would make the step flaky.

## Open questions

- Q1 — Where is IDLE0 guaranteed to run? (a) At a kernel boundary every app's file and device I/O passes through, when IDLE0 has not run within the bound. (b) Only on the spawn/reap path between commands. (c) Both.
  Default: (a), plus (b) only if the AC2 measurement shows a gap with no I/O call longer than the bound. (b) alone leaves step (c) red.
- Q2 — What is the bound, and how is it measured? Options: time since IDLE0 last ran, or time since the calling task last blocked.
  Default: time since IDLE0 last ran, bound 1000 ms. That is a fifth of the 5 s watchdog, and below the 3000 ms `wdt_timeout_ms` that apps use.
- Q3 — Should `sched_yield` / `duneos_task_yield` start blocking one tick?
  Default: no. POSIX `sched_yield` yields to equal priority; the change is documented, not made.
- Q4 — Should `ls` stop calling `stat()` per entry when it lists names only?
  Default: no, not in this spec, unless the diagnosis shows `ls` alone takes more than 5 s.
- Q5 — Which base, given MAIN-FIX-02 is unmerged?
  Default: branch from origin/main once MAIN-FIX-02 is merged. If it is still open when the cycle starts, branch from origin/main and run the AC2 reproduction on both origin/main and the MAIN-FIX-02 build.
- Q6 — The CardPuter may not reproduce on the unfixed build (different timing, no PSRAM).
  Default: AC4 still applies to the CardPuter. AC2 only records whether it reproduces.
- Q7 — Is a numeric throughput bound needed?
  Default: no hard bound. The delivery record gives the wall time of steps (a) and (b) on both boards.

## Diagnosis (code reading and host test; the figures are the orchestrator's, in the measurements section below)

- **H1 holds.** Every step of one iteration (expand, spawn and load in the shell task, `ls` over LittleFS with synchronous flash reads, exit, reap at priority 3, wake of the shell) is CPU-bound or blocks only while another core-0 task is ready, so IDLE0 (priority 0) never runs. Measured: IDLE0 ran 0 times from the first command to the reset about 4.9 s later, one iteration is about 256 ms (`ls` 223 ms of it, 26 `stat()` taking 179 ms), so the threshold is 14 to 22 iterations and moves between boots. The `echo` write path (CDC `cdc_write`) never blocks on origin/main either. Three iterations pass because the budget is not yet spent. The corollary holds only where nothing blocks: `sh -c 'cat /dev/zero > /dev/null'` resets at about 5 s (`sh_poll_ctrl_c()` returns at once), whereas a direct `cat` under a resident shell passes (its Ctrl-C read blocks 100 ms).
- **H2, H3, H4, H5, H6 are not the cause.** The cost of an iteration is flat over 200 iterations, no `readdir` failed to end, and `null_write`, the relay waits (`osal_sem_take(..., 100)`) and the shell's wait (`duneos_child_wait` on `x->wake`) all return or block.
- **Fix.** The file and device calls of the API table and of the export table (`read`, `write`, `open`, `close`, `stat`, `fstat`, `lseek`, `ioctl`, `opendir`, `readdir`, `mkdir`, `rmdir`, `unlink`, `rename`, `dup2`, `dprintf`) call `duneos_idle_guard_point()` first, outside any lock. An idle hook on core 0 stamps the time IDLE0 last ran; while the stamp is older than 1000 ms, every caller is asked to block 2 ms (two ticks), until the next idle pass restamps. It is not throttled, so two busy tasks both block and IDLE0 gets a window. If the hook cannot be registered the guard stays off. `test_idle_guard` shows both properties of AC3 with a fake clock. Q1 (a) only: the spawn path is untouched, because every iteration passes through `opendir`/`stat`/`write` of the child. Measured with the guard on: longest idle gap 1005 ms (x30), 1013 ms (x200), 1000 ms (`sh -c 'cat ...'`), 224-226 ms per iteration.

## Orchestrator note (2026-12-23)
- Board runs (AC2 reproduction on the T-Embed, AC4, AC11) are the orchestrator's: builders do not open serial ports. The cycle delivers the script, the host test and the fix; the orchestrator runs the unfixed and fixed builds.

## Orchestrator measurements on the T-Embed (2026-12-23)
origin/main 4545f527, instrumented with an IDLE0 hook, an event ring and a 2 ms PC sampler. These figures replace any reasoning they contradict, here or in the code comments.
- **AC2 reproduction.** `ls /bin > /dev/null` ×30 resets (`starved: IDLE0; CPU 0: 'ls' prio 2`), ×20 resets, ×15 passes. The CardPuter passes the unfixed script end to end.
- **H1 holds.** In every reset run IDLE0 ran 0 times from the first command to the reset, about 4.9 s later. One iteration is about 256 ms: `sh` 9, load 20, start 1.3, `ls` 223, exit and reap 2. In `ls`, 26 `stat()` take 179 ms and `readdir` 32 ms, over 1410 flash reads of about 103 µs. H2 is false inside a loop (flat over 200 iterations), H3 did not occur, H4-H6 are not the cause.
- **It varies between boots.** 1197 to 2108 flash reads per `ls`, 224 to 365 ms, so the threshold moves between about 14 and 22 iterations. Suspected, not isolated: `write_board_info()` (`vfs.c:1149`) rewrites `/board.info` at every boot.
- **Why under `/bin/sh` and not under `usb_shell`.** A resident shell checks for Ctrl-C with a read that blocks 100 ms, so a direct `cat /dev/zero > /dev/null` passes. `sh_poll_ctrl_c()` returns 0 at once (`sh.c:47`), so nothing blocks: `sh -c 'cat /dev/zero > /dev/null'` resets at about 5 s. PSRAM is not the cause. The CardPuter's pass is probably a matter of timing.
- **The candidate kernel change (1c0537d9) works.** Same build, guard off: reset. Guard on: `ls` ×30 passes (longest idle gap 1005 ms), ×200 passes in about 46 s (1013 ms), `sh -c 'cat …'` shows no reset over 10 s (1000 ms). No visible slowdown: 224-226 ms per iteration.

Changes required before approval:
1. Board script step (c) becomes `sh -c 'cat /dev/zero > /dev/null'`; a direct `cat` cannot go red. `sh` is absent on a no-PSRAM board, so the CardPuter needs its own variant with a direct `cat`, and the header says so.
2. The Diagnosis section and the code comments match these figures. The guard asks every caller while idle is stale, not "at most once per 1000 ms": say what the code does.
3. No guard point covers `fstat`, `unlink`, `rename`, `mkdir`, `rmdir`, `closedir`, `dup`, `fcntl` and `dprintf`. Cover those that reach the file system or a device, or give the reason per call. A host test shows that a long loop of them asks for a block.
4. The end-of-command marker can be lost on a base without MAIN-FIX-02 (CDC transmit drops), which makes the board script time out. The delivery runs wait for MAIN-FIX-02 on main.

Recorded for a follow-up, not here: `/board.info` rewritten at every boot, and the cost of a LittleFS path lookup.

## Delivery record (orchestrator, 2026-12-23)
Unfixed origin/main 4545f527: `ls` ×30 resets the T-Embed (`starved: IDLE0; CPU 0: 'ls' prio 2`); the CardPuter passes.
Fixed build: tree 78585240, factory/main-fix-02 merged in. The M5 Core ran ff3db8a4, before that merge.
| Board | smoke ×3 | Script | Boot-stack margin | Internal free |
| --- | --- | --- | --- | --- |
| T-Embed (`t-embed-default`) | 8/8 each | `wdt-ls-01.yaml` 5/5: `ls` ×30, `ls` ×200, `sh -c 'cat /dev/zero …'` 8 s, no `previous reset:` | 1128 B | 263479 |
| CardPuter (`cardputer-default`) | 8/8 each | `wdt-ls-01-cardputer.yaml` 5/5 | 1160 B | 124496 |
| M5Stack Core (`m5stack-core-default`) | 8/8 each | `wdt-ls-01-cardputer.yaml` 5/5, `m5core-01.yaml` 21/21 | 1420 B | not recorded |
Boots are `reboot`s on the T-Embed and the CardPuter. AC2, AC4 and AC11 are met on the two boards the spec names. The Guition was not plugged in and is not in this spec's delivery condition; its kernel links the same guard, so its next boot is worth a look.
Merge order: after MAIN-FIX-02, which this branch contains.
