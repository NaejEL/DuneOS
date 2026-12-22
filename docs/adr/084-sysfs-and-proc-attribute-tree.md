# ADR 084 — A minimal `/sys` and `/proc` attribute tree, and the device interfaces that follow Linux

Status: Accepted 2026-12-22. Extends [ADR 019](019-linux-device-interface-semantics.md); consistent with [ADR 083](083-linux-userland-names-and-formats.md) and [ADR 062](062-native-vfs.md) (the tree is two native backends of `duneos_vfs`).

## Context

[ADR 021](021-pwm-device-interface.md) concluded that DuneOS has no sysfs. That left each scalar a device exposes (battery level, brightness) behind a private ioctl or an ambient blob, which no Linux program or habit can read, and the default route behind a private socket ioctl. GPIO, the kernel log and the USB serial gadget each carried a DuneOS-only name or call shape as well.

## Decision

1. **Two native pseudo file systems, one engine.** `/sys` and `/proc` are mounted at boot over a small generic engine (`vfs/vfs_attrfs.c`): a const node table in flash, providers that render one text line on demand, and a table of 6 handles per instance. Nothing is stored per node.
2. **`/sys`** holds `class/power_supply/battery/{type,status,capacity,voltage_now,present}` and `class/backlight/backlight0/{brightness,max_brightness,actual_brightness}`. Values are text with a trailing newline, as on Linux. A driver registers an ops table; it does not create a node. On a board with a fuel-gauge chip the gauge daemon writes the attributes (a named deviation: the chip is read in userspace by `battery_daemon`), so they exist with `present` 0 until it does.
3. **`/proc`** holds `meminfo`, `mounts`, `net/route` and `<pid>/status` (a pid is the supervisor slot index plus one). `/proc/net/route` is the Linux table; it replaces `DUNEOS_SIOCGDEFROUTE`, which is removed.
4. **Permissions** ([ADR 047](047-fs-read-and-device-bits-at-call-time.md)): power_supply needs `BATTERY` (plus `FS_WRITE` to write), backlight needs `FB` (plus `FS_WRITE`), `/proc/net/route` needs `NET`, the other `/proc` files need `FS_READ`; the directories need nothing; every other path is refused (fail-closed).
5. **The old interfaces are removed in the same change, with no alias**: `GPIOCHIP_*` and `gpio_req_t` (now the GPIO v2 uAPI), `/dev/battery0`, `/dev/backlight0`, `/dev/klog` (now `/dev/kmsg`), `/dev/ttyUSB0` (now `/dev/ttyGS0`), `DUNEOS_SIOCGDEFROUTE`, the `/tmp/battery` snapshot and `battery_pub` with it. `DUNEOS_ABI_VERSION` is 17. The PC-side name of a USB adapter is not renamed.
6. **`max_brightness` is 100 on a dimmable panel and 1 on a switch-only one**, as on Linux; the SDK reads it and falls back to 1 on `EINVAL`.

## Resident RAM (the ceiling was 512 B)

Measured on the CardPuter kernel linker map (`build-m5stack-cardputer/duneos.map`), internal RAM only; the node tables, names and providers are `.rodata`, in flash:

| Object | Section | Bytes |
| --- | --- | --- |
| `vfs_sysfs.c` instance (`s_fs`) | `.data` | 64 |
| `vfs_procfs.c` instance (`s_fs`) | `.data` | 64 |
| `vfs_attrfs.c` lock | `.data` | 8 |
| `vfs_sysfs.c` gauge store and two ops pointers | `.bss` | 16 |
| **`/sys` + `/proc`** | | **152** |

The whole kernel moved by +3092 B (`.dram0.data` + `.dram0.bss` + `.noinit`, 61168 B against 58076 B of the main checkout's build); the difference is mostly the GPIO v2 request and event tables (4096 B ring, 512 B of requests), which are not part of this ADR's ceiling.

## Consequences

- A program that reads the battery or the backlight, or a script that does `cat /proc/meminfo`, works as it does on Linux.
- Every app that used a removed interface is rebuilt; manifests that read the battery declare `BATTERY`.
- Further attributes (a thermal zone, a leds class) are a table row and a provider, not a new driver surface.

## Alternatives

- **Keep the ioctls beside the attributes.** Two ways to do one thing, and the old ones never leave. Rejected (the owner's no-alias rule of 2026-12-22).
- **A tmpfs of written files.** Costs RAM per attribute and goes stale; rejected.
