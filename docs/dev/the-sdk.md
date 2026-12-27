# The SDK

The DuneOS SDK is what you write apps against. It is two layers:

- **`libdune.a`** — a POSIX subset (file I/O, memory, threads, time) plus the
  DuneOS-specific calls (`duneos_exit`, IPC, the supervisor and loader). It is
  linked into every app **automatically** by `dbt build`, so an app is plain C
  with an `app_main(void)` entry point and standard `#include`s.
- **The libraries under `sdk/`** — higher-level, opt-in helpers: drawing
  (`libgfx`), displays (`libdisp`/`libst7789`), portable input (`libinput`), a
  small widget toolkit (`libui`), battery gauges (`libbattery`), and more. An
  app pulls these in through its manifest's `capabilities` and `sources` lists.

This page is the reference. For the hands-on walkthrough, see
[Writing an app](writing-an-app.md); for how an app reaches the kernel at all,
see [The ABI](abi.md).

## What `libdune.a` is

`libdune.a` provides the C surface an app expects — `open`, `read`, `malloc`,
`pthread_create`, `clock_gettime`, and so on — without a full libc runtime
underneath it. The standard-library implementation it builds against is
**PicoLibc**: the headers of the toolchain's PicoLibc laid over a pinned
upstream PicoLibc that `dbt` builds for the app without thread-local storage
(`third_party/picolibc`, cached under `build/applibc/` on first build, so the
first `dbt build` on a machine takes about a minute longer and needs `cmake`).
The kernel keeps the SDK's own PicoLibc. Every call that must reach the kernel is a thin wrapper that
dispatches through a single injected pointer, `__duneos_api_ptr`, to the typed
`duneos_api_t` table (see [The ABI](abi.md#the-typed-dispatch-table)). That
table has one sub-struct per module — `fs`, `mem`, `thread`, `time`, `sys` —
mirroring the libdune source files.

Two consequences worth internalising before you write anything:

- **You do not call the kernel directly.** You call POSIX (or the
  `duneos_*` extensions) and libdune routes it. The kernel's job is to validate
  buffers, enforce permissions, and reach the VFS.
- **`__duneos_api_ptr` is NULL until the loader fills it in**, just before
  `app_main()`. Calling any libdune function before `app_main()` is entered
  (for example from a C constructor) is undefined.

### How `dbt build` links it

You never build or name `libdune.a` yourself. `tools/dbt/builder.py` compiles
it once per architecture (cached at `libdune/build/<arch>/libdune.a`) from the
`.c` files in `libdune/src/`, and appends it to the final link of every `.dap`.
The archive is selected with `-r`-style member selection: the moment your app
references any libdune symbol, the linker pulls in `libdune_ptr.c`, which
defines the `__duneos_api_ptr` anchor the loader looks for.

## The libdune modules

The POSIX surface is split across the files in `libdune/src/`. Standard POSIX
calls need **no DuneOS include** — just the normal `<unistd.h>`, `<fcntl.h>`,
`<pthread.h>`, `<time.h>`. The non-POSIX extensions (the `sys` group) are
declared in `<duneos/libdune.h>`. Which standard interfaces an app can link
today is measured in [POSIX conformance](posix-conformance.md).

| Module | Header | What it gives |
| --- | --- | --- |
| `libdune_ptr` | — | the `__duneos_api_ptr` anchor; no app-facing calls |
| `libdune_fs` | `<fcntl.h>`, `<dirent.h>`, … | `open`/`close`/`read`/`write`/`lseek`/`stat`/`fstat`/`unlink`/`rename`/`mkdir`/`rmdir`, `opendir`/`readdir`/`closedir`, `dup`/`dup2`, `fcntl`/`ioctl`, `dprintf` |
| `libdune_mem` | `<stdlib.h>` | `malloc`/`free`/`realloc`/`calloc` |
| `libdune_thread` | `<pthread.h>`, `<semaphore.h>` | `pthread_*` (create/join/exit/self, mutexes), POSIX `sem_*` |
| `libdune_pthread`, `libdune_key` | `<pthread.h>` | thread, mutex, cond and rwlock attributes, cancellation (refused), thread-specific data |
| `libdune_time` | `<time.h>`, `<unistd.h>` | `clock_gettime`/`gettimeofday`, `usleep`/`sleep`/`nanosleep` |
| `libdune_termios` | `<termios.h>` | `tcgetattr`/`tcsetattr`, `cfgetispeed`/`cfgetospeed`/`cfsetispeed`/`cfsetospeed`/`cfsetspeed`, `cfmakeraw`, `tcflush`, `tcdrain`, over the `TCGETS` ioctls of `/dev/ttyS*` and `/dev/ttyGS0` |
| `libdune_sys` | `<duneos/libdune.h>` | `duneos_exit`, IPC, supervisor, loader, VFS queries, config/data paths |

### Files and the VFS (`libdune_fs`)

Every I/O call routes through the kernel VFS, so the same code reaches flash,
the SD card, and `/dev` nodes uniformly. The VFS is a fd-based POSIX layer; the
flash filesystem mounts at the **root** (`/bin`, `/etc`, `/board.info` — there
is no `/flash` prefix), and the SD card at `/sd`. A few calls are special
because PicoLibc cannot express them the usual way:

- **`printf` is not an exported kernel symbol.** Apps reach it through
  PicoLibc → `_write()` → the VFS, exactly like any other stdout write.
  Exporting it directly would bypass the VFS, so the ABI deliberately omits it
  ([The ABI](abi.md#the-symbol-table)).
- **`dprintf` is implemented locally** as `vsnprintf` into a 256-byte stack
  buffer followed by `write()` — forwarding a `va_list` through a
  function-pointer indirection would be undefined behaviour.
- **`dup`/`dup2` cannot have their address taken safely** in the libc, so the
  kernel exposes them as `duneos_dup`/`duneos_dup2` and `libdune_fs` wraps them
  back to the standard names.

!!! warning "A bin app that reads its arguments needs `FS_READ`"
    Shell built-ins retrieve `argc`/`argv` with `duneos_bin_args()`
    (`<duneos/bin_args.h>`), which `open()`s `/tmp/.exec_args`. That open is
    gated on the `FS_READ` permission bit. With `permissions: 0` the open fails
    silently, `argc` comes back `0`, and the app never sees its arguments — a
    fault invisible to host tests and visible only on hardware. Any
    arg-reading bin must declare `permissions: 32` (`FS_READ`) or higher.
    The shell always writes `argv[0]`, so `argc == 0` means the file never
    arrived: refuse to run rather than treat it as "no operands".

### Memory (`libdune_mem`)

`malloc`/`free`/`realloc`/`calloc` allocate from the app's **per-app heap pool**
when the manifest declares `heap_size > 0`. With no `heap_size`, the app borrows
the fixed captured pool (8 KiB, 32 KiB in PSRAM on PSRAM boards) when it is free,
reclaimed when the app exits; a second concurrent child uses the **global kernel
heap**, so free what you allocate. A request the pool cannot serve returns `NULL`:
declare a `heap_size` if you need more (see [Captured vs spawned](#captured-vs-spawned)).

### Threads (`libdune_thread`)

`pthread_*` and the POSIX `sem_*` calls reach the kernel's pthread
implementation (ESP-IDF over FreeRTOS). **`pthread_create` only works in spawned
mode.** A captured app that calls it gets `EPERM` from the kernel, see the
contract below. Raw FreeRTOS primitives (`xTaskCreate`, `vTaskDelay`) are not
part of the ABI; FreeRTOS is an implementation detail.

A thread does not outlive its app: when the app ends, the kernel stops every
thread the app created that is still running before the app's memory is
released, so join or stop your threads yourself if they have cleanup to do.

What an app can use: threads (`pthread_create`, `_join`, `_detach`, `_exit`,
`_self`, `_equal`) and their attributes (`pthread_attr_*`: stack size and detach
state), mutexes with `pthread_mutexattr_settype`, `pthread_mutex_timedlock`,
condition variables (`pthread_cond_*`, `pthread_condattr_*`), reader/writer
locks (`pthread_rwlock_*`), `pthread_once`, thread-specific data
(`pthread_key_*`, `pthread_getspecific`, `pthread_setspecific`),
`sched_yield`, and the semaphores of `<semaphore.h>` (`sem_init`, `_wait`,
`_trywait`, `_timedwait`, `_post`, `_getvalue`, `_destroy`). Named semaphores,
barriers, spin locks and priority scheduling are not provided.

- **Stack cost.** A thread's stack comes from internal RAM, 3072 bytes unless
  `pthread_attr_setstacksize` says otherwise (minimum 768, no upper cap). A
  request the heap cannot serve makes `pthread_create` return `EAGAIN` or
  `ENOMEM`; the board keeps running. Several 8 KiB threads can starve the WiFi
  bring-up on a board without PSRAM, so size them with care.
- **Keys** live in the app: at most 16 per app;
  `pthread_key_create` returns `EAGAIN` past that. A thread's values and their
  destructors are released when the thread ends, however it ends.
- **Cond vars** time out against the clock named in their attribute:
  `pthread_condattr_setclock(CLOCK_MONOTONIC)` makes `pthread_cond_timedwait`
  immune to the wall clock being set (SNTP). `CLOCK_REALTIME` is the default;
  any other clock is `EINVAL`. `sem_timedwait`, the rwlock and mutex timed waits
  measure `CLOCK_REALTIME`, as POSIX says.
- **Cancellation is refused.** `pthread_cancel` always returns `ENOSYS`.
  `pthread_setcancelstate` and `pthread_setcanceltype` store and report the
  value and no request is ever pending, so `pthread_testcancel` does nothing.
- **`pthread_exit` on the app's main task** ends the instance with exit code 0,
  like a return from `app_main`. The instance does not wait for its other
  threads.
- **Which blocking calls let a stop through.** `pthread_cond_wait`,
  `pthread_cond_timedwait`, `sem_wait`, `sem_timedwait`, `pthread_join`,
  `clock_nanosleep`, `sleep`, `usleep` and `nanosleep` on the app's own task
  end at once when the app is stopped (`kill`, a restart). A mutex or rwlock
  wait does not: keep critical sections short. Threads of the app are not
  stopped with it; join them, or make them watch a flag, before you return.
- **Undestroyed objects leak.** A cond, rwlock or mutex the app never destroys
  stays in the kernel heap after the app ends, as `pthread_mutex_init` always
  did. Destroy what you init.

### Time (`libdune_time`)

`clock_gettime`, `clock_getres`, `gettimeofday`, `usleep`, `sleep`,
`nanosleep` and `clock_nanosleep` share the kernel's monotonic clock and RTC.
**The supported clocks are `CLOCK_REALTIME` and `CLOCK_MONOTONIC`**, both with
1 microsecond resolution; `clock_nanosleep` takes flags 0 or `TIMER_ABSTIME`
and fails with `EINVAL` for anything else. `clock_settime(CLOCK_REALTIME)`
needs the `TIME` permission, like `settimeofday`. `time`, `gmtime`,
`gmtime_r` and `difftime` are linked into the app from the libc and read the
same clock.

**Calendar time and the zone.** `localtime`, `localtime_r`, `mktime`, `timegm`,
`strftime`, `tzset`, `asctime`, `asctime_r`, `ctime` and `ctime_r` are linked
into the app too. They take the zone from the app's own `TZ`
(`getenv("TZ")`, so `setenv("TZ", ...)` followed by `tzset()` changes it for
the app and its children). Unset `TZ` is UTC. A POSIX string is accepted:
`std offset [dst [offset] [,start[/time],end[/time]]]`, where a name is three or
more letters or is quoted as `<+03>`, the offset counts west of Greenwich
(a zone east of Greenwich has a negative offset), and a rule is `Mm.w.d`, `Jn` or `n`. There is no zone
database and no `:Europe/Paris` form. A `TZ` that is set but empty is the libc's
`EST5EDT`, not UTC. The functions share the libc's tables behind a recursive lock,
so several threads of the app may call them; `localtime`, `ctime` and `asctime`
return one buffer shared by the app, as POSIX allows. An app that uses `strftime`
and `localtime_r` grows by about 27 KiB of code, loaded into the exec pool. **`nanosleep` is not in the ESP-IDF libc**, the kernel provides it.
Use these for delays; never reach for `vTaskDelay` (it is neither exported nor
portable).

### Environment and signals (`libdune_env`, `libdune_signal`)

`getenv`, `setenv`, `unsetenv` and `environ` belong to the app: an app starts
with an empty environment unless its parent had one, and a child it starts
inherits a copy of the parent's `environ` when it is spawned. The copy is
bounded to 512 bytes; a larger environment makes the spawn fail with `E2BIG`.

`signal`, `sigaction`, `raise` and `abort` work on the signals `SIGINT`,
`SIGTERM` and `SIGKILL` (the ones a stop can carry) plus any number below 32 for
`raise`. `sigaction` accepts flags 0 and `SA_RESETHAND`; any other flag is
`EINVAL`. `SIGKILL` and `SIGSTOP` cannot be caught. There is no asynchronous
delivery: a handler runs at a safe point on the app's own task, which is where
the app waits in `select`, `poll`, a sleep, `pthread_cond_wait`, `sem_wait`,
`pthread_join` or `pause`. The interrupted call returns `-1` with `EINTR`
(`usleep`, `sleep` and `nanosleep` report the time left). An app that never
reaches such a call is not interrupted. A handler cannot cancel a stop: the
supervisor still forces the app out after its grace period, whatever the
handler or `SIG_IGN` says. An app ended by a signal reports 128 plus its
number (130, 143, 137; `abort` gives 134).

`kill(pid, sig)` reaches the children the caller started, with signal 0
(is it alive), `SIGINT`, `SIGTERM` or `SIGKILL`; anything else is `EINVAL`, and
a pid that is not the caller's running child is `ESRCH`. `sigprocmask`,
`sigpending`, `sigsuspend`, `sigwait`, `sigqueue`, `sigtimedwait` and
`sigwaitinfo` exist so code links, and fail with `ENOSYS`; `alarm`,
`pthread_kill` and `pthread_sigmask` do not exist.

### Processes (`libdune_spawn`)

There is no `fork` and no `exec` (no MMU). An app starts another with
`posix_spawn` or `posix_spawnp` and waits for it with `waitpid` or `wait`; the
child is a foreground child of the caller, with its own task, stack and
permissions (launching lends no authority: the caller's manifest is not checked).
`posix_spawnp` looks for `NAME.dap` in `/bin`, `/sd/bin` and `/sd/apps`, as `run`
does; `posix_spawn` takes a path. Only an app's main task may spawn: a thread
gets `EPERM`. A caller holds at most six live children, then `EAGAIN` (RAM can
refuse earlier with `ENOMEM`). Every launch has a pid; `getpid()` is the app's own
(a thread answers the same) and `getppid()` is the spawning app's, or 1 when no
app spawned it or its parent has ended. `exit`, `_exit` and `_Exit` end the app
with that code; no `atexit` handler runs and no stdio is flushed.

The argument vector reaches the child through `duneos_bin_args()` (511 bytes in
all: more is `E2BIG`, a line break inside an argument is `EINVAL`); the working
directory it reads is `/sd`. An `envp` becomes the child's environment, `NULL`
passes the caller's on (512 bytes at most). The parent needs no file permission
to pass arguments.

The descriptor table is shared by every task, so a file action cannot move
descriptors: it sets where the **child's** standard streams go, and only fds 0, 1
and 2 can be a target (`EBADF` for any other). `addopen` is opened for the child
and judged by the child's permissions (a child without `FS_WRITE` cannot be
given a file to write: `EACCES`); `adddup2(fd, 1)` copies a descriptor the caller
holds; `addclose` makes reads return 0 and writes fail with `EBADF`. Actions apply
in order. With no action on fd 1, a child's output goes where its caller's does,
while the caller runs, not only while it waits. Attribute flags other than 0 are
`EINVAL`; `posix_spawnattr_*` only stores what it is given.

`waitpid(pid, &status, options)` takes a child's pid or -1, and options 0 or
`WNOHANG` (0 back while the child still runs); the status is delivered once,
then `ECHILD`. `status` is the `<sys/wait.h>` word: an app's own exit code,
`exit(139)` included, is `WIFEXITED`; a stop (Ctrl-C, `kill`, `service NAME stop`), a fault, a
stack overflow or the app watchdog is `WIFSIGNALED`: `SIGINT`,
`SIGTERM` or `SIGKILL` for a stop, `SIGKILL` for the watchdog, `SIGSEGV`, `SIGILL`, `SIGFPE` or `SIGABRT` for a
fault. In the shell, `$?` is 128 plus that number. A child that is never waited for holds one of the
eight child records until its parent ends, and a child whose parent ends is
stopped.

On a serial console, Ctrl-C is taken by the kernel, not by the program: a program in the foreground reads
`STDIN_FILENO` through the console's terminal (a job reads `EIO`), and the key raises `SIGINT` on every foreground
task. Catch `SIGINT` to end a loop and still print a summary; do not compare a byte with `0x03`.

### DuneOS extensions (`libdune_sys`)

Everything beyond POSIX lives in `<duneos/libdune.h>`:

- **Lifecycle** — `duneos_exit(code)` (never returns), `duneos_service_ready()`
  for daemons, `duneos_wdt_reset()` to kick the per-app software watchdog.
- **IPC** — `duneos_send(dest, data, len)` / `duneos_recv(&msg, timeout_ms)`
  route fixed-size messages through the destination app's mailbox. No shared
  memory.
- **Supervisor** — `duneos_supervisor_launch`, `_running_count`,
  `_wait_for_completion`, `_list_slots`, `_list_mem`, `_restart_by_name`,
  `_chain`. Prefer `duneos_supervisor_wait_for_completion(target)` over polling
  `running_count` in a `usleep` loop — the former blocks on a semaphore instead
  of busy-waiting.
- **VFS queries** — `duneos_vfs_list_mounts`, `duneos_vfs_flash_available`,
  `duneos_vfs_sd_available`.
- **Dynamic loader** — `duneos_loader_load`/`_run`/`_run_captured`/`_unload`/
  `_get_manifest`, used by the shell's `run` command.
- **Paths** — `duneos_config_path(app, …)` builds `/etc/<app>/config.yaml`;
  `duneos_data_path(app, file, …)` builds (and creates) `/data/<app>/<file>`
  for small writable state, with `duneos_data_path_lookup()` as its read-only
  twin for apps without `FS_WRITE`.
- **Preferences** — `duneos_pref_get(key, out, outsz)` and
  `duneos_pref_set(key, value)` (0 / -errno) read and write the system prefs
  file `/data/settings/prefs`, one `key: value` per line (key 1-31 of
  `[a-z0-9_.]`, value up to 63 bytes, file up to 1024 B). `get` needs FS_READ
  and gives `-ENOENT` for an absent key; `set` needs FS_WRITE, rewrites the file
  through `prefs.tmp` + `rename`, and keeps lines it does not understand. Both
  return `-ENODEV` and write nothing when `/data` is not mounted
  ([ADR 054](../adr/054-persisted-system-preferences.md)). Apps read the theme
  through `sdk/ui`, never the file. `duneos_input_open()` reads `input.encoder_invert`
  (`1` flips the wheel, relative to the board) and `input.long_ms` (300-2000 ms,
  the long-press threshold of keys that already have one); anything else falls
  back to the board's value, and an app linking `libinput_fd.c` needs FS_READ
  ([input intents](../../sdk/input/README.md)).
- **Low level** — `duneos_sys_restart()`, `duneos_sys_free_heap()`.

## SDK libraries

The libraries under `sdk/` are ordinary C you compile *into* your app — not a
shared runtime. You add them with two manifest keys: a `capabilities` token
pulls the matching library in automatically (the resolver maps, for example,
`display` → the display sources), and `sources` lets you name individual files
with the `$SDK`/`$ROOT` prefixes. Each library ships its public header under
`sdk/<area>/include/duneos/`, so an app includes `<duneos/<name>.h>` and the
build finds it.

They split into a handful of areas, each documented on its own page:

| Area | Headers | What it covers |
| --- | --- | --- |
| [Graphics & display](../../sdk/display/README.md) | `<duneos/gfx.h>`, `<duneos/disp.h>` | RGB565 drawing (`libgfx`), buffered vs stream modes, the chip-agnostic display front-end (`libdisp`) and the ST7789 backend |
| [UI widget toolkit](../../sdk/ui/README.md) | `<duneos/ui.h>`, `<duneos/ui_carousel.h>` | `libui` — lists, title/status bars, text entry, on-screen keyboard — and the launcher's reusable icon carousel |
| [Input & intents](../../sdk/input/README.md) | `<duneos/input.h>` | `libinput` — portable input: raw hardware events translated into a small vocabulary of **intents** so apps are not keyboard-bound (ADR 042) |
| [Sensors & battery](../../sdk/sensor/README.md) | `<duneos/battery.h>` | `libbattery` — chip-agnostic fuel-gauge reads, backend selected from the board YAML |
| [Access point & HTTP server](../../sdk/net/README.md) | `<duneos/httpd.h>`, `<duneos/psk_file.h>` | the soft-AP calls, the poll-driven HTTP server and reading a passphrase from a file |
| [App manifest & capabilities](sdk/app-manifest.md) | `<duneos/appmeta.h>` | the `duneos.yaml` manifest, the permission bitmask, `capabilities`/`requires`, and `libappmeta` for launchers |

Other areas under `sdk/` follow the same shape — `sdk/game`, `sdk/ir`,
`sdk/radio`, `sdk/nfc`, `sdk/net` (`wpa_conf.c`, the reader and writer of `wpa_supplicant.conf` (`<duneos/wpa_conf.h>`), `wpa_client.c`, the client of the `wpa_supplicant` control requests (`<duneos/wpa_client.h>`), `wpa_scan.c`, the `SCAN_RESULTS` table (`<duneos/wpa_scan.h>`), `net_exclusive.c` with `net_exclusive_sys.c`, which start the station or the access point one at a time on a board without PSRAM (`<duneos/net_exclusive.h>`, see [Networking](networking.md)), `known_yaml.c`, the reader of the old saved-network list that [`wpa_migrate`](../../apps/system/wpa_migrate/README.md) converts, `httpd.c`, the small poll-driven HTTP server, and `psk_file.c`, which reads a passphrase from a file; see [Access point & HTTP server](../../sdk/net/README.md)), `sdk/log`, `sdk/re` (the regex matcher `re.c` and the one shell/`find` glob matcher `glob.c`, `<duneos/glob.h>`), `sdk/image` — each with a
header in its `include/duneos/` directory.

### Infrared (`sdk/ir`)

Userspace, pure C, no allocation, linked by the app that wants it:

| File | Header | What it does |
| --- | --- | --- |
| `ir_decode.c` | `<duneos/ir_decode.h>` | `ir_decode()` and `ir_decode_proto()` turn LIRC mode2 samples from `/dev/lirc0` into a frame for one of 14 protocols (NEC, NECext, NEC42, NEC42ext, Samsung32, RC5, RC5X, RC6, SIRC, SIRC15, SIRC20, Kaseikyo, RCA, Pioneer); `ir_proto_*` give names, field widths, carrier, duty and repeats |
| `ir_encode.c` | `<duneos/ir_encode.h>` | the inverse, `ir_encode()`, plus `ir_encode_raw()` for a raw waveform; the words go to `write()` on `/dev/lirc0` |
| `ir_file.c` | `<duneos/ir_file.h>` | the Flipper `.ir` format: a streaming reader (`ir_reader_next`, one record per call from a fixed buffer, a `data:` line of any length), an exact serializer, and crash-safe edits (`ir_edit_*`: write `<path>.tmp`, unlink, rename; `ir_edit_recover` completes an interrupted one) over a file-system table the app supplies |
| `ir_learn.c` | `<duneos/ir_learn.h>` | Learn: `ir_learn_raw_append` joins the frames of one signal into a raw record (the silence between two frames kept as a space duration, 1024-duration bound), `ir_learn_gap_us` measures that silence from the receive timeout and the app's own clock |

The kernel side, `/dev/lirc0`, follows the board's `ir:` block: `rx_pin` adds the receiver
(`CONFIG_DUNEOS_DRV_IR_RX`), `tx_pin` the emitter, either alone is enough. On a transmit-only board
`LIRC_GET_FEATURES` reports only `LIRC_CAN_SEND_PULSE` and a read-access `open()` fails with
`ENODEV`. Apps ask for a side with the capabilities `ir_rx` and `ir_tx` (`ir` keeps meaning "any");
`optional_capabilities: [ir_rx]` lets one app build without the receiver, and the generated
`<duneos/board.h>` says which sides exist (`DUNEOS_IR_HAS_RX`, `DUNEOS_IR_HAS_TX`). A write may carry
up to 1024 words; a run over 32 767 us is split into several RMT symbols instead of clamped. A raw
capture of up to 1024 runs is read with repeated `read()` calls until the `LIRC_MODE2_TIMEOUT` word,
because the driver wakes the reader mid-frame.

An address or command is the value Flipper writes in its file: the first 4 bytes, little-endian. Send
a protocol's repeats with `ir_proto_repeats()`. The `infrared` app is the reference user.

### GPIO, SPI and serial devices

GPIO, SPI and serial ports follow the Linux interfaces, so Linux man pages and ported
code apply ([ADR 019](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/019-linux-device-interface-semantics.md)).

- **GPIO** (`<duneos/gpio_ioctl.h>`, permission `GPIO`). `/dev/gpiochip<N>` speaks Linux's
  v2 character-device interface (`<linux/gpio.h>`): `GPIO_GET_CHIPINFO_IOCTL`,
  `GPIO_V2_GET_LINEINFO_IOCTL`, and `GPIO_V2_GET_LINE_IOCTL`, which returns a line-request fd
  for up to 16 lines with `INPUT`, `OUTPUT`, `ACTIVE_LOW`, `BIAS_PULL_UP`/`PULL_DOWN`/`DISABLED`
  and `EDGE_RISING`/`EDGE_FALLING` flags. On that fd `GPIO_V2_LINE_GET_VALUES_IOCTL`,
  `GPIO_V2_LINE_SET_VALUES_IOCTL` and `GPIO_V2_LINE_SET_CONFIG_IOCTL` work by bit mask, and
  `read()` returns `struct gpio_v2_line_event` records (timestamps in nanoseconds on the
  monotonic clock). Closing the fd releases the lines; a line held by another request answers
  `EBUSY`. The header's `gpio_v2_request()`, `gpio_v2_get()` and `gpio_v2_set()` wrap the
  request struct, which is 592 bytes and so belongs on the heap, not on a stack. Deviations
  from Linux (no debounce or open-drain, 16 lines and 8 requests at most, edge events on the
  native chip only) are listed at the top of the header.

- **SPI** (`<duneos/spidev.h>`, permission `SPI`). Each chip-select a board
  declares on a raw bus is one node, `/dev/spidev<B>.<C>`; the board macros
  `DUNEOS_DISPLAY_SPI_DEV` and `DUNEOS_RADIO_SPI_DEV` name the display's and
  the radio's. Set the mode and speed with `SPI_IOC_WR_MODE` and
  `SPI_IOC_WR_MAX_SPEED_HZ`, then `write()`/`read()` for one direction or
  `ioctl(fd, SPI_IOC_MESSAGE(n), xfers)` for full duplex (it returns the bytes
  moved). Mode and speed belong to the device, so every open of a node shares
  them. Deviations from Linux are listed at the top of the header: `cs_change`
  is ignored, a message is at most 4096 bytes, only modes 0-3 and 8 bits per
  word exist.
- **Serial** (`<termios.h>`, permission `UART`). `tcgetattr`/`tcsetattr` on
  `/dev/ttyS<N>` change the live line: rate, 5 to 8 data bits, parity, one or
  two stop bits. Use `cfsetspeed(&t, B115200)`, or `BOTHER` with `c_ospeed` for
  a rate such as 256000. The board's `default_baud` is the rate at boot, and a
  rate you set lasts until reboot (a port that is also the console, the T-Embed's `/dev/ttyS0`, takes the console text with it). `VMIN`/`VTIME` are stored but a `read()`
  still returns within 100 ms, with no bytes when the line is idle.
  `/dev/ttyGS0` accepts the same calls and keeps the values, with no effect on
  the wire.

- **Sub-GHz capture and transmit** (`<duneos/lirc_ioctl.h>`, permission `GPIO`). On a board
  whose CC1101 declares `gdo2_pin`, `/dev/lirc1` returns the pulse and space widths of the
  chip's demodulated output as LIRC mode2 words, the format `/dev/lirc0` uses for infrared; the
  board macro `DUNEOS_RADIO_RX_DEV` names it. Put the chip in async receive first
  (`cc1101_config_rx_async()` loads the full register set and PATABLE of a preset;
  `cc1101_config_custom_rx()` loads a `Custom` preset's own pairs), open the node with
  `O_NONBLOCK`, and `read()`. A line with no carrier is noise and never idles, so the kernel
  wakes the reader every 128 queued words and an overrun is one `LIRC_MODE2_OVERFLOW` word, after
  which capture resumes. Drop the noise with the RSSI gate (`sub_gate_*`, `<duneos/sub_capture.h>`:
  poll `cc1101_read_rssi_raw()` and filter), then `sub_cap_feed()` yields the signed microsecond
  samples (up to 16384) that `sub_serialize_to()` streams into a Flipper `.sub` file; `sub_parser_*`
  reads one back a chunk at a time. A silence longer than the receive timeout (at most 32767 us,
  the default on this node) is one space of that length.
  Opened with `O_WRONLY` the same node transmits, where the board declares `gdo0_pin`
  (`DUNEOS_RADIO_TX_PIN` in the kernel, `LIRC_CAN_SEND_PULSE` in the features): configure the
  chip with `cc1101_config_tx_preset()` (or `cc1101_config_custom_tx()`), tune, open the node,
  strobe `STX`, wait the calibration time, then one `write()` of mode2 words is one blocking
  transmission, timed by the RMT, with no carrier. The node is either receiving or transmitting:
  one opener at a time. `cc1101_transmit_raw()` toggles GDO0 from the task and is only the
  fallback for a transport without the node. A frequency outside the chip's bands is refused with
  `-EINVAL` by `cc1101_freq_word()`; there is no region table. `sub_is_rolling_code()`
  recognises a KeeLoq-shaped frame so an app can warn before it replays one.
  Above the RAW samples sit the pure units the `subghz` app is built from, all host-tested:
  `sub_proto_decode()` finds a frame of Princeton, CAME, Nice FLO, Linear, GateTX or Holtek
  in a sample array (the shape is pulse-width bits of one to two or three base times, closed by
  a one-TE pulse and a gap; the base time is measured over the whole frame and a result needs a
  second frame with the same key) and labels a KeeLoq-shaped capture `KeeLoq`;
  `sub_proto_encode()` builds the frames of a Key file back (five repeats by default) and answers
  `-EPERM` for a rolling-code protocol, which is never encoded; `sub_proto_fill_meta()` and
  `sub_proto_meta_key()` move between a decode and the `sub_meta_t` of a Key file.
  `sub_names.h` holds the file-name rules (`[A-Za-z0-9_-]`, 1 to 40, no overwrite, lowest free
  `<Prefix>_NNN`), the frequency list the analyzer sweeps, the short list Read hops through
  (`sub_hop_tick()` keeps a frequency while a reading at or above the threshold is recent) and the
  analyzer's peak hold. The nominal times of the six protocols are re-entered from public
  descriptions; the measured time travels in the Key file's `TE:` line.

!!! note "These libraries are userspace, by design"
    A display or radio chip on an SPI/I2C bus is a *userspace* library that
    opens a `/dev` node and speaks the chip protocol in C — not a kernel driver.
    Why a given chip lands on one side of the line is on
    [Adding a driver](adding-a-driver.md).

## The manifest

Every app carries a `duneos.yaml` manifest, compiled into the `.duneos_manifest`
ELF section as JSON. It declares the app's identity, its `permissions` bitmask,
its `heap_size` (its own heap pool, see [Captured vs spawned](#captured-vs-spawned)), and the
`capabilities`/`sources` that pull the libraries above into the build. The full
field reference, the `DUNEOS_PERM_*` bits and how `dbt system check` validates
them against a board are on
[App manifest & capabilities](sdk/app-manifest.md).

## Captured vs spawned

A shell runs every command as a **spawned** app
([ADR 059](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/059-shell-spawn-and-wait.md)): its own task and slot,
threads allowed, stack from your manifest. What `heap_size` still decides is the heap: with none, the
app borrows the fixed captured pool (8 KiB, or 32 KiB in PSRAM on PSRAM boards) when it is free,
reclaimed when the app exits, and the kernel heap otherwise; with `heap_size` it has a pool of
its own, reclaimed wholesale on exit. A leak with no `heap_size` is therefore bounded but an over-pool
request returns `NULL`: declare `heap_size` if you need more, or a `libgfx` back-buffer. Either way,
`app_main()` returning is equivalent to `duneos_exit(0)`.

**Captured mode** (the app body called inline in the caller's task, with a `setjmp` checkpoint) is
kept in the kernel for the QEMU payload only; its three contracts (no `pthread_create`, free what you
`malloc`, close what you `open`) are in the "Captured app contract" block of `<duneos/libdune.h>`,
[ADR 016](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/016-captured-app-exit.md).

The rationale in full is on the
[Kernel / userspace boundary](kernel-userspace-boundary.md#captured-vs-spawned-apps)
page.

## See also

- [The ABI](abi.md) — the symbol table, the typed dispatch table, versioning.
- [Writing an app](writing-an-app.md) — the hands-on tutorial and manifest
  reference.
- [Adding a driver](adding-a-driver.md) — where a new chip or bus belongs.
