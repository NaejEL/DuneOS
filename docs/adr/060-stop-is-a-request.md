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
- **Drivers.** `input/event0`, `gpiochip0`, `ir0`: now wait on the queue (stop-aware). `shellpipe` (a child's stdin): the pull loop polls the stop request every 100 ms and returns `-EINTR`. `ttyGS0` (CDC; `ttyUSB0` before ADR 084), `uart*`: each read is bounded at 100 ms and returns 0, so the caller's loop reaches a safe point on its own. `logic0`: a capture bounded by its own timeouts. `null`, `zero`, `kmsg` (`klog` before ADR 084), `i2c-*`, `spi-*`: their `read` is synchronous; `fb0`, `dsp`, `shot0`, `sdctl` have none (`backlight0` is a sysfs attribute directory since ADR 084, not a node).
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


## Addendum - MAIN-FIX-01: the failure cadence of poll() does not wait out a stop

A `poll()` whose `select()` failed waited the caller's timeout (100 ms for an infinite wait) in one unsliced `usleep`, which is not a safe point, so a `kill` of an app blocked in `poll(..., 5000)` was forced at `DUNEOS_STOP_GRACE_MS`. `EINTR` is the wake of a stop or a signal, not a refusal: it now goes straight to the stop point with no wait. Any other failure (`ENOMEM`, no free waiter, the TWDT-01 cadence) is kept, but is waited in slices of `DUNEOS_STOP_SLICE_MS` with a stop point after each, so a stop completes within one slice. ABI unchanged.

## Addendum - MAIN-FIX-01 (2026-12-22): threads are asked to leave

The POSIX-03 lines "A thread has no stop to notice" and "Threads are still not stopped with their app" describe the state before this change. When an app exits, the supervisor now asks each thread it created to leave (a flag on the thread's registry node), waits up to 50 ms, and a thread reaching its next safe point (the start or end of a `select`, `pause`, or the entry of a cond-wait: the end of every sleep wrapper (`usleep`, `sleep`, `nanosleep`, `clock_nanosleep`) calls the stop point, so a thread that sleeps in short steps reaches one; a thread's waits are not sliced, so a join, a cond or sem wait, or a single long sleep already under way reaches none until it returns) detaches itself and calls `pthread_exit`, which frees ESP-IDF's record and runs the thread's key destructors; the owner record's destructor re-arms itself and so runs last, and only then does the reap see the thread gone and free the app's memory. A thread that reaches no safe point in that time is deleted by force, as before, and logged. The wait runs with the supervisor's lock dropped. This runs before the app's fds are reclaimed and its pools freed. A mutex or rwlock wait is still not a safe point.

While an exiting app's threads are asked to leave and, failing that, deleted (up to about 150 ms, and only when the app had threads), the slot stays active with no task: the supervisor's lock is dropped for the wait so a thread calling `open`, `close`, `send` or `ps` can reach its safe point. In that window a start by name answers `-EALREADY`, and a stop or restart by name finds a slot with no task and is refused (the target check sees no task) instead of reaching a deleted task control block. The app is already ending, so the caller retries. ABI unchanged.

## Addendum - MAIN-FIX-02 (2026-12-22): a stop that ends a thread at a cond safe point releases the cond's mutex

`pthread_cond_wait` and `pthread_cond_timedwait` reach the safe point at their entry and after each slice of the wait, with the caller's mutex held by contract. When the stop ends the caller there (a thread the reap asked to leave, or the app task, `DUNEOS_SIGACT_EXIT`), the wrappers now unlock that mutex first (`duneos_supervisor_signal_point_cond`). Without it the thread left holding it, and a thread of the same app blocked in `pthread_mutex_lock` on that mutex, which is not a safe point, could never reach its own: the reap deleted it by force after `DUNEOS_THREAD_EXIT_WAIT_MS`. When a signal handler runs at that point instead (`DUNEOS_SIGACT_HANDLE`, `DUNEOS_SIGACT_DISCARD`) the call returns 0 with the mutex still held, as POSIX requires, and nothing is unlocked.

A mutex an app holds at any other safe point (a sleep, a `select`, a `poll`) is still kept when the stop ends the thread there: no wrapper knows which mutexes the caller holds. A thread blocked on such a mutex is deleted by force after `DUNEOS_THREAD_EXIT_WAIT_MS`, which leaks its ESP-IDF pthread record (about 70 B), and the app's sync records are dropped with it instead of destroyed. The thread that left may have left shared state half updated; the thread that takes the mutex runs app code only until its own next safe point. ABI unchanged.

## Addendum - IDLE0 is guaranteed time at the kernel's file and device boundary

Every DuneOS task runs on core 0 above IDLE0, and a chain of commands (a shell `for` loop of spawned bins, or one child that reads and writes without ever waiting) can stay ready for the whole 5 s of the task watchdog, which then resets the board. The file and device calls of the kernel now guard against it: `read`, `write`, `open`, `close`, `stat`, `fstat`, `lseek`, `ioctl`, `opendir`, `readdir`, `mkdir`, `rmdir`, `unlink`, `rename`, `dup2` and `dprintf`, in the API table and in the export table, call `duneos_idle_guard_point()` before they take any lock. `dup`, `fcntl` and `closedir` are not guarded: they only copy or flag an fd-table entry or free a handle, and reach no file or device. If the idle hook cannot be registered the guard stays off, so no call ever blocks for it. An idle hook on core 0 stamps the clock each time IDLE0 runs. When it has not run for `DUNEOS_IDLE_GUARD_BOUND_MS` (1000 ms) every caller blocks for `DUNEOS_IDLE_GUARD_BLOCK_MS` (two ticks) until the hook stamps again: not throttled, so two busy tasks both block and IDLE0 gets a window. The wrappers are reached only from apps, never with a kernel lock held. The decision is the pure `idle_guard.c`, built by the host test `test_idle_guard`; the hook and the delay go through the OSAL (`osal_idle_hook_register`), allocate nothing and hold no lock.

Nothing feeds the task watchdog: IDLE0 has to run, and the 5 s timeout, the panic and the priorities are unchanged. `sched_yield` and `duneos_task_yield` still only yield to equal priority. What stays a fault is a spin with no system call: such an app is killed by its `wdt_timeout_ms` (code 125) or resets the board on the task watchdog. ABI unchanged.

## Addendum — ESP-IDF 6.1.1 (2026-12)

The chain above was read against 6.0.1. FreeRTOS's `tasks.c`, `queue.c` and `timers.c` are byte-identical in 6.1.1, and the task watchdog (`task_wdt.c`) is unchanged, so the chain holds; the interrupt watchdog default on boards with PSRAM goes from 300 to 800 ms, which lengthens only how long a stuck CPU runs before the reboot.

## Addendum - STOP-FORCE-01: the kernel never deletes a task inside a kernel section

**Rule.** The kernel never force-deletes a task or a thread that is inside a kernel section, and the section check runs under the lock section entry takes, just before the delete: a section entered after the timer decided is not deleted. The delete follows in the supervisor task with no lock held, and it is made safe by the stop, not by where the task runs: the supervisor first stops the task (OSAL clause C20, [ADR 050](050-osal-boundary.md): `osal_task_suspend` of another task returns once it runs on no core), checks its sections again and resumes it, refusing the stop, when it entered one meanwhile, and deletes it only after that. A task inside a section thus cannot be deleted whichever core or priority it runs at; the earlier reasoning, that every app task is pinned to core 0 below the supervisor's priority and so cannot enter a section in between, is not relied on. A thread's claim and its commit are one step under the thread registry lock; the stop and the delete follow outside it, and a thread that entered a section meanwhile is resumed instead of deleted. A section's end is a safe point only when the outermost one ends (depth 0): a nested call finishes its caller's bookkeeping first, and a launch ends its section without a safe point until its slot is committed. The app watchdog (125) follows the same rule: inside a section it is not fired, and a section with no progress for the bound reboots by name. A section is a call into the kernel that owns something a delete would strand: a driver lock, a socket, a file system, the radio, the supervisor's own mutex.

**Correction.** Earlier text on this page says `duneos_recv` is a safe point reached at a wake of the wait. It was one unsliced queue wait that a stop did not wake, so an idle daemon in `duneos_recv(..., 5000)` always missed the grace. A stop now posts an empty wake message into the slot's mailbox: `duneos_recv` discards it, reaches its safe point and leaves; an idle daemon is not woken periodically. The statement about `duneos_recv` in the Decision section stands as corrected here.

**Bound.** `DUNEOS_STOP_DEFER_MAX_MS` is 15000 ms without progress. A section that makes no progress for that long (an SD command, a flash write, a radio call returning counts) reboots the board through the liveness guard and names the app (`stop/<app>`), instead of deleting a task and corrupting what it held. A passive survey takes about 5 s and a network call may wait 5 s, so a shorter bound would reboot healthy boards.

**Classes.** Every export and every `duneos_api_t` function has one class in `kernel/duneos_kernel/src/section_classes.txt`, checked by `tools/dbt/tests/test_kernel_sections.py`:

| Class | Meaning |
| --- | --- |
| `section` | The call runs inside a kernel section: through the VFS dispatcher (`vfs`), the socket wrappers (`sock`), the supervisor lock (`svlock`) or a `DUNEOS_SECTION(...)` wrapper (`wrap`). |
| `wait` | A wait that owns nothing: a stop ends it at its safe point (`select`, sleeps, `duneos_recv`, cond and sem waits, `pthread_join`, child waits). |
| `pure` | Touches no kernel state. Never a file system, `/dev` or socket call. |

**Waits that were not safe points.** `getaddrinfo` keeps its request in kernel-owned memory (a heap record that the lwIP callback or the caller frees, whichever comes second) and waits in slices; a stop abandons it and returns `EAI_AGAIN`. The station association wait, the wait for an address and the child wait end at a stop.

**Abort report.** The kernel's exception handler prints one report on first entry (text, cause, pc, address, task, core, an 8-frame backtrace) to the ring, then resets as a panic. A nested exception still halts. The report's code lives in flash: an abort taken while the flash cache is off (inside a flash erase or write, or an ISR that runs with it disabled) cannot run it, and leaves no text, only the reset and the reason the next boot reads. It is not moved to IRAM: that would cost about 1 KB of the 64 KB of IRAM the boards have for a case the reset reason already names.


## Addendum — STOP-FORCE-01, second round: what a section may wait for

**One rule for a wait inside a section.** A call that waits inside a kernel section ends its wait when a stop is pending, and also once the grace period (`DUNEOS_STOP_GRACE_MS`) of a stop that was *delivered* is over: a handler that returned, or `SIG_IGN`, consumed the signal but not the request. The call returns (`EAI_AGAIN`, `EINTR`, a short count), the section closes, and the app is deleted outside every section with nothing half done. A reboot stays reserved for a real hang: a section with no progress for 15 s while a stop is pending, whose wait did not look at the stop at all. The checks are `duneos_supervisor_stop_overdue()` (pure decision: `duneos_stop_state_overdue`) and, for transmitters, `duneos_tx_go_on` in `stop_wait.h`; the slice waits of the lookup, the association wait, the readers of input, infrared and sub-GHz, the shot mirror, the radio teardown and the transmit waits use them. A wait outside a section keeps the signal semantics of the Linux call (a handler that returned ends it with `EINTR`).

**Who ends an app that ignores the stop.** The timer deletes an app only when it finds it at depth 0 on a tick. An app that ignores the stop and keeps calling the kernel is almost never at depth 0 on a tick, so the outermost end of a kernel section does the same check for its own app, after its safe point: when the grace of its stop is over, or its watchdog (125) is due, it runs the timer's per-slot step (`slot_watch`), which posts the forced exit with the code the timer would have used (0 for a stop, 125 for the watchdog). It runs only at the outermost end, never inside a section, never from a section end that is not a safe point (`duneos_supervisor_io_leave_nostop`, the supervisor's own lock), and only for a task that owns a slot: a kernel task is never ended this way.

**Waits inside sections, with their bound.** `getaddrinfo`: 20 s, in 50 ms slices. `duneos_wifi_sta_connect`: the caller's timeout (0 is unlimited), in slices. `duneos_wifi_scan` and `_survey`: about 5 s, not stop-aware (the stop completes when the call returns). The radio teardown: a drain of at most 6 s polled every 10 ms, then about 1.5 s of stop and deinit. `netdev_call`: 5 s. `netdev_stack_start`: one start, another caller waits for its outcome. A file-system call: one SD command (5 s budget) or one flash operation at a time, each a progress mark. A `/dev` read or write: bounded by its driver (`uart` read 100 ms and its write in pieces of 256 bytes, `dsp` 500 ms, an event reader in 100 ms slices). An infrared or sub-GHz transmission is started once, as the frame was written, and waited for in 50 ms slices that mark progress; a stop (or an overdue one) cancels it at the hardware (the interrupt is silenced, the data line parked low, the channel enabled again for the next frame) and the write returns `EINTR`. A cancelled frame is not resumed or cut in pieces: a frame is bit-exact or cancelled. The accept waits outside any section; only the claim of the accepting thread (one at a time per kernel, so that a thread whose connection was taken by another never waits in lwIP), the non-blocking accept, the adoption of the fd and the supervisor's record of it are one. A `/dev` read that waits for a peer and owns nothing (the shell pipe) sets `read_waits`, as its write sets `write_waits`, and runs outside a section; every other `/dev` read and write runs in one, `uart`, `i2c` and a capture of `dsp` included.

**The console.** The SDK's console passthrough holds the SDK's own locks (the USB serial JTAG, the UART) across a call. Its write runs in a section. Its read is the SDK's own, unchanged and outside any section: on a board with no console driver `select` on fd 0 answers `EINTR` at once, so a wait built on it would spin every program that polls its standard input, and `O_NONBLOCK` is the caller's to set. A stop reaches a console read the way it always did.

**Spawn and launch.** A launch (`launch_policy_keeping`) and a spawn (`child_spawn_common`: the reservation of the child, the staging of its arguments, its descriptors and the launch) are each one section, and end without a safe point: a stop at any call inside left the slot active and the image loaded for good, or a pid and a staged file behind. The stop completes where the caller next waits.

**Progress.** Counted as progress for the bound: any section entry or exit, an SD command that completes (also in an app's thread: it is counted as that thread's activity, which the reap of its app reads), a flash program or erase that completes (`duneos_lfs_progress_hook`), each piece of a `uart` write, each slice of a transmission, and the nested file-system sections of an app load.

**Lookups.** The name is asked of the resolver through a request in kernel memory, which keeps the addresses of the answer. The result is built from them in lwIP's own blocks (every address in order, `ai_canonname` on the first, `AI_V4MAPPED`), so `lwip_freeaddrinfo` frees it; lwIP's own `getaddrinfo` is never asked again for a name, because an answer with a TTL of 0 is not cached and a second query would wait on a semaphore of the caller's stack. Names up to 255 characters are resolved, and a bad family or service is reported before any query. An abandoning caller whose request was answered at the same moment waits for the answering side's give before it frees the request's semaphore.

## Addendum 2026-12-25: Ctrl-C and the terminal

A Ctrl-C typed at a serial console is a stop request like any other: the terminal marks every foreground slot stopped with status 130, raises `SIGINT` at its safe point and wakes its wait, so a read of fd 0 ends within about 150 ms ([ADR 087](087-terminal-line-discipline.md)). A program that catches `SIGINT` (`ping`) ends its loop and still prints its statistics.

## Addendum 2026-12-27: who owns a slot, and until when

An app's end is seen before its memory is back: from then on nobody finds the app by name, pid or task. A slot that could be taken at that moment had the stack of its next app freed under it. So the slot has a life of its own, in `slot_life.c`: free, taken, running, reaping, then free again. A launch takes a slot only when it is free; the reaper gives it back once nothing in it points to memory; a launch that fails gives it back the same way, under the lock. The count behind `duneos_supervisor_running_count()` and `duneos_supervisor_wait_for_completion()` drops at that point too, so who waits for an app finds its memory returned.

| What | Freed by | When |
| --- | --- | --- |
| Task and its control block | `osal_task_delete` | before the end is seen |
| Threads, directory handles | `threads_reap`, `dirs_reap` | before the end is seen |
| Locks the app's threads held in the kernel | `lazy_sync_reap`, by slot and generation | reaping |
| Open files | the reaper, from its own copy of the mask | reaping |
| Code and data | the loader's `unload`, from a local pointer | reaping |
| Heap pool, stack | the reaper, from the slot | reaping |
| Mailbox | the reaper, from a local pointer | reaping |
| Exit code for the parent, ends of a pipeline, exit observer, relaunch | the reaper | after the slot is given back |

A new field that points to memory is freed before `slot_give_back()`.
