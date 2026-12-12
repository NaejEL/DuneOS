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
declared in `<duneos/libdune.h>`.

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
- **Low level** — `duneos_sys_restart()`, `duneos_sys_free_heap()`.

## The higher-level SDK libraries

The libraries under `sdk/` are ordinary C you compile *into* your app — not a
shared runtime. You add them with two manifest keys: a `capabilities` token
pulls the matching library in automatically (the capability resolver maps, for
example, `display` → the display sources), and `sources` lets you name
individual files with the `$SDK`/`$ROOT` prefixes. Each library ships its public
header under `sdk/<area>/include/duneos/`, so an app includes
`<duneos/<name>.h>` and the build finds it.

| Library | Header | What it is for |
| --- | --- | --- |
| `libgfx` | `<duneos/gfx.h>` | RGB565 drawing: fill, rect, text, pixel, blit, offscreen canvas |
| `libdisp` / `libst7789` | `<duneos/disp.h>` | chip-agnostic display front-end; the ST7789 backend |
| `libinput` | `<duneos/input.h>` | portable input: hardware events translated to **intents** |
| `libui` | `<duneos/ui.h>` | a minimal widget toolkit (lists, title/status bars, text entry, vkbd) on top of `libgfx` |
| `ui_carousel` | `<duneos/ui_carousel.h>` | the launcher's coverflow icon carousel, reusable |
| `libbattery` | `<duneos/battery.h>` | chip-agnostic battery / fuel-gauge reads |
| `libappmeta` | `<duneos/appmeta.h>` | read a `.dap`'s manifest without loading it (launchers) |
| `libimage` | `<duneos/image.h>` | `.dr` raster images (icons, sprites) |

Other areas under `sdk/` follow the same shape — `sdk/game`, `sdk/ir`,
`sdk/radio`, `sdk/nfc`, `sdk/net`, `sdk/log`, `sdk/re` — each with a header in
its `include/duneos/` directory. The three detailed below are the ones most apps
touch.

### Drawing: `libgfx`

`<duneos/gfx.h>` is the drawing API. `gfx_open()` picks the best display backend
at runtime: `/dev/fb0` (the kernel PSRAM framebuffer, on boards that have it) or
the userspace `libst7789` streaming path. Colours are RGB565; pack them with
`GFX_RGB(r, g, b)`.

It has two drawing models, chosen at open time by the app's memory budget:

- **`GFX_MODE_BUFFERED`** (the default, `gfx_open()`): all drawing goes into a
  userspace back-buffer and `gfx_flush()` pushes the whole frame at once. Best
  for animation and per-pixel work, but the back-buffer costs
  `width × height × 2` bytes — 63 KiB on a 240×135 CardPuter, 150 KiB on a
  320×240 panel. The app's `heap_size` must cover it plus slack.
- **`GFX_MODE_STREAM`** (`gfx_open_mode(GFX_MODE_STREAM)`): no back-buffer; each
  call writes straight to the display, `gfx_flush()` is a no-op. Tiny memory
  cost, at the price of `gfx_pixel()` being one SPI transaction per pixel —
  prefer the batched calls (`gfx_rect`/`gfx_text`/`gfx_blit`). This mode exists
  so the graphical launcher and several gfx apps can coexist on the CardPuter's
  no-PSRAM DRAM (Phase 24.10).

!!! tip "Size per-row buffers with `GFX_MAX_ROW_PX`"
    When you compose a row on the stack, size it with `GFX_MAX_ROW_PX` (320),
    never one board's width — a 240-wide buffer overflows the stack on a 320 px
    panel. For flicker-free partial redraws, compose the moving region in a
    `gfx_canvas_new()` offscreen canvas and `gfx_canvas_present()` it in one
    blit.

### Displays: `libdisp` and `libst7789`

`<duneos/disp.h>` is the chip-agnostic display front-end. The chip library
(`libst7789.c`, future `libssd1306.c`, …) defines the `duneos_disp_ops` symbol;
`libdisp.c` dispatches through it and never changes as chips are added. Most
apps should use `libgfx` and let it choose; reach for `disp.h` directly only
when a back-buffer is too expensive and you want to draw line-by-line (see
`apps/user/g_shell`).

The split follows the [driver boundary](adding-a-driver.md): a display chip on
an SPI bus is **userspace**. The userspace `libst7789` opens its SPI node at
`/dev/spi-<DUNEOS_DISPLAY_DEV_INDEX>` — a macro bspgen emits into the generated
`<duneos/board.h>` from the board YAML, so no board constants are hard-coded in
app code. On a PSRAM board the kernel owns the panel through `/dev/fb0`
instead, and apps there should not link `libst7789` — `libgfx` picks `/dev/fb0`
on its own.

### Portable input: `libinput`

`<duneos/input.h>` is the portability model for input, and it matters because a
CardPuter has a keyboard matrix, a T-Embed has a rotary wheel plus two buttons,
and a future board may have a touchscreen. Rather than switch on raw `KEY_*`
codes, an app reads **intents**: the board declares what its hardware can
express through `ioctl(INPUT_GET_TOPOLOGY)`, and `libinput` translates the raw
events into a small fixed vocabulary the `sdk/ui` widgets dispatch on
([ADR 042](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/042-input-intents-in-the-sdk.md)).

There are nine actionable intents (plus an `INPUT_INTENT_NONE` sentinel):

| Intent | Meaning |
| --- | --- |
| `INPUT_INTENT_PREV` / `_NEXT` | primary navigation axis |
| `INPUT_INTENT_ALT_PREV` / `_ALT_NEXT` | second axis (e.g. a wave pan) |
| `INPUT_INTENT_VALIDATE` | confirm / activate |
| `INPUT_INTENT_BACK` | cancel / go up |
| `INPUT_INTENT_TEXT` | a printable character (carries `ch`) |
| `INPUT_INTENT_ERASE` | backspace |
| `INPUT_INTENT_MENU` | open the app's action menu (long-press only) |

Open the device with `duneos_input_open()`, then `duneos_input_read()` returns a
batch of translated intents. For hint lines, ask `duneos_input_intent_label()`
for the board-appropriate word ("Enter" on a keyboard, "Press"/"Turn" on a
rotary) rather than naming a physical key. `duneos_input_has_keyboard()` lets a
text field choose the line editor over the on-screen keyboard.

!!! warning "Keep translation state off the file scope in a captured app"
    `duneos_input_state_t` is caller-owned and must not be file-scope `static`
    in a captured app: static BSS lives in the app's heap pool, outside the
    shell slot's bounds, and the kernel's `read()` pointer validation rejects
    it. Put it on the stack or in a struct the app already owns, and zero it
    before the first call. (Not every app is on intents yet — `g_shell` and the
    raw `input` diagnostic read `KEY_*` directly, by design; the list is at the
    top of `<duneos/input.h>`.)

### Widgets and sensors

`libui` (`<duneos/ui.h>`) is a few-KiB, allocation-free widget toolkit on top of
`libgfx` — lists, title and status bars, text entry, an on-screen keyboard. It
is deliberately not LVGL, whose `.text` alone would overflow an app's shared
64 KiB IRAM exec pool. `ui_carousel` (`<duneos/ui_carousel.h>`) is the
launcher's coverflow icon strip, reusable by any picker; it pulls in `libimage`,
so add both `$SDK/ui/ui_carousel.c` and `$SDK/image/libimage.c` to `sources`.

`libbattery` (`<duneos/battery.h>`) is the chip-agnostic battery API:
`battery_open()` / `battery_read()` / `battery_close()`. The capability resolver
selects the backend from `board.yaml`'s `battery.type`, and the backend reads
its I2C path and address from `<duneos/board.h>` — so the app never names the
chip. This is userspace because a fuel gauge speaks a register-level I2C
protocol with a single client; ADC voltage-divider batteries stay in the kernel.
See [Adding a driver](adding-a-driver.md) for the full boundary.

## The manifest and permissions

Every app carries a `duneos.yaml` manifest, compiled into the `.duneos_manifest`
ELF section as JSON. [Writing an app](writing-an-app.md#the-manifest) lists all
the fields; the two with SDK consequences are:

- **`permissions`** — the OR of the `DUNEOS_PERM_*` bits from `abi.h`. At load
  time the loader refuses to resolve any kernel symbol whose `required_perm`
  bits the manifest does not grant. Filesystem and `/dev` access is checked a
  little differently — because `open` is one symbol the app defines itself, the
  kernel checks `FS_READ`/`FS_WRITE` and the per-device bit **at call time**
  (ADRs 046/047). The full bit table is on the
  [Kernel / userspace boundary](kernel-userspace-boundary.md#permissions) page;
  the `FS_READ`-for-arguments trap is the warning above.
- **`capabilities`** / **`sources`** — how the `sdk/` libraries above get
  compiled into the app.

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
2. **Free what you `malloc`** — there is no per-app pool to wipe; allocations
   land on the global kernel heap.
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
