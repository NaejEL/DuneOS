# SPEC — STOP-FORCE-01: a forced stop never deletes a task inside the kernel, and a kernel abort leaves its text

Status: APPROVED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/supervisor_policy.c, kernel/duneos_kernel/src/thread_reg.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/api.c, kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/src/liveness.c, kernel/duneos_kernel/src/liveness_guard.c, kernel/duneos_kernel/src/vfs/**, kernel/duneos_kernel/src/drivers/**, kernel/duneos_kernel/src/**, kernel/duneos_kernel/include/duneos/**, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/Kconfig, kernel/duneos_boot/**, arch/xtensa_esp32s3/hal/hal_wifi*.c, arch/xtensa_esp32s3/hal/hal_lwip*.c, arch/xtensa_esp32s3/hal/lwip_start_idf.c, tests/host/**, tests/board/stop_force_01.yaml, tests/board/stop_force_01_peer.yaml, tools/dbt/tests/**, .github/workflows/ci.yml, boards/*/ram_budget.yaml, docs/adr/060-stop-is-a-request.md, docs/dev/kernel-internals.md, docs/dev/adding-a-driver.md, docs/dev/networking.md, project/port-inventory.md, project/roadmap/board-runs-pending.md, ROADMAP.md, CHANGELOG.md, specs/SPEC-stop-force-01.md, .knowledge/**, tests/board/**, project/**, docs/dev/**
Depends on: `train/2026-12-24` (cded498b) or main once it is merged. WIFI-BLOB-01 edits `hal_wifi.c` too: do not run both at once.
Delivered when: the verifier approves AC1-AC13 AND, before merge, the orchestrator's board runs AC14-AC17 pass and are recorded (LEG-37).

## Context

**The crash** (T-Embed, 2026-12-24 01:24:56, `_tmp/br/train/te-kernel-log.txt:325-334`): `iw dev wlan0 disconnect`, `stop wifi_daemon`, `WiFi driver released`, `forced after 1000 ms, no safe point`, then `kernel exception cause=0 pc=0x4037ec3c`. That address is the `ill` of `panic_abort`.

**Why the stop was forced**
- An idle daemon sits in `duneos_recv(…, 5000)`, one unsliced queue wait that a stop does not wake. `DISCONNECT` restarts that wait, so a stop just after it always misses the 1000 ms grace.
- NET-RAM-04 AC20 left this open (11 stops of 20 forced on the Core and the CardPuter).
- The radio release is not the cause. It runs after the delete, in the supervisor task, so it should not count against the grace.

**Is there a fresh chance when a section closes?** Yes, for the app's own task: `io_leave` is a safe point (`supervisor.c:1112`). Four gaps remain:
- **Decision and delete are apart.** The timer reads `io_depth` (`:999`) and posts a message; the supervisor deletes later (`:1254`) without looking again. If it was busy (a radio release, a thread reap), the app may have entered a new section.
- **The bound still deletes.** Past `DUNEOS_STOP_DEFER_MAX_MS` (4000 ms), `duneos_supervisor_stop_force_allowed` allows the delete inside the section.
- **Threads have no section.** `io_depth_add` (`:1094`) finds only slot tasks. `threads_reap` (`:2442`) deletes a thread 50 ms after asking, wherever it is.
- **A lost message is final.** `stop_forced` is set before a zero-timeout post (`:1001-1005`). A full queue loses the stop for good.

**Who takes this path.** Stop and restart by name, `kill`, Ctrl-C and the child of a dead parent all go through `slot_request_stop` and the same timer. The app watchdog (125) is deleted with no section check. Threads take the shorter path above.

**What no section covers today**

| Call | What a delete leaves behind |
| --- | --- |
| `getaddrinfo` (`vfs_socket.c:762`) | A request on a freed stack and a freed semaphore, used by lwIP later. |
| `duneos_wifi_scan`, `_survey` (up to about 5 s) | The WiFi task signals a freed per-thread semaphore (`esp_adapter.c:198-232`); the record buffer leaks. |
| `duneos_wifi_init`, `_sta_connect` (30 s wait), `_sta_disconnect`, `_ap_start`, `_ap_stop` | A half-built driver, an AP stuck in `AP_BUSY`, or the radio library's own lock. |
| `netdev_stack_start` (`netdev.c`) | `s_starting` stays true and every later start loops for ever. |
| lwIP socket calls (`lwip_socket`, `bind`, `sendto`, `close`…) | The same request-on-stack pattern, for microseconds. |
| Calls on `/`, `/data`, `/tmp`; path calls on `/sd` | The LittleFS, tmpfs or FAT mutex owned by a dead task: every later access blocks. |
| Framebuffer and other driver calls outside `drv_spi`, `drv_ledstrip`, `drv_shot` | The driver's mutex. |

`netdev_call` and `hal_lwip_dhcps.c` are already safe. They keep the request in kernel-owned memory, and `hal_lwip_dhcps.c:8-16` describes this very hazard.

**Which abort**, ranked. `CONFIG`-default asserts; IDF paths under `components/`:

| # | Candidate | For | Against | What would tell |
| --- | --- | --- | --- | --- |
| 1 | An expired lookup signals a freed semaphore: `dns_check_entry` → `lwip_netconn_do_dns_found` (`lwip/src/api/api_msg.c:2200`) → `sys_sem_signal` (`port/freertos/sys_arch.c:132`) → `queue.c:936` or `:937`, or an assert of `spinlock.h` | The daemon retries SNTP about every 30 s while unsynced. The peer AP announces itself as DNS server and nothing answers, so a lookup lasts about 7 s. The reset came within 5 s of the stop | An earlier T-Embed run (`te3-load.log:861`) shows the same log without a crash. Freed memory does not always assert | Task `tiT`. The daemon's file log has no `user disconnect` line for that session |
| 2 | The same lookup corrupts the heap: `api_msg.c:2210` writes through `msg->err` into the freed stack, and a later TLSF check fails | Same cause, same fix | None | Any task, a heap assert |
| 3 | A WiFi API call was cut and the WiFi task signalled a freed semaphore | Same class | The release that followed went through the same API without blocking, and the WiFi task was gone by then | Task `wifi`. The file log ends with `user disconnect` |
| 4 | A mutex owned by the deleted task (`tasks.c`, priority inheritance) | Possible for `/tmp`, `/data`, `/sd` | The usual result is a hang, not an abort | The assert names `tasks.c` |

**Why the text was lost.** `app_exception_handler` (`supervisor.c:821-848`) prints cause and pc, finds no previous handler, and calls `esp_system_abort`. That raises a nested exception, and the handler spins until the interrupt watchdog resets the board. ESP-IDF's panic handler never runs, `g_panic_abort_details` is never printed, and the next boot blames the interrupt watchdog.

## Scope

1. **One rule.** The kernel deletes an app's task or thread by force only when it is in app code, or in a wait that owns nothing another task will use. This covers stop, restart, kill, Ctrl-C, a dead parent's child, the app watchdog and the thread reap.
2. **Coverage.** Every exported call that can take a kernel, file system, lwIP, radio or driver lock, or hand its memory to another task, runs in a kernel section, for tasks and threads alike. Each export of `symbols.c` and each field of `duneos_api_t` is declared as `section`, `wait` or `pure`, and a test enforces it.
3. **Decision at the delete.** The section check happens under the lock that section entry takes, immediately before the delete, which follows in the supervisor task: the task is stopped first (OSAL clause C20, OSAL-05) and checked again once stopped, then resumed or deleted; nothing relies on where it runs (the first delivery did, through the core 0 pinning). The threads' claim and commit are one step under the registry lock; the stop and the delete follow outside it (OSAL-05). A task found inside a section stays pending and is looked at again. A force that could not be posted is retried.
4. **Bound.** A section that outlives a stop is never cut. `DUNEOS_STOP_DEFER_MAX_MS` becomes the time without progress after which the liveness guard reboots the board and names the app (Q1). An SD command or a flash operation that completes counts as progress.
5. **Waits that see a stop**
   - `duneos_recv` is woken by a stop, with no periodic wake-up of an idle daemon.
   - `getaddrinfo` keeps its request in kernel-owned memory. A stop abandons it, and a late answer touches nothing of the caller. A handled signal does not end the lookup, as on Linux.
   - The association wait of `duneos_wifi_sta_connect`, `duneos_netif_wait_ip` and `duneos_child_wait` end at a stop.
   - The waits listed in ADR 060 keep their behaviour.
6. **Kernel abort report (Xtensa).** On the first entry the ring gets the abort text (or cause, pc and vaddr), the task name, the core and a short backtrace. The board then resets at once, and the next boot reports a panic.
7. **Documentation.** An ADR 060 addendum corrects the `duneos_recv` statement everywhere it appears. `adding-a-driver.md` states the section rule.

**RAM budget**
- At most 8 B more per app slot (608 B today) and 8 B per app thread.
- At most 64 B of `.data` + `.bss`.
- 0 B resident for DNS; at most 256 B of kernel heap per lookup in flight, returned when lwIP drops the request.
- No new task and no larger stack.

## Acceptance criteria

- [ ] AC1 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for m5stack-cardputer, lilygo-t-embed-cc1101, m5stack-core, guition-jc4880p443c and kincony-A16. `python3 tools/dbt.py buildall` passes. `DUNEOS_ABI_VERSION` and the exported names are unchanged.
- [ ] AC2 — `tests/host/test_svc_policy.c`: a force is refused inside a section whatever the time elapsed; past the bound without progress the verdict is "liveness", never "delete"; progress restarts the bound; code 125 obeys the same rule. The first assertion fails on today's code (`:329` asserts the opposite).
- [ ] AC3 — A host test of the shipped decision code covers a task that enters a section between the timer's decision and the delete: it is not deleted and its stop completes at the section's end. It also covers a refused post: the force is posted on the next tick. Both cases fail on today's logic.
- [ ] AC4 — `tests/host/test_thread_reg.c`: a thread inside a section is never handed out as a victim. It becomes one, or leaves by itself, once the section closes. The case fails today.
- [ ] AC5 — A host test compiles the shipped `duneos_recv` wait. A stop during a 5000 ms wait returns within 100 ms, with an empty mailbox and with a full one. An idle 5000 ms wait wakes once. A message that arrives with the stop is not returned as a corrupt message. The first case fails today.
- [ ] AC6 — `tests/host/test_vfs_socket.c`, with a fake lwIP that never answers:
  - a stop ends `duneos_sock_getaddrinfo` within 100 ms;
  - the answer delivered after the caller's stack and semaphore are poisoned touches neither (run under AddressSanitizer);
  - 20 abandoned lookups return every byte once answered;
  - success, failure, numeric host, NULL host and a handled signal keep today's results.

  The first two cases fail today.
- [ ] AC7 — `tests/host/test_drv_wifi.c`: every `hal_wifi_*` call made for an app happens inside a section. A stop during the association wait returns within 100 ms with the attempt cancelled and `s_inflight` back to 0. A stop during a survey deletes nothing and completes when the survey returns. The first two cases fail today.
- [ ] AC8 — `tools/dbt/tests/test_kernel_sections.py` fails when an export or API field has no class, when a `section` entry does not go through a section, and when supervisor code deletes a task without the check. Each failure is proven on a copy in `tmp_path`. No `/`, `/data`, `/tmp`, `/sd` or socket call is classed `pure`.
- [ ] AC9 — A host test of the pure report formatter checks: abort text, task, core and backtrace on lines of at most 200 characters and 600 B in all; a NULL text; a text with no end within 200 characters; a stack pointer outside RAM ends the backtrace. The handler allocates nothing and takes no lock (read in review).
- [ ] AC10 — `objdump` of the CardPuter and T-Embed kernels shows that the first-entry path reads `g_panic_abort_details` and reaches a reset without a second `esp_system_abort`.
- [ ] AC11 — The builder records in this spec `size` before and after for the five boards, `sizeof(app_slot_t)`, the size of the thread record and the DNS request size. They stay within the RAM budget, and `ram_budget.yaml` rows that quote the slot size are updated.
- [ ] AC12 — ADR 060 has the addendum (rule, bound, table of classes, the `duneos_recv` correction). `docs/dev/kernel-internals.md` and `docs/dev/adding-a-driver.md` describe sections in product terms, and `test_wiki_is_product_docs.py` passes. ROADMAP and CHANGELOG are updated.
- [ ] AC13 — `python3 tools/dbt.py test` passes on the committed tree. The CI count floor is raised by the number of pytest cases added. Both board scripts parse (`tools/dbt/tests/test_shell_script.py`).

**Board runs (orchestrator; CardPuter and T-Embed, each once as the peer)**

- [ ] AC14 — Confirming the cause. `tests/board/stop_force_01.yaml` runs once on the image flashed today, before any new flash. A reset confirms the class; its absence is recorded and does not block.
- [ ] AC15 — `stop_force_01.yaml` passes on both boards with the fix. `stop_force_01_peer.yaml` offers the open network `net-ram-peer`, whose DNS never answers.
  - Setup: write a marker file in `/tmp` (a reset erases it).
  - 30 cycles, ten each with a wait of 3, 5 and 8 s after the connect command: `run -b wifi_daemon`, sleep 2, `iw dev wlan0 connect net-ram-peer`, wait, `iw dev wlan0 disconnect`, `stop wifi_daemon`, sleep 12 (longer than a lookup), read the marker.
  - 10 cycles that stop the daemon during `iw dev wlan0 scan` run in the background, and 5 that interrupt `ping pool.ntp.org` after 1 s.
  - A `klog` step inside every cycle, because the ring holds about three. It fails on `forced after|kernel exception|kernel abort|nested exc|assert|abort|panic|backtrace|liveness|watchdog|corrupt|alloc failed`.
  - The script fails when the marker is gone. `run -b wifi_daemon` succeeds in every cycle.
- [ ] AC16 — On both boards, `cat /proc/meminfo` after cycles 5 and 30 differs by less than 1 KiB. A `stop` of the idle daemon logs a safe point under 200 ms. `ram05_flash_load.yaml`, `net_ram_down.yaml` and `poll-stop.yaml` pass, and the boot-stack margin stays at least 844 B over three boots.
- [ ] AC17 — With a T-Embed build that enables the existing test-hook option, a deliberate abort in a kernel task reboots the board. The next `klog` shows its text, task and backtrace, and `previous reset:` says panic. The release build has no hook.

## Out of scope

- The ABI, `libdune/**`, `sdk/**`, app sources (`wifi_daemon` included) and bspgen-generated files.
- Raising `DUNEOS_STOP_GRACE_MS`, or moving the radio release out of the supervisor task.
- ESP-IDF sources; vendoring lwIP; replacing the radio's event loop (WIFI-BLOB-01).
- The abort report on RISC-V: the Guition does not use this handler, and its ring is not in RTC memory.
- Objects an app shares between its own threads: they are leaked with one log line, as today.

**Builder rules.** Never open a serial port. No `git reset`, `restore`, `checkout -- <path>`, `stash` or `commit --amend`. No worktree or build under `/tmp`. Never commit `dependencies.lock`. Every cycle runs with `--no-ship`. Commit before running the tests that read the git index. Do not read `build/` or `managed_components/` around the guard.

## Risks

- **A reboot replaces a delete.** Where a stuck section was cut after 4 s, the board now reboots by name. A section wrongly placed around a long wait would reboot a healthy board; AC8 and the progress rule guard this.
- **Sections around waits.** A wait inside a section that ignores the stop holds the stop until the bound. Each `wait` entry needs its host case.
- **Cost per call.** Section entry takes a spinlock and walks the slot list. Measure 10000 small writes to `/dev/null` before and after, and record the result.
- **Second core.** App threads may run on core 1. The check must hold the lock that entry takes, and the task must be stopped before it, or the race remains (OSAL-05).
- **The supervisor waits for threads.** While an app's thread finishes its section, other exits wait too.
- **Report in a damaged state.** The handler runs on the faulting task's stack. Keep its frame small and validate every backtrace pointer.
- **Unproven assert.** If AC14 does not reset and AC15 later does, the new report names the cause. The class fix stands in both cases.

## Open questions

- Q1 — Bound without progress before the liveness reboot: (a) 15 s; (b) keep 4 s; (c) 30 s.
  Default: (a). A passive survey takes about 5 s and `netdev_call` may wait 5 s, so (b) would reboot healthy boards.
- Q2 — A stop during a scan: (a) it completes when the scan ends, about 5 s at worst; (b) the scan is cancelled through ESP-IDF's scan event.
  Default: (a). It is safe with no new event path, which WIFI-BLOB-01 would remove.
- Q3 — A CPU fault or stack overflow while the task is inside a section: (a) kill the app as today and log that it died inside the kernel; (b) reboot.
  Default: (a). A faulting task cannot finish its section, and (b) would let one bad pointer reboot the board. The log line shows whether (b) is needed.
- Q4 — How the kernel knows a task is inside: (a) declared sections with an enforced list; (b) read FreeRTOS's count of held mutexes at the delete.
  Default: (a). (b) misses semaphores and requests on the stack, which is this crash, and reads a private field behind the OSAL.
- Q5 — Depth of the backtrace: (a) 8 frames; (b) 16.
  Default: (a). It costs about 180 B of the 7680 B ring.

## Orchestrator notes

- Every question keeps its default. This fix blocks the merge of the train, so keep to the scope: no refactoring beyond it.
- AC14 is being run by the orchestrator tonight; its result does not change the design.
- Board scripts of this branch: the base still has `run` and `wifi_daemon`; the next train renames both, so keep every such name in the YAML files, not in Python or C.
- RAM is the owner's first priority: record the bytes per app slot and per thread, and the kernel's static bytes, on the CardPuter and the M5Stack Core.
- **Shared build queue.** Several cycles work on this PC (8 threads, 15 GB). Kernel builds, `dbt test`, `buildall`, `system build` and full host-suite runs wait by themselves for one of two slots, then run on 4 threads at low priority; type them as usual (`python3 tools/dbt.py test`). Waiting several minutes is normal, so use a long timeout or the background, one heavy job at a time per cycle, and none for a check a single test file can answer.
- `TMPDIR` is set to a folder on the disk; never write to `/tmp`, no worktree or build there.
- **No board**: never flash, never open a serial or MTP port, never call esptool. Board criteria become rows of `project/roadmap/board-runs-pending.md`, run later by the orchestrator; the Verifier judges the rest, and that the board scripts exist.
- Tests read the git index: commit, then run the gates. Restore a file with `git show <rev>:<path> > <path>`; `git checkout -- <path>`, `git restore`, `git reset` and `git stash` stop the cycle. Leave no background test run behind.
- `docs/` is product documentation in English: no ticket ID, phase or board run in it. The repository is public: no SSID, password or real MAC address anywhere.

## If this cycle starts again

It may be cut by a time limit; its work is then in the tree. When `.harness/runs/` already holds `builder-*.md` or `verifier-*.md` at the start, read them first and close every finding still open instead of starting over.

## Orchestrator note, 2026-12-24 04:55

- The toolchain is on PATH now: call `xtensa-esp32s3-elf-size` and `xtensa-esp32s3-elf-objdump` by their bare names, never by a path.
- Remaining before the Verifier: AC10 and AC11, and one full `python3 tools/dbt.py test` on the committed tree. `test_dap_section_gc.py` and `test_posix_inventory.py` fail in a worktree that never built an app, because the app-libc cache is missing: run `python3 tools/dbt.py buildall` first.
- Kernels of the other boards (T-Embed, M5 Core, Guition, kincony-A16) are built by the orchestrator after approval, not by this cycle.

## Earlier run

This cycle was cut by a time limit, its work is in the tree. Before anything else read the reports named here and close every finding still open; do not start over.

- .harness/runs/cut-1224-0454/ (builder-1.md )

## AC11 measurements (m5stack-cardputer kernel, builder, 2026-12-24)

- CardPuter, base cded498b against 7414b3ea, same ESP-IDF 6.0.1 (`xtensa-esp32s3-elf-size -A duneos.elf`, orchestrator): `.dram0.data` 21845 and 21845; `.dram0.bss` 37832 and 37848 (+16 B); `.iram0.text` 56423 and 56423; `.flash.text` 908922 and 913942 (+5020 B); `.flash.rodata` 187228 and 187516 (+288 B). The static internal RAM grows by 16 B. The other four boards are built by the orchestrator before the board run.
- `sizeof(app_slot_t)`: 608 B (read from DWARF), unchanged, so the `ram_budget.yaml` rows quoting 608 stay correct.
- Thread record (`duneos_thread_reg_node_t`): 24 B, 4 B more than the 20 B of the base (one `uint32_t depth`), within the 8 B bound.
- `dns_req_t`: under 256 B (128 B name + semaphore, state, flag, type, address), kernel heap per lookup in flight, freed when lwIP drops the request; 0 B resident.

## Fix round 2 (builder, 2026-12-24)

- m5stack-cardputer kernel after round 2: text 984584, data 209349, bss 2118668 (dec 3312601), no new compiler warning. `.data` and `.bss` are unchanged from round 1 (the new code adds no static). `sizeof(app_slot_t)` stays 608 B.
- `duneos_thread_reg_t` gained one `uint32_t activity` (4 B, one registry in the kernel): within the 64 B static budget.
- AC1 and AC11 for lilygo-t-embed-cc1101, m5stack-core, guition-jc4880p443c and kincony-A16, the T-Embed `objdump` of AC10, the "before" size of all five boards and the M5 Core per-slot and static bytes are not measured by this cycle: `python3 tools/dbt.py flash kernel` has no board option (it reads `.duneos_board`, which this cycle must not edit), and the base kernel needs a second worktree. They stay with the orchestrator.

## Fix round 3 (builder, 2026-12-24)

- The activity mark moved from the registry to each thread record (`duneos_thread_reg_node_t.activity`, summed per (slot, gen) by `duneos_thread_reg_activity`), so another app's busy thread cannot hold off the no-progress bound. The thread record is now 28 B, 8 B more than the 20 B of the base (`depth` and `activity`), at the 8 B bound; `duneos_thread_reg_t` is back to its base size. This supersedes the 24 B and the registry `activity` figures above.
- The devfs backend keeps `.waits = true`: a blocking `/dev` read waits outside any section; the driver's read after the readiness hook, and its write, are sections opened by `devfs_read` and `devfs_write`.
- AC11, CardPuter "before" size: not recorded. The orchestrator measures it, with the "before" sizes of the other boards, by building the base commit before merge.
- Cost per call (Risks): not measured. A host micro-benchmark would time the host's spinlock and a short list, not the ESP32-S3's, so it would say nothing about the board. The 10000 small `/dev/null` writes, before and after, are left to the board run.
- .harness/runs/cut-1224-0854/ (builder-1.md builder-2.md verifier-1.md verifier-2.md )

## Fix round 4 (builder, 2026-12-24)

- `/dev/shellpipe` writes no longer run in a section: `duneos_dev_driver_t.write_waits` (set by the shell pipe, whose relay wait cannot end at a stop) makes `devfs_write` open none, so a stop of a pipeline producer whose consumer is idle is deleted after the grace as before, not refused until a liveness reboot. Host case `test_a_write_that_waits_for_a_peer_runs_outside_a_section`.
- `input_read`, `ir_read` and `sg_read` wait on their semaphore in 100 ms slices and return `EINTR` at `duneos_supervisor_stop_pending()`; the other readable drivers (`kmsg`, gpio v2) never block in `read`.
- AC11, m5stack-cardputer kernel after round 4: text 984700, data 209413, bss 2118668 (dec 3312781); data +64 B is the new `write_waits` field in the const driver structs. The "before" size is NOT recorded: a second worktree of cded498b was created under `_tmp/wt/sf01-base`, but copying `.duneos_board` and `.duneos_idf` into it was denied (outside this cycle's working directory), so the base kernel could not be built. Deferred to the orchestrator before merge, with the 8 B static estimate; the empty worktree `_tmp/wt/sf01-base` is left for the orchestrator to remove (`git worktree remove` was refused by the guard).

### Second round, dd4f16a7 against cded498b (orchestrator, same ESP-IDF 6.0.1, `size -A duneos.elf`)

| Board | `.dram0.data` + `.dram0.bss` | `.iram0.text` | `.flash.text` | `.flash.rodata` |
|---|---|---|---|---|
| m5stack-cardputer | +32 B | 0 | +6316 B | +304 B |
| lilygo-t-embed-cc1101 | +48 B | 0 | +6248 B | +304 B |
| m5stack-core | +24 B | 0 | +5836 B | +272 B |
| guition-jc4880p443c | +32 B | 0 | +5850 B | +264 B |
| kincony-A16 | +48 B | 0 | +5688 B | +256 B |

## Fix round 5 (builder, 2026-12-24)

- Infrared and sub-GHz transmissions go back to one start of the whole frame, as the base did: no pieces, no word limit. `duneos_hal_ir_tx_send` and `duneos_hal_rf_tx_send` take a `duneos_hal_tx_wait_t` and wait in 50 ms slices; each slice calls `duneos_tx_go_on` (progress, then false once a stop is pending or overdue). A cancelled frame is stopped with `rmt_disable()` (the interrupt is silenced before it returns, so nothing reads the caller's buffer afterwards, and the line is parked at the end-of-transmit level, low), the in-flight transaction is recycled and the channel enabled again; the write returns `EINTR`. A failed transmission returns its error. The carrier is the RMT's, so it stops with the frame; the CC1101's own state is the app's. Checked on the host by `tests/host/test_hal_ir_tx.c`, which compiles the shipped `hal_ir.c` over a model of the RMT driver. NOT run on a board.
- An app that ignores a delivered stop (SIG_IGN, a handler that returns) while it keeps calling the kernel is ended at the outermost section end when the grace of its stop is over or its watchdog is due: the timer's per-slot step `slot_watch` is shared, so the forced exit it posts is the one the timer would have posted. Static checks in `test_kernel_sections.py`.
- The console passthrough: its write runs in a section. Its read is back to what the base does (no section, no readiness wait, the caller's `O_NONBLOCK` untouched): fd 0 on a board with no console driver answers `select` with `EINTR` at once, so a sliced read made every poller of stdin spin. `test_a_console_read_reaches_the_backend_once_as_the_caller_set_it` keeps it so. The `whole_path` flag exempts a backend's read, not its write, from a section.
- `getaddrinfo` keeps the addresses of the resolver's answer and builds the lwIP result itself (`gai_build`); lwIP is never asked a second time for a name.
- The accept claim: one accepting thread at a time checks that a connection is queued and takes it, so a second thread on the same listener never calls `lwip_accept` on an empty queue inside the section (`test_two_accepters_never_wait_inside_lwip_for_the_connection_the_other_took`, which fails without the claim).

### Cost of a section on a board (to measure at the board run)

A section is one `osal_critical_enter`/`exit` pair taking the slot lock twice (enter and leave), a scan of the slot list and a depth counter. The board script measures it with a test app that times, with `clock_gettime(CLOCK_MONOTONIC)`, 20000 calls of a section-free export (`getpid`) and 20000 of a cheap sectioned one (`lseek` on `/tmp`, then `stat` of `/`), on a board with the app at its normal priority and no other app running. The report is three numbers: microseconds per call of each, and their difference, which is the cost of one section. No threshold is set here: the owner judges the figure against the call rates of the apps that matter (a display app at 30 frames per second makes tens of calls per frame).
