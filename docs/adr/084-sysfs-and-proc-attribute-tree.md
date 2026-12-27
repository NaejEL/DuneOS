# ADR 084 — A minimal `/sys` and `/proc` attribute tree, and the device interfaces that follow Linux

Status: Accepted 2026-12-22. Extends [ADR 019](019-linux-device-interface-semantics.md); consistent with [ADR 083](083-linux-userland-names-and-formats.md) and [ADR 062](062-native-vfs.md) (the tree is two native backends of `duneos_vfs`).

## Context

[ADR 021](021-pwm-device-interface.md) concluded that DuneOS has no sysfs. That left each scalar a device exposes (battery level, brightness) behind a private ioctl or an ambient blob, which no Linux program or habit can read, and the default route behind a private socket ioctl. GPIO, the kernel log and the USB serial gadget each carried a DuneOS-only name or call shape as well.

## Decision

1. **Two native pseudo file systems, one engine.** `/sys` and `/proc` are mounted at boot over a small generic engine (`vfs/vfs_attrfs.c`): a const node table in flash, providers that render one text line on demand, and a table of 6 handles per instance. Nothing is stored per node.
2. **`/sys`** holds `class/power_supply/battery/{type,status,capacity,voltage_now,present}` and `class/backlight/backlight0/{brightness,max_brightness,actual_brightness}`, and `fs/pstore/console-ramoops-0`, the previous boot's log rendered from the klog ring while it still holds some of it (since 2026-12-27; a file read through a cursor, so its lines may leave the ring under the reader). Values are text with a trailing newline, as on Linux. A driver registers an ops table; it does not create a node. On a board with a fuel-gauge chip the gauge daemon writes the attributes (a named deviation: the chip is read in userspace by `battery_daemon`), so they exist with `present` 0 until it does.
   Since 2026-12-27 also `block/{mtdblockN,mmcblk0,mmcblk0/mmcblk0p1}/{size,dev,ro,removable}` and `block/mmcblk0/device/name`: the flash partitions are a constant table bspgen writes, the card is shown as last seen, and no command goes to it. `module/supervisor/parameters/log_launches` is a switch, as a Linux module's: `1` makes each app start log its manifest, where its code went and its memory, about 500 bytes in a ring of 7680; off, those lines do not push out the log of the boot before.
3. **`/proc`** holds `meminfo`, `mtd`, `mounts`, `net/route` and `<pid>/status` (a pid is the supervisor slot index plus one). `/proc/net/route` is the Linux table; it replaces `DUNEOS_SIOCGDEFROUTE`, which is removed.
4. **Permissions** ([ADR 047](047-fs-read-and-device-bits-at-call-time.md)): as on Linux, where the attributes are world-readable, reading any `/sys` attribute, any `/proc` file or a directory needs `FS_READ` only, so `cat` needs nothing more. Writing an attribute needs the node's device bit with `FS_WRITE`: `BATTERY` for power_supply, `FB` for backlight (settings and `splash` hold them; the shells do not). Every other path is refused (fail-closed).
5. **The old interfaces are removed in the same change, with no alias**: `GPIOCHIP_*` and `gpio_req_t` (now the GPIO v2 uAPI), `/dev/battery0`, `/dev/backlight0`, `/dev/klog` (now `/dev/kmsg`), `/dev/ttyUSB0` (now `/dev/ttyGS0`), `DUNEOS_SIOCGDEFROUTE`, the `/tmp/battery` snapshot and `battery_pub` with it. `DUNEOS_ABI_VERSION` is 18. The PC-side name of a USB adapter is not renamed.
6. **`max_brightness` is 100 on a dimmable panel and 1 on a switch-only one**, as on Linux; the SDK reads it and falls back to 1 on `EINVAL`.

## Resident RAM (the ceiling was 512 B for `/sys` and `/proc`)

Measured on the CardPuter kernel linker map (`build-m5stack-cardputer/duneos.map`), internal RAM, `.data` + `.bss` + `.noinit` summed per object, against a baseline built from the spec's parent commit (975012e6) in a scratch worktree with the same toolchain. The node tables, names and providers are `.rodata`, in flash.

| Object | Baseline | Now | Change |
| --- | --- | --- | --- |
| `vfs_sysfs.c` (instance 64, gauge store and two ops pointers 16) | 0 | 80 | +80 |
| `vfs_procfs.c` instance | 0 | 64 | +64 |
| `vfs_attrfs.c` lock | 0 | 8 | +8 |
| **`/sys` + `/proc`** | | | **+152** |
| `drv_gpio.c` (the old 512-entry edge ring of 8 B, 4096 B, and its state) | 4116 | 0 | -4116 |
| `gpio_v2.c` (256-entry ring 2048 B, 8 requests 512 B, state) | 0 | 2576 | +2576 |
| `klog.c` (time stamps of the last 64 lines for the `/dev/kmsg` timestamp field) | 7709 | 8099 | +390 |
| `drv_klog.c` | 172 | 188 | +16 |
| other (`drv_spi`, `drv_ledstrip`, `drv_uart`, 4 B each) | | | +12 |
| **Kernel total** | **68520** | **67550** | **-970** |

The GPIO v2 engine replaces the old driver's ring and keeps a smaller one (256 entries, each request holding at most 64 undelivered events, so one request nobody reads cannot fill it); its request table is the only growth there. An earlier version of this ADR put the kernel at +3092 B against a main checkout build that was not the parent commit and blamed the GPIO tables; the parent-commit build shows the old ring was the same 4096 B, so the GPIO engine added 512 B at the time and the rest of that figure was the baseline's difference.

App side, `dbt system size --profile cardputer-release` and `cardputer-full` (S2a background: launcher + iconcache): the baseline is already short of the exec pool, by 1844 B, and is now short by 1796 B, so this change costs the stage nothing. The launcher reads the battery from `/sys/class/power_supply/battery` in place of the ambient blob (a reader that takes no `snprintf`, percent and status only), and the display library requests DC/RST/BL as one GPIO v2 output line request; both were first measured at +716 B in the launcher, and are brought back by building line bits by doubling instead of 64-bit shifts (no libgcc helpers in the app), a request helper for lines that share their flags (`gpio_v2_request_same`), and compile-time bit numbers in `libst7789.c`. The launcher is 20244 B in the pool. The sysbin is 186 of 256 blocks on `cardputer-release` and 177 on `cardputer-full`; `battery_pub` leaves. The shortfall is not new: the launcher hands off to `iconcache` when it does not fit, as before.

## Consequences

- A program that reads the battery or the backlight, or a script that does `cat /proc/meminfo`, works as it does on Linux.
- Every app that used a removed interface is rebuilt; reading needs only `FS_READ`, which a display app already declares.
- Further attributes (a thermal zone, a leds class) are a table row and a provider, not a new driver surface.

## Alternatives

- **Keep the ioctls beside the attributes.** Two ways to do one thing, and the old ones never leave. Rejected (the owner's no-alias rule of 2026-12-22).
- **A tmpfs of written files.** Costs RAM per attribute and goes stale; rejected.
