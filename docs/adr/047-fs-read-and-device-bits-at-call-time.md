# ADR 047 — FS_READ and the device-node bits are checked at call time; launching lends no authority

**Status:** Accepted · 2026-12-10 · amended by PERM-03 (console VFS paths, fail-closed `/dev` names)

## Context

[ADR 046](046-fs-write-at-call-time.md) moved FS_WRITE to call time because
libdune defines the filesystem calls inside every app, so the loader's
load-time `required_perm` check never sees them. FS_READ and the device bits
(GPIO, UART, SPI, I2C, NET, BATTERY, INPUT, FB, NET_RAW) were left with the
same hole: a manifest of `0` could read any file and open any `/dev` node.
ADR 046 also left the confused-deputy question open: an app may launch, or
run captured, an app whose manifest holds bits it lacks.

## Decision

**FS_READ and the device bits are enforced at call time, with ADR 046's pure
decision, attribution and refusal.** `duneos_fs_perm_needed()`
(`kernel/duneos_kernel/src/fs_perm.c`, host suite `tests/host/test_fs_perm.c`)
returns the bits a call needs; `duneos_supervisor_fs_permit()` compares them
with the calling task's permissions.

1. **FS_READ.** Outside the device paths, `open` needs FS_READ when its access
   mode reads (`O_RDONLY`, `O_RDWR`), and FS_WRITE when it writes (`O_WRONLY`,
   `O_RDWR`) or its flags hold `O_CREAT`, `O_TRUNC` or `O_APPEND`, so `O_RDWR`
   needs both. `stat` and `opendir` need FS_READ. FS_WRITE does not imply
   FS_READ. Not gated: `fstat`, `readdir`, `closedir`, `read`, `lseek`,
   `ioctl`, `select` (they act on a handle already obtained), and the kernel's
   own reads (`loader_load`, `supervisor_launch` reading a `.dap`).
2. **Device nodes.** A path that begins with `/dev/` and has no `..`
   component is a device path. `open` of one is decided by this table alone,
   whatever the flags; FS_READ and FS_WRITE are not consulted:

   | Node name after `/dev/` | Required bit |
   |---|---|
   | `gpiochip<digits>` | GPIO |
   | `ledstrip<digits>` (LED-01: an addressable strip; GPIO already lets an app drive the pin raw) | GPIO |
   | `gpio-line` (a GPIO v2 line request: its fd is made by `GPIO_V2_GET_LINE_IOCTL` on `gpiochip<digits>`, never by a path, so the row only keeps the name closed) | GPIO |
   | `lirc<digits>` (IR-01; `lirc1` is the sub-GHz capture and, opened for writing, transmit, SUBGHZ-03/04, [ADR 071](071-subghz-raw-capture.md)) | GPIO |
   | `i2c-<digits>` | I2C |
   | `spidev<digits>.<digits>` (24.12; was `spi-<digits>`) | SPI |
   | `ttyS<digits>` (was `uart<digits>`), `ttyUSB<digits>`, `usbserjtag` (Q4) | UART |
   | `console`, `uart` (so `/dev/uart` and `/dev/uart/<anything>`), `secondary`, `cdcacm` (PERM-03) | UART |
   | `fb<digits>` | FB |
   | `backlight<digits>` (SETTINGS-04, [ADR 056](056-backlight-brightness.md)) | FB |
   | `shot<digits>` (SHOTS-01, [ADR 061](061-screen-capture.md)) | FB |
   | `input/<anything>` | INPUT |
   | `battery<digits>` | BATTERY |
   | `eth<digits>` | NET |
   | `raw80211` | NET_RAW |
   | `dsp` (AUDIO-01, [ADR 049](049-audio-pcm-device-interface.md)) | AUDIO |
   | `companion<digits>` ([ADR 076](076-companion-firmware.md)) | FIRMWARE to open |
   | `power` (PWR-03, [ADR 067](067-wake-locks-and-deep-sleep.md)) | POWER |
   | `sdctl` (SETTINGS-05, [ADR 055](055-sd-card-administration.md)) | FS_READ to open; FS_WRITE for eject, remount and format, asked by the driver at call time |
   | `null`, `zero`, `kmsg`, `shellpipe`, `logic0` (Q4) | exempt; `kmsg` (was `klog`) is also writable (below) |
   | any other name (PERM-03) | refused to every app, all bits included |

   Empty and `.` components are skipped before the match, and only the first
   real component is matched: `/dev//gpiochip0`, `/dev/./gpiochip0` and
   `/dev/gpiochip0/x` all need GPIO, because the decision must not be weaker
   than whatever the VFS makes of the spelling. `unlink`, `rename`, `mkdir`
   and `rmdir` on a device path still need FS_WRITE (ADR 046).

   `kmsg` (was `klog`) takes writes from any app with no bit, with Linux `/dev/kmsg`
   semantics: one `write()` is one record, an optional leading `<0>`..`<7>`
   sets the level, the record is prefixed with the writing task's name,
   truncated to 160 characters and limited to 20 records per second per task
   (the excess is counted and reported once). It adds no authority: the ring is
   already readable by every app.

   The PERM-03 rows are the ESP-IDF console wires: `/dev/uart` (`uart_vfs.c`),
   `/dev/secondary` (`usb_serial_jtag_vfs.c`), `/dev/cdcacm` (`vfs_cdcacm.c`)
   and `/dev/console` (`stdio_vfs.c`), which reaches one of them. A name that
   matches no row is **fail-closed**: `duneos_fs_perm_needed()` returns
   `DUNEOS_FS_PERM_UNMAPPED`, which no permission set satisfies. An exemption
   is silent, a refusal names the path; the fix for a refused node is a row
   here and in `fs_perm.c`, never a manifest bit.
3. **Reading `/dev` itself is free.** `stat` and `opendir` on `/dev`, `/dev/`
   or any device path need nothing: they touch no hardware, and `ls /dev`
   stays the discovery tool.
4. **An unattributed task holds no bit and reads nothing.** ADR 046 §5's
   attribution is unchanged; its "an unattributed task may still read" is
   withdrawn. Such a task keeps the exempt device nodes only. This includes
   threads created through the ABI ≤ 2 `pthread_create` symbol, which is raw.
5. **Both entry points.** The API table (`api.c`: `open`, `stat`, `opendir`)
   and the ABI ≤ 2 symbols (`symbols.c`: `open`, `stat`, `opendir`) apply the
   same check. The load-time `SYM_P("opendir", …, FS_READ)` stays.
6. **The deny line names what is missing.** One `klog_w`, from an out-of-line
   cold function (LEG-37): the app or "unattributed task", the operation, the
   path, and the missing bits by their `abi.h` short names
   (`app 'cat': open /init.yaml denied, no FS_READ`). A name no row lists has
   no bit to name: `app 'x': open /dev/net/tap denied, unmapped device`.
7. **No caller-holds-callee check (confused deputy).** `supervisor_launch`,
   `loader_run_captured`, `start_by_name` and `restart_by_name` check nothing
   about the caller. Each callee runs under its own manifest, so the caller
   lends it no authority it did not already have; what can be launched is
   bounded by the flashed image and the SD card, which `dbt system check` and
   [ADR 011](011-threat-model.md)'s provenance plan cover. A caller-holds-callee
   rule would break, in-tree:
   - `usb_shell`/`uart_shell`/`jtag_shell` (98) running `gpio` (GPIO),
     `ping` and `ifconfig` (NET), `input` (INPUT), `battery` (BATTERY);
   - `wifi` (869) launching `wifi_daemon` (NET);
   - the launcher (869) starting `i2cscope` (I2C) and `radar` (UART);
   - `settings` (805, no FS_WRITE) handing off to `wifi` and the launcher;
   - `start` and `restart` (32) relaunching any service by name.

## Consequences

- Every manifest under `apps/` was audited against its own sources, the `$SDK`
  sources it lists and those its capabilities resolve to. The display stack
  needs GPIO|SPI|FB on every display app: `gfx.c` opens `/dev/fb0` (PSRAM
  boards), and falls back to `libst7789.c` on `/dev/spi-N` + `/dev/gpiochip0`;
  without FB a PSRAM board would quietly drive the panel behind the kernel's
  framebuffer driver. `dbt system check` warns about FB on boards without
  `CONFIG_DUNEOS_DRV_FB`; those warnings are expected. Every bin that reads
  its arguments through `duneos_bin_args()` (`/tmp/.exec_args`) needs FS_READ.
- A `.dap` built with an old manifest gets `EACCES` on reads and device opens.
  No ABI bump: no struct layout or calling convention changed, and the deny
  line names the app and the bit.
- Every non-exempt read now runs the attribution lookup that ADR 046 skipped
  for reads, on a bin's path (on its own stack since SHELL-SPAWN-01, on the shell's before), recursively for
  `find` and `du` (LEG-37). The allowed path holds no buffer and no
  formatting frame; only the board run proves the headroom.
- **Adding a device node means adding a row here, in `fs_perm.c` and in
  `test_dev_nodes`.** Without the row every app is refused it, loudly, and
  `tools/dbt/tests/test_devfs_rows.py` fails before any board run. That
  includes ESP-IDF paths a future config would register, such as
  `/dev/net/tap` (`CONFIG_ESP_NETIF_L2_TAP`): the spec enabling it picks its
  bit. A probe for a node absent from the table now sees `EACCES`, not
  `ENOENT`.
- **PERM-03 audit.** `git grep -nE '"/dev|/dev/%' -- apps sdk libdune`, plus
  the board macros boardgen emits (`DUNEOS_INPUT_DEV`, `DUNEOS_*_I2C_DEV`,
  `DUNEOS_RADIO_SPI_DEV`, `DUNEOS_DISPLAY_DEV_INDEX`) and `#include`d `.c`
  units, resolved per app for every board under `boards/` with dbt's own
  `resolve_sources()` and capability `resolve()`. Every opened path maps to a
  row and every manifest holds the bit; **no manifest changed**. The display
  apps are `drview`, `files`, `gfx_demo`, `g_shell`, `i2cscope`, `launcher`,
  `radar`, `settings`, `snake`, `splash`, `subghz_scan`,
  `test_requires_psram`, `tetris`, `waves` and `wifi`, built only for the
  boards that declare a display:
  - `/dev/gpiochip0` (GPIO): `bin/gpio`, `kb_iomatrix`, and
    through `libst7789.c` (capability `display`) every display app,
    through `libcc1101.c` `subghz_scan`.
  - `/dev/spi-<N>` (SPI): `libst7789.c:59` (`snprintf` of
    `DUNEOS_DISPLAY_DEV_INDEX`) for every display app; `subghz_scan`
    (`DUNEOS_RADIO_SPI_DEV` through `cc1101_open`).
  - `/dev/i2c-0` (I2C): `i2cscope`; `bqinfo`, `bqprov`, `battery_daemon`
    through `libbq27220.c`/`libbq25896.c` (`DUNEOS_BATTERY_I2C_DEV`,
    `DUNEOS_CHARGER_I2C_DEV`).
  - `/dev/ttyS0` (UART): `uart_shell`, `uart_echo`, `qemu_smoke`,
    `qemu_calloc`. `/dev/ttyS1` (UART): `radar` (`libld2450.c`).
    `/dev/ttyUSB0` (UART, now `/dev/ttyGS0`): `usb_shell`. `/dev/usbserjtag` (UART):
    `jtag_shell`.
  - `/dev/fb0` (FB): `gfx.c:42`, every display app. On a board without the
    framebuffer the probe still fails at the VFS (`ENOENT`) and `gfx.c`
    falls back to libdisp whatever the errno.
  - `/sys/class/backlight/backlight0` (FB + FS_WRITE to write; was `/dev/backlight0`, ADR 084): `splash` and `settings`, through
    `sdk/display/backlight.c`.
  - `/dev/input/event0` (INPUT): `bin/input`, `kb_iomatrix`,
    `drview`, `files`, `g_shell`, `i2cscope`, `launcher`, `radar`, and
    through `libinput_fd.c`/`libgame.c` `settings`, `subghz_scan`,
    `test_requires_psram`, `waves`, `wifi`, `snake`, `tetris`.
  - `/sys/class/power_supply/battery` (FS_READ; was `/dev/battery0`, ADR 084): `bin/battery`.
  - `/dev/eth0` (NET): `bin/ifconfig`.
  - `/dev/dsp` (AUDIO, added by AUDIO-01): `tone`.
  - `/dev/sdctl` (FS_READ, added by SETTINGS-05): `settings`.
  - exempt: `/dev/kmsg` (was `/dev/klog`; `bin/klog`, `logd`, `qemu_smoke`, `qemu_calloc`),
    `/dev/null` (`shell_fd_guard.c`, in every shell and `g_shell`),
    `/dev/logic0` (`i2cscope`).
  - No source under `apps/`, `sdk/` or `libdune/` opens `/dev/console`,
    `/dev/uart/…`, `/dev/secondary`, `/dev/cdcacm`, `/dev/raw80211` or any
    unmapped name; `/dev/disp0` appears only in comments. No in-tree code
    branches on `ENOENT` from a `/dev` open.
- **Kernel and ESP-IDF opens are raw and not gated**: boot stdio
  (`esp_libc/src/init.c:20` opening `/dev/console`, and the nested opens of
  `console_open()` in `esp_stdio/stdio_vfs.c:64-75`), the loader's open of
  `/dev/shellpipe` onto fd 1 (`stdout_bind()` in
  `kernel/duneos_loader/src/captured_stdout.c`) and `console_init()` in
  `kernel/duneos_boot/duneos_boot.c`. A spawned app's fd 0/1/2 are inherited,
  not opened through the check.
- Still a policy guard, not a security boundary: ADR 011 stands.

## Alternatives

- **FS_WRITE implies FS_READ** (keep ADR 046's short-circuit): rejected; the
  bits are separate in `abi.h`, and the load-time `opendir` check already
  treats them so.
- **Bits derived by dbt from `capabilities: display`**: rejected for now; the
  grant stays visible in `duneos.yaml` with no tooling change.
- **Gate `stat`/`opendir` under `/dev`**: rejected; no hardware is touched.
- **A LAUNCH bit, or caller-holds-callee**: rejected, see §7.

## Addendum — SPI nodes are `spidev<B>.<C>` (24.12)

The SPI row of the table above now matches `spidev<digits>.<digits>`, one node per
chip-select ([ADR 019](019-linux-device-interface-semantics.md)). `/dev/spi-<N>`
is gone and is refused like any unmapped name. Where the audit above says
`/dev/spi-N`, `DUNEOS_DISPLAY_DEV_INDEX` or `DUNEOS_RADIO_SPI_DEV`, read
`/dev/spidev<B>.<C>`, `DUNEOS_DISPLAY_SPI_DEV` and `DUNEOS_RADIO_SPI_DEV`: the
same apps open them under the same SPI bit, and no manifest changed. `tcgetattr`
and the other termios calls go through `ioctl()` on the UART nodes, so they need
the UART bit the open already requires.

## Addendum — attribute files and the renamed nodes (LINUX-04)

[ADR 084](084-sysfs-and-proc-attribute-tree.md) retires `/dev/battery0` and `/dev/backlight0`, which the table above maps to BATTERY and FB, and renames `klog` to `kmsg` and `ttyUSB0` to `ttyGS0`; the old names are refused like any unmapped one. `/sys` and `/proc` follow Linux's world-readable attributes (owner decision 2026-12-22): reading any attribute, any `/proc` file or a directory of either needs FS_READ only; writing an attribute needs the node's device bit with FS_WRITE (`/sys/class/power_supply/**` BATTERY, `/sys/class/backlight/**` FB); nothing in `/proc` is writable; any other path under `/sys` or `/proc` is refused (fail-closed). `kmsg` stays exempt and writable by any app.

## Addendum — the local shells are root (2026-12-24)

**Rule.** `usb_shell`, `uart_shell`, `jtag_shell`, `g_shell` and `sh` declare every permission bit but FIRMWARE (`permissions: 24575`). FIRMWARE stays with `companion` alone: `test_companion_permission.py` pins it (PORT-P4-10), so `/dev/companion<N>` is still refused to a shell; the owner may widen both if he wants a shell to flash a companion chip. A redirection a local shell opens (`echo 60 > /sys/class/backlight/backlight0/brightness`, in a loop, a pipe or a script) passes the call-time check for any node, as root does on Linux. A command the shell starts keeps its own manifest: the mask is still not transitive, and nothing else changes. `telnetd` keeps `NET | FS_READ | FS_WRITE` (112) until it has a password: it reads `/sys` and writes `/tmp`, `/sd` and `/data`, and `echo 60 > /sys/...` is refused there.

**Why.** Writing the backlight needs the FB bit (ADR 084), and no in-tree app took that bit only to write one attribute, so the one tool that exposes `/sys` to a person could not write it. The owner chose the Linux model for a console that is physically or serially attached.

**`sh` under another parent.** `sh` runs the redirections of the shell that handed it a line, and a telnet session can start it too (a line that needs the interpreter, or `sh -c ...` typed). With every bit, a script started from telnet would have gained rights `telnetd` lacks. The kernel cannot cap a child by its caller (§7), so `sh` does it in its own code (`apps/system/bin/sh/sh_rights.h`): at start it reads the name of its parent in `/proc/<ppid>/status`; unless that is one of the four local shells it applies the former mask (FS_READ | FS_WRITE) to the paths it opens itself, a redirection target or a script, with `duneos_fs_perm_check` (the kernel's `fs_perm.c`, compiled into the app) and answers `Permission denied`. No parent, an unreadable name, `telnetd`, another app and a nested `sh` all count as not local. The consequence is that a nested `sh` (a script that runs `sh other.sh`) cannot write `/sys` or a device either; it is the price of not trusting a name it cannot verify. This is a guard against a mistake, not a boundary: a command the shell starts is bound by the kernel, `sh` is bound by its own code.

**Foreground test.** The FB bit now also sits on four shells, and `duneos_recover_slot_is_foreground` (limbo after a handoff that cannot return, `supervisor_policy.c`) counted any active slot with FB as the app on screen: a running shell would have ended limbo, and the board restart that follows it would never have come. The test no longer rests on the permission alone: the slot must also hold an open fd on the display node. The node is `/dev/fb<N>` (a board with PSRAM) or the board's own display spidev node (a board without: libdisp draws through it), which `drv_spi` identifies at registration as the node whose chip-select is the board's `DUNEOS_DISPLAY_CS_PIN` and hands to the supervisor (`duneos_supervisor_set_display_node`), so no node name is hard-coded. `duneos_supervisor_fs_permit` notes an allowed open of such a node by a slot holding FB, `duneos_supervisor_track_fd` binds it to the fd the open returned (a refused or failed open leaves nothing: the next permit clears it), `untrack_fd` drops it, and a launch clears them all. A display app holds that fd for as long as it runs. A shell redirection (`echo x > /dev/fb0`) holds one too, but only while the redirected command runs; the limbo check, every 500 ms, may see it during that time, so a long write to the panel from a shell can end limbo early. That is accepted: it needs a person at a shell, and limbo only matters when none is. The loader, the launcher handoff, screen idle and the exclusive display rules do not read the permission mask (each works from a name, a file descriptor or a driver lock), and nothing opens a GPIO, SPI or sound device at start: a bit grants the right to open a node, not the node. `dbt system check` prints a soft warning, as before, for a bit whose driver the board does not build.

**Spawn file actions.** A spawned child's file actions are opened under the child's mask. An app that spawns `sh` with a redirected fd therefore gets the file opened with `sh`'s wide mask, whoever the app is, and the parent check of `sh_rights.h` never sees it: it is a spawn feature, not a path through the shell, and the guard above does not cover it. A mask is still granted by the manifest alone, so this is open until a spawn opens its file actions under the caller's rights too.

**`sh -p`.** The hand-off's `sh -p IN OUT` opens, reads, unlinks and writes the two paths it is given. `sh` accepts only `/tmp/.sh_in.<digits>` and `/tmp/.sh_out.<digits>` (the whole path, no `..`, not truncated), and the restricted check applies at each of its opening sites (redirection target, script, state read, state write); `tests/host/test_sh_restricted.c` covers one case for each.

**Refusal message.** A refused redirection prints `shell: /path: Permission denied` (the errno text of the open), as BusyBox does, in place of `cannot open redirection target`.
