# ADR 060 — A stop is a request, completed at a safe point; the kernel owns select registrations

**Status:** Proposed · 2026-12-16 — accepted once TWDT-01's board run (spec "Board run") is recorded.

## Context

On the T-Embed, `stop launcher`, then `run -b` and `kill` of settings, wifi, snake and radar, then `start launcher`, reset the board on the task watchdog, three times. The chain, confirmed from the code and against ESP-IDF v6.0.1:

- A kill deleted the target task wherever it was. Every app spends most of its time in `select()` on its input fd, and the supervisor outranks it on core 0, so the kill almost always landed inside `select()`.
- devfs holds `DEVFS_MAX_SELECTS` (4) select registrations, freed only by `devfs_end_select` in the selecting task's own `esp_vfs_select` epilogue, which a deleted task never reaches. Each kill leaked one registration for good.
- With the table full, `devfs_start_select` fails and `esp_vfs_select` returns `-1` at once with `errno` `EINTR` (`vfs_calls.c`, the `start_select` error branch), without waiting.
- launcher, settings, wifi and wifiscan read `select() <= 0` as a timeout and `continue`: a priority-2 loop with no wait on core 0 starves IDLE0, and five seconds later the task watchdog resets the board.

## Decision

1. **The kernel owns the registrations.** The devfs select table is a pure module (`dev_select.c`); each entry records its owning task. After every `osal_task_delete()` in `supervisor_task` the supervisor reaps the deleted task's entries (`duneos_dev_select_reap_task`), whatever the exit: kill, Ctrl-C, crash, app WDT, stack overflow. A reaped entry is never notified again. The table stays at 4: only live selects count, and the first refusal of an exhaustion episode is logged with the holders' names.
2. **A stop is a request.** Stop and restart by name, `duneos_child_stop` and the stop of a dead parent's child mark the slot stop-pending and wake the task (a trigger on its select registration). The kernel wrappers behind `select`, `usleep`, `sleep`, `nanosleep` and `duneos_recv` are the safe points: a task with a stop pending leaves through `duneos_exit(0)` there, holding no driver lock and with no SPI transfer in flight. The stop's code (143 by name, 130 for Ctrl-C) stays in the child record, as before.
3. **Bounded fallback.** A task that reaches no safe point within `DUNEOS_STOP_GRACE_MS` (1000 ms, a define in `supervisor_policy.h`) is deleted as before; the WDT timer (500 ms period) notices, so the forced path takes 1.0 to 1.5 s. Crash, app-WDT and stack-overflow exits stay immediate. The decision is pure (`duneos_supervisor_stop_decide`).
4. **Apps do not spin on a select error.** `duneos_input_select` (`sdk/input/libinput_fd.c`) waits out the caller's timeout when `select` fails. Every app loop that read `<= 0` as a timeout uses it; `tools/dbt/tests/test_select_error_no_spin.py` refuses a raw `select(...) <= 0` in `apps/user` and `sdk`.
5. **Diagnostics.** The task-WDT ISR hook writes an RTC_NOINIT record (starved tasks, running task per CPU) that the next boot prints after `previous reset: task watchdog`. The supervisor logs how each stop ended: at a safe point after N ms, or forced after the grace period.

## Consequences

- No ABI change: the exported names and signatures are the same; they point at kernel wrappers. `DUNEOS_ABI_VERSION` is untouched.
- A kill is asynchronous for up to the grace period: `start <name>` right after `kill <name>` may answer "already running".
- Until VFS-NATIVE-01 S2, a forced delete inside `select` still leaked `esp_vfs_select`'s own allocations (a semaphore and per-VFS fd sets in the kernel heap), and one inside a display flush can leave the framebuffer mutex held. Both are now the exception; the forced-stop warning makes them visible.
- An app's pthreads are not stopped with it (the supervisor logs a warning when some are left). Out of scope here.

## Addendum — poll() is a safe point too

`poll()` (exported since ABI 8) is a translation onto `select()`: it runs the pending-stop check before and after the wait, so a task blocked in `poll()` is woken by the same trigger on its select registration and leaves through the same exit path. It shares the four devfs registrations with `select()`. When the `select()` under it fails at once, `poll()` waits out the caller's timeout (100 ms when it asked to block) before it returns `-1`, so a loop that reads `poll() <= 0` as a timeout does not spin either.

## Alternatives considered

- **Raise `DEVFS_MAX_SELECTS`.** Hides the leak and moves the cap; the first kill loop that outlasts it resets the board again.
- **Fix only the apps.** The kernel would still leak a registration per kill and deny select to every later app.
- **Make `esp_vfs_select` blocking when `start_select` fails.** It is ESP-IDF code; the failure is reported by design.

## Addendum — SHOTS-01: a forced stop waits out an I/O section on /sd

Board run, CardPuter: `kill snake` while `shot arm` was active was forced after 1000 ms (armed, snake spends its frame in `/dev/shot0` writes, each an SD write, and reaches no `select` in time). The delete landed inside the FAT write path; the next SD access found the command-stream lock (`s_sd_bus`, held per SD command in `sd_transaction_guarded`) or the FAT mutex owned by a dead task, and the `sd/xfer` liveness section the dead task had entered never ended: reboot, `previous reset: liveness watchdog, section 'sd/xfer'`. The hazard is general, not shot's: any app deleted inside `write`, `read`, `open` or `close` on `/sd`.

- **Kernel I/O section.** `duneos_supervisor_io_enter/leave` (per-slot depth). The read, write, open and close wrappers of the symbol table and of the API table open one when the fd (`sd_admin_fd_on_sd`) or path is on `/sd`; `/dev/shot0` opens one around everything it does on the card. While a slot is inside a section, the supervisor's timer does not force its stop (`duneos_supervisor_stop_force_allowed`), for at most `DUNEOS_STOP_DEFER_MAX_MS` (4000 ms from the request, under the 5 s `sd/xfer` liveness budget). `io_leave` is itself a safe point, after the locks are released.
- **Shot polls the request.** `shot_write` checks `duneos_supervisor_stop_pending()` between rows and returns `-EINTR`; the leave then exits the app at once, so an armed app stops at the request instead of at the deferral limit.
- **Why not a kernel copy and writer task (b).** It needs a buffer of an area's size (up to a full 64 KB frame on the CardPuter) or a queue, against about 25 KB of free heap there; the section costs 4 bytes per slot.
- **Not covered.** Path operations (`unlink`, `rename`, `mkdir`, `rmdir`, `readdir`, `stat`) are exported straight from the libc and take no section; they are short (one directory entry) and tracked in ROADMAP (SHOTS-01 follow-up). The limit past 4 s is a genuinely stuck card, which is the liveness watchdog's case.

## Addendum — VFS-NATIVE-01 S2: the waiters are the kernel's, and the leak is gone for /dev

devfs no longer registers with `esp_vfs`, so `select()` and `poll()` on a `/dev` or `/tmp` fd no longer go through `esp_vfs_select`. They wait on the native queues of ADR 062 (decision 5, stage S2): a waiter is a slot of a fixed table of 8 with one binary semaphore made at boot, owned by the selecting task. Consequences for the points above:

- Decision 1 holds, with the table moved: the supervisor still reaps after every `osal_task_delete()`, now by `duneos_vfs_task_reap`, and a reaped waiter is never notified again. `dev_select.c` and its four registrations have no caller.
- Decision 2 holds: a stop request calls `duneos_vfs_task_wake`, which wakes every waiter the task owns, whatever fds it watches, and the wait returns `-EINTR` to the select wrapper's stop point. A task in `poll()` is covered the same way.
- The consequence "a forced delete inside `select` still leaks `esp_vfs_select`'s own allocations" no longer exists for `/dev` and `/tmp` waits: a native wait allocates nothing, so a task deleted inside one leaves only a table slot, which the reap frees. A wait on a socket still goes through `esp_vfs_select` and keeps that leak until S3.
- A full table no longer makes `select` return at once with `EINTR`: a wait that finds nothing ready returns `-ENOMEM` (`ENOMEM`), one line in klog per episode (`select: no free waiter`), and `duneos_poll_run` and `duneos_input_select` wait out the timeout on it. The table is 8, twice the old 4.

## Addendum — DEVREAD-01: a blocking read() on /dev is a safe point

Board run 2026-12-17 (S2 build, both boards): `files` was stopped by force every time (`forced after 1000 ms, no safe point`, 3 of 3 on the T-Embed) and `snake` once on the CardPuter. Both spend their idle time in a blocking `read()` of `/dev/input/event0` (`duneos_input_read`), where the driver waited on its own FreeRTOS semaphore: no wait the stop could wake, no wrapper to complete it. `tone` and `poll_smoke` wait in `select`/`poll` and stopped at a safe point in 1 to 7 ms.

- **devfs waits for readiness on the native queue.** `devfs_read` of a driver that has a `readable` callback, on an fd without `O_NONBLOCK`, first checks `readable`; when it says no, the task registers a waiter on the fds naming that handle and blocks as `select()` does (rearm, check, block, loop). The driver's own notify (`duneos_dev_select_notify[_isr]`, unchanged) wakes it, and the driver is asked only once data is there, so its internal semaphore no longer blocks. Nothing is allocated; no ISR touches the heap.
- **A stop wakes it.** `duneos_vfs_task_wake` marks the waiter, the read returns `-EINTR` with no data, and the kernel's `read` wrappers (`symbols.c`, `api.c`: `duneos_read_safe_point`) call `duneos_supervisor_stop_point()` on `EINTR`: the app leaves through `duneos_exit(0)` there. A request made before the waiter existed woke nobody, so the wait looks at `duneos_supervisor_stop_pending()` once registered, as `select` does at its wrapper.
- **Unchanged.** A non-blocking fd goes straight to the driver (gpio, ir answer `EAGAIN` themselves). A full waiter table (8) degrades to the driver's own blocking, as before. Drivers without `readable` are not waited on here.
- **Drivers.** `input/event0`, `gpiochip0`, `ir0`: now wait on the queue (stop-aware). `shellpipe` (a child's stdin): the pull loop polls the stop request every 100 ms and returns `-EINTR`. `ttyUSB0` (CDC), `uart*`: each read is bounded at 100 ms and returns 0, so the caller's loop reaches a safe point on its own. `logic0`: a capture bounded by its own timeouts. `null`, `zero`, `klog`, `i2c-*`, `spi-*`: their `read` is synchronous; `fb0`, `dsp`, `shot0`, `sdctl`, `backlight0` have none.
- No ABI change.


## Addendum — POSIX-03: the waits of the thread and clock calls are safe points

Decision 3's list of safe points grows by the blocking calls an app's own task can sit in. All of them are the kernel's wrappers, reached from the export table and from `duneos_api_t` alike (`symbols.c`, `supervisor.c`):

- `pthread_cond_wait`, `pthread_cond_timedwait`, `sem_wait`, `sem_timedwait`, `clock_nanosleep`, and `sleep`, `usleep`, `nanosleep`: the wait is cut in slices of `DUNEOS_STOP_SLICE_MS` (50 ms) and `duneos_supervisor_stop_point()` runs between two slices, so a stop completes in at most one slice plus the grace of the slice's own wake-up. A relative sleep is measured on the monotonic clock, a `CLOCK_REALTIME` deadline is measured again after every slice, so a clock set during the wait is followed. A slice that times out inside a cond or semaphore wait is not a return: the wait resumes, and only the caller's own deadline gives `ETIMEDOUT`.
- `pthread_join`: ESP-IDF's join blocks on a task notification nothing can interrupt, so the kernel keeps a record per joinable thread an app creates (`supervisor.c`, `join_rec_t`) that the thread signals as its last act; the joiner waits on that in slices, and calls ESP-IDF's join only once the thread is done. A detached thread frees its record itself.
- Only the app's own task is sliced. A thread has no stop to notice and waits in one piece, as before. A mutex or rwlock wait is not a safe point: lock waits are short by design and leaving one gains nothing.
- The sleeps used to be plain `usleep` between two stop points, so a stop during `sleep(5)` was forced after the grace period; they no longer are.
- Threads are still not stopped with their app (Consequences, unchanged). The sync objects an instance leaves behind (cond, rwlock, mutex, a join record of a thread nobody joined) stay in the kernel heap.
- No change to the supervisor's grace period or to the forced path.


## Addendum — POSIX-04 (signals)

A signal is a stop request that carries its number (ADR 064). A registered handler runs at the safe point and the interrupted call returns `EINTR`; the deadline is unchanged and not cancelled by a handler or `SIG_IGN`. `select`, `poll`, the sleeps, the cond and sem waits, `pthread_join` and `duneos_recv` are the delivery points.


## Addendum - the radio release is a kernel I/O section

A daemon that stops the radio spends about a second in calls that are not stop safe points (`esp_wifi_stop`, `esp_wifi_deinit`, lwIP teardown). A stop forced after `DUNEOS_STOP_GRACE_MS` there deleted the task between two of those calls and left the driver's handles half released. The release now runs inside a kernel I/O section (`duneos_supervisor_io_enter` and `_leave`): a forced stop that arrives inside it is deferred until the section ends, for at most `DUNEOS_STOP_DEFER_MAX_MS`, after which it is forced as before. The wait for a call still inside the radio (up to 6000 ms, a passive survey) is the part that outlasts that bound, so it is a safe point of the kind this ADR asks for rather than a stretch the section may defer a stop across: the section is entered before it (`radio_teardown`), but the drain polls `duneos_supervisor_stop_pending()` every 10 ms, and a stop restores `s_tearing`, leaves the section (the pending stop completes there, long before the grace) and lets the reap of the stopped task retry the release. What stays inside the section, the stop and deinit of the radio (about 1500 ms), is under the 4000 ms bound; `drv_wifi.c` asserts it. The data path is closed before the release too: the TCP/IP thread's frames reach the radio through `esp_wifi_internal_tx`, which posts to a queue `esp_wifi_deinit` frees, so `wifi_netif_down` shuts the transmit path (and the receive callback) and waits for a frame in flight; a frame handed down afterwards is dropped with `-ENETDOWN` until the next association. `DUNEOS_STOP_GRACE_MS` is unchanged and the rule of this ADR stands: a wait is a safe point or is bounded.

## Addendum - the radio release runs in its own task (BALA-NET-01)

The release of an idle radio (about a second of `esp_wifi_stop`, `esp_wifi_deinit` and lwIP teardown) used to run in the task whose call dropped the last hold, `wifi_daemon`'s own in the usual case, or in the supervisor while it reaped a stopped app. A stop of `wifi_daemon` landing after `iw disconnect` therefore waited for that second before its safe point: 9 of 15 stops of the board run were forced at the grace and the others completed at 1113 to 1305 ms. The release is now a short-lived kernel task (`wifi_release`, 4 KiB of internal stack, priority 3, any core, `duneos/oneshot_task.h`) started by `radio_release_request`; the call that dropped the hold returns at once and reaches its own safe point at the next poll. A request that arrives while the task runs makes it look again before it ends, so the radio is still released and a new start still waits for `s_tearing` as before. The task is no app: it sees no stop, never holds a kernel I/O section for a stop to defer on, and ends with `osal_task_delete(NULL)`. If the task cannot be created (no heap for 4 KiB) the release runs in the caller, with the rules of the previous addendum. `DUNEOS_STOP_GRACE_MS` is unchanged. `tests/host/test_wifi_release.c` runs the shipped driver without `HOST_WIFI_RELEASE_INLINE` against a HAL whose deinit takes 1000 ms: the call returns inside a quarter of the grace, the deinit runs on another thread, the driver comes back on the next use and no flag stays set; the other WiFi suites (`test_drv_wifi`, `test_wifi_ap`, `test_wifi_hosted`) compile the same driver with the two OSAL task calls renamed to a host fake (`tests/host/host_release_task.c`) that runs the task body inside the start call, so every teardown check goes through the shipped dispatch, and `test_wifi_ap` covers the fallback when the task cannot start. Against the previous behaviour (the release in the caller) `test_wifi_release` fails 5 checks: the call takes the whole second and the deinit runs on the caller's thread.
