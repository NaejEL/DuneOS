# ADR 047 — FS_READ and the device-node bits are checked at call time; launching lends no authority

**Status:** Accepted · 2026-12-10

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
   | `i2c-<digits>` | I2C |
   | `spi-<digits>` | SPI |
   | `uart<digits>`, `ttyUSB<digits>`, `usbserjtag` (Q4) | UART |
   | `fb<digits>` | FB |
   | `input/<anything>` | INPUT |
   | `battery<digits>` | BATTERY |
   | `eth<digits>` | NET |
   | `raw80211` | NET_RAW |
   | `null`, `zero`, `klog`, `shellpipe`, `logic0` (Q4), any unmatched name | exempt |

   Empty and `.` components are skipped before the match, and only the first
   real component is matched: `/dev//gpiochip0`, `/dev/./gpiochip0` and
   `/dev/gpiochip0/x` all need GPIO, because the decision must not be weaker
   than whatever the VFS makes of the spelling. `unlink`, `rename`, `mkdir`
   and `rmdir` on a device path still need FS_WRITE (ADR 046).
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
   (`app 'cat': open /init.yaml denied, no FS_READ`).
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
  for reads, on captured bins' path on the shell's stack, recursively for
  `find` and `du` (LEG-37). The allowed path holds no buffer and no
  formatting frame; only the board run proves the headroom.
- **Adding a device node means adding a row here and in `fs_perm.c`.** An
  unmatched name is exempt. Known unmatched ESP-IDF VFS paths today:
  `/dev/console`, `/dev/secondary`, `/dev/cdcacm` (the console) and, on boards
  whose console is the UART, `/dev/uart/<N>`.
- Still a policy guard, not a security boundary: ADR 011 stands.

## Alternatives

- **FS_WRITE implies FS_READ** (keep ADR 046's short-circuit): rejected; the
  bits are separate in `abi.h`, and the load-time `opendir` check already
  treats them so.
- **Bits derived by dbt from `capabilities: display`**: rejected for now; the
  grant stays visible in `duneos.yaml` with no tooling change.
- **Gate `stat`/`opendir` under `/dev`**: rejected; no hardware is touched.
- **A LAUNCH bit, or caller-holds-callee**: rejected, see §7.
