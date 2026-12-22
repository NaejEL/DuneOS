Status: APPROVED (orchestrator on the owner's "finis ce que tu as à faire", 2026-12-22; no structural choice taken, see Decisions)
Blocking questions: none
Files scope: kernel/duneos_kernel/src/lazy_sync.c, kernel/duneos_kernel/include/duneos/lazy_sync.h, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/src/api.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/supervisor_policy.c, kernel/duneos_kernel/include/duneos/supervisor_policy.h, tests/host/test_lazy_sync.c, tests/host/test_svc_policy.c, tests/host/Makefile, tests/board/posix-rerun.yaml, project/legacy-audit.md (LEG-17 suite count only), kernel/duneos_kernel/src/vfs_poll.c, kernel/duneos_kernel/include/duneos/vfs_poll.h, tests/host/test_poll_shim.c, tests/host/.gitignore, tests/host/test_es8311_seq (delete from the index), tests/host/test_ir_learn (delete from the index), apps/system/bin/sh/.harness/runs/** (delete from the index), apps/system/usb_shell/.harness/runs/** (delete from the index), apps/user/test_posix_sock/.harness/runs/** (delete from the index), .gitignore, tests/board/ledring.yaml, tests/board/ledring-absent.yaml, tests/board/posix-suite.yaml, tests/board/poll-stop.yaml (new), tools/dbt/flashimg.py, tools/dbt/board_reset.py, tools/dbt/toolchain/esp_idf.py, tools/dbt/serial_ports.py, tools/dbt/posix_inventory.py, tools/dbt/tests/**, apps/system/usb_shell/**, apps/system/shell_core/**, apps/system/bin/reboot/**, docs/dev/posix-conformance.md (regenerated only), docs/dev/build-and-flash.md, docs/user/flashing.md, docs/adr/060-stop-is-a-request.md (addendum only if the poll failure-cadence rule changes), specs/SPEC-posix-07-conformance-suite.md (AC12 wording only, see AC14), specs/SPEC-main-fix-01.md, .github/workflows/ci.yml (pytest floor only), project/roadmap/board-runs-pending.md, ROADMAP.md, CHANGELOG.md
Delivered when: the board runs AC5, AC6, AC10, AC13, AC14, AC17 and AC24 have passed on the boards they name, on a build of this branch (kernel and sysbin both flashed from it), and are recorded in `project/roadmap/board-runs-pending.md`. The owner does not allow untested work to be merged into main.
Verified: factory-run-20261222-010651

# SPEC — MAIN-FIX-01: defects found by the 2026-12-21/22 headless board runs of main 456cebb6

## Context

Evidence: `/home/naej/repos/DuneOS.harness-wt/_tmp/boardruns-cardputer-2026-12-21.md`, `/home/naej/repos/DuneOS.harness-wt/_tmp/boardruns-tembed-2026-12-21.md`, the logs in `/home/naej/repos/DuneOS.harness-wt/_tmp/br/` (`suite.log`, `ledring.log`), and a second CardPuter wedge reproduced by the orchestrator on 2026-12-22 with `system flash --profile cardputer-default --port /dev/ttyACM1` (same sequence, same "No serial data received", exit 2).

**D1 — The CardPuter wedges in its ROM loader during `system flash`.** The CardPuter runs USB OTG (`boards/m5stack-cardputer/board.yaml`, `usb: mode: otg`). Both `flash kernel` and `system flash` reach the ROM the same way: `board_reset.ensure_flashable()` sends `reboot download`, then does the 1200-baud touch, and the board comes back as 303a:0009. Then:
- `flash kernel` (`kernel.py:204`) runs **one** esptool session, `--before no-reset --after watchdog-reset write_flash`. It worked on the same board just before the failure.
- `system flash` (`flashimg.py:852-864`) runs **two**: the staleness read (`warn_if_kernel_is_stale` → `esp_idf.read_kernel_version`, `read_flash` with `--before no-reset --after no-reset`), then `wait_for_port()` (`serial_ports.py:238`), which returns as soon as the device path opens (possibly before the drop DBT-FLASH-02 measured, about 0.5 s after esptool exits), then the write. The write got "No serial data received" (exit 2) in all three runs.

Inferred, not observed: after `--after no-reset` the ROM-USB-OTG device re-enumerates, the write connects inside or across that re-enumeration, and the ROM stops answering; nothing in software can reset a ROM-USB-OTG chip (no DTR/RTS: the `Errno 71`). The extra session is the one code difference between the path that works and the one that fails. DBT-FLASH-02's 6/6 pass on 2026-12-14 shows the race is intermittent.

**D1b — `reboot download` got no answer on the CardPuter** (2026-12-21 and 2026-12-22, DuneOS running, CDC console 303a:4dae present), so dbt fell back to the 1200-baud touch. The owner asked why (2026-12-22): find the cause.

**D2 — `kill` of `poll_smoke` blocked in `poll()` is forced at 1000 ms.** `poll_smoke` runs three `poll(…, 5000)` windows, then `poll(…, -1)` (`apps/user/poll_smoke/poll_smoke.c:42-58`); the kill landed in the third timed window. The stop wakes the waiter correctly (`vfs_wait.c:106` returns `-EINTR`), but `duneos_poll_run()` handles every failed `select()` other than EBADF with the "failure cadence" (`vfs_poll.c:80-87`): it waits the caller's timeout (5000 ms), or `DUNEOS_POLL_FAIL_WAIT_MS` (100 ms) for an infinite wait, through `dev_wait_ms` → plain `usleep` (`vfs_poll.c:126-129`), unsliced and not a safe point. So the stop is forced at `DUNEOS_STOP_GRACE_MS` (1000 ms) and `leaked 1 fd(s)` follows. Earlier passes saw 101-103 ms because they killed during the `-1` wait. `test_select_failure_waits_out_the_timeout` (`tests/host/test_poll_shim.c:221`) uses `EINTR` as its generic failure and locks the defect in. Same class: a stop during the ENOMEM ("no free waiter") cadence of a timed poll.

**D3 — POSIX-07 suite: missing app and a RAM delta over the bound.** `posixts_ifaces` was added after the SD was last filled by hand (POSIX-07 Q13 "deployed by hand"; `test_no_suite_app_ships_in_an_image` forbids the suite in any profile). RAM: `INTERNAL free` 182667 → 180075, all in `free`'s "services" bucket (96620 → 99212; `free.c:106`), the kernel bucket unchanged; candidates: `wifi_daemon` `/tmp` rewrites, TCP TIME_WAIT PCBs (`sockets peak` 1 → 3), `posixts_spawn` exiting with a live thread. Unattributed so far.

**D4 — `ledring.yaml`'s forbidden pattern matches an expected line.** `'BAD'` (`tests/board/ledring.yaml:48`, `ledring-absent.yaml:16`) matches `ledring observers n=4 write=EBADF`. `ledbench` prints a verdict word ` BAD` (`apps/user/ledbench/ledbench.c:527,554,668,675,696,738`).

**D5 — Tracked files that must not be.** 7 `.harness/runs/*.log` under `apps/system/bin/sh`, `apps/system/usb_shell`, `apps/user/test_posix_sock` (root `.gitignore:80` `.harness/runs/` only matches at the root); `tests/host/test_es8311_seq` and `tests/host/test_ir_learn` (x86-64 ELF). `firmware/esp_hosted_slave_c6/dependencies.lock` is a deliberate pin (`recipe.yaml`, `companion.py:50,140`) and stays tracked. No gate catches any of this today.

## Scope

- D1: on a ROM-class port, `system flash` makes a single esptool connection, for the write. A write failure on a ROM port leads to at most one read-only recovery attempt and a clear message, never a silent wedge.
- D1b: the cause of the unanswered `reboot download` is shown with evidence and fixed, so dbt reaches the ROM through the shell on the CardPuter.
- D2: a stop or signal that wakes a `poll()` reaches the safe point without the failure-cadence wait; any remaining cadence wait is stoppable within one stop slice. The no-free-waiter cadence (TWDT-01) is kept.
- D3: the suite script first checks every suite app is on the board; the run steps deploy the suite with one existing command; the 2592 B is attributed with board evidence, then either the leak is fixed or the bound measures what AC12 means, with the reason stated.
- D4: the forbidden pattern matches only the verdict word, plus a generic gate over every `tests/board/*.yaml`.
- D5: remove the logs and host binaries from the index, ignore rules at any depth, an index-reading gate.

## Acceptance criteria

D1 — sysbin flash on a ROM-class port

- [ ] AC1 — A new pytest under `tools/dbt/tests/` drives `dbt.cli.main(["system", "flash", "--profile", <p>, "--port", <dev>, …])` with `PYTHONPATH=tools`, a fake port listing (303a:0009, and separately a 303a:4dae taken to ROM by a faked `ensure_flashable`), a faked image build and a recording fake `subprocess.run`. It asserts exactly **one** esptool argv on that port: `write_flash` with `--before no-reset --after watchdog-reset`, no `read_flash`, and one output line saying the kernel staleness check is skipped on a ROM download port. It fails on 456cebb6.
- [ ] AC2 — Same harness on a 303a:1001 (USB-Serial-JTAG) port: the staleness `read_flash` still runs before the write (non-regression).
- [ ] AC3 — Same harness with the fake write returning 2 on a ROM port: at most one more esptool call, with `--before no-reset --after watchdog-reset`, read-only, no `write_flash`; non-zero exit; the message names the port and says the board is in ROM download mode. When the recovery call also fails, the message also says the board needs a hand reset or power cycle, that the sysbin may be incomplete and must be flashed again, and that a default (DTR/RTS) reset must not be retried on this port. No esptool call on a ROM port lacks `--before no-reset`.
- [ ] AC4 — `flash kernel` on a ROM port still records a single `write_flash` session with the same reset flags.
- [ ] AC5 — Board run, CardPuter (`--usb 3-2`), this branch's kernel flashed and DuneOS running: `python3 tools/dbt.py system flash --profile cardputer-default --port <CDC by-id path>` 3/3, then once `--profile cardputer-full`; each exits 0 with `Flash complete.`; after each, `python3 tools/dbt.py shell run "ps" --usb 3-2` answers within 60 s with no hand reset; then `tests/board/smoke.yaml --usb 3-2` passes. If a run wedges, the Builder records the esptool output and STOPS (no retry loop); the owner power-cycles the CardPuter by its switch.
- [ ] AC6 — Board run, T-Embed (`--usb 3-4`), **only after AC5 has passed**: `system flash --profile t-embed-default` 3/3 with the same checks, then `smoke.yaml --usb 3-4` passes.

D1b — `reboot download` through the shell

- [ ] AC24 — The cause of the unanswered `reboot download` on the CardPuter is stated with evidence (a captured transcript of what dbt sends and what the CDC port returns, and the code path that explains it). Fix it, with a host test or pytest that fails before and passes after. Board run: on the CardPuter, `system flash` reaches ROM download through `reboot download` (the output shows no 1200-baud touch), 3/3, inside AC5's runs. If the cause is outside this Files scope, stop and report it rather than widening the change.

D2 — poll stop

- [ ] AC7 — New host test in `tests/host/test_poll_shim.c`: a poll with `timeout 5000` whose select fails with `EINTR` while a stop is pending reaches the stop point after it; the recorded `wait_ms` total is ≤ `DUNEOS_STOP_SLICE_MS`. It fails on 456cebb6 (5000 ms recorded). `make -C tests/host test` passes.
- [ ] AC8 — A host test where select fails with `ENOMEM` and `timeout 700` still waits 700 ms in total, and with `-1` waits `DUNEOS_POLL_FAIL_WAIT_MS` (TWDT-01 cadence kept). `test_select_failure_waits_out_the_timeout` and its siblings use `ENOMEM`, not `EINTR`.
- [ ] AC9 — A host test: a stop arriving during an ENOMEM cadence wait of a `timeout 5000` poll reaches the stop point after at most one more `DUNEOS_STOP_SLICE_MS` slice.
- [ ] AC10 — New board script `tests/board/poll-stop.yaml`, run on the T-Embed (`--usb 3-4`) and the CardPuter (`--usb 3-2`), passes. Phase 1: `run -b poll_smoke`, sleep 7 s (inside a timed window), `kill poll_smoke`. Phase 2: after a reboot, `run -b poll_smoke`, sleep 18 s (the untimed wait), `kill poll_smoke`. Each phase has a `klog` step (`this_boot: true`) expecting `'poll_smoke' stopped at a safe point after ([0-9]|[1-9][0-9]|1[0-4][0-9]) ms`, with `forced after` in its `alerts_pattern`. The header states `poll_smoke` must be on the SD first. A pytest asserts both phases and both patterns.

D3 — POSIX-07 suite

- [ ] AC11 — `tests/board/posix-suite.yaml` starts, after `wait_prompt`, with one step listing the suite's SD location and expecting `\bposixts_<area>\.dap\b` per suite app. A pytest (`tools/dbt/tests/test_posix_suite.py`) asserts the names are exactly the `posixts_*` set of `apps/user/posix_suite/*/duneos.yaml`. It fails on 456cebb6.
- [ ] AC12 — The suite run steps (`SUITE_RUN_STEPS` in `tools/dbt/posix_inventory.py`, regenerated into `docs/dev/posix-conformance.md`) deploy every suite app with one existing command, `python3 tools/dbt.py buildall <sd>`. `python3 tools/dbt.py posix --check` and `test_wiki_is_product_docs.py` pass.
- [ ] AC13 — Board evidence on the T-Embed (`--usb 3-4`, `wifi_daemon` up), recorded with numbers in `project/roadmap/board-runs-pending.md`, attributing the 2592 B with at least: (a) a control window — `free`, sleep for the suite's duration, `free`, no suite app run; (b) `free` after each suite app (or each half by bisection); (c) `free` after a sleep longer than 2×`CONFIG_LWIP_TCP_MSL` of the built sdkconfig, after `posixts_sockets`.
- [ ] AC14 — Outcome of AC13: if a suite app or a kernel path keeps memory, it is fixed, with a host test or board-script step showing the loss before and gone after. If not, `posix-suite.yaml` takes its last `free` where AC13 shows the non-suite drift is excluded (e.g. after the settle sleep), and AC12 of `specs/SPEC-posix-07-conformance-suite.md` states what the 1 KiB bound excludes and why, citing the AC13 numbers; a pytest asserts the script matches that text. Either way the board run of `posix-suite.yaml` on the T-Embed then the CardPuter (`--usb 3-2`) shows every app's `POSIXTS-END` with 0 FAIL, the `free` within 1 KiB by the stated measure (with the control-window figure beside it), empty `/tmp` and `/sd/posixts` leftovers, `ps` with only services, and a clean klog.

D4 — board-script patterns

- [ ] AC15 — In `ledring.yaml` and `ledring-absent.yaml`, `expect_not` forbids only the verdict word (e.g. `\bBAD\b`). A pytest runs the `dbt.shell` step check of the `run ledbench ring` step against the 2026-12-21 output embedded as a fixture (including `ledring observers n=4 write=EBADF`): it passes; with one added `… lit=1 expect=3 BAD` line it fails.
- [ ] AC16 — A generic pytest over every tracked `tests/board/*.yaml`, read from the index: no `expect_not` regex of a step `search()`-matches the pattern text of an `expect` regex of the same step. It fails on 456cebb6 and passes after.
- [ ] AC17 — Board run: `tests/board/ledring.yaml --usb 3-4` and `tests/board/ledring-absent.yaml --usb 3-2` pass all steps.

D5 — repository hygiene

- [ ] AC18 — `git ls-files` lists no path matching `(^|/)\.harness/runs/`, and neither `tests/host/test_es8311_seq` nor `tests/host/test_ir_learn`.
- [ ] AC19 — `git check-ignore -q` succeeds for `apps/x/.harness/runs/a.log`, `tests/host/test_es8311_seq` and `tests/host/test_newname`, and fails for `tests/host/test_newname.c` and `tests/host/Makefile`.
- [ ] AC20 — A new pytest reads the git index only: it fails if `git ls-files -ci --exclude-standard` is non-empty, if a tracked path matches `(^|/)\.harness/runs/`, or if a tracked file under `tests/host/` has no extension and is not `Makefile`. It fails on 456cebb6 and passes after.

Gates and docs

- [ ] AC21 — `python3 tools/dbt.py test` is green; the pytest floor in `.github/workflows/ci.yml` goes up by the cases added.
- [ ] AC22 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `m5stack-cardputer` and `lilygo-t-embed-cc1101`. `DUNEOS_ABI_VERSION` not bumped.
- [ ] AC23 — `docs/dev/build-and-flash.md` (and `docs/user/flashing.md` where it describes the sequence) state the single-session rule on ROM ports and the failure message; `CHANGELOG.md` `## [Unreleased]` entry stating "ABI unchanged"; a MAIN-FIX-01 row in `project/roadmap/board-runs-pending.md` listing AC5, AC6, AC10, AC13, AC14, AC17, AC24; `ROADMAP.md` links this spec.

## Out of scope

bspgen-generated files, `boards/*/board.yaml`, profiles' `apps_flash`, any `init.yaml`; the ABI and `symbols.c`; the vfs wait core (`vfs_wait.c`, `vfs_dispatch.c`); `poll_smoke.c`; new dbt commands, new `dbt shell script` step kinds or fields; kernel watchdog changes for the ROM loader; `firmware/esp_hosted_slave_c6/dependencies.lock` and the root `dependencies.lock` stay tracked.

## Risks

- **Wedging a board.** A T-Embed wedge means disassembly (reset button under the battery). AC6 runs only after AC5 passes on the CardPuter, whose power switch recovers it. A partly written sysbin is fatal at boot, so the D1 message says a reflash is needed. Never retry a failed ROM write in a loop.
- **D1 cause is inferred.** If AC5 still fails with a single session, record the esptool output and stop rather than adding retries.
- **D2 regression.** Dropping the cadence for every failure would bring back TWDT-01's starvation; AC8 guards it.
- LEG-37: the kernel change alters what both boards link, hence AC10 and smoke on both boards before merge.
- **AC13 noise.** The control window (a) is mandatory before any conclusion.
- **Index-reading tests** read the git index: commit before running the gates. The root `conftest.py` refuses a test that opens an ignored path, so AC20 uses git commands only.
- Builders and verifiers never run `git reset`, `git restore`, `git checkout -- <path>`, `git checkout <rev> -- <path>`, `git stash` or `git worktree remove`.
- Board ports: the CardPuter is unplugged now and the Guition sits on 3-2. Check `/sys/bus/usb/devices/*/product` before any board step; the CardPuter rows wait until the owner plugs it back. Never touch the M5Stack Core on /dev/ttyUSB0.

## Decisions (orchestrator, 2026-12-22, defaults with no structural change)

- Q1: keep `firmware/esp_hosted_slave_c6/dependencies.lock` tracked (deliberate pin).
- Q2: deploy with the existing `dbt buildall <sd>` plus the AC11 preflight; no profile change, no new command.
- Q3: skip the staleness read on a ROM port, with one info line.
- Q4: no ROM-loader watchdog in this spec; recorded as a follow-up for the owner (kernel/architecture choice).
- Q5: no new `dbt shell script` field; numbers read from the transcript and recorded.
- Q6: 1 KiB, measured after the settle point chosen in AC14, the control-window figure recorded beside it.
- Q7: the owner asked why `reboot download` gets no answer: it is in scope as D1b / AC24, not deferred.
- Q8: AC5 covers both `cardputer-default` and `cardputer-full`.
- `dependencies.lock` changes during local builds: leave it modified and never commit it; never restore it with git (the guard ends the run).

## Board run findings 2026-12-22 (branch 413b7ce9) — to fix before delivery

Evidence: `/home/naej/repos/DuneOS.harness-wt/_tmp/boardruns-mainfix01-2026-12-22.md`.

- Passed: T-Embed kernel flash; AC10 `poll-stop.yaml` on the T-Embed 10/10 (`'poll_smoke' stopped at a safe point after 2 ms`, both phases, no `forced after`); AC17 `ledring.yaml` 5/5; Guition AC2 non-regression (`Flash complete.`, no ROM download) and `smoke.yaml` 8/8.
- **G1 — AC13/AC14 memory kept by suite apps (T-Embed, internal free).** Control window: 242535 → 242535 after 45 s idle (drift 0). Per app: `posixts_spawn` −1152, `posixts_fdio` −580, `posixts_sync` −340, `posixts_threads` −240, `posixts_timeconv` −112, `posixts_signals` −112 (`posixts_mathatan` −528 came back after the next app). About 12.5 KB over the suite. After `posixts_sockets`: −10156, and only +204 after 130 s (> 2× `CONFIG_LWIP_TCP_MSL` = 60000 ms). With drift 0, these are losses: AC14's first branch applies — find what each app's run keeps (kernel path, socket/lwIP state, thread or fd records, pool not returned), fix it, with a host test or board-script step showing the loss before and gone after. If part of the sockets figure is lwIP state that is designed to persist (for example a pool sized at first use), prove it with numbers (a second run of `posixts_sockets` must not lose it again) and state it in the spec.
- **G2 — `posixts_ifaces.dap` still missing on the SD:** the AC11 preflight caught it (good). Deploy the suite as AC12 decided (`python3 tools/dbt.py buildall <sd>`, or the board's MTP deploy path) before the run; the Builder does that itself.
- **G3 — `poll_smoke` logs `leaked 1 fd(s) - reclaimed` on every kill**, even when the stop is at a safe point. Find which fd is left open on the stop path (the app's or the kernel's), and fix it so a stop at a safe point leaks nothing; the poll-stop script gains `leaked` in its alerts pattern.
- **G4 — Guition: after `flash kernel`, the USB-Serial-JTAG port re-enumerated as /dev/ttyACM2 and `system flash --port /dev/ttyACM1` failed**; the second try on ACM2 worked. Make `system flash` follow the same board when its port name changes after a kernel flash (by USB path or serial number), or say clearly which port to use; host test with a fake listing.
- Board for these runs: the T-Embed (3-4) with **kernel-only** flashing until AC5 has passed on the CardPuter (the CardPuter is unplugged for now; its rows wait). Never `system flash` the T-Embed before AC5. The Guition (3-2) may be flashed fully. Never touch /dev/ttyUSB0 (M5).

### Handled (cycle after the 2026-12-22 board runs; code and host gates only, the board re-runs are `Delivered when:`)

- **G1 — found by reading, fixed in part.** (a) `PTHREAD_MUTEX_INITIALIZER`, `PTHREAD_RWLOCK_INITIALIZER` and `PTHREAD_COND_INITIALIZER` objects get their kernel-heap object at the first lock, and an app that never destroys them kept it for ever (`posixts_threads` has two static mutexes and a static cond, `posixts_sync` a static rwlock: the -240 and -340). Fixed: every app-facing mutex, rwlock and cond call records what it creates by handle (`lazy_sync.c`, wrappers in `symbols.c`, the same wrappers in the API table for libdune's `pthread_mutex_*`), and the supervisor destroys what is left after `threads_reap` (`lazy_sync_reap`, debug line) - unless `threads_reap` stopped a thread by force: ESP-IDF's `pthread_rwlock_destroy` and `pthread_cond_destroy` take an internal lock with no timeout and have no try variant, so a thread deleted holding it would block the supervisor for ever; those records are dropped and the objects leaked with one `klog_w`. The records are capped at `DUNEOS_LAZY_MAX` (96) so the scan inside the critical section stays short; an object past the cap is not recorded. (b) A joinable thread stopped with its app left its `join_rec_t` on the list for good; the owner's release now frees it. Host test `tests/host/test_lazy_sync.c` (registry model, its bound of 96 records, the reap decision `duneos_lazy_reap_action`; the glue in `symbols.c`/`supervisor.c` that calls them is kernel code and covered by pytest text checks and the board run, which alone proves "loss before, gone after"), pytest `test_every_app_mutex_entry_point_records_what_it_makes`. (c) Believed not a leak, pending the second-run numbers of `posix-rerun.yaml`: the supervisor's slot list only grows to the peak of concurrent apps (a `posixts_spawn` child needs a slot: -1152 is about two slots of 608 B each plus heap overhead, taken once; lock-free walkers forbid freeing them); the TCP/IP stack and radio state `posixts_sockets` starts once, with only TIME_WAIT PCBs (+204 after 130 s) returning. (d) Not located from the code: `posixts_fdio` -580, `posixts_timeconv` and `posixts_signals` -112 each (no kernel allocation on their paths was found). `tests/board/posix-rerun.yaml` (the one script; it reboots, then runs every keeper twice) runs every keeper again with `free` between: a loss only after the first run is first-use state, a loss at each run is a leak still to find. The board run decides (a), (c), (d).
- **G2 —** the deploy is AC12's `python3 tools/dbt.py buildall <sd>` (it builds every `apps/user/posix_suite/*` app, `posixts_ifaces` included) and the AC11 preflight of `posix-suite.yaml` catches a missing one. For the owner's run: `buildall <sd>` first, then `posix-suite.yaml`.
- **G3 —** nothing leaked: `poll_smoke` is stopped inside `poll()` holding `/dev/input/event0`, and the safe point ends the task from the wrapper, so it cannot `close()`; the supervisor's reclaim is the designed teardown. It now logs a debug line `stopped holding N fd(s) - reclaimed` for a stop at a safe point (`duneos_supervisor_fd_reclaim_log_level`, host test `test_fd_reclaim_log_level`); `leaked` stays a warning for an app that ends on its own or a forced stop, and `poll-stop.yaml` has `leaked` in its alerts pattern.
- **G4 —** `resolve_port` refuses an explicit `--port` that is not attached while Espressif ports are (naming each by tty, by-id and USB path, with no `--usb` option in the message; `dbt shell` never takes this refusal, so a reboot that drops the board from the listing is retried until its budget ends); tests in `test_serial_ports.py`. It does not guess which board moved.
- Open from verifier round `.harness/runs/verifier-42-1.md` (2026-12-22): (1) `supervisor.c` must not destroy an app's recorded mutexes/rwlocks/conds after a forced stop or crash of its task if that can block on a lock the dead task held — prove it cannot, or skip/leak with a `klog_w`; (2) the stale-`--port` refusal in `serial_ports.py` must name an option the command accepts; plus its four minor issues. No `.knowledge/*` files in commits.

Known limits (G1): a joinable thread that ends on its own and is never joined or detached keeps its join record (struct plus semaphore) until the process ends, as does a record claimed by a joiner that is deleted mid-join; only a thread stopped with its app is reaped. The lazy-sync registry holds at most `DUNEOS_LAZY_MAX` (96) records across all apps; past it an object is not recorded, stays lost when its app ends, and the kernel logs one warning per object.
- `test_bala_run` (host) passes on main 63e7185d (58 checks, 0 failed, orchestrator 2026-12-22) but failed at lines 175/184/189 in round 2 of this branch: find whether the branch causes it or it is flaky, and fix the cause. The `.knowledge/` restore to main's version is accepted. Never run git restore/checkout of paths by any route, subprocess included.
