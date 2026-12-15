# SD card administration (`/dev/sdctl`)

SETTINGS-05, [ADR 055](../adr/055-sd-card-administration.md). Run-time card info, eject,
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
| `SDCTL_FORMAT` | unused | 0 or -1 with `errno` |

`sdctl_info_t` fields: `state` (`SDCTL_STATE_NO_CARD`, `MOUNTED`, `EJECTED`), `card_bytes`
(from the CSD), `fs_total`, `fs_free`, `fat_type` (12, 16, 32, or 0), `label` (up to 11
characters, `""` when none), `card_name` (the CID), `open_handles` (the ledger count) and `usb`
flags (`SDCTL_USB_MSC_OWNS`, `SDCTL_USB_MTP_SESSION`, `SDCTL_USB_MSC_BUILT`). While the USB host
owns the medium no SD command is issued: the filesystem fields are 0 and the label is empty.

`errno` of an action: `EACCES` (no FS_WRITE), `ENODEV` (nothing mounted; eject and format),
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
| No volume mounted (eject, format) | `-ENODEV` |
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
from the path instead of carrying a token, so no loader frame grows (LEG-37).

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
only `EBADF` means closed (`vfs_fat_fcntl` answers `F_GETFD` with `EINVAL` on an open fd, so any
other errno keeps the fd counted). Directory handles are not tracked per app slot (the
supervisor's masks cover fds only): an `opendir` leaked by a dead or killed app keeps the count
raised, and blocks an eject, until reboot.
Format: when the remount at the end of `esp_vfs_fat_sdcard_format` fails, ESP-IDF frees the card
but leaves its internal mount context entry (a dangling card pointer that holds one `FF_VOLUMES`
slot) until reboot. This is an ESP-IDF gap DuneOS does not work around.

## Eject, remount, format (`vfs.c`)

- **Eject**: `esp_vfs_fat_sdcard_unmount` (frees the `sdmmc_card_t`, so `duneos_vfs_get_sd_card()`
  returns NULL afterwards), `/sd` leaves the mount registry, `duneos_vfs_sd_available()` is false.
- **Remount**: the boot mount again. The SPI bus is brought up only if it is down; the sibling
  chip-selects are driven only by the boot mount (a remount that re-reset them would take the
  display's and the CC1101's away from the bus). `/sd` is in the registry once.
- **Format**: `esp_vfs_fat_sdcard_format` (`f_mkfs`, FAT, 16 KiB allocation unit); `/sd` stays
  mounted and empty. A failure ejects the card internally and reports `ejected`.

**None of them calls `spi_bus_free`.** `tools/dbt/tests/test_sd_admin_source.py` pins this: no
`spi_bus_free` in those paths, and exactly the two calls of the boot path in the file, each under
`#if !DUNEOS_SD_BUS_SHARED`. `esp_vfs_fat_sdcard_unmount` runs `call_host_deinit`, which for sdspi
is `sdspi_host_remove_device`: it removes the device and nothing else (checked against the
ESP-IDF v6.0.1 source).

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

- `logd` keeps its `/sd/log` base after an eject: its writes fail quietly until a remount, and
  after a format until it restarts.
- `/sd/board.info` is not rewritten on a remount.
- USB MSC storage is not re-registered after a remount (it refuses the action instead).

## Tests

`tests/host/test_sd_admin.c` (decision table, ledger, boot-sector label), `test_mtp.c` (session
accessor, busy gate), `test_fs_perm.c` (`/dev/sdctl`), `test_settings_model.c`,
`tools/dbt/tests/test_sd_admin_source.py`. The board run is listed in ROADMAP §6.
