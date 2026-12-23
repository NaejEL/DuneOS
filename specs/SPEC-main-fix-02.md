# SPEC — MAIN-FIX-02: defects found by the 2026-12-22 board runs

Status: APPROVED (orchestrator, 2026-12-22: every default kept, none structural)
Blocking questions: none
Files scope: apps/system/bin/free/**, apps/system/shell_core/shell_core.c, apps/system/shell_core/shell_cmds.c, kernel/duneos_kernel/src/drivers/usb/**, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/include/duneos/liveness_guard.h, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/include/duneos/supervisor.h, kernel/duneos_kernel/src/vfs.c, apps/user/test_netmem/**, apps/user/posix_suite/spawn/**, tests/host/**, tests/board/*.yaml, tools/dbt/tests/**, .github/workflows/ci.yml, docs/adr/060-stop-is-a-request.md, docs/adr/008-memory-fragmentation.md, docs/dev/**, ROADMAP.md, project/roadmap/board-runs-pending.md, specs/SPEC-main-fix-02.md
Delivered when: the verifier approves AND the orchestrator has run every board check of AC21 on kernel + sysbin flashed from the branch, with the results recorded in `project/roadmap/board-runs-pending.md` (owner rule: no untested merge; the CDC, symbols.c/supervisor.c and vfs.c changes alter what the physical boards link, LEG-37).
Verified: factory-run-20261223-015510

## Context

The board runs of 2026-12-22 found eight defects on `main` (37d002c8, which contains MAIN-FIX-01 #294. RAM-04 179cc148 is **not** an ancestor of origin/main). Evidence is under `/home/naej/repos/DuneOS.harness-wt/_tmp/`: `boardruns-ac15-main-2026-12-22.md`, `boardruns-ram04-peer-2026-12-22.md`, `boardruns-mainfix01-cardputer-2026-12-22.md`, `boardruns-ram04-m5-2026-12-22.md`, `boardruns-guition-2026-12-22.md`, `boardruns-sd-esp32-01-2026-12-22.md`, `boardruns-ram04-merged-2026-12-22.md`, and the klogs `br/cp/smoke-klog-before.txt` and `br/ram04-m5-base-klog-1.txt`. Line numbers below are origin/main. The rgkb index is slightly stale: only untracked `apps/user/touchtest/` and the root `smoke-klog-*.txt` files differ, and nothing in scope.

**E1 — `free` reads past its stack buffer.** `apps/system/bin/free/free.c:54` declares `char b[128]`. `:107-117` `snprintf`s the four-line "consumed by" block into it. That block is about 140 B with 6-digit values: 21 + 22 + ~59 + 37. `put(b, n)` at `:117` writes the untruncated `n` that `snprintf` returns, so about 17 B past `b` reach the console. The same unguarded `put(b, n)` after `snprintf` appears at `:62, :73, :77, :81, :85, :91, :101, :124`. Only `put_netmem` (`:46, :49`) guards. Symptom on every board: `services ... (ap\0<garbage>arena ...`. On the M5 CP2104 console it shows as a NUL plus U+FFFD (`boardruns-ram04-m5`, line 46).

**E2 — the USB CDC console drops output during a log burst.** `kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc.c:177-188` `cdc_write` discards the return value of `tinyusb_cdcacm_write_queue`. That call queues only `MIN(size, tud_cdc_n_write_available)` of a `CONFIG_TINYUSB_CDC_TX_BUFSIZE=512` FIFO. The function flushes with timeout 0 (`:184`) and reports `size` (`:187`). ESP-IDF log lines go into the same FIFO through `s_cdc_log_vprintf` (`:194-206`), using the same queue-and-forget pattern. That path also drops the whole line when the mutex is not free within 10 ms (`:200`).

A second mechanism breaks lines apart. `sh_outln` (`apps/system/shell_core/shell_core.c:96-100`) writes the text, then `"\r\n"`, as two `write()`s. A log line can take the mutex between them. The result is `__DBT_<nonce>:0I (...) wifi:...`, and the harness's `^__DBT_<nonce>:(\d+)\n` (`tools/dbt/shell.py:258-271`) never matches.

Symptoms:
- `tests/board/net_ram_down.yaml` step 7 (`iw join --temp`) timed out in 1 of 3 runs on main and 2 of 3 on RAM-04.
- On the T-Embed, `run -b ap_smoke net-ram-peer --open` timed out after a burst of 4 `wifi:` lines.

Applicable lessons from CLAUDE.md:
- All CDC TX goes through one mutex, and flushes use `timeout_ticks=0`.
- BRICK-01: one elementary operation per `liveness_guard` section (`DUNEOS_LIVENESS_CDC_FLUSH_MS` = 5000), never the whole action.
- Nothing may block forever or trip the 5 s task watchdog.

**E3 — `select()` for writability on a TCP socket returns only once the send buffer has fully drained.** I read the code; the cause is not a DuneOS wait bug.

- The native wake path is correct. `sock_event` (`kernel/duneos_kernel/src/vfs/vfs_socket.c:40-59`) notifies `DUNEOS_VFS_WAIT_WRITE` on `NETCONN_EVT_SENDPLUS`. `native_select` (`vfs_dispatch.c:278-327`) rearms and rescans. The host model covers it (`tests/host/test_vfs_socket.c:665` `test_connect_completing_wakes_a_write_wait`).
- What lwIP signals is the problem. `sdkconfig.defaults:113-114` sets `CONFIG_LWIP_TCP_SND_BUF_DEFAULT=2880` (2 × MSS 1440, the "frugal budget"). lwIP's default `TCP_SNDLOWAT = MIN(MAX(SND_BUF/2, 2*MSS+1), SND_BUF-1)` (`esp-idf/components/lwip/lwip/src/include/lwip/opt.h:1409`) therefore comes out at **2879**.
- `lwip_netconn_do_writemore` (`api_msg.c:1810-1822`) raises SENDMINUS as soon as `tcp_sndbuf <= 2879`, which is after any write at all. `sent_tcp` (`api_msg.c:425-431`) raises SENDPLUS only when `tcp_sndbuf > 2879`, which means every byte has been acknowledged.
- `test_netmem`'s source (`apps/user/test_netmem/probe_core.c:189-212`, `test_netmem.c:165-182`) sends one 1 KiB chunk per wake. That puts one segment in flight, so the peer's delayed ACK sets the pace. The measured 245760 B / 30 s is exactly 8 chunks per second.
- The blocking-write source (67 kBps) fills the whole 2880 B. Two full segments get an immediate ACK.

**E4 — capture regex with an optional group.** `tools/dbt/shell.py:664` was already fixed on main by 0db333ca (`hit.group(1) is None` guard). That commit added no test, so a regression would go unnoticed.

**E5 — a thread stopped at a cond-wait safe point leaves holding the app's mutex.**
- `duneos_pthread_cond_wait` / `_timedwait` (`kernel/duneos_kernel/src/symbols.c:492-510`) call `duneos_supervisor_signal_point()` at entry, with the caller's mutex held by contract. `cond_wait_until` (`:488`) does the same after a slice, with the mutex re-acquired.
- For a thread whose reap asked it to leave, `signal_point` → `thread_exit_point` (`supervisor.c:2128-2143`) → `pthread_exit` keeps the mutex. For the app task, `DUNEOS_SIGACT_EXIT` → `duneos_exit` (`supervisor.c:1062`) does the same.
- Consequence: another thread of the app blocked in `pthread_mutex_lock` on that mutex reaches no safe point. It is deleted by force after `DUNEOS_THREAD_EXIT_WAIT_MS` (`threads_reap`, `supervisor.c:2405-2445`), leaking its ESP-IDF pthread record (~70 B). After a forced stop the app's lazy sync records are dropped and leaked (MAIN-FIX-01 G1).
- The ADR 060 addendum "MAIN-FIX-01: threads are asked to leave" does not mention it.

**E6 — flaky host tests.**
- `tools/dbt/tests/test_imu_capability.py:150-171` runs bspgen twice and compares bytes. `tools/duneos-bspgen.py:1502` stamps `Generated by duneos-bspgen on %Y-%m-%d %H:%M UTC`, so two runs that straddle a minute differ.
- `tools/dbt/tests/test_net_ram_04_tooling.py:170-184` opens a real `shell.Session`, whose `device_lock` (`shell.py:108-125`) flocks `LOCK_DIR = tempfile.gettempdir()` (`:34`) under the key derived from location `3-2:1.0`. It fails while a live `dbt shell --usb 3-2` holds `/tmp/dbt-shell-3-2.lock`.
- `tests/host/test_bala_run.c:132-190` sleeps in wall-clock time (1700, 50 and 800 ms) against a 200 Hz control thread. It failed 1 of 4 runs with 16 busy processes (`specs/SPEC-main-fix-01.md:133`).

**E7 — Guition `sd remount` prints an ESP-IDF error.** A slot that ran a card is rebuilt through `sdmmc_host_deinit_slot` (`kernel/duneos_kernel/src/vfs.c:526-532`). ESP-IDF's legacy wrapper (`esp_driver_sdmmc/legacy/src/sdmmc_host.c:150-164`) always tries `sd_host_del_controller`. While slot 1 (the WiFi companion, ADR 055 addendum) is registered, that call logs `E SD_HOST: sd_host_del_sdmmc_controller(353): host controller with slot registered` and returns `ESP_ERR_INVALID_STATE`. The wrapper maps that to `ESP_OK` "for backward compatibility", so the line is cosmetic. Remount works (exit 0).

**E8 — `app arena could not serve N B ... kernel heap used`.**
- The klogs identify each one. 4688 B is `logd`'s stack, at boot, with the arena's largest block at 1152 B (`br/cp/smoke-klog-before.txt:59-62`). 5568 B is `ps`'s stack and 4656 B is `free`'s; these come from the script's shell commands, not from boot (`:75-88`).
- The M5 base build 63e7185d (before RAM-04) shows the same `ps`/`free` fallbacks (`br/ram04-m5-base-klog-1.txt:58-65`).
- The warning itself is the SUP-03 rule: every arena fallback ≥ 4096 B logs (`supervisor.c:173-206`).

## Scope

- E1: complete, in-bounds `free` output on every board.
- E2: CDC TX that does not drop shell output under a log burst, and a shell that writes a line and its CRLF together. Both bounded, with no new watchdog or liveness trip.
- E3: the probe source fixed so its rate measures the link. The lwIP low-water fact documented, with the cause confirmed on the board.
- E4: regression test for the fixed capture guard.
- E5: release of the cond's mutex when a stop ends a thread or the app at a cond-wait safe point (default of Q4), documented in the ADR 060 addendum.
- E6: the three tests made deterministic.
- E7: no ESP-IDF error line on a normal remount.
- E8: investigation recorded. A code change only if a regression or a cheap, correct fix is found.

## Acceptance criteria

E1
- [ ] AC1 — A host test registered in `tests/host/Makefile` `TESTS` compiles the shipped `apps/system/bin/free/free.c` (or the pure unit the fix moves its formatting into), with stubs for `write`, `duneos_meminfo*` and `open`. The target is built with `-fsanitize=address`. It feeds 6-digit values into every field and asserts the exact complete text of the INTERNAL, EXEC, DMA, exec-pool, "consumed by" (all four lines) and arena lines. It also asserts that no `write()` length exceeds what was formatted. It fails (ASan report or text mismatch) on 37d002c8's `free.c` and passes after. `make -C tests/host test` passes.
- [ ] AC2 — `python3 tools/dbt.py buildall` builds `free` with no new warning.

E2
- [ ] AC3 — The CDC TX policy lives in a pure C unit with no ESP-IDF or FreeRTOS includes, compiled into the kernel and into a host test under `tests/host`. That test uses a fake FIFO, a fake clock and a fake DTR, and asserts:
  - (a) with a FIFO that accepts fewer bytes per queue call than requested and drains between calls, every byte of a write is queued in order and the reported count equals `size`;
  - (b) with DTR false, the write returns without waiting;
  - (c) with DTR true and a FIFO that never drains, the write returns once a named bound with no progress expires, never later, and the waiting function yields between attempts;
  - (d) a log write never lands inside a shell write.
- [ ] AC4 — Every wait `drv_usb_cdc.c` does for FIFO space is inside a `duneos_liveness_guard` section, with progress reported after each successful queue, and no single section can exceed `DUNEOS_LIVENESS_CDC_FLUSH_MS`. The no-progress bound is a named constant below 1000 ms. All TX still goes through `s_write_mutex`, and every `tinyusb_cdcacm_write_flush` call still passes timeout 0 (pytest text check over `drv_usb_cdc.c`, plus inspection).
- [ ] AC5 — `sh_outln` (and every path `echo` takes) emits a line and its `\r\n` in a single `write()` when the line fits the shell's output buffer. A host test over `shell_core.c` (the existing `SHELL_INCS` harness, `tests/host/Makefile:704-707`) counts exactly one `write()` for `echo __DBT_x:$?`. It counts two on 37d002c8.
- [ ] AC6 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `m5stack-cardputer` and `lilygo-t-embed-cc1101`.

E3
- [ ] AC7 — The `test_netmem` source keeps sending on each writable wake until the socket answers `EAGAIN` (or the run ends). `tests/host/test_netmem_probe.c` gains a case whose fake socket accepts up to 2880 B and turns writable again only when empty, as lwIP does with `TCP_SNDLOWAT = SND_BUF - 1`. The case asserts that one wake fills the whole buffer. It fails on 37d002c8's `probe_core.c` and passes after.
- [ ] AC8 — The page under `docs/dev/` that documents sockets and `select()` states, in product terms, that with the shipped 2880 B send buffer a TCP socket reads writable only when its send buffer is empty, so a sender should write until `EAGAIN` on each wake. `tools/dbt/tests/test_wiki_is_product_docs.py` passes. If the owner picks Q1 option B or C instead, the AC is replaced by that option's own host or pytest check and board rate.

E4
- [ ] AC9 — A pytest in `tools/dbt/tests/` drives `_Runner` with a `run` step whose `capture` regex is `free (\d+)?`, against output that leaves the group unmatched. It asserts the step fails with the `no number for capture` message and raises no exception. It passes on main. It fails with AttributeError when `shell.py:664` is reverted to 0db333ca^ (the verifier checks this on a scratch copy, never with git restore).

E5
- [ ] AC10 — When a stop request ends a thread (`thread_exit_point`) or the app task (`DUNEOS_SIGACT_EXIT`) at a safe point inside `pthread_cond_wait`/`pthread_cond_timedwait`, at entry or after a slice, the cond's mutex is unlocked first. When a signal handler runs instead (`DUNEOS_SIGACT_HANDLE`/`DISCARD`), the call still returns 0 with the mutex held, as POSIX requires. A pytest text check over `symbols.c` and `supervisor.c` asserts that the cond wrappers reach the safe point through the mutex-releasing path.
- [ ] AC11 — `apps/user/posix_suite/spawn` gains a `PSX_CASE_BOARD` case. By construction, a thread A holding mutex M reaches a cond-wait entry after the reap has asked it to leave, while a thread B is blocked in `pthread_mutex_lock(M)`. B must reach a later safe point that does not hold M. The child's exit must log `they left at a safe point` and never `stopped by force` (checked in the board run, AC21).
- [ ] AC12 — `docs/adr/060-stop-is-a-request.md` gains a dated addendum. It says that the cond's mutex is released when a stop ends the caller at a cond safe point, and that a mutex an app holds at any other safe point (a sleep, a `select`) is still kept. It names the consequence: a thread blocked on that mutex is deleted by force, leaking about 70 B, and the app's sync records are dropped.

E6
- [ ] AC13 — `test_imu_capability.py` compares the bspgen outputs with the generation timestamp masked or pinned (Q6). It passes 20/20 when the system clock is faked to cross a minute boundary between the two bspgen calls, which the test itself constructs.
- [ ] AC14 — `test_net_ram_04_tooling.py` passes while another process holds `flock` on `$(python3 -c 'import tempfile;print(tempfile.gettempdir())')/dbt-shell-3-2.lock`, verified with `flock <that path> sleep 120 &` and then the pytest. It writes no lock file outside `tmp_path`.
- [ ] AC15 — `tests/host/test_bala_run.c` passes 20/20 consecutive runs of `make -C tests/host test_bala_run && tests/host/test_bala_run` while 16 `yes > /dev/null` processes run, with the same assertions it has today (no check removed or weakened). It still passes on an idle host.

E7
- [ ] AC16 — On the Guition, a normal `sd remount` prints no `E SD_HOST` line and still answers `SD card mounted` with exit 0. A non-OK return from the slot release is still reported by DuneOS's own `klog_w` (`vfs.c:528-529`). `python3 tools/dbt.py flash kernel --build-only` passes for `guition-jc4880p443c` with no new warning.

E8
- [ ] AC17 — `specs/SPEC-main-fix-02.md` (hand-back section) lists each arena-fallback warning seen at boot and after the script commands on the CardPuter and the M5: size, the allocation (stack, data pool or heap pool) and the app, and whether 63e7185d shows it. It also lists what `python3 tools/dbt.py system size --profile cardputer-full` reports for the arena row. If that row says the boot set fits the arena while `logd`'s stack falls back on the board, the discrepancy is stated with numbers. A code change is made only if the warning is a regression or the fix is cheap and correct (Q5). Otherwise ADR 008 gets a dated addendum saying these fallbacks are expected and why.

Common
- [ ] AC18 — `DUNEOS_ABI_VERSION` and the `SYM(...)`/`SYM_P(...)` rows of `symbols.c` are unchanged (`git diff origin/main -- kernel/duneos_kernel/include/duneos/abi.h` is empty).
- [ ] AC19 — `python3 tools/dbt.py test` passes. The CI pytest floor in `.github/workflows/ci.yml` is raised by exactly the net number of new pytest cases, with a comment naming MAIN-FIX-02.
- [ ] AC20 — `python3 tools/dbt.py buildall` passes with no new warning.
- [ ] AC21 — Board runs (the orchestrator runs them; the builder writes the scripts):
  - `tests/board/free-output.yaml`, new: `free` expects `^services +\d+ +\(apps \+ WiFi\)` and, where an arena exists, `^arena +free`. Its `expect_not` contains `\x00` and `�`. It passes on the CardPuter (`--usb 3-2`), T-Embed (`--usb 3-4`), M5 (`--usb /dev/ttyUSB0`) and Guition.
  - `tests/board/net_ram_down.yaml` on the CardPuter, with the T-Embed as peer AP (`run -b ap_smoke net-ram-peer --open`): 3 of 3 runs fully pass, each from a fresh reboot. The peer command returns its marker in 3 of 3 starts.
  - A board script step on CardPuter and T-Embed prints at least 2 KiB in one command while a `wifi:` burst runs, and expects the command's first and last line.
  - `test_netmem` source from the CardPuter to a T-Embed sink: median of 3 runs ≥ 63 kBps (90 % of the 70 kBps ledger figure).
  - `tests/board/posix-rerun.yaml` and `tests/board/posix-suite.yaml` on the T-Embed, with the AC11 case on SD: all steps pass, and the AC11 case's klog has no `stopped by force`.
  - Guition: an `sd eject` / `sd remount` script whose remount step has `expect: SD card mounted` and `expect_not: E SD_HOST`.
  - `tests/board/smoke.yaml` × 3 boots on each of the four boards: no `previous reset:`, klog alerts none, boot-stack margin ≥ 844 B.

## Out of scope

- bspgen-generated files, `boards/*/board.yaml`, profiles, `init.yaml`, `boards/*/ram_budget.yaml`.
- The ABI and the export table.
- `sdkconfig.defaults` lwIP sizes and any lwIP compile option. These are reserved to the owner through Q1.
- The vfs wait core: `vfs_wait.c`, `vfs_dispatch.c`, `vfs_socket.c` (no defect found there).
- The USB-Serial-JTAG console (Guition `jtag_shell`) and UART consoles (M5): they carry no CDC FIFO.
- The harness's marker regex (Q3).
- The MSC/MTP paths of `drv_usb*.c`.
- New `dbt` commands or new `dbt shell script` step kinds or fields.
- Raising the arena size or any boot app's `stack_size`.
- Other bins' `snprintf`/`write` patterns beyond `free`, which may be reported as follow-ups.
- `dependencies.lock` (leave as is, never commit, never restore).
- Builders never run `git reset`, `git restore`, `git checkout -- <path>`, `git stash` or `git worktree remove`.

## Risks

- E2 — a wait for FIFO space with the mutex held delays every other writer:
  - Log writers from the WiFi/lwIP tasks wait up to 10 ms and then drop their line, so log lines may be lost where shell output used to be. The task watchdog is 5 s and the liveness budget 5000 ms; a bound that is too long, or a wait taken with DTR false (no terminal, boot without a host), would stall every writer.
  - A wait that does not yield starves IDLE (TWDT-01).
  - Concurrent flushes caused "Flush failed" before; keep the single mutex and timeout 0.
  - This path runs on CardPuter and T-Embed at every boot (LEG-37): the boot-stack margin must be re-measured.
- E5 — unlocking a mutex while leaving can let thread B see state A left half-updated. B is itself being asked to leave, so it runs app code only until its next safe point, but it does run it. The unlock must reach ESP-IDF's mutex (the lazily initialised object of a `PTHREAD_MUTEX_INITIALIZER`) and not double-unlock on the HANDLE path. `threads_reap` timing (50 ms) makes the AC11 case timing-sensitive; it must be deterministic by construction, not by luck.
- E3 — the probe fix makes the measurement honest but leaves portable apps that write small chunks after each `select()` at about 8 KiB/s. That is why Q1 exists. The NET-RAM-01 "136192 B TCP stall" figures may share this cause; not addressed here.
- E7 — hiding the `SD_HOST` tag around the call also hides a real controller error from that one call. DuneOS's own `klog_w` on a non-OK return must remain. On an SDMMC board with no companion, `sdmmc_host_deinit_slot` really deletes the controller and `__wrap_sdmmc_host_init` (`arch/xtensa_esp32s3/hal/hal_wifi_hosted.c:111-121`, where it is linked) would skip re-creating it. That case is not exercised on the bench and must not be made worse.
- E1 — with longer lines, `free` output must still fit its consumers. `tests/board/net_ram_*.yaml` and `ram04_baseline.yaml` parse `free` lines; their regexes must still match.
- E6 — masking the timestamp must not hide a real byte difference elsewhere in the generated files (LEG-38: assert against what the test constructs).
- Memory: no new static buffers above a few hundred bytes in the kernel (CardPuter ~50-80 KiB heap free, no PSRAM).

## Open questions

- Q1 — E3 fix route. Options:
  - (A) Fix the probe, sending until `EAGAIN` on each wake, and document the lwIP low-water behaviour.
  - (B) Override `TCP_SNDLOWAT` (for example to `TCP_MSS`) for ESP-IDF's lwIP build through a compile definition from the platform/arch CMake. This costs no RAM, but it changes how an SDK component is built (ADR 065 boundary).
  - (C) Raise `CONFIG_LWIP_TCP_SND_BUF_DEFAULT` above 2 × MSS + 1. This costs RAM per sending socket, against the owner's RAM priority.

  Default: (A). It avoids the structural and RAM choices, and B is recorded as the recommended follow-up for the owner.
- Q2 — E2 policy when the FIFO does not drain. Options: (A) wait with a short no-progress bound, then discard the rest and report `size`; (B) report the short count so the caller retries.

  Default: (A), with these details:
  - The bound is 200 ms without progress.
  - There is no wait at all when DTR is false.
  - A whole `cdc_write` is atomic with respect to other writers.
  - The log path keeps its 10 ms mutex wait, waits at most 20 ms for FIFO space, then drops the line.

  Reason: `raw_write` (`shell_core.c:67-71`) would loop on a short count and multiply the wait, and today's callers expect `size`.
- Q3 — Should the harness also accept a marker followed by other text before the newline (defence in depth)? Default: no. The kernel and shell fix removes both mechanisms, and changing the harness regex could hide a console fault the board runs should see.
- Q4 — E5: fix or only document? Default: fix (AC10/AC11) plus the ADR addendum (AC12). The task asks to fix or document; the fix is local to the cond wrappers and the exit points, and changes no ABI.
- Q5 — E8: is a fallback of a shell command's stack (`ps`, `free`) when the arena is full worth a `klog_w` at all? Options: (A) keep the SUP-03 rule as is and document it; (B) log at debug level for foreground children only. Default: (A), keep the rule. A code change only if AC17 finds a regression or a `dbt system size` miscount.
- Q6 — E6 timestamp: (A) mask the `Generated by duneos-bspgen on` line in the test; (B) make bspgen honour `SOURCE_DATE_EPOCH`. Default: (A). It is test-only and does not change bspgen's output or every generated header.
- Q7 — E7: (A) hide the `SD_HOST` tag around the one `sdmmc_host_deinit_slot` call, as `vfs.c:562-565` already does for `sdmmc_common`; (B) release only the slot through the new `sd_host` API without trying to delete the controller. Default: (A). It is the existing pattern, and B reaches into ESP-IDF's legacy-driver internals (the static slot handle).

## Decisions (orchestrator, 2026-12-22)

Q1 (A) fix the probe and document; option B (TCP_SNDLOWAT override) is recorded as a follow-up for the owner. Q2 (A) with the stated bounds. Q3 no. Q4 fix + addendum. Q5 (A). Q6 (A). Q7 (A). Board runs (AC21) are the orchestrator's; builders do not open serial ports. Builders never run git reset/restore/checkout -- <path>/stash/worktree remove; `dependencies.lock` changes during builds: leave it, never commit or restore it.

## Hand-back: E8 investigation (AC17)

Arena fallback warnings (`app arena could not serve N B ... kernel heap used`), from the klogs of the 2026-12-22 runs (`br/cp/smoke-klog-before.txt`, `br/ram04-m5-base-klog-1.txt`):

| Board | Size | Allocation | App | When | Arena at that point | In 63e7185d |
| --- | --- | --- | --- | --- | --- | --- |
| CardPuter | 4688 B | stack | `logd` | boot | largest 1152 B, free 1292 B | no CardPuter log of that build; the M5 log has no `logd` |
| CardPuter | 5568 B (twice) | stack | `ps` | script command | largest 3712 B, free 4960 B | yes on the M5 (5568 B) |
| CardPuter | 4656 B | stack | `free` | script command | largest 3712 B, free 4336 B | yes on the M5 (4656 B) |
| M5 (`ram04-m5-base`) | 4656 B | stack | `free` | command | largest 3968 B, free 6516 B | this is 63e7185d |
| M5 (`ram04-m5-base`) | 5568 B | stack | `ps` | command | largest 3968 B, free 7140 B | this is 63e7185d |

No data-pool or heap-pool fallback is logged. `klog` (stack 4080 B) also takes the heap, silently, under the 4096 B threshold. `dbt system size --profile cardputer-full` (apps built by `buildall`, board `m5stack-cardputer`) reports for the arena: S1 boot, 5 apps, `internal RAM + arena` need 73797 B of 210844 B (headroom 137047 B) and `largest block, arena` need 11264 B of 49152 B (headroom 37888 B), so "fits". Discrepancy: the first row is compared with internal RAM plus arena together, the second with one block; neither compares the sum of the boot set's arena allocations (data, heap, stack: about 73.8 KB in the klog's `launch mem` lines) with the 64 KB arena (65536 B), which it exceeds by about 8 KB. That sum is what leaves 1152 B for `logd` and 3.7 KB after boot. The fallbacks are therefore the arena being full, not a regression and not a `dbt system size` miscount of what it models; no code change (Q5 default). ADR 008 carries the dated addendum.

Follow-up (tool, not done here): `dbt system size` reports the CardPuter boot set as fitting while its arena allocations (about 73.8 KB) exceed the 64 KB arena by about 8 KB. The tool should compare the sum of the boot set's arena allocations (data, heap, stack) with the arena size.

## Board runs, round 1 (orchestrator, 2026-12-22, on f67cd1d6 + ad6c033b)

Kernel and default-profile sysbin flashed from the branch on each board.
- Guition: free-output 2/2, sd-write-01 21/21 (remount, no `E SD_HOST`), smoke 8/8 × 3 boots.
- M5Stack Core: free-output 2/2, free-output-arena 2/2, smoke 8/8 × 3 boots.
- T-Embed: free-output 2/2, posix-rerun 41/41, posix-suite 64/64, smoke 8/8 × 3 boots. free-output-arena 1/2 is not applicable (PSRAM board, no arena line, as the script header says). cdc-burst first run 6/18: the script asked a `for` of 40 words and the shell takes 32 (`FOR_WORDS_MAX`, truncated silently: an ADR 083 follow-up for the shell spec); every run returned its first line, its last (32nd) line and its marker. Fixed script (ad6c033b, 30 lines of 84 B = 2.5 KiB): 18/18, **but no `wifi:` line reached the console during the run** (no `net-ram-peer` on the bench), so the log-burst condition is not yet exercised.
- Open: the CardPuter runs (net_ram_down 3/3 with the T-Embed peer, test_netmem ≥ 63 kBps, cdc-burst with a live peer, smoke × 3) and cdc-burst on the T-Embed with the CardPuter as peer. The CardPuter is not plugged in.

## Board runs, round 2 (orchestrator, 2026-12-23, on 5ccb62a9 = branch merged with origin/main, ABI 17)

Kernel and default-profile sysbin (`cardputer-default`, `t-embed-default`) flashed from 5ccb62a9 on the CardPuter and the T-Embed, one try each, all four flashes `Flash complete.`
- `net_ram_down.yaml` on the CardPuter, T-Embed as the open peer, each run from a `dbt reboot`: **27/28 × 3**. The peer's `run -b ap_smoke net-ram-peer --open` returned `[bg] ap_smoke` / `[exit 0]` 3 of 3 starts. The one failed step is the same in all three: step 4 `run -b wifi_daemon` gets exit 1 `already running`, because `cardputer-default` starts `wifi_daemon` at boot (it was associated with the saved network before the script). Every other step passed, the first `iw join --temp` returned its marker too (the RAM-04 AC15 loss is gone): `state: up` after both joins, `state: down` right after `ifconfig wlan0 down` and after 60 s, no scan or connect attempt in the second klog step, no alert. `free` INTERNAL free per point (idle, daemon, associated, down, down 60 s, associated again, stopped): 124496/124496/124912/153320/153340/124800/154776, 124496/124496/124912/153320/153320/124752/154780, 124496/124496/124912/153332/153332/124776/154764 B. The "point 4 within 1024 B of point 2 minus `network.permanent`" check does not apply as written: point 2 is not "driver never started" on this profile. The script needs a `stop wifi_daemon` first or no `status: 0` on that step.
- `test_netmem source` CardPuter → T-Embed sink (`run -b test_netmem sink 5601 120` on the T-Embed AP, `--peer 192.168.4.1 source 192.168.4.1 5601 30`): **FAIL, median 16 kBps** (16, 14, 16 kBps; 501216, 446528, 483520 B in 30 s) against ≥ 63. The branch's build was deployed to `/sd/apps/test_netmem.dap` over MTP and run by that explicit path. `run test_netmem` by name still loads an older copy earlier in the scan order, which gave 8 kBps (245760 B / 30 s) 6 times. The send-until-EAGAIN fix doubles the rate but does not reach the ledger's 70 kBps. The cause is elsewhere and the lwIP low-water explanation is not confirmed. `source-peak` low-water 114048 B (dlow −2864 B).
- `cdc-burst.yaml` on the CardPuter (T-Embed AP up): 17/18, the same `run -b wifi_daemon` `already running` step. All 12 bursts returned 30/30 lines, first, last and marker. 5 `wifi:` lines arrived in the first burst's command window, all before L01, none between L01 and L30.
- `cdc-burst.yaml` on the T-Embed (CardPuter AP up): 18/18 twice, **0 `wifi:` lines** in either transcript, even with the CardPuter's AP killed right after the join (the T-Embed's driver logs nothing on the console for station loss or reconnect). A scratch variant (not in the tree) with `run -b ap_smoke <ssid> --open;` in the same command line as the 2.5 KiB `for` passed 25/25. Its 6 bursts each had 5 `wifi:` lines in the command window and 30/30 lines, but all of them before L01. **Unproven on both boards: no `wifi:` line was ever logged between the first and the last line of a burst.**
- `smoke.yaml` × 3 on the CardPuter (each after a `dbt reboot`): 8/8 × 3, no `previous reset:`, boot-stack peak 4440/4520/4520 of 5632 B (margin 1192/1112/1112 B ≥ 844).
- `free-output.yaml` 2/2 and `free-output-arena.yaml` 2/2 on the CardPuter.
- Found on the T-Embed (scratch command, not a spec step): `for n in 01 … 30; do echo "L$n <80 B>"; ls /bin > /dev/null; done` reset the board on the task watchdog after about 7 s. The next boot printed `previous reset: task watchdog — starved: IDLE0; CPU 0: 'ls' prio 2; CPU 1: 'IDLE1' prio 0`. The same loop with 3 iterations passed. Not investigated; it needs its own ticket (a spawned `ls` with stdout on `/dev/null` keeps CPU 0 for 5 s).
- Not re-run in round 2: Guition, M5 Core, and the T-Embed's free-output, posix and smoke runs (round 1 passed).

## Orchestrator ruling after board runs round 2 (2026-12-23) — changes requested
1. `test_netmem` CardPuter → T-Embed: median 16 kBps (16, 14, 16) against ≥ 63. The send fix doubled the rate but the lwIP low-water cause is not confirmed. Find the measured cause (instrument the send path; host test where possible) and reach the target, or show with numbers why 70 kBps is no longer the right reference.
2. `net_ram_down.yaml` and `cdc-burst.yaml`: the `run -b wifi_daemon` step fails with `already running` on `cardputer-default`, which starts it at boot. Make the scripts correct on that profile (stop the daemon first, then measure point 2 before the driver starts).
3. The `wifi:`-lines-during-a-burst condition is unproven: no `wifi:` line ever landed between L01 and L30 on either board. Make the test produce them inside the burst window deterministically (e.g. a trigger that logs from another task while the burst runs), or state why the condition cannot be built and change the AC with the owner's OK.
4. Stale apps on the CardPuter SD: `run test_netmem` by name loads an older copy found earlier in the scan order. Board scripts must not depend on the SD's app copies; say how the run gets the branch's binary.
Out of scope here, own spec: the T-Embed task-watchdog reset under `for … ls /bin > /dev/null; done` (`previous reset: task watchdog — starved: IDLE0; CPU 0: 'ls' prio 2`).

## Round 3 changes (builder, 2026-12-23)

Hardware not available to the builder: every board figure below is reasoning from the code and the round 2 numbers, and the board run stays in `Delivered when:`.

### 1. `test_netmem source` 16 kBps

Cause from the code, not yet confirmed on a board. Round 1's fix (send until `EAGAIN` on each writable wake) still sent in 1024 B chunks (`CHUNK`). lwIP's send buffer is 2880 B (2 x MSS 1440) and the socket is writable again only when it is fully drained (low-water 2879). A wake that sends 1024 + 1024 + 832 B leaves segments [1024, 1440, 416]: the first 1024 B leave alone (nothing unacknowledged, so Nagle lets it go), the rest queue behind it. The peer's lwIP acknowledges at once only on the second segment it receives while an ACK is already pending; a cycle ending on a short or odd segment waits for its delayed-ACK timer (up to 250 ms). The wake that follows therefore comes 125-250 ms after the send. 2880 B per ~180 ms is 16 kBps, which is the measured 14-16 kBps; the same 2880 B per cycle with two whole segments gets an immediate ACK (a few ms of round trip) and gives the ledger's 67-70 kBps. That is also why the old blocking-write source (a write sized to fill the buffer) read 67 kBps: it was not the buffer size that changed, it was the segment layout.

Change: the source sends `PROBE_SEND_CHUNK` = 2880 B (two whole segments) per `send()`, then keeps sending until `EAGAIN` (`probe_core.h`, `probe_core.c`, `test_netmem.c`; the buffer is 2880 B of the app's 8192 B pool). The 70 kBps reference stays valid: 2880 B per round trip of about 40 ms is 72 kBps, and the ledger's runs (2026-12-21) were taken with a 2-segment-aligned write.

Instrumentation the board run reads: `test_netmem source` now prints, after the rate line, `netmem: source-stats chunk=<bytes per send> wakes=<W> sends=<S> eagain=<E> short=<H> bytes_per_wake=<B> wakes_per_s=<R>`. The line starts with `netmem: source-stats chunk=`; `source <ip> <port> <s> [chunk]` takes a run-time chunk (1..2880, default 2880), so one board run can compare 1024 against 2880 on the same link (`tests/board/net_ram_source.yaml` runs both). Expected on the fix: `chunk=2880`, `bytes_per_wake=2880`, `short=0`, `eagain` equal to `wakes`, `wakes_per_s` about 25. What the stats can tell: whether the sender's wakes are whole-segment pairs, and the wake-to-wake time (1000 / wakes_per_s ms). What they cannot: why a round trip is slow. With `bytes_per_wake=2880` and a low rate the delay can still be in the peer (the sink's 2880 B window read 1024 B at a time can split a pair of segments), the radio or the T-Embed's ACK timing; the 1024-against-2880 comparison on the same link is what supports or rejects the segment-pair reading.

Host tests (`tests/host/test_netmem_probe.c`): `test_a_wake_sends_whole_segments_so_the_peer_acknowledges_at_once` models the socket with its segments and lwIP's `tcp_ack` rule (the peer acknowledges every second segment at once, whatever its size; an odd segment left over waits for the 125 ms delayed-ACK timer): 1024 B chunks leave three segments and give delayed cycles, under 10 x 2880 B in 1 s; `PROBE_SEND_CHUNK` gives no delayed cycle. Its kBps figures are model output (they check the arithmetic of the chunk size), not board evidence. `test_the_source_stats_line_is_parsable` (with the chunk), and the `[chunk]` argument cases in `test_source_and_conns`.

Out of the Files scope, not edited: if the board run still misses with the stats above, option B of Q1 (`TCP_SNDLOWAT` override, or `CONFIG_LWIP_TCP_SND_BUF_DEFAULT` change in `sdkconfig.defaults`) is the next lever; the app-side fix needs neither.

### 2. `already running` on `cardputer-default`

`tests/board/net_ram_down.yaml`: after reading point 1, `stop wifi_daemon` (it exits 0 where no daemon runs), 10 s, then `run -b wifi_daemon` and `free` in the very next command, which is point 2 read before the daemon has brought the driver up. With a saved network in range the driver can start inside that command; the script header says so and tells the reader to check points 1 and 2 and the first klog step before trusting the "point 4 within 1024 B of point 2 minus `network.permanent`" check. `tests/board/cdc-burst.yaml` stops the daemon the same way before starting it. The previous 5 s sleep before point 2 is gone (that was what let the driver start).

### 3. `wifi:` lines inside the burst window

The kernel prints every error record written to `/dev/klog` through `ESP_LOGE`, which `s_cdc_log_vprintf` routes to the CDC under the same mutex the WiFi driver's lines use, from the writing task. `test_netmem` gains a mode `logs <count> <interval_ms>` (no network; count 1-1000, interval 55-60000 ms, because `/dev/klog` admits 20 records per second per task): it writes `<3>burstlog <n>` records. `cdc-burst.yaml` types ONE line per burst: 15 `L` lines, `run /sd/apps/test_netmem.dap logs 20 55` (a foreground child, 1.1 s), 15 `L` lines. The log records therefore fall between L01 and L30 by construction, and the console is quiet again when the command returns, so the next step's `wait_prompt` (which needs the prompt as the last line and 0.3 s of silence) does not wait a background logger out; the first version started the logger in the background and the verifier showed, with the real `shell.Session` and a fake port, that every burst then started after the logger had finished. The 84 B line body lives in the shell variable `P` (set by one step), because dbt's line limit is 255 B. What the script proves: each burst returns L01, L30, its marker and at least one `E (<ms>) test_netmem: burstlog <n>` line. The order is guaranteed by the command line, not asserted (`expect` matches single lines). The lines are an `E (...)` record of another task through the same console log path, not `wifi:` lines; the literal `wifi:`/AC wording stays a question for the owner and the AC is unchanged. `tools/dbt/tests/test_cdc_burst_script.py` runs the checked-in script through `dbt shell script` against a fake console (it interprets the `P=` step, the loops and the logger command) and asserts 12 passing bursts with a burstlog line between L01 and L30, every command under the line limit, and no background logger; it does not time the board. Host test: `test_logs_mode_parses_within_the_klog_rate_budget`.

### 4. Stale SD apps

`cdc-burst.yaml` runs `/sd/apps/test_netmem.dap` by explicit path, and the new `tests/board/net_ram_source.yaml` (the CardPuter to T-Embed source check; each run only parses the kBps and stats lines, and the median of three at 63 kBps or more is read by the orchestrator from the transcripts) does the same; both headers say to deploy the branch's build first (`cd apps/user/test_netmem && python3 ../../../tools/dbt.py build`, then `deploy <sd target>`) and check the file date on the card. The older scripts that run `test_netmem` by name (`net_ram_units`, `net_ram_tune`, `net_ram_ap_get`, `net_ram_lwipstats`) are unchanged: their header already says to deploy first, and on `m5stack-core-netram` the app is in `/bin` (first in the scan order).

### Round 3 fixes after the verifier (builder, 2026-12-23)

1. `cdc-burst.yaml`: the logger moved into each burst's command line (above); `test_cdc_burst_script.py` added.
2. The false claims ("a burst shorter than one 60 ms interval would fail", "produces log lines during every burst") are gone from this section and from the script header.
3. `test_bspgen_pin_groups.py`: the comparison masks bspgen's `Generated by ... UTC` stamp with `test_imu_capability._masked` (imported, not copied), so a minute boundary between the two runs no longer flakes it.
4. `test_netmem_probe.c`: the segment model follows lwIP's `tcp_ack` (every second segment acknowledged at once, an odd one waits for the timer) and its kBps is worded as model output.
5. `source` takes `[chunk]` and the stats line starts with `chunk=`; `net_ram_source.yaml` runs 2880 then 1024.
6. `net_ram_source.yaml`: each run only checks that the kBps and stats lines are present; the median of three at 63 kBps is read by the orchestrator.
7. `probe_core.h`: the stray empty line in the usage comment is gone.
8. Every changed file is `git add`ed (the spec included).

## Board runs round 3 (orchestrator, 2026-12-23)

On e21629ba (origin/main 4545f527 merged). Kernel and sysbin flashed on the CardPuter and the T-Embed, one try each, `Flash complete.` No SD write: the sysbins came from temporary untracked copies of `cardputer-default` and `t-embed-default` with `test_netmem` and `ap_smoke` (and on the T-Embed `wifi_daemon`, `iw`, `ifconfig`, `ping`) added to `/bin`, 111 and 110 of 256 blocks. The scripts ran as copies with `/sd/apps/test_netmem.dap` replaced by `/bin/test_netmem.dap`. RSSI -35 dBm on the CardPuter, -32 dBm on the T-Embed's own station; both boards on the same PC's USB, host load average 4 to 8.

| Run | CardPuter | T-Embed |
| --- | --- | --- |
| `smoke.yaml` x 3 | 8/8 x 3, no `previous reset:`, boot-stack margin 1176/1128/1112 B | 8/8 x 3, no `previous reset:`, margin 1112/1160/1112 B |
| `free-output.yaml` | 2/2 | 2/2 |
| `free-output-arena.yaml` | 2/2 | not applicable (PSRAM) |
| `net_ram_down.yaml` x 3, reboot before each | 29/29 x 3 | peer AP 3 of 3 starts, marker each time |
| `cdc-burst.yaml` | 21/21; 12/12 bursts with L01-L30 in order, 20 of 20 burstlog records between L01 and L30, marker | 21/21; the same figures, 12/12 and 20 of 20 |
| `echo` of 195 characters x 20 | 0 missing | 0 missing |
| `free` x 30 in one `for`, 11 times | 0 of 11 end markers lost, 330 of 330 outputs whole | 0 of 11 lost (main: 3 of 11), 330 of 330 whole |

`net_ram_down` INTERNAL free, points 1 to 7:

| Run | 1 idle | 2 daemon | 3 associated | 4 down | 5 down 60 s | 6 associated again | 7 stopped |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | 124504 | 153456 | 124624 | 153084 | 153084 | 124580 | 154680 |
| 2 | 124480 | 153428 | 124604 | 153076 | 153076 | 124544 | 154644 |
| 3 | 124480 | 153448 | 124592 | 153084 | 153084 | 124512 | 154664 |

Point 2 is read before the driver starts, as the script intends; point 4 is 352 to 372 B below it, inside the 1024 B limit before `network.permanent` is subtracted.

### `test_netmem source`, CardPuter to T-Embed sink, 30 s: PASS, median 185 kBps (target 63)

Both boards rebooted before each run. The peer's station was associated beside its open AP, on channel 1.

| Run | Chunk 2880: kBps | wakes | bytes/wake | short | wakes/s | Chunk 1024: kBps | wakes | bytes/wake | short | wakes/s |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | 184 | 1917 | 2880 | 0 | 63 | 15 | 158 | 2978 | 157 | 5 |
| 2 | 185 | 1932 | 2878 | 0 | 64 | 19 | 188 | 3055 | 187 | 6 |
| 3 | 185 | 1931 | 2878 | 0 | 64 | 20 | 198 | 3082 | 197 | 6 |

The sink's own count agrees (183, 185, 185 and 15, 19, 20 kBps). Both chunk sizes put about the same number of bytes in a wake; only the time between wakes differs: 15.6 ms at 2880 B, 153 to 191 ms at 1024 B, where every wake ends with a short send. This supports the segment-pair reading of round 3 change 1, and 1024 B gives round 2's 14-16 kBps again on the same link. Radio, distance and the sink are therefore not what limited round 2. Not observed: the acknowledgements themselves (no capture), so "delayed ACK" stays the explanation that fits, not a measurement. The builder's estimate of a 40 ms round trip is not what the board shows (15.6 ms), and 70 kBps is not the ceiling of this link. The swapped-roles experiment was for a miss and was not run.

An application that sends 1024 B chunks without blocking still gets 15 to 20 kBps: the fix is in the probe, not in the stack. Q1 option B stays the owner's follow-up.

The first attempts failed on the script's own instructions, not on the product: the sink exits `no network after 15 s` when the peer has only its AP up, and it ends with its first client, so the second transfer needs a second sink. The header of `net_ram_source.yaml` now says so (own commit).

### Log lines racing the shell's output

In `cdc-burst.yaml` the logger is a foreground child, so its records fall between L15 and L16 while the shell writes nothing: it proves that no line is lost around a log burst, not that two writers can race. Two scratch scripts (not in the tree) made them race, with `battery > /dev/null` after each of the 30 `echo` lines so that a burst lasts more than a second:

- `run -b ap_smoke net-ram-test --open; for … echo` (2.5 KiB): **18 `wifi:` lines between L01 and L30 in 6 of 6 bursts on each board**, 30/30 lines, marker present, 28/28 steps. This is the `wifi:` condition of AC21, which no earlier run had met.
- `run -b test_netmem logs 40 55; for … echo`, 42 bursts per board: 1260 of 1260 lines and every marker present on both boards. **On the T-Embed 5 of 1260 lines were cut from their newline by a log record** (raw bytes: `L03 …789E (560935) test_netmem: burstlog 2\n\n\r\nL04`); 0 of 1260 on the CardPuter.

Cause of the cut, from the source: on a PSRAM board the resident shell hands a `for` line to `/bin/sh`, whose own `sh_outln` (`apps/system/bin/sh/sh.c:41-45`) still writes the text and `"\n"` in two `write()` calls. AC5's single write is in `shell_core.c` only, which is the whole interpreter on the CardPuter. No byte is lost, but `dbt shell` wants its marker alone on its line, so a log record in that gap on the T-Embed would read as a lost marker (none seen in the 42 bursts, nor in the 11 `free` loops). **Open: AC5 says "every path `echo` takes" and this one is not covered.** `apps/system/bin/sh/**` is outside the Files scope; not edited.

Not re-run in round 3: Guition, M5Stack Core, and the T-Embed's posix scripts. They passed in round 1 on ad6c033b, before origin/main was merged into the branch; `kernel/`, `arch/`, `platform/` and `libdune/` have changed since (20 files). origin/main has moved again since these runs (7cdc9082).

## Runs on the branch merged with main (orchestrator, 2026-12-23)
Tree 947935a5 (origin/main 7cdc9082 merged). That merge brought tests and docs only: no file under `kernel/`, `arch/`, `platform/`, `libdune/`, `apps/`, `sdk/` or `lib/` changed since round 3, so its CardPuter and T-Embed results hold.
- PC: `make -C tests/host test` rc 0; pytest 4159 passed, 16 skipped, 0 failed.
- T-Embed: `posix-rerun` 41/41, `posix-suite` 64/64, no `stopped by force`.
- M5Stack Core: smoke 8/8 ×3, `free-output` 2/2, `free-output-arena` 2/2, `m5core-01` 21/21.
- AC5 on `/bin/sh`: `sh_outln` still writes the text and the newline separately here; factory/linux-01 already replaces it with a single write. Re-check there with the racing script.
- **Open: the Guition.** It passed in round 1 (free-output 2/2, sd-write-01 21/21, smoke ×3) before main was merged; it is not plugged in. Merging without a new run is the owner's decision.
