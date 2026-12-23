# Kernel / userspace boundary

DuneOS keeps the kernel small and pushes as much as possible into userspace.
The boundary between them is a function-pointer table, not a CPU privilege
level — there is [no MMU](architecture.md#no-mmu) to enforce one.

## What lives where

**In the kernel:**

- the ELF loader and relocation,
- the supervisor (app slots, FreeRTOS tasks, mailboxes) and the `klog` ring,
- the VFS and the POSIX glue (PicoLibc `_write`, `_read`, … → VFS),
- the bus-level drivers that have to be shared and arbitrated: UART, GPIO,
  the I2C and SPI bus controllers, the framebuffer, the input subsystem,
  WiFi/Ethernet control.

**In userspace (apps and the SDK libraries under `sdk/`):**

- device drivers for specific chips, written as ordinary libraries that open a
  `/dev` node and speak the chip's protocol in C — an SSD1306 or ST7789 display,
  a CC1101 radio, an I2C/SPI fuel gauge, a GPIO expander,
- the shell and its built-in commands, the launcher, daemons, and every demo
  app.

The rule of thumb: the kernel owns the *bus* (so two apps don't corrupt each
other's I2C transactions), and userspace owns the *chip on the bus*. A fuel
gauge, for example, is a userspace `sdk/sensor/lib<chip>.c` that opens
`/dev/i2c-0`, not a kernel driver.

## `/board.info`

The kernel keeps `/board.info` (and `/sd/board.info` when a card is mounted) up to
date at every boot, on every board, display-less ones included. One `key: value` per
line; apps read it as text. Capability keys are what board.yaml declares, not a
probe of the hardware.

The kernel reads the file first and writes it only when it is missing or unreadable,
when any line other than `heap` differs from what it would write, or when `heap`
differs by 4096 bytes or more. An ordinary boot therefore writes nothing to flash.
Read `heap` as accurate to 4 KiB: it is the free heap of the boot that last wrote
the file.

| Key | Position | Source | Written |
| --- | --- | --- | --- |
| `board` | 1 | `DUNEOS_BOARD_NAME` | always |
| `psram` | 2 | `DUNEOS_PSRAM_SIZE_MB`, decimal MB, `0` = none | always |
| `heap` | 3 | free internal heap measured at boot, bytes | always |
| `version` | 4 | `DUNEOS_VERSION_STRING` (`abi.h`) | always |
| `sd_slot` | 5 | `DUNEOS_HAS_SD` (board.yaml `has_sd`, default true) | always, `true`/`false` |
| `battery` | 6 | `DUNEOS_HAS_BATTERY` (a `battery:` section, any type) | always, `true`/`false` |
| `wifi` | 7 | `DUNEOS_HAS_WIFI` (`wifi: true`) | always, `true`/`false` |
| `backlight` | 8 | `DUNEOS_HAS_BACKLIGHT` (`display.bl_pin` >= 0) | always, `true`/`false` |
| `display`, `width`, ... `display_bus_shared` | after `backlight` | `DUNEOS_DISPLAY_*` | `DUNEOS_HAVE_DISPLAY` |
| `i2c0_scl`, `i2c0_sda` | last | `DUNEOS_I2C0_*_PIN` | `CONFIG_DUNEOS_DRV_I2C` |

The facts come from bspgen-generated `board_config.h` macros (always defined,
0 or 1, used as initialiser values in `vfs.c`, so a misspelt name fails to compile);
the text is built by the header-only `board_info.h` and compared with the file by
`board_info.c`, neither of which has an ESP-IDF include; they are host-tested by
`tests/host/test_board_info.c` and `tests/host/test_flash_boot.c`. See
[ADR 045](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/045-manifest-requires.md).

## The ABI is a function table, not syscalls

An app reaches the kernel through a table of function pointers obtained from
`duneos_symbol_table_get()` (declared in
`kernel/duneos_kernel/include/duneos/abi.h`). Each entry is a
`duneos_symbol_t`:

```c
typedef struct {
    const char *name;
    void       *ptr;
    uint32_t    required_perm;  /* 0 = always allowed */
} duneos_symbol_t;
```

There is no trap, no privilege transition — the comment in `abi.h` is explicit
that this is *not* a CPU-level syscall table, because there is no privilege
separation on Xtensa without an MMU. Apps built against `libdune.a` reach the
table through a single injected pointer (`__duneos_api_ptr`), the typed dispatch
table introduced at ABI v3. See [The ABI](abi.md) for the versioning rules.

## Permissions

Each exported symbol can carry a `required_perm` bitmask. At load time, when the
loader resolves a symbol the app imports, it refuses to bind any symbol whose
`required_perm` bits are not all present in the app's manifest `permissions`
field. The permission bits are defined in `abi.h`:

| Bit | Meaning |
| --- | --- |
| `DUNEOS_PERM_GPIO` | GPIO access |
| `DUNEOS_PERM_UART` | UART access |
| `DUNEOS_PERM_SPI` | SPI access |
| `DUNEOS_PERM_I2C` | I2C access |
| `DUNEOS_PERM_NET` | network / sockets |
| `DUNEOS_PERM_FS_READ` | filesystem reads (`open`/`stat`/`opendir`) |
| `DUNEOS_PERM_FS_WRITE` | mutating filesystem calls |
| `DUNEOS_PERM_BATTERY` | battery / fuel-gauge access |
| `DUNEOS_PERM_INPUT` | input events |
| `DUNEOS_PERM_FB` | framebuffer |
| `DUNEOS_PERM_NET_RAW` | raw 802.11 frame injection (`/dev/raw80211`) |
| `DUNEOS_PERM_AUDIO` | PCM playback and capture (`/dev/dsp`) |
| `DUNEOS_PERM_TIME` | set the wall clock (`settimeofday`, [ADR 053](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/053-wall-clock-sntp-in-userspace.md)) |
| `DUNEOS_PERM_FIRMWARE` | companion chip firmware (`/dev/companion*`) |
| `DUNEOS_PERM_NET_ADMIN` | change an interface address, a route or a DHCP server (the `SIOC*` writes), checked at call time |

Not every check happens at symbol-resolution time. The filesystem calls are a
single `open` symbol that an app defines itself (in `libdune`), so the loader
never sees it — instead the kernel checks `FS_WRITE` at call time on the
mutating wrappers (`open` for write, `unlink`, `rename`, `mkdir`, `rmdir`), per
[ADR 046](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/046-fs-write-at-call-time.md),
and `FS_READ` plus the per-device bit when a `/dev` node is opened, per
[ADR 047](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/047-fs-read-and-device-bits-at-call-time.md).

## Captured vs spawned apps

Every command a shell runs is a **spawned** app
([ADR 059](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/059-shell-spawn-and-wait.md)): the shell starts it as its foreground child in
its own task and slot (`duneos_child_spawn`), waits for its exit code and forwards its output
(`duneos_child_wait`). Threads are allowed; the app's stack comes from its manifest. With no
`heap_size` it borrows the fixed captured pool when it is free (reclaimed when it exits), else
the kernel heap; with `heap_size > 0` it has a pool of its own.

**Captured mode** remains in the kernel for the QEMU payload (`qemu_captured`): the caller runs
the `.dap` *inline*, inside its own task, with a `setjmp` checkpoint installed before `app_main()`.
Whoever uses it honours three contracts
([ADR 016](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/016-captured-app-exit.md),
spelled out in the "Captured app contract" block of
`kernel/duneos_kernel/include/duneos/libdune.h`):

1. **No `pthread_create`.** The kernel refuses it with `EPERM` — a thread would
   outlive the captured app when it unwinds and corrupt the caller's task.
2. **`malloc` is bounded and dies with the run.** The kernel lends the caller one
   fixed pool (`CONFIG_DUNEOS_CAPTURED_POOL_KB`: 8 KiB on the CardPuter, from the
   app arena; 32 KiB on PSRAM boards, from PSRAM) for the length of the run
   and resets it when the run ends, by return and by `duneos_exit` alike.
   A leak is reclaimed; a request the pool cannot serve returns `NULL`; keep no
   pointer past the run. Only where no pool was carved (the PSRAM carve failed at boot, or on a
   no-PSRAM board the arena shrank below four times the pool) does the run fall back
   to the global kernel heap, so keep freeing.
3. **Close what you open.** Only memory is reclaimed — there is no slot teardown
   to reclaim descriptors.

`duneos_exit()` from a captured app does **not** call `vTaskDelete(NULL)` (which
would kill the caller) — it `longjmp`s back to the loader's checkpoint.
