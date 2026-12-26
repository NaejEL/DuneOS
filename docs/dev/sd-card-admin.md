# SD card administration (`/dev/sdctl`)

Design: [ADR 055](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/055-sd-card-administration.md). Run-time card info, eject,
remount and format, for the Settings "SD card" panel and for any app that holds the
permissions. No export was added and the ABI did not move: the interface is a device node
reached through the exported `ioctl`.

## The node

`kernel/duneos_kernel/include/duneos/sd_ioctl.h`. The node exists on a board with an SD slot
(`DUNEOS_HAS_SD`), whether or not a card is in it.

```c
int fd = open("/dev/sdctl", O_RDWR);
sdctl_info_t info;
ioctl(fd, SDCTL_GET_INFO, &info);
if (ioctl(fd, SDCTL_EJECT, 0) != 0) { /* errno */ }
close(fd);
```

| Request | Argument | Result |
| --- | --- | --- |
| `SDCTL_GET_INFO` | `sdctl_info_t *` (56 bytes) | 0 |
| `SDCTL_EJECT` | unused | 0 or -1 with `errno` |
| `SDCTL_REMOUNT` | unused | 0 or -1 with `errno` |
| `SDCTL_FORMAT` | 0, or a label: a NUL-terminated string in a buffer of `SDCTL_LABEL_MAX` (12) bytes | 0 or -1 with `errno` |

`sdctl_info_t` fields: `state` (`SDCTL_STATE_NO_CARD` 0, `MOUNTED` 1, `EJECTED` 2, `UNMOUNTABLE` 3), `card_bytes`
(from the CSD), `fs_total`, `fs_free`, `fat_type` (12, 16, 32, or 0), `label` (up to 11
characters, `""` when none), `card_name` (the CID), `cluster_bytes` (0 when nothing is mounted), `open_handles` (the ledger count) and `usb`
flags (`SDCTL_USB_MSC_OWNS`, `SDCTL_USB_MTP_SESSION`, `SDCTL_USB_MSC_BUILT`). While the USB host
owns the medium no SD command is issued: the filesystem fields are 0 and the label is empty.

`health` (the byte that used to be reserved; the struct stays 56 bytes, no ABI change) carries
`SDCTL_HEALTH_WP_TEMP`, `SDCTL_HEALTH_WP_PERM` and `SDCTL_HEALTH_WP_GROUP` (0x08, CSD
`WP_GRP_ENABLE`: groups of sectors can be locked, which is normal on SDSC cards and no proof that one
is; CSD bits 12, 13 and 31, taken from the CMD9 answer that `sd_transaction_guarded` sees while the
card initialises: `sdctl_csd_wp_flags()` on the 16 data bytes in SPI mode,
`sdctl_csd_wp_flags_native()` on ESP-IDF's raw R2 words in SDMMC mode; cleared at eject) and
`SDCTL_HEALTH_WRITE_ERR`, set when a write command fails or, in SPI mode, the status commands that
follow a write (CMD13) answer non-zero, and cleared at each mount. ESP-IDF sends CMD13 twice after
an SPI write and judges the write by the second answer only; `sdctl_wstat_*` carries a refusal seen
on the first into the second, so FatFS gets the I/O error instead of an acknowledged lost write. SDMMC
hosts answer CMD13 in the native layout and are not judged this way. The first such failure of a mount also leaves
one `SD write failed: cmd, err, card status (...)` line in klog, the status decoded by
`sdctl_r2_text()`: on a board with `console: uart`, ESP-IDF's own error line goes to UART0 and
never reaches klog.

`errno` of an action: `EACCES` (no FS_WRITE), `ENODEV` (nothing mounted, for eject; no card answers, for format), `EINVAL`/`EFAULT` (a bad label or label pointer),
`EALREADY` (remount while mounted), `EBUSY` (see below), or the mount's own failure (`EIO`,
`ENOMEM`, `ETIMEDOUT`).

## Permissions

`fs_perm.c` `dev_node_perm()` has the `sdctl` row: opening it needs FS_READ (ADR 047 table).
The three actions need FS_WRITE as well, asked by `drv_sdctl.c` at call time through
`duneos_supervisor_fs_permit(DUNEOS_FS_OP_MKDIR, "/sd", 0)`. A manifest that only wants the
info declares `permissions` with FS_READ and nothing else.

## What `EBUSY` means

`sd_admin_decide()` (`src/sd_admin.c`, host-tested by `tests/host/test_sd_admin.c`) answers, in
this order:

| Condition | Result |
| --- | --- |
| Caller lacks FS_WRITE | `-EACCES` |
| No volume mounted (eject only; format of a card that is not mounted is allowed) | `-ENODEV` |
| Already mounted (remount) | `-EALREADY` |
| `usb.msc` storage registered, or the MSC host owns the medium | `-EBUSY` |
| MTP session open | `-EBUSY` |
| Ledger count above 0 | `-EBUSY` |
| Another operation running | `-EBUSY` |

### The ledger

Counts open `/sd` file descriptors and directory handles, kernel-wide. Fed by:

- `api.c` and `symbols.c`: `open`, `close`, `dup`, `dup2`, `opendir`, `closedir`;
- `loader.c`: the image read by `duneos_loader_load`, the manifest read of a scan, the scan's
  own `opendir`, and `/sd/autoboot`.

The protocol, so that the check and an open never miss each other:

1. `sd_admin_hold(path)` is called **before** the open. For a path on `/sd` it takes a slot and
   the count includes it; it answers `-EBUSY` while an operation runs.
2. After the open, `sd_admin_fd_bind` (or `dir_bind`) turns the slot into a tracked handle, or
   drops it when the open failed.
3. On close, `sd_admin_fd_unbind` moves the handle back to "in flight", `close()` runs, then
   `sd_admin_release` ends it. The count never dips while the descriptor is still being closed.

Every ledger call runs under one mutex (`ledger_lock` in `vfs.c`). The loader derives its release
from the path instead of carrying a token, so no loader frame grows.

The ledger adds no limit of its own. File descriptors are tracked up to 128; directory handles
sit in a 64-slot table and any handle past it is counted in a saturating overflow counter instead
of failing `opendir`, so deep recursion (`find`, `du`, `rm -r`, `cp -r`) is never refused because
of the ledger. Overflowed handles still raise the count and block an eject (refusing an eject is
the safe side). A handle in no slot is released against the overflow counter first, so while more
than 64 directories are open at once an off-`/sd` `closedir` can release one early: only an
overflowing process can see it.

Known gaps, by design: a `fopen` an app makes through its own libc does not pass the wrappers; the
boot-time read of `/sd/init.yaml` closes before any app runs; fds the supervisor closes for a
dying app skip `close` and are dropped at the next check by an `fcntl(F_GETFL)` probe, where
only `EBADF` means closed (the FAT backend answers `F_GETFD` with `EINVAL` on an open fd, so any
other errno keeps the fd counted). A directory handle is tagged with the app instance that opened it
(threads included) in the VFS directory table: an `opendir` left open by an app that exits, is
stopped, killed or crashes, or by a captured run, is closed when the instance ends, which also
releases its SD hold, with one log line. Handles the kernel opens for itself carry no owner and are
never reaped.
Format: when the remount at the end of `duneos_fat_format` fails, the volume is torn down there
(drive released, `FATFS` freed) and `vfs.c` releases the card, so a failed format leaves nothing
behind. `esp_vfs_fat_sdcard_format`, which it replaced, freed the card but left a dangling mount
context that held one `FF_VOLUMES` slot until reboot.

## Eject, remount, format (`vfs.c`)

- **Eject**: `duneos_fat_unmount` (`f_mount(NULL)`, the drive released) and `sd_card_release` (frees
  the `sdmmc_card_t`, so `duneos_vfs_get_sd_card()` returns NULL afterwards), `/sd` leaves the mount
  registry, `duneos_vfs_sd_available()` is false. The `/sd` entry of the native mount table stays:
  the FAT instance has no volume and every path on it answers `ENOENT`.
- **Remount**: the boot mount again. On an SDMMC board a mount whose card no longer answers a status command (it was pulled) is dropped first, so a re-inserted card mounts without an eject. The SPI bus is brought up only if it is down (on an SDMMC board the LDO is brought up once and stays up; the controller slot is rebuilt for each card); the sibling
  chip-selects are driven only by the boot mount (a remount that re-reset them would take the
  display's and the CC1101's away from the bus). `/sd` is in the registry once.
- **Format**: `duneos_fat_format` (unmount the volume, `f_mkfs`, FAT, 16 KiB allocation unit, mount
  again); `/sd` stays mounted and empty. A failure ejects the card internally and reports `ejected`.

The card host is chosen per board: SPI (`sdspi`) by default, or SDMMC when `board.yaml` declares
`sd_card: {interface: sdmmc}`. Both feed the same `sd_transaction_guarded`, so the SD lock and the
`sd/xfer` liveness section hold on either. On an SDMMC board an eject, a remount or a format never
releases the LDO that powers the card: the card's supply is the LDO channel itself. The controller
slot is torn down and set up again when the next card is brought up, because a slot that has run a
card stays wedged otherwise and the remount fails reading the card's SCR.

**None of them calls `spi_bus_free`.** `tools/dbt/tests/test_sd_admin_source.py` pins this: no
`spi_bus_free` in those paths, and exactly the two calls of the boot path in the file, each under
`#if !DUNEOS_SD_BUS_SHARED`. `sd_card_release` runs the host's deinit, which for sdspi
is `sdspi_host_remove_device`: it removes the device and nothing else (checked against the
ESP-IDF v6.1.1 source).

### Info

`duneos_vfs_sd_info`: the FAT type and sizes come from `f_getfree` (`FATFS.fs_type`,
`n_fatent`, `csize`); the label is `BS_VolLab` of the boot sector, read by
`sd_admin_boot_label` (behind the MBR through `sd_admin_mbr_first_lba` when the card has one),
because `f_getlabel` needs `FF_USE_LABEL` and the project does not set `CONFIG_FATFS_USE_LABEL`.
On a FAT32 card whose free count is unknown the first `f_getfree` scans the FAT: the Settings panel
reads it once on entry and after an action, never on its refresh tick.

## MTP and USB

`mtp_session_open()` and `mtp_set_admin_busy()` (`mtp.h`). OpenSession sets the session, then asks
the probe; busy rolls it back and answers `Device_Busy` (0x2019). `drv_usb_mtp.c` registers
`sd_admin_busy()` as the probe and the session accessor with `sd_admin_set_mtp_probe()`.
`sd_admin_begin()` reads the session and raises the operation flag in one critical section, so one
side always sees the other.

Under `usb.msc` the check refuses everything whenever the MSC storage is registered: it holds the
boot card pointer an eject would free ([usb-msc-shared-spi.md](usb-msc-shared-spi.md)).

## Settings

`apps/user/settings`: the "SD card" panel is listed when `/dev/sdctl` exists (a runtime source,
ADR 024). Pure parts in `settings_model.c`: visibility, actions per state (`Eject` and `Format...`
when mounted, `Remount` otherwise), the FAT type text, the failure message and the format
confirmation title. `Format...` opens a second menu spanning the screen, titled with the size and
"erases everything"; BACK cancels. The manifest declares FS_WRITE (`permissions: 869`).

## After an action

- `syslogd` and the apps' logs live in `/sd/var/log`. After an eject `syslogd` stops reading
  the kernel log and writes nothing until the card is back; after a format the directory is
  created again on the next pass.
- `/sd/board.info` is not rewritten on a remount.
- USB MSC storage is not re-registered after a remount (it refuses the action instead).

## Tests

`tests/host/test_sd_admin.c` (decision table, ledger, boot-sector label), `test_mtp.c` (session
accessor, busy gate), `test_fs_perm.c` (`/dev/sdctl`), `test_settings_model.c`,
`tools/dbt/tests/test_sd_admin_source.py`; `tests/host/test_sd_cli.c` and `test_sd_bin_in_profiles.py` for the `sd` bin.

## `UNMOUNTABLE`, `cluster_bytes`, the label, the unmounted format

- **`SDCTL_STATE_UNMOUNTABLE` (3)** is reported when a card answered the raw bring-up but the
  filesystem did not mount, at boot or on remount. `sd_mount_card()` brings the card up itself
  (`sdspi_host_init_device` and `sdmmc_card_init`) and then mounts it (`duneos_fat_mount`), so the two
  failures are told apart by where they happen rather than by an error code. A boot with no card is
  `NO_CARD`; a remount with no card keeps the prior `EJECTED` or `UNMOUNTABLE`
  (`sd_admin_state_after_mount`, host-tested). While `UNMOUNTABLE` the info reports `card_bytes`
  and `card_name` from the CSD/CID read at bring-up; the filesystem fields are 0.
- **`cluster_bytes`** replaces `reserved1[4]` at offset 52: the struct stays 56 bytes and the ABI
  does not move. `csize` times the sector size, 0 when nothing is mounted.
- **FORMAT's argument** is 0 (no label, Settings' call) or a pointer to a 12-byte buffer holding a
  label of 1-11 characters from `[A-Za-z0-9 _-]`. The kernel checks the pointer
  (`duneos_supervisor_check_user_ptr`, `EFAULT`), validates and upper-cases it
  (`sd_admin_label_normalize`, `EINVAL`) and writes `BS_VolLab` into the boot sector of the fresh
  volume with `sd_admin_boot_label_set` (behind the MBR `f_mkfs` writes), so `sd_admin_boot_label`
  reads it back. `FF_USE_LABEL` stays off; the root-directory label entry Windows reads is not written.
- **Format when nothing is mounted** (`sd_admin_format_unmounted`, the card layer injected for the
  host test): bring the SPI bus up if a failed boot mount gave it back (`sd_spi_bus_ensure`, the
  helper the remount uses; a failed format leaves it up, as a failed remount does), bring the card
  up raw (`ENODEV` when no card answers, `ETIMEDOUT` on a timeout, `EBUSY` when the bus is down
  or owned by the host), `f_mkfs` on a drive
  number of its own (`duneos_fat_mkfs_card`), write the label, mount, adopt. A failed mkfs or
  mount releases the raw card and reports `UNMOUNTABLE`; a failed label write still leaves a
  formatted, mounted card and returns its error. An ejected card with a valid filesystem is
  formatted too: FORMAT is an explicit request to erase. Every command goes through
  `sd_transaction_guarded`, the only `sdmmc_host_t` of `vfs.c` is the one in `sd_card_bring_up`,
  every mount configuration keeps `format_if_mount_failed = false`, and `spi_bus_free` appears in none
  of the new functions (all listed in `ADMIN_FUNCTIONS` of `test_sd_admin_source.py`).
- The path runs on the caller's task, a shell's stack for the `sd` bin, so its frames stay small.

### The `sd` bin

`apps/system/bin/sd` is a bin the shell runs as a foreground child (`permissions: 96`, no `heap_size`). `sd_cli.c` is the
libdune-free part (argument parsing, the sentence for each errno, the `info` and dry-run text) and is
what `tests/host/test_sd_cli.c` compiles; `sd.c` only opens `/dev/sdctl`. It is listed in
`apps_flash` of every CardPuter and T-Embed profile, the recovery ones included, because
`/init.yaml.safe` uses the same flash `/bin`; `test_sd_bin_in_profiles.py` keeps it there.

### `mount`, `umount` and `mkfs.vfat`

Three more bins give the same requests Linux's command shape: `umount /sd` is `SDCTL_EJECT`,
`mount /sd` is `SDCTL_REMOUNT`, `mkfs.vfat [-n LABEL] /dev/mmcblk0p1` is `SDCTL_FORMAT` with the label.
`mount` with no operand reads `/proc/mounts` (`<fs> <dir> <type> <options> 0 0`) and prints
`<fs> on <dir> type <type> (<options>)`. Any other mount point or device is refused with status 1.

`apps/system/bin/mount/sdfs_cli.c` holds the decisions behind three hooks (`sdctl`, `read_mounts`,
`out`/`err`), which `tests/host/test_sd_cli.c` drives; `sdfs_bin.h` supplies the device hooks and the
three bins (`mount`, `umount`, `mkfs.vfat`) compile `sdfs_cli.c` and `sd/sd_cli.c` in through
`sources:`. They are listed beside `sd` in the profiles that ship it, except the recovery ones.
