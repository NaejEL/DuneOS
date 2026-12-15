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
**PicoLibc**; every call that must reach the kernel is a thin wrapper that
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
| `libdune_time` | `<time.h>`, `<unistd.h>` | `clock_gettime`/`gettimeofday`, `usleep`/`sleep`/`nanosleep` |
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
    fault invisible to host tests and visible only on hardware (USB-02). Any
    arg-reading bin must declare `permissions: 32` (`FS_READ`) or higher.

### Memory (`libdune_mem`)

`malloc`/`free`/`realloc`/`calloc` allocate from the app's **per-app heap pool**
when the manifest declares `heap_size > 0`, and from the **global kernel heap**
otherwise. Which one you get is the same switch that decides captured vs spawned
mode (below), so it is not a free choice — a captured app shares the kernel's
~50–80 KiB of free DRAM and must keep its allocations small.

### Threads (`libdune_thread`)

`pthread_*` and the POSIX `sem_*` calls dispatch to the kernel's pthread
implementation (ESP-IDF over FreeRTOS). **`pthread_create` only works in spawned
mode.** A captured app that calls it gets `EPERM` from the kernel — see the
contract below. Raw FreeRTOS primitives (`xTaskCreate`, `vTaskDelay`) are not
part of the ABI; FreeRTOS is an implementation detail.

### Time (`libdune_time`)

`clock_gettime`, `gettimeofday`, `usleep`, `sleep`, and `nanosleep` share the
kernel's monotonic clock and RTC. **`nanosleep` is not in the ESP-IDF libc** —
the kernel emulates it on top of `usleep()`. Use these for delays; never reach
for `vTaskDelay` (it is neither exported nor portable).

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
  ([input intents](sdk/input-intents.md)).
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
| [Graphics & display](sdk/graphics.md) | `<duneos/gfx.h>`, `<duneos/disp.h>` | RGB565 drawing (`libgfx`), buffered vs stream modes, the chip-agnostic display front-end (`libdisp`) and the ST7789 backend |
| [UI widget toolkit](sdk/ui-toolkit.md) | `<duneos/ui.h>`, `<duneos/ui_carousel.h>` | `libui` — lists, title/status bars, text entry, on-screen keyboard — and the launcher's reusable icon carousel |
| [Input & intents](sdk/input-intents.md) | `<duneos/input.h>` | `libinput` — portable input: raw hardware events translated into a small vocabulary of **intents** so apps are not keyboard-bound (ADR 042) |
| [Sensors & battery](sdk/sensors-battery.md) | `<duneos/battery.h>` | `libbattery` — chip-agnostic fuel-gauge reads, backend selected from the board YAML |
| [App manifest & capabilities](sdk/app-manifest.md) | `<duneos/appmeta.h>` | the `duneos.yaml` manifest, the permission bitmask, `capabilities`/`requires`, and `libappmeta` for launchers |

Other areas under `sdk/` follow the same shape — `sdk/game`, `sdk/ir`,
`sdk/radio`, `sdk/nfc`, `sdk/net` (including `sntp.c`, the SNTPv4 client `wifi_daemon` uses to set the clock, `<duneos/sntp.h>`, and `known_yaml.c`, the one reader and writer of `/data/wifi/known.yaml` shared by `wifi_daemon`, `iw` and the wifi app), `sdk/log`, `sdk/re` (the regex matcher `re.c` and the one shell/`find` glob matcher `glob.c`, `<duneos/glob.h>`), `sdk/image` — each with a
header in its `include/duneos/` directory.

!!! note "These libraries are userspace, by design"
    A display or radio chip on an SPI/I2C bus is a *userspace* library that
    opens a `/dev` node and speaks the chip protocol in C — not a kernel driver.
    Why a given chip lands on one side of the line is on
    [Adding a driver](adding-a-driver.md).

## The manifest

Every app carries a `duneos.yaml` manifest, compiled into the `.duneos_manifest`
ELF section as JSON. It declares the app's identity, its `permissions` bitmask,
its `heap_size` (which decides captured vs spawned mode, below), and the
`capabilities`/`sources` that pull the libraries above into the build. The full
field reference, the `DUNEOS_PERM_*` bits and how `dbt system check` validates
them against a board are on
[App manifest & capabilities](sdk/app-manifest.md).

## Captured vs spawned

An app runs in one of two modes, decided solely by whether its manifest declares
a `heap_size`. This is the single most important thing to get right as an SDK
author, because it changes what your code is allowed to do.

**Captured mode** (no `heap_size`): the shell runs your `.dap` *inline, in its
own task*, with a `setjmp` checkpoint installed before `app_main()`. It is cheap
but carries three contracts (spelled out in the "Captured app contract" block of
`<duneos/libdune.h>`,
[ADR 016](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/016-captured-app-exit.md)):

1. **No `pthread_create`** — the kernel returns `EPERM`; a thread would outlive
   the app and corrupt the shell's task.
2. **`malloc` is bounded and dies with the run** — allocations come from one
   fixed pool (8 KiB, or 32 KiB in PSRAM on PSRAM boards) the kernel lends the shell and resets when the run ends
   (TLSF-02), so a leak is reclaimed and an over-pool request returns `NULL`.
   Keep no pointer past the run; declare `heap_size` if you need more.
3. **Close what you `open`** — descriptors stay in the shell's fd table
   otherwise.

`duneos_exit()` is safe in captured mode: instead of `vTaskDelete(NULL)` (which
would kill the shell), the kernel `longjmp`s back to the loader's checkpoint and
unwinds cleanly.

**Spawned mode** (`heap_size > 0`): the shell gives the app its own FreeRTOS
task and a dedicated heap pool of the requested size. All three contracts are
lifted — threads are allowed and the pool is reclaimed wholesale on exit. If you
need threads, a `libgfx` back-buffer, or simply would rather not track every
allocation and descriptor, declare `heap_size` and the shell auto-dispatches you
to spawned mode. Either way, `app_main()` returning is equivalent to
`duneos_exit(0)`.

The rationale in full is on the
[Kernel / userspace boundary](kernel-userspace-boundary.md#captured-vs-spawned-apps)
page.

## See also

- [The ABI](abi.md) — the symbol table, the typed dispatch table, versioning.
- [Writing an app](writing-an-app.md) — the hands-on tutorial and manifest
  reference.
- [Adding a driver](adding-a-driver.md) — where a new chip or bus belongs.
