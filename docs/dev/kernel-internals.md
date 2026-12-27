# Kernel internals

This page is the per-file map of the DuneOS kernel, for someone about to
**modify** it. The [Architecture](architecture.md) page explains the layer
stack and [The kernel/userspace boundary](kernel-userspace-boundary.md) explains
the ABI from an app's point of view; this page assumes both and goes down into
the source tree.

The kernel is two ESP-IDF components. `duneos_kernel` is everything below the
ABI — the supervisor, the VFS, the device drivers, the log ring, the export
tables. `duneos_loader` is the ELF loader. They depend on each other, and the
way that cycle is broken is the single most important thing to understand before
you touch either one (see [The loader/supervisor cycle](#the-loadersupervisor-cycle)).

## Map of the kernel

Files under `kernel/duneos_kernel/src/` unless noted.

| File | Responsibility |
| --- | --- |
| `kernel/duneos_boot/duneos_boot.c` | `duneos_boot_run()` — the boot sequence (VFS → loader → supervisor → launch). SDK-neutral: it names no SDK header and reaches the platform only through `duneos/platform.h`. Not a component of its own; the SDK's entry component compiles it in place. |
| `platform/esp_idf/duneos_entry/` | The ESP-IDF entry component: `app_main()` calls `duneos_boot_run()` and returns; `platform.c` answers the four platform hooks (console, reset cause, boot-stack size, console backend); `console_dev.c` is the board's console as files, on `hal_uart.h` and `hal_usj.h`, and opens fds 0, 1 and 2. |
| `platform/esp_idf/log/` | The component `log` in ESP-IDF's place: `ESP_LOGx()` of its libraries reaches the console through the log's sink, and an error or a warning the `dmesg` ring as well. |
| `init.c` | Parses `/init.yaml` (+ `/sd/init.yaml`), de-duplicates services by name, launches them honouring `restart:` and `after:`. Reads the recovery pin for safe boot. |
| `supervisor.c` | Owns running apps: slots, FreeRTOS tasks, mailboxes, per-app heap pools, the software WDT, and the crash-recovery handlers. Receives the loader ops struct. |
| `task.c` | Kernel task create/delete/delay API on top of the OSAL (`osal_task_*`). Kept separate so apps never see an RTOS header. |
| `vfs.c` | Mounts the filesystems: flash LittleFS at the root, `/data`, `/sd`, `/tmp`, `/dev`. Drives USB pre-init. `duneos_vfs_init()` lives here; the `duneos_vfs_*` functions return 0 or `-errno`. |
| `vfs_dev.c` | The native devfs backend at `/dev`: routes each call to the registered `duneos_dev_driver_t`, owns the devfd table and the readiness notify that wakes `select()`/`poll()` waiters. |
| `vfs_poll.c` | The exported `poll()`: a translation of the `pollfd` array onto `select()`, with the stop point of `select()` around the wait. The translation is pure (`duneos_poll_run`) and host-tested. |
| `vfs_tmp.c` | RAM-backed tmpfs at `/tmp` and `/run`. 16 files and directories in a table, more from the heap; chunked files (`duneos/tmpfs_store.h`) served first from a fixed 16 KB chunk pool on a board with a 16 KB data cache, then from the heap, one mutex. |
| `klog.c` | Ring logger behind `/dev/kmsg` (in memory a warm reset keeps: 7680 B on the ESP32 and ESP32-S3, 16 KiB on the ESP32-P4), plus the `esp_rom_printf` capture hook. `klog_ring.c` is its pure core. |
| `symbols.c` | The name-keyed export table (`duneos_symbol_t[]`) the loader resolves app imports against. One of the two ABI surfaces. |
| `api.c` | The typed `duneos_api_t` dispatch table handed to libdune apps. The other ABI surface. |
| `duneos_loader/src/loader.c` | Full ET_REL loader: parse, relocate, resolve against `symbols.c`, run (spawned or captured). Registers its ops with the supervisor at init. |

## Boot sequence

`app_main()` (ESP-IDF's entry, `platform/esp_idf/duneos_entry/entry.c`) calls `duneos_boot_run()`, which runs the whole boot on the IDF `main_task`. The
order is fixed and each step is fatal-or-fallback, never skipped:

```mermaid
flowchart TD
  rom["klog_capture_rom_output()<br/>capture esp_rom_printf into the ring"]
  vfs["duneos_vfs_init()<br/>USB pre-init → flash root → /data → /sd → /tmp → /dev"]
  loader["duneos_loader_init()<br/>alloc exec pool · register loader ops"]
  sup["duneos_supervisor_init()<br/>slots, queues, WDT timer, exception handlers"]
  launch["launch_from_init_yaml()<br/>or autoboot fallback"]
  ret["return<br/>ESP-IDF deletes main_task"]
  idle["kernel_idle()<br/>failure paths only"]
  rom --> vfs --> loader --> sup --> launch --> ret
  vfs -.-> idle
  sup -.-> idle
  launch -.-> idle
```

On the success path `duneos_boot_run()` returns right after `publish_boot_stack_mark()` and `app_main()` returns with it:
ESP-IDF deletes `main_task` and frees its stack and TCB (about 5.4 KB
of internal RAM on the CardPuter). Nothing waits for the services any more, so
the old `all services exited` line is gone. The failure paths (VFS init failed,
supervisor init failed, nothing to run) still park in `kernel_idle()` so the log
line stays on the console. `init.c` keeps its own copy of the parsed config, so
the deferred `after:` launches do not depend on main's frame.

The supervisor's stack is `CONFIG_DUNEOS_SUPERVISOR_STACK_SIZE` (default 7168: the worst board-run peak, 3676 B, plus 3072 B, rounded up to 1024).
It logs `supervisor stack peak <used> of <total> B` the first time it handles a
message and again each time the peak grows by 256 B; read it with
`dmesg | grep "supervisor stack peak"` after the deep paths (restart, `after:`
fan-out, kill) before lowering the default again. The peak line stays so a regression names itself.

Two points worth knowing before you reorder anything:

- **`klog_capture_rom_output()` is first on purpose.** Panic, assert and abort
  details go out through `esp_rom_printf` to UART0, which has no header on the
  CardPuter. The hook routes that channel into the klog ring so the output is
  readable post-mortem via `dmesg`. Capture it before anything can fault.
- **The deepest point of the boot is the init launch**, because
  `duneos_supervisor_launch()` runs a full `duneos_loader_load()` on the
  `main_task` stack. `publish_boot_stack_mark()` is taken right after it
  and published as ambient state rather than logged.

If `/init.yaml` is absent or unparseable the kernel falls back to a legacy
single-app autoboot that scans `/bin`, `/sd/bin`, `/sd/apps`.

## Error convention

Every kernel public API follows [ADR 001](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/001-error-model.md):
return `int`, `0` on success, negative `-errno` on failure. There is no
`duneos_status_t` enum. Internal `.c` files may hold an `esp_err_t` for the
duration of an ESP-IDF call, but must convert to `-errno` before the value
crosses a public boundary. `task.h` and `supervisor.h` completed the migration
from `esp_err_t` in ABI v4; a few returns inside `.c` files are still
`esp_err_t` where they never leave the file.

## The loader/supervisor cycle

This is the non-obvious core of the kernel's structure.

- The **supervisor** has to call the loader: to launch an app it must
  `load()` the ELF, `run()` it, `unload()` it on exit, and read its manifest.
- The **loader** has to call the supervisor: it resolves app imports, reports
  exec-pool stats, and unwinds captured exits back through supervisor state.

If both `#include`d each other's headers the two components would form a hard
build cycle. Instead the dependency is made one-directional at link time and
closed at runtime with a struct of function pointers:

- `duneos_loader` depends on `duneos_kernel` (it includes `supervisor.h`,
  resolves against `symbols.c`). **The kernel never includes `loader.h`.**
- At init, the loader hands the supervisor an ops table:

```c
/* loader.c — duneos_loader_init() */
static const duneos_loader_ops_t ops = {
    .load             = duneos_loader_load,
    .run              = duneos_loader_run,
    .unload           = duneos_loader_unload,
    .get_manifest     = duneos_loader_get_manifest,
    .get_data_pool    = duneos_loader_get_data_pool,
    .captured_active  = duneos_loader_captured_active,   /* ADR 016 */
    .captured_longjmp = duneos_loader_captured_longjmp,  /* ADR 016 */
    .exec_pool_stats  = duneos_loader_exec_pool_stats,
};
duneos_supervisor_register_loader(&ops);
```

- The supervisor stores a copy (`static duneos_loader_ops_t s_loader_ops;`) and
  calls through it — `s_loader_ops.run(slot->app)` and so on. It never names a
  loader function directly.

`duneos_loader_init()` runs before `duneos_supervisor_init()` in the boot
sequence, so the ops are always in place before the first launch. The
`duneos_loader_ops_t` typedef and `duneos_supervisor_register_loader()` live in
`supervisor.h`; the fields marked "may be NULL" there (`captured_*`,
`exec_pool_stats`) must be null-checked by the supervisor before use.

!!! note "Where an app's `.text` lives"
    By default `.text`/`.literal` are carved from the internal IRAM exec pool
    (`CONFIG_DUNEOS_EXEC_POOL_KB`). `CONFIG_DUNEOS_PSRAM_APP_EXEC`
    (an S3 board with PSRAM; on by `psram_app_exec: true` in
    `board.yaml`, which the T-Embed sets) allocates no pool and instead places each app's code in its own PSRAM
    block, executed through the instruction-bus alias; `exec_pool_stats` then
    reports `size` 0 and `used` = live code bytes. See
    [App code in PSRAM](psram-app-exec.md).

!!! note "When the pool has no extent for an app (ESP32-S3 without PSRAM)"
    The fixed pool stays the first range. A load that none of its free extents serves
    takes one more range from the internal heap, sized to that app and as large as
    `CONFIG_DUNEOS_EXEC_OVERFLOW_KB` allows together (32 KB by default, 0 turns it off),
    and gives it back when its last block is freed. Small apps never go there while the
    pool has room. The heap is D/IRAM with the pool's own linear alias, so the loader writes
    it the same way. The range is refused, with a log line, when what would be left of the
    internal heap falls under the WiFi bring-up watermark (`wifi_min_free_internal`) with the
    radio down, or under `CONFIG_DUNEOS_EXEC_OVERFLOW_FLOOR_NET` (32 KB: the radio's dynamic
    buffers plus one TCP connection) with it running. A block outside the D/IRAM window (RTC
    fast RAM is executable and has no such alias) is refused and freed.
    `/proc/meminfo` counts the range in the exec pool figures while it is held.

!!! note "The same pattern appears twice more"
    `api.c` and `symbols.c` forward-declare the loader functions they export
    (`duneos_loader_load`, etc.) rather than including `loader.h`, for the same
    reason. And `init.c` registers an *exit observer* callback with the
    supervisor (`duneos_supervisor_set_exit_observer`) to drive `after:`
    dependencies — a callback hand-off, not an include.

## Supervisor: slots, WDT, crash recovery

The supervisor owns a grow-only linked list of `app_slot_t`. Slots are
`malloc`'d on demand and never freed — stable addresses let the ISR-context
slot walkers (`slot_by_task_unsafe`) run lock-free. An inactive slot is reused
before a new one is allocated; the only ceiling is RAM. Each live slot holds its
`duneos_app_t`, FreeRTOS task handle and TCB, a mailbox queue, an optional
per-app heap pool, an fd bitmask for leak reclamation, and the crash/WDT state.

### Normal lifecycle

```text
supervisor_launch() → xTaskCreate(app_task_entry) → app->entry() runs
app calls duneos_exit(code) → posts to s_exit_queue → vTaskSuspend(NULL)
supervisor_task receives → vTaskDelete(task) → unload → marks slot free
```

The exiting task **suspends** rather than self-deleting: a self-deleted task
lingers on FreeRTOS's termination list until IDLE reaps it, and the supervisor
(which outranks IDLE) could relaunch into the same slot and overwrite a still-
linked TCB. Deleting a *suspended* task from the supervisor is synchronous and
closes that window. If `app_main()` returns without calling `duneos_exit()`, the
wrapper treats it as `duneos_exit(0)`.

### Captured vs spawned ([ADR 016](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/016-captured-app-exit.md))

The lifecycle above is **spawned** mode — the app gets its own task and slot,
as `init.yaml` services do. A shell runs every command in it too ([ADR 059](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/059-shell-spawn-and-wait.md)): `duneos_child_spawn_piped()` (`duneos_child_spawn()` for
one command) starts the app as the **foreground child** of the calling slot task, its stack from its
own manifest, and `duneos_child_wait()` drains what it wrote to fd 1 on the shell's task and returns
its exit code once the child is fully reaped. The stages of a pipeline are children too, running
together: each upstream stage's stdout fills a 512 B buffer that the next stage reads as
`/dev/shellpipe`. The child records live in `child_table.c`, the buffer in `stdout_relay.c`; the
exec-args file the shell wrote is renamed to `/tmp/.exec_args.<pid>` and served to the child under
the old name. The file goes when the child has opened it, or at its end if it never did. A child with no `heap_size` borrows the captured pool when it is free.

**Captured** mode is what remains of the old shell path, kept exported for the QEMU payload:
`duneos_loader_run_captured()` calls `app_main()` as an ordinary
function **in the caller's task** and captures its stdout.
fd 1 is bound to `/dev/shellpipe` on the first captured run and a healthy run
never touches it (each run probes it and rebinds if an app closed or replaced it);
the bind opens the device and puts it on fd 1 with the fd table's atomic `dup2`, so fd 1
is never free for another task's `open()` to take;
a run only switches the sink, and fds the app leaves open are closed when it ends
(ADR 016 addendum).
`/dev/shellpipe` forwards a write to the sink only when the writing task is the one
that set the sink (ADR 032 addendum): fd 1 is global, so a spawned or
background app writes the same device, and its bytes are dropped (the full length is
still reported) instead of landing in the shell's current command, except a
foreground child's, which the supervisor relays to its parent. A shell starts a
command word as a foreground child, found in `$PATH` (default `/bin:/sd/bin:/sd/apps`).
A lone trailing `&` starts the same child without waiting: it is a job of the
shell that read the line, which prints `[N] PID`, drains the job's output between
prompts, reports its end just before a prompt and reaps it. A job with no
`heap_size` allocates from the kernel heap, never from the captured pool. When the
shell ends, its jobs get TERM. `/bin/sh` starts the children of a job, which the shell hands it with the line.
For a program that must outlive the shell, `start-stop-daemon -S -b -x PATH` launches it
detached, with no terminal.

The two modes share one `duneos_exit(N)`, and its meaning differs
catastrophically: in a captured app the default `vTaskDelete(NULL)` would delete
the shell. The fix is a `setjmp` checkpoint the loader installs before
`app_main()`; `duneos_exit()` asks `s_loader_ops.captured_active()` and, when
true, `longjmp`s back through `captured_longjmp()` instead of deleting the task.
Captured runs therefore keep three contracts (no `pthread_create` — the
kernel returns `EPERM`; malloc is served from one fixed pool lent to the shell for
the run and reset when it ends; close what you open — leaked fds and directory handles are closed
at run end). A shell command does not run under them any more:
it is spawned, with threads allowed.

### Software WDT and crash recovery

Three independent paths can kill a misbehaving app without taking the kernel
down. All of them set `slot->crashed` (guarding against a double exit) and post a
**forced** exit to `s_exit_queue`; the supervisor task then `vTaskDelete`s the
task before unloading its code.

- **Software WDT** — `wdt_timer_cb()` runs every 500 ms in the timer-daemon
  task (deliberately not on the supervisor, to keep it off the delayed-task
  list). A slot whose `wdt_timeout_ticks` elapsed since its last
  `duneos_wdt_reset()` is killed with status 137 (SIGKILL).
- **Stack overflow** — the RTOS hook (`vApplicationStackOverflowHook()`, in
  `osal_freertos.c`) fires from tick ISR context on canary corruption and calls
  the supervisor's handler, registered through `osal_set_stack_overflow_handler`,
  which posts status 139 (SIGSEGV). A kernel task overflow (handler declines)
  still aborts.
- **CPU exception (Xtensa)** — `app_exception_handler()` is installed per-core
  for a set of fault causes. If the fault was in app task context it records the
  cause/PC, redirects the frame to a landing pad and recovers, with the status Linux gives
  (139, 132, 134 or 136); a kernel-context
  fault prints cause/PC/VADDR once and aborts (re-entry guarded, because
  `esp_system_abort()` itself raises an intercepted cause).

#### Stopping an app (ADR 060)

`kill` and `killall`, `service NAME stop` and `restart`, `duneos_child_stop` (Ctrl-C on a serial console is taken by the kernel's terminal, `duneos/tty.h`: one static `duneos_tty_t` claimed with `TIOCSCTTY`, a pure `n_tty` line discipline, the owner's wait answering `-EINTR` once, and fd 0 of a foreground child routed to it) and the stop of a dead
parent's child do **not** post a forced exit. They mark the slot `stop_pending` and wake the
task through its devfs select registration. The exported `select`, `usleep`, `sleep`,
`nanosleep` and `duneos_recv` are kernel wrappers (`symbols.c`, `duneos_recv` in
`supervisor.c`) that call `duneos_supervisor_stop_point()` before and after the wait: a task with
a stop pending leaves through `duneos_exit(0)` there, holding no driver lock. The exit code
(143 / 130) is the child record's. If no safe point is reached within `DUNEOS_STOP_GRACE_MS`
(1000 ms), `wdt_timer_cb()` queues the forced exit, but never for a task inside a kernel section (a call that owns a driver lock, a socket, a file system or the radio): that task finishes the call and leaves at the next safe point, and a section with no progress for `DUNEOS_STOP_DEFER_MAX_MS` (15 s) reboots the board naming the app. A wait inside a section ends at a stop, and also once the grace period of a stop whose signal a handler took (or `SIG_IGN` dropped) is over, so the app is deleted outside the section and never reaches the reboot. `duneos_recv` is woken by the stop through an empty message posted to the mailbox. `supervisor_task` logs which way
it ended (`stopped at a safe point after N ms` or a warning `forced after 1000 ms, no safe point`).

A blocking `read()` of a `/dev` node with a `readable` callback (input, gpio, ir) is a safe point
too (ADR 060 addendum): `devfs_read` waits on the native queue first, a stop wakes it
with `-EINTR` and no data, and the read wrappers complete the stop on that `EINTR`.

After every `osal_task_delete()` the supervisor calls `duneos_vfs_task_reap()`: the native wait
queues (`vfs/vfs_wait.c`, pure) record the owning task of each of their 8 waiters, and a task
deleted inside `select` never reaches its own `wait_end`. A wait on `/dev` or `/tmp` allocates
nothing, so the reap leaves nothing behind. When all 8 are held, a wait that finds nothing ready
returns `ENOMEM` and logs `select: no free waiter (8 held)` once per episode. A stop request calls
`duneos_vfs_task_wake()`, which ends every wait the task is in with `EINTR`.

The task-WDT ISR hook (`esp_task_wdt_isr_user_handler` in `osal_freertos_esp.c`, record in `twdt_report.c`, RTC_NOINIT) saves the starved
tasks and the running task per CPU; after a task-WDT reset the boot core prints
`previous reset: task watchdog — starved: ...; CPU 0: '<task>' prio <p>; ...`.

#### Task watchdog and interrupt watchdog

`sdkconfig.defaults` makes the hardware watchdogs reboot the board, project-wide
and not overridable per board (bspgen refuses a raw `kconfig:` entry for these
symbols): `CONFIG_ESP_TASK_WDT_PANIC=y` with a 5 s timeout and both idle-task
checks, `CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT=y` and `CONFIG_ESP_INT_WDT=y`. A
battery board whose reset button is under the battery cannot otherwise recover
from a hang. ESP-IDF v6.1.1 was read for the abort path:

- On timeout the TWDT interrupt calls `task_wdt_timeout_abort()`
  (`esp_system/task_wdt/task_wdt.c`), which sets the reset hint
  `ESP_RST_TASK_WDT` and calls `xt_unhandled_exception(frame)` **directly** — a
  plain C call from the TWDT ISR (or the cross-core interrupt for the other
  core), not a CPU exception. It never goes through `_xt_exception_table`, so
  **`app_exception_handler` is not reached**, and the context is ISR, never task.
  The panic handler prints the cause and reboots.
- A CPU fault in an app in task context is unchanged: `app_exception_handler`
  kills the app, no reboot.
- An app with `wdt_timeout_ms` below 5000 is killed by `wdt_timer_cb` (500 ms
  period) before the task watchdog fires; `test_app_wdt_timeouts_stay_below_the_task_watchdog`
  pins every manifest under the limit.
- Any other starvation of an idle task for more than 5 s reboots the board. An
  app that spins with no `wdt_timeout_ms` (`apps/user/test_hang`) now does so.
  A chain of file or device calls that never waits is the exception: once core 0's
  idle task has not run for a second, each `read`, `write`, `open`, `close`,
  `stat`, `fstat`, `lseek`, `ioctl`, `opendir`, `readdir`, `mkdir`, `rmdir`,
  `unlink`, `rename`, `dup2` and `dprintf` blocks for about 2 ms so the
  idle task runs and the watchdog is fed.
- The nested-exception `while (1) { }` in `app_exception_handler` runs with
  interrupts masked at the exception level; `CONFIG_ESP_INT_WDT=y` (300 ms by
  default, 3000 ms on `kincony-A16`) resets the CPU from there, so it ends in an
  interrupt-watchdog reset instead of a halt.
- A task blocked forever while the idle tasks run leaves the idle tasks fed, so
  the task watchdog cannot see it. The liveness sections below cover the kernel
  paths that can wait on hardware.
- A **blocked shell or app task** on a TinyUSB board is recovered from the PC by
  the 1200-baud touch: `drv_usb_cdc_line_coding_cb` and
  `drv_usb_cdc_line_state_cb` feed the pure `usb_touch.c` from the TinyUSB task,
  and a DTR drop at exactly 1200 baud calls `duneos_reboot_download()` (2400 baud:
  the ROM software reset). No `s_write_mutex`, no `esp_restart` shutdown
  handlers, no wait on the stuck task. It does not cover a stuck TinyUSB task
  (with MTP that task also runs VFS calls); the liveness sections are the net
  there. `apps/user/test_block` reproduces the blocked shell.

The boot core writes one `klog_w` line (`previous reset: task watchdog`,
`interrupt watchdog` or `panic`) at boot when the last reset was one of these,
since nothing else survives the reboot.

#### Kernel liveness sections

A kernel path that can wait on hardware brackets ONE elementary operation:
`duneos_liveness_guard_enter("name", budget_ms)` / `duneos_liveness_guard_leave(token)`
(`liveness_guard.h`). Never a whole action: a copy, a scan, a format is thousands
of sections. The criterion is lack of progress, not duration: an operation that
is long but advancing calls `duneos_liveness_guard_progress(token)` and its
budget restarts. The state machine is the pure `liveness.c` (enter, progress,
leave, check with an injected clock, generation-tagged tokens so a token left over
after slot reuse is ignored, host suite `tests/host/test_liveness.c`); the glue in
`liveness_guard.c` runs it from the `duneos_live` task, priority
`configMAX_PRIORITIES - 4`, every 500 ms. A section that went its whole budget
without progress makes the checker write the section name to RTC no-init memory,
print it with `osal_panic_print` (no klog, no heap in that context) and
`esp_restart()`. The next boot logs `previous reset: liveness watchdog, section
'<name>'`.

Each operation type has its own named budget in `liveness_guard.h`, derived from
the hardware worst case and documented there: `DUNEOS_LIVENESS_SD_XFER_MS`
(5 s; the SD spec bounds a block write at 250 ms, 500 ms for SDXC) and
`DUNEOS_LIVENESS_CDC_FLUSH_MS` (5 s).

Wrapped today:

- `sd/xfer`, one SD command, in the slot's driver (`sd_slot_spi.c`,
  `sd_slot_sdmmc.c`). Every access goes through it: FatFS, an app's
  `open`/`read`/`write` on `/sd`, the kernel's own `/sd` accesses and the USB MSC
  sector callbacks.
- `cdc/tx`, `cdc_write` in `drv_usb_cdc.c`: the queue + flush, after the write
  mutex is taken.

A section is never opened around `duneos_fat_info` (a FAT scan, `f_getfree`) or a path walk: those are whole actions made of
many `sd/xfer` sections. Never bracket a wait that is allowed to be long (a shell
blocking on a keypress): it would reboot the board.

The checker is a task above every app, so it still runs while an app spins; a CPU
spin that starves the idle tasks is the task watchdog's, above. With
`CONFIG_DUNEOS_LIVENESS_TEST_HOOK=y` (default n, for hardware tests only) a file
`/sd/.liveness_block` makes the next boot delete it and block inside a section
`test/hook` with a 3 s budget.

A circuit breaker disables restart after too many counted exits in a
window, so a bad `init.yaml` cannot loop forever and lock the user out.

## klog ring and ROM capture

`klog.c` is a circular buffer: 7680 B in RTC SLOW memory (`RTC_NOINIT_ATTR`) on
the ESP32-S3 and the plain ESP32, behind `CONFIG_DUNEOS_KLOG_RING_RTC` (default on for
them); 16 KiB in the 32 KiB of low-power memory of the ESP32-P4, behind the same option; in DRAM on
other chips. RTC SLOW is 8 KiB and also holds the liveness and
TWDT records, so the ring plus its 28 B header leave about 290 B free
(`rtc_slow_seg` in the link map; the link fails if it does not fit). The ring
left DRAM `.bss`, so the heap starts 16 KiB lower.

The validation, append and read live in `klog_ring.c`, a pure unit the host
tests (`tests/host/test_klog_ring.c`). The header holds a magic, a layout
version, the capacity, a check word over those three, the absolute write
position, and where the lines of this boot and of the one before start (not covered by the check
word, so a write torn by a panic never invalidates the ring). The first ring access of a boot validates
the header, whichever API makes it: a valid one keeps the lines; a cold one (power-on garbage,
another capacity or version) resets it. `/dev/kmsg` shows this boot only. What the previous one left is
`/sys/fs/pstore/console-ramoops-0`, console text rendered from the ring as it is read; it exists until
this boot has overwritten the last of those lines. The QEMU GDB report reads
`s_klog_store.hdr.write_abs` and `s_klog_store.data`.

Writes always succeed (overwrite
oldest on wrap) under a `portMUX` spinlock, so `klog_write()` is callable from
any task context. Readers track an absolute position and are clamped to the
oldest available byte if they fall behind; `/dev/kmsg` (`drv_klog.c`) exposes the
ring so a shell can read it without touching app stdout. A `read()` returns one Linux
record, `pri,seq,ts_us,-;text`, followed by ` TAG=<tag>` on a second line of the
same record when the line had a tag. `pri` is the syslog severity (error 3, warning 4,
info 6, debug 7), `seq` counts the ring's lines, and `ts_us` is the monotonic time the line was
written, a whole number of milliseconds: the ring keeps it in the line itself, `[L]<ms>[tag] text`. ROM
panic output has none and takes that of the line before it. A buffer smaller than the record gets `EINVAL`; a reader that has
caught up blocks until the next line, or gets `EAGAIN` when it opened the node with
`O_NONBLOCK`, as on Linux; only `dmesg -w` blocks, the other in-tree readers open it non-blocking.
`lseek(0, SEEK_SET)` and `SEEK_DATA` go back to the oldest record, `SEEK_END` to the
next one to be written.

An app can also `write()` to `/dev/kmsg`: each write
is one record. A leading `<N>` (0..7) sets the level (default info), the record
is prefixed with the writing app's name, control characters become spaces,
the text is cut at 160 characters, and a task may write 20 records per second;
the excess is dropped and counted, and the next record that gets through says
how many were lost. `klog_record_parse()` and `klog_rate_admit()` in
`klog_ring.c` hold the pure part.

Two deliberate asymmetries:

- **`DEBUG` is kept out of the ring** (it still reaches the live console) — the
  loader emits ~180 relocation lines per app load, which would otherwise evict
  the boot sequence from the ring.
- **Only `ERROR` is forwarded to the console**; info and warnings live in the
  ring only.

ESP-IDF's libraries log through `ESP_LOGx()`, which `platform/esp_idf/log` answers. Every line goes
to the console, as ESP-IDF formats it; an error or a warning goes into the ring too, as
`[W][tag] text`. Its info lines do not: WiFi alone would push the kernel's own boot out of a ring
this small. What ESP-IDF prints during its start-up, before `app_main`, is in the ring, ahead of
the kernel's first line: it is the first to leave when the ring is full.

The `esp_rom_printf` capture (`klog_capture_rom_output()`, installed first in
`app_main`) uses a **lock-free** `rom_putc` on purpose: it runs in exception
context where taking the spinlock could deadlock, and a torn byte in a panic
message beats a hung panic handler. With the ring in RTC memory the captured
panic output survives the reboot the panic causes.

A kernel panic leaves `[KERN]` lines there: the cause, the address, the task, and the calls that led
to it. An Xtensa chip has a chain of frames to follow. A RISC-V chip has none, so
`arch/riscv32/hal/panic_keep.c` lists every code address found at the top of the stack: the callers
are among them, and so are leftovers of earlier calls. Read them with `addr2line` on the `duneos.elf`
of that image.

## tmpfs and devfs

- **tmpfs** (`vfs_tmp.c`, mounted at `/tmp` and `/run`) is a RAM-backed, mutex-
  guarded filesystem. Files and directories are entries, each holding its whole path (under 64
  characters): the first 16 are in a fixed table, any more take about 100 bytes of the heap each,
  under the rule of a chunk below. A file removed while it is open lives until it is closed. Files are lists of 2 KiB chunks that grow on write
  without copying, refused with `ENOSPC` once a write would take the
  heap below `CONFIG_DUNEOS_TMPFS_RESERVE_KB` (except the first chunk of
  `.exec_args` / `.exec_args.<pid>`, which keeps an 8 KiB floor instead);
  small limits (the MCU has no swap). It backs captured-app
  stdout redirection among other things.
  `ioctl(fd, TMPFS_IOC_TRUNCATE, &size)` (`duneos/tmpfs_store.h`)
  cuts a file opened for writing back to `size`; the shell uses it to restore a
  `>>` target after a failed write, since the ABI has no `ftruncate`.
  `open(O_TRUNC)` keeps the file's first chunk, zeroed, until `unlink`, so a
  small state file stays rewritable when free heap is under the reserve.
  A directory stream is an opaque pointer the VFS records and never writes
  into (ADR 062, S2); `tests/host/test_tmpfs_readdir.c` drives the shipped
  `vfs_tmp.c` and checks that two open streams keep their own position.
- **devfs** (`vfs_dev.c`, mounted at `/dev`) is a pure dispatcher. It exports a
  native `duneos_vfs_backend_t` and routes each call to the `duneos_dev_driver_t`
  registered for the open handle; per-fd state lives in the devfd's `priv[]` with no
  heap allocation. Driver registration is covered in
  [Adding a driver](adding-a-driver.md).

Both are native backends of `duneos_vfs` (ADR 062), like the root, `/data`, `/sd`
and sockets. ESP-IDF's own virtual file system is off (`CONFIG_VFS_SUPPORT_IO=n`), and a
call to it is refused by a test. The console files (`/dev/console`, `/dev/uart/<n>`,
`/dev/usbserjtag`, `/dev/secondary`) are one more backend, given by the platform
(`console_dev.c`) and mounted below `/dev` with their whole path, so devfs never shadows
them. What each is depends on the `console:` of the board:

| `console:` | `/dev/console` writes to | reads from | also there |
| --- | --- | --- | --- |
| `uart` | the UART | the UART | `/dev/uart/<n>` |
| `usb_jtag` | the USB Serial/JTAG port | that port | `/dev/usbserjtag` |
| `none` | the USB Serial/JTAG port where the chip has one, or nothing | an end of file | `/dev/secondary` |

Before a port is open the text goes out a character at a time and nothing is read. The FAT
volume is FatFs R0.16 from `third_party/fatfs`; what it asks of the system is in
`src/vfs/fat/fat_port.c`, and its options in `ffconf.h` beside it.

## Screen idle policy

`power.screen_off_s` in `board.yaml` arms a screen inactivity timer
([ADR 051](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/051-screen-idle-policy.md)).
`src/power/screen_idle.c` is the pure state machine (host-tested); every event in
`drv_input_push_event()` is submitted to it under the ring lock, which is how the
waking input is dropped before the ring and before `select`, also from the
encoder's PCNT ISR. `src/power/screen_power.c` owns one `duneos_pwr` task that
applies ON/OFF in task context: on the T-Embed the fb driver sleeps the panel
(`SLPIN`/`SLPOUT` under its flush lock) and repaints on wake; on the CardPuter
only the backlight changes, and `/dev/gpiochip0` writes to the backlight pin are
recorded, not applied, while the screen is off. A board without the key compiles
all of it to no-ops.

## Event-driven input and sleep-ready sources

Input sources wait on interrupts wherever the hardware allows
([ADR 069](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/069-event-driven-input-and-light-sleep.md)).
The GPIO buttons a board declares under `buttons:` are kernel-side
(`src/drivers/input/btn_irq.c`): an edge interrupt opens a debounce window
(`btn_debounce.c`, pure), a one-shot timer confirms it, and the press or release
enters `/dev/input/event0` stamped with the edge's own time. They are armed from
`duneos_init_load()`, after the recovery-pin read, because a button can share that
pin. The encoder is counted by the pulse counter: one unit interrupts on each detent, a second one
holds the position, so an interrupt that comes late reports every detent and loses none.

When the screen goes off every source enters a sleep-ready state
(`input_sources.c`, decided by the pure `input_sleep.c`): it holds no power-management
lock and its lines are armed as level wake sources through the GPIO HAL
(`duneos_hal_gpio_wake_arm`). The encoder parks its counter
(`duneos_hal_encoder_park`) and re-seats the decoder from the A/B levels when it
resumes (`enc_reconcile.c`). The `duneos_pwr` tick re-reads the wake lines while a
source sleeps, so a key held down lights the screen even when no interrupt
reached the kernel. A safe boot never enters the state.

The keyboard matrix cannot raise an interrupt (its row decoder has no enable line),
so `kb_iomatrix` keeps a periodic scan, made cheap by the GPIO v2 line requests: the
row-select lines are one request and the columns another, each set or read whole in one
ioctl, 16 calls per full scan.

## `/sys` and `/proc`

`src/vfs/vfs_attrfs.c` is one small engine, mounted twice by `vfs_pseudo.c`: `/sys`
(`vfs_sysfs.c`: `class/power_supply/battery`, `class/backlight/backlight0` and `bus/iio/devices`) and `/proc`
(`vfs_procfs.c`: `meminfo`, `mounts`, `net/route` and `<pid>/status`, the pid being the supervisor's own process number, the one `ps` prints and `kill` takes). The `/proc` directory walk keeps the last pid it returned and asks the supervisor for the smallest running pid above it (`duneos_supervisor_next_pid`), under the slot lock for that one call only: it allocates nothing, has no process limit, and a birth or a death between two `readdir` calls cannot repeat a pid or skip one that lives throughout (the way Linux's `next_tgid` walks). A pid name has up to ten digits, the whole range the counter hands out; it wraps from `INT_MAX` to 2. A node is a row of a const table in flash; its provider renders one text line when the
file is read, so nothing is stored per node, and each instance holds 6 open handles. A driver adds an
attribute by registering an ops table (`duneos_sysfs_power_supply_register`,
`duneos_sysfs_backlight_register`), never a `/dev` node. The permission rows are in `fs_perm.c`
(`sys_node_perm`, `proc_node_perm`); a path with no row is refused
([ADR 084](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/084-sysfs-and-proc-attribute-tree.md)).

`/sys/bus/iio/devices/iio:deviceN` is one ADC unit: `in_voltageC_raw` is a sample of channel C and
`in_voltageC_input` the calibrated millivolts at its pin. Only the ADC battery's channel and the ADC pins of
`pin_groups` are there; a pin group is taken for the time of a read, which fails with `EBUSY` while a UART or an
I2C bus holds it.

## Wake locks and deep sleep

`/dev/power` ([ADR 067](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/067-wake-locks-and-deep-sleep.md))
takes four ioctls from `<duneos/pm_ioctl.h>` and needs the `POWER` permission bit. A lock
(`PM_LOCK_CPU`, `PM_LOCK_DISPLAY`) belongs to the file descriptor, so `close()` and any app
exit release it. `src/power/pm_lock.c` is the pure, host-tested ledger (8 holders, a type
counts once per holder); `pm.c` serialises it and applies the display lock to the idle policy
(`screen_idle_set_display_lock`: held, the screen never goes off; the last release restarts
the countdown). Kernel code holds a lock through `duneos/pm.h` (`duneos_pm_open`,
`duneos_pm_acquire`, `duneos_pm_close`), not exported: `/dev/dsp` holds the CPU from open to
close and the MTP responder for a session.

`PM_SUSPEND` runs `duneos_pm_suspend`: `pm_suspend_decide` (pure) refuses without a wake pin
(`ENOTSUP`) or with a CPU lock held and no `PM_SUSPEND_FORCE` (`EBUSY`, one klog line naming the
holders); then it waits for the wake pin to read inactive for 50 ms (5 s at most; the pin is
configured once at boot and only read here, so a wake key that is also a button keeps its
interrupt when the sleep is refused; a stop sent to the caller ends the wait with `EINTR`, and the wait reports progress to the kernel section it runs in), ejects `/sd`
through the `/dev/sdctl` path (`EAGAIN` when the card is in use), looks at the CPU locks once more
(a lock taken meanwhile refuses with `EBUSY` and the card is remounted), arms the wake source,
switches the panel off and enters deep sleep.
All SDK sleep calls live in the arch HAL behind `duneos/hal_sleep.h`. Wake is a reboot: the boot
core logs `previous reset: deep sleep wake (pin N)` or `(timer)`, `PM_GET_STATUS` reports it, and
`init.c` skips the recovery-pin read for that reset reason only. The wake pin is `power.wake_pin`
in `board.yaml`.

## Backlight

`src/drivers/backlight/drv_backlight.c` registers its ops with the `/sys` tree as
`class/backlight/backlight0` (priority 2, before `fb0`; priority 8, after it, on a MIPI-DSI panel,
which must be scanning before the light comes on) on any board with `display.bl_pin >= 0`
([ADR 056](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/056-backlight-brightness.md),
[ADR 084](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/084-sysfs-and-proc-attribute-tree.md)).
`brightness` and `actual_brightness` speak a percent, 0-100 (`max_brightness` is 1 on an on/off
panel); reading the files needs FS_READ, writing needs FB and FS_WRITE. The driver is the only code that configures or writes the BL pin:
`st7789_hw` asks for light, `screen_power` and the fb sleep path call `backlight_screen_off/on`, and
`drv_gpio.c` hands it every direction change and value write a GPIO line request makes on that pin (1 = lit at the
current level, 0 = dark), so `libst7789`'s request cannot detach LEDC. It applies the level only while
the panel is lit and the screen is on, so wake restores the level. The mode comes from
`display.backlight` (`pwm` through `hal_pwm`, `pulse`, `switch`); `backlight_level.c` is the pure,
host-tested mapping. Userspace helper: `sdk/display/backlight.c`, see
[Graphics](../../sdk/display/README.md).

### `/dev/fb0` on a MIPI-DSI panel

A board whose `display:` says `bus: mipi_dsi` (the Guition JC4880P443C, ESP32-P4) gets
`CONFIG_DUNEOS_DRV_FB_DSI` and `src/drivers/display/drv_fb_dsi.c` instead of the ST7789
driver; the contract of `<duneos/fb_ioctl.h>` is the same. The screen is the one the board
declares: the Guition is held portrait, camera up, 480x800, rotation 0. With rotation 0 the
apps draw into one of the two frame buffers the DPI controller owns (2 x 768000 B of PSRAM,
the one that is not scanned); `FB_FLUSH` and `FB_FLUSH_RECT` write back the touched rows, swap the
scanned buffer at a frame boundary (no tearing, no rotation) and copy those rows into the buffer
just left so both stay equal. Rows written but not yet flushed are shown by the next flush. With any
other `display.rotation` the apps write a logical back-buffer in PSRAM, and a flush
turns the flushed rectangle onto the scan-out: the PPA does the work
(`duneos_hal_dsi_rotate`), or, if it is absent or fails, the CPU through `fbx_copy_rect()`
and a cache write-back of the touched rows. The scan-out is a single buffer, so a frame
being drawn while the panel reads it can tear.

Three pieces are kept apart on purpose. `lib/fb_xform` holds the whole logical-to-panel
transform, driven by `display.rotation` (clockwise quarter turns) and nothing else; the touch
controller maps its coordinates back through `fbx_point_to_logical()`. `lib/st7701` is the
panel's init table, held to its source by a test. `arch/riscv32/hal/hal_dsi_display.c` drives
the DSI link, the panel's commands and the scan-out behind `<duneos/hal_dsi_display.h>`, with every failure
an `-errno`; `ll_ppa.c` beside it drives the PPA, powered by the first rotation. The scan-out goes on while the
flash is written. A bring-up that fails leaves
`/dev/fb0` unregistered and logs the step that failed; the kernel boots on to the shell.
The boot log prints the geometry, the lane rate, the pixel clock, which engine turns the
image (or the vsync buffer flip), the PSRAM both buffers took, the panel's power-mode byte and the measured scan-out rate.

## How-to: add an exported ABI symbol

There are **two** ABI surfaces and a symbol usually needs both:

1. **`symbols.c` — the name-keyed table.** This is what the loader resolves app
   imports against (the legacy per-symbol path, and the path for any symbol
   resolved by name). Add one line to `s_symbol_table[]`:

    ```c
    SYM("my_call",   my_call);                         /* always allowed */
    SYM_P("my_call", my_call, DUNEOS_PERM_FS_WRITE);   /* gated by a permission bit */
    ```

    Export POSIX primitives and DuneOS calls, never FreeRTOS symbols, and never
    `printf` (the kernel's would bypass the VFS; apps use `write()`/`dprintf`). If the real
    link name differs, point the entry at a thin wrapper (as `socket` →
    `duneos_socket`). Gate anything sensitive with `SYM_P` and a `DUNEOS_PERM_*`
    bit so the loader refuses to resolve it for an app that lacks the permission.

2. **`api.c` + `api.h` — the typed table.** libdune apps (ABI v3+) dispatch
   through the `duneos_api_t` struct the loader injects into `__duneos_api_ptr`,
   not by name. To reach those apps, append a function-pointer field to the
   **end** of the relevant sub-struct in `duneos/api.h` (never reorder or change
   an existing field) and wire it in the matching sub-struct of `s_api` in
   `api.c`, via a wrapper if the signature needs adapting.

3. **Bump `DUNEOS_ABI_VERSION`** in `duneos/abi.h` and add a `vN:` note in the
   header comment. Adding a symbol or an end-of-struct field is **additive and
   backward-compatible** — the loader only rejects an app whose
   `required_abi_version` is *greater* than the kernel's, so older `.dap` keep
   loading. (ABI v5 is exactly this: it added `duneos_reboot_download` /
   `duneos_usb_set_boot_mode` to `symbols.c` only, board-gated behind
   `CONFIG_DUNEOS_DRV_USB_CDC`.)

A symbol wanted only by name-resolved tools (not libdune's typed calls) can skip
step 2 — but still bump the version. See
[The ABI](abi.md) for how apps consume these tables.

## Launch memory and the exec pool

A launch takes, in order: the ELF section tables, the app descriptor, the manifest (parsed
and freed), the symbol and string tables, the exec block (`.text` + `.literal`, from the exec pool), the data pool
(arena, or PSRAM first on a PSRAM board), then in the supervisor the heap pool and the
stack. Each of these that fails logs one `alloc failed: <what> <bytes> B (<source>:
largest <n> B, free <n> B)` line, and a successful launch logs, once
`echo 1 > /sys/module/supervisor/parameters/log_launches` has asked for it,
`launch mem: '<app>' exec … data … heap … stack … load transient … internal largest
before load …`. That pair is the first thing to read when an app answers `ENOMEM`.

- **Relocations are read in chunks.** `apply_relocations` keeps one heap buffer of 1020 B
  (85 `Elf32_Rela` entries) and refills it, so the load's transient peak is the section
  tables + symtab + strtab + that chunk (the manifest, raw buffer + cJSON allowance of
  2048 B, is freed before the symbol tables are read and only counts if it is larger) (about 12 KiB for the launcher), whatever the
  size of `.rela.text`. The launcher's `.rela.text` is 38988 B: read whole, it was the
  one allocation that no longer fit the CardPuter's 31744 B largest free block.
- **Exec placement per chip.** On the ESP32-S3 the pool is a block of internal RAM reached through its
  linear DRAM alias, so relocations write in place. On the plain ESP32 the pool is the IRAM-only range
  from the end of the kernel's code to the D/IRAM alias, reserved from the heap by the HAL
  (`CONFIG_DUNEOS_EXEC_POOL_KB`, 128 by default, caps it; a 512 B guard is left): it has no data alias, so the loader writes it with aligned 32-bit stores (`exec_write.c`) and a
  relocation that patches bytes reads and rewrites the words it touches. A second range, taken from the
  8-bit heap on demand, holds an overflow of at most 12544 B and is released when empty. `/proc/meminfo` reports the
  IRAM-only part apart (`duneos_meminfo_exec_split`). A PSRAM app
  exec board allocates no pool at all.
- **The exec pool reuses holes** (`duneos_loader/src/exec_pool.c`). It is a sorted list of
  free extents over offsets (pure C, host-tested; nothing is stored in the IRAM pool). A
  load takes the smallest extent that fits, from its low end (on a board with `exec_keep_bytes`, an app of 4096 B or more that would leave the IRAM-only part's largest extent below that figure goes to an overflow range instead); an unload returns its
  extent and neighbours coalesce, so an app freed under a live one can serve the next
  load. The failure line reports the largest free extent, not the total.
- **A declared heap is not optional.** See the app manifest page.
- **Per-app memory on a PSRAM board.** A heap pool above 8 KiB is one
  `OSAL_MEM_EXTERNAL` block (`duneos_heap_pool_route`, `app_heap.c`), internal RAM only if
  PSRAM cannot serve; `launch mem:` then says `heap … (psram)`. Smaller pools and every
  no-PSRAM board keep the arena path. The data pool was already external. **Task stacks stay
  internal**: ESP-IDF only allows PSRAM task stacks with `CONFIG_SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY`,
  which no board sets, and a stack in PSRAM is unusable while the cache is off for flash/SD
  operations. **DMA**: a PSRAM pool is not DMA-capable, and nothing needs it to be. The
  framebuffer driver copies into an internal 4 KiB chunk, `spi_device_transmit` bounces any
  non-DMA-capable buffer through internal RAM, I2S `write` copies into the driver's ring, and
  the SD/FAT path bounces too; apps' `.data`/`.bss` already lived in PSRAM.
- **Heap code runs from flash.** `CONFIG_HEAP_PLACE_FUNCTION_INTO_FLASH=y` keeps the heap
  (`lib/heap`, `heap_caps_*`; see [Internal RAM](internal-ram.md#the-heap)) in flash, and `launch_autoboot()` keeps its app list on the
  heap instead of in `.bss`: together they move `_heap_start` 29056 B lower on the CardPuter,
  measured as +28236 B of heap total (310028 B -> 338264 B; idle free 62248 B -> 90880 B, largest block 31744 B -> 46080 B on the CardPuter), which is
  what lets WiFi start without shrinking the arena. The rule that makes it safe: **no ISR
  registered with `ESP_INTR_FLAG_IRAM`, and no `IRAM_ATTR` function, may call the heap**
  (`test_ram02_static_ram.py`; ADR 008 addendum).
- The RAM gate of `dbt system size` models all of this: see
  [System images](dbt/system-images.md#ram-budget-gate).

## Adding an SDK

The kernel core is SDK-neutral; a new SDK adds files beside it and edits none of them:

1. `platform/<sdk>/setup.cmake`, included by the root `CMakeLists.txt` before `project()` for every board whose `board.yaml` says `sdk: <sdk>` (dashes become underscores in the directory). It holds everything the SDK needs before the project starts: its configuration fragments, component directories and its own project file.
2. An entry component under `platform/<sdk>/` that calls `duneos_boot_run()` from the SDK's own entry point and implements the four functions of `duneos/platform.h`: `duneos_platform_early_console()`, `duneos_platform_reset_cause()`, `duneos_platform_boot_stack_bytes()` and `duneos_platform_console_backend()`. The core boot file, `kernel/duneos_boot/duneos_boot.c`, is compiled in place by that component.
3. `tools/dbt/toolchain/<sdk>.py`, a plugin with every member of `REQUIRED_MEMBERS` in `tools/dbt/toolchain/__init__.py`. `dbt` refuses a plugin that lacks one, by name. The plugin's `setup_cmake()` returns the file of step 1.

The kernel's source list is in `kernel/duneos_kernel/sources.cmake`, shared by every SDK; only the component registration differs.
