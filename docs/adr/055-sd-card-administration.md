# ADR 055 — SD card administration is `/dev/sdctl`, not a new export

**Status:** Proposed · 2026-12-15 — accepted once SETTINGS-05's board run (`specs/SPEC-settings-05-sd-card-panel.md`, AC12-AC17) is recorded.

## Context

The SD mount happens once, at boot (`duneos_vfs_mount_sd`). Nothing could unmount it, mount it again, format it or describe the card. SETTINGS-05 puts an "SD card" panel in Settings: card info, Eject, Remount, Format.

Three facts shape the design.

- **Unmounting under an open file is a use-after-free.** FatFS keeps a `FIL` per open file; `esp_vfs_fat_sdcard_unmount` frees the volume it points into. The kernel has no per-path view of open fds: `duneos_supervisor_track_fd` is per app slot, and `opendir`, pthread children and the kernel's own readers are not in it.
- **On the T-Embed the SD mount owns SPI2's init.** The display and the CC1101 only attach to the bus (`DUNEOS_SD_BUS_SHARED`). Freeing it on an eject blacks the screen out (`docs/dev/usb-msc-shared-spi.md`).
- **An MTP session reaches `/sd` from the TinyUSB task** (ADR 052), and under `usb.msc` the MSC storage holds the boot `sdmmc_card_t`.

## Decision

**A `/dev/sdctl` node with four ioctls, in `duneos/sd_ioctl.h`: `SDCTL_GET_INFO`, `SDCTL_EJECT`, `SDCTL_REMOUNT`, `SDCTL_FORMAT`.** No export is added, `duneos_api_t` does not change and `DUNEOS_ABI_VERSION` stays 5: `ioctl` is already exported and a `/dev` node is reached through it. The node is compiled whenever the board has an SD slot (`DUNEOS_HAS_SD`); SD has no Kconfig switch, so the node has none either.

**Permissions** (ADR 047 table): opening the node needs FS_READ. The three actions also need FS_WRITE, asked by the driver at call time with `duneos_supervisor_fs_permit()` for a mutation of `/sd`, because the open-time check only sees the node. Settings gains FS_WRITE for this and writes no file.

**A pure decision and a handle ledger** (`sd_admin.c`, no ESP-IDF, host-tested). The check refuses, in this order: no FS_WRITE (`EACCES`), no volume to act on (`ENODEV`), remount while mounted (`EALREADY`), `usb.msc` storage registered or the host owning the medium (`EBUSY`), an MTP session open (`EBUSY`), any `/sd` handle open (`EBUSY`), another operation running (`EBUSY`).

The ledger counts open `/sd` files and directories kernel-wide, fed by the app-facing `open`/`close`/`dup`/`dup2`/`opendir`/`closedir` in `api.c` and `symbols.c` and by the loader's reads of images, manifests and the autoboot file. A slot is taken *before* the open is issued and the count includes it, so an open that began before the check is seen; one that begins while an operation runs is refused with `EBUSY`. A close keeps the count raised until `close()` has returned. fds the supervisor closes for a dying app never pass through the wrappers: the check probes `fcntl(F_GETFL)` and drops the ones that answer `EBADF` (an `EINVAL` keeps the fd counted).

**Eject, remount and format never call `spi_bus_free`, on any board.** `esp_vfs_fat_sdcard_unmount` removes the sdspi device and nothing else (`vfs_fat_sdmmc.c`, `sdspi_host_remove_device`). The bus is brought up by the first mount that needs it and stays up. The boot mount alone keeps its two existing `spi_bus_free` calls, under `#if !DUNEOS_SD_BUS_SHARED`; a test pins that count.

**Format** is `esp_vfs_fat_sdcard_format` (FatFS `f_mkfs`, FAT, the mount's 16 KiB allocation unit) on the mounted volume. A failed format ejects the card internally and reports `ejected` (the volume may be unusable), so the panel offers Remount.

**MTP.** `mtp.c` exposes whether a session is open and takes an "administration is running" probe. OpenSession marks the session, then asks the probe; busy rolls it back and answers `Device_Busy` (0x2019). The administrator raises its flag and reads the session under the same ledger lock, so exactly one of the two sees the other and no filesystem operation reaches FatFS under an eject.

**`usb.msc` builds** refuse all three actions whenever MSC storage is registered (`EBUSY`): the storage holds the boot card pointer and runtime MSC detach has never run on a board (Q2).

**Label and FAT type.** The type is `FATFS.fs_type`. `f_getlabel` needs `FF_USE_LABEL` (`CONFIG_FATFS_USE_LABEL`), which the project does not set, so the label is `BS_VolLab` read from the boot sector (behind the MBR when the card has one) by a pure function.

## Consequences

- An eject while a file is open, a directory is being listed, an MTP session is open or `usb.msc` is built in fails with `EBUSY`; the panel adds the open-file count.
- Not in the ledger, by choice: the boot-time read of `/sd/init.yaml` (closed before any app runs), `fopen` made by an app's own libc (not an exported symbol path). An `opendir` leaked by an app that died without `closedir` is not a gap: the VFS directory table tags each handle with its owning slot and the supervisor closes the leftovers (and releases their hold) when the slot ends or a captured run returns, as it does for fds. The ledger never refuses an `opendir`: past its 64 directory slots a saturating overflow counter keeps counting, and still blocks the eject.
- `logd` keeps its `/sd/log` base after an eject and fails quietly until a remount; after a format it needs a restart. `iconcache` and `logd` are not taught to re-create their directories.
- `/sd/board.info` is not rewritten on remount. USB MSC storage is not re-registered after a remount.
- Known ESP-IDF gap: when the remount inside `esp_vfs_fat_sdcard_format` fails, IDF frees the card but keeps its mount-context entry (dangling card pointer, one `FF_VOLUMES` slot held until reboot).
- Format duration on a large card is the open risk: `f_mkfs` writes megabytes over SPI from the caller's task (AC16 on the board).

## Alternatives rejected

- **New exported symbols** (`duneos_sd_eject`...): an ABI bump for four calls a device node carries for free.
- **A `CONFIG_DUNEOS_DRV_SDCTL` option and a bspgen emit**: SD has no switch; it would touch bspgen and its tests for nothing.
- **Counting through the supervisor's per-slot fd masks**: they are per slot, miss `opendir`, pthread children and kernel openers.
- **Freeing the bus on eject on boards where it is not shared**: the next remount would only bring it up again, and "never free" is one rule with no per-board exception to get wrong.

## Addendum — SDTOOL-01

Status: accepted, delivered with a board run still open.

**Context.** Format needed a mounted volume, at two levels (`sd_admin_decide` and
`duneos_vfs_sd_format`), so a card whose filesystem cannot be read, which is the card that needs a
format, could not be formatted on the device; and Settings was the only way to reach it.

**Decisions.**

- A `sd` shell command (a captured bin over `/dev/sdctl`, no new export, ABI 6 unchanged) with
  `info`, `eject`, `remount`, `format [--label] [--yes]` and `check`. Exit status 0, 1 (refused or
  failed), 2 (usage, and `format` without `--yes`).
- FORMAT is allowed on a card that is not mounted. `ENODEV` stays for EJECT, and for FORMAT only when no
  card answers. The precedence of the other refusals, the ledger and the MTP exclusion are unchanged.
- The card is brought up raw, formatted on a drive number of its own and mounted. The card layer is
  injected into a pure sequence (`sd_admin_format_unmounted`) so the host suite runs it.
- `SDCTL_STATE_UNMOUNTABLE = 3` is appended; `cluster_bytes` takes `reserved1`'s place, same offset
  and size. FORMAT's `arg` becomes an optional label pointer, 0 keeping Settings' call valid. The label
  is written as `BS_VolLab` only: `CONFIG_FATFS_USE_LABEL` stays unset.
- The boot and remount mount keep `format_if_mount_failed = false`; only an explicit FORMAT erases.
- `sd` ships in `apps_flash` of the CardPuter and T-Embed profiles, `*-recovery` included, since the
  safe init shares the flash `/bin`; `flashimg.py` does not force it.

**Consequences.** The format of a mounted card is still `esp_vfs_fat_sdcard_format`; a label written
after it goes to the raw sector. The format runs on the task of the `sd` bin (a foreground child of the shell since SHELL-SPAWN-01, the shell's own before), so its stack depth and watchdog
behaviour are a board run (LEG-37). When the mount inside a failed format fails, ESP-IDF's context
entry for the volume can stay until reboot, as for a remount.

## Addendum — a failed multi-block write is not acknowledged (SD-LOST-WRITE-01)

ESP-IDF 6.1.1's `sdmmc_write_sectors_dma` follows a failed CMD25 with CMD13 and then reuses
`err` for `sdmmc_send_cmd_num_of_written_blocks` (CMD55 + ACMD22). When that pair succeeds the
function returns `ESP_OK` for a write that failed and FatFS believes it, on SPI and SDMMC boards
alike. ESP-IDF is not patched: every card command goes through `sd_transaction_guarded()`, which
now remembers, per task (four slots, a free one taken before an old one is replaced), the error
of a CMD25 and answers that task's next CMD55 with it without putting anything on the bus, so
ACMD22 is never sent. The error is `do_transaction`'s, else `cmd->error`: the SDMMC host returns 0
and leaves the failure there (`sdmmc_send_cmd` returns it), the SPI host never writes it, and
`sd_note_transaction` and the read-then-CMD13 shortcut take the same combined error. CMD13 does
not end the memo (ESP-IDF polls it in between, up to 5 s on a slow card); any other command ends
it, and the next one is always the CMD55. There is no time limit. The memo is the pure `sd_lostwrite.h`, replayed against ESP-IDF's sequence by
`tests/host/test_sd_lostwrite.c`; `tools/dbt/tests/test_sd_lostwrite_idf.py` reads the pinned
ESP-IDF source when installed and fails if the lines relied on moved. The SDMMC host
sends CMD12 itself (auto stop). The SPI host does not after a rejected block:
`start_command_write_blocks` returns at once with no stop token and no CMD12, so the card may
still be in its write-multiple state. A CMD12 after a failed CMD25 on SPI is a follow-up, not
built here; the next mount's wake sequence (SD-WAKE-01) is what recovers such a card today. Reads, single-block writes and erase return their own
error and have no second command. The `sdctl_wstat` pairing of CMD13 answers is unchanged. A
board-run probe (`dbt flash kernel --sd-probe`, in `build-<board>.sd-probe/`, never shipped;
`dbt release` also refuses a build carrying it, like the liveness test hook) refuses one CMD25
before the card sees it, as an error return on SPI and as `ESP_OK` with `cmd->error` set on SDMMC:
`tests/board/sd-lost-write.yaml`.

## Addendum — SDMMC boards (PORT-P4-02)

The SD host is SPI or SDMMC per board (`sd_card.interface` in `board.yaml`). Both go through `sd_transaction_guarded`. On an SDMMC board the first bring-up powers the card through the on-chip LDO channel, initialises the controller and its slot. Eject, remount and format never release the LDO, the SDMMC counterpart of "never `spi_bus_free`": the card's VDD is the LDO channel itself, so releasing or lowering it would cut the card. The slot itself is rebuilt (`sdmmc_host_deinit_slot`, then the init again) each time a card is brought up after the first: board run R4 showed a slot that had run a card fails the next `sdmmc_card_init` at `send_scr` whatever width and clock are put back, and setting the clock on a slot before its first transaction asserts in the driver. No UHS-I and no 1.8 V: `ldo_mv` is 3300 only.

## Addendum — Linux command shape (LINUX-04)

ADR 083 says a command takes the Linux name and flags. `/dev/sdctl` stays: no block-device node is
exposed to apps, and Linux's eject, remount and format are spread over the block layer, so the node is a
named deviation in ADR 019's table. Three bins give its requests Linux's command shape:

- `umount /sd` issues `SDCTL_EJECT`, `mount /sd` issues `SDCTL_REMOUNT`, `mkfs.vfat [-n LABEL]
  /dev/mmcblk0p1` issues `SDCTL_FORMAT` with the label. `mount` with no operand lists `/proc/mounts` as
  `<fs> on <dir> type <type> (<options>)`.
- Deviations, named: `/sd` is the only mount point and `/dev/mmcblk0p1` the only device accepted (that
  name stands for the card; nothing is opened under it); every refusal exits 1; `mkfs.vfat` asks for no
  confirmation (as on Linux, no `--yes`) and needs the card unmounted first, which `sd format` did not.
- `sd eject`, `sd remount` and `sd format` stay for one release and print a hint naming the Linux
  command. The messages are the `sd` bin's (`sd_cli_message`): the new bins compile `sd_cli.c` in.
- Pure unit `apps/system/bin/mount/sdfs_cli.c`, tested in `tests/host/test_sd_cli.c`. The bins ship in
  every profile that ships `sd`, the recovery ones excepted.

## Addendum — a card cut in the middle of a transfer (SD-WAKE-01)

A reset does not cut the card's power. A card cut inside a read block (a CMD18 goes on until CMD12) or a write block ignores a CMD0 whose bytes it takes for data, and every command times out: `SD mount failed: ESP_ERR_TIMEOUT` through any number of warm reboots. ESP-IDF's SPI host clocks 80 cycles before CMD0 and sends it twice; it never drains a block. The T-Embed cannot be powered off without opening it, so the kernel recovers the card itself.

- `sd_wake.c` (pure, `tests/host/test_sd_wake.c`) runs over an injected transport. Fast path: 80 clocks with the select high, a gate, CMD0 twice; the second answer decides (some healthy cards miss the first), so a healthy card costs under 80 bytes (about 1.6 ms) and is never reported as woken. Full path: 528 bytes of 0xFF with the select low, CMD12, the stop token 0xFD, then up to eight CMD0, each behind the gate. Only if the line stayed at 0xFF throughout and no CMD0 was answered (a card that answered CMD24 and waits for its token looks like that, and so does an empty slot) a start token and a 512-byte block follow, which the card's CRC16 rejects, and the CMD0 are tried again. With CRC off that last block would be written to the sector; it is never sent to a card that answered anything.
- **The gate.** No CMD0 is ever sent while the line reads busy: eight bytes read, and the last four at 0x00 (a card programming, a card a byte late to pull the line, or a line held low) make the run wait for the release, at most 800 chunks of 64 bytes (1.02 s) for the whole run, then give up with `-EBUSY` without a CMD0. A CMD0 during programming aborts it. CMD12 is the one command sent whatever the line says: a multi-block read over zero sectors looks like busy, and a card in programming ignores it.
- **Why the filler is safe.** A write block cut half way is completed by the drain with 0xFF, so its CRC16 is wrong and the card answers 0x0B (data rejected) and keeps the old sector. `sdmmc_card_init` (ESP-IDF 6.1.1) sets CMD59 on for every card, so the CRC is checked on every card DuneOS mounts; a filler block would pass only by a 1 in 65536 chance for one sector. With CRC off, the card would store the filler: that sector is lost, as it was with the cut.
- **Bound.** At most 60000 bytes at the 400 kHz init clock (1.2 s). The worst case is a line that stays busy: about 51300 bytes, 1.03 s. The wake enables the internal pull-up on MISO (every SPI board) before its first byte, because a card does not drive its data-out until the first CMD0 and an undriven line that reads 0x00 is the card's busy level. With it an empty slot takes the short path: one run of 1715 bytes (34 ms) and then the bring-up's own failure (`-ENODEV` skips the second run after a failed bring-up). A line really driven low costs 1.03 s: on a power-on boot (`esp_reset_reason()` is `ESP_RST_POWERON`) a line that only ever read 0x00 goes on to the bring-up, since a card powered a moment ago does not drive the line yet (log line `SD line reads only 0x00 at power-on`); at any other boot and at `mount` / `sd remount` the mount is skipped without a command (`SD mount skipped: the card stays busy, no command sent`) and the command reports `-ETIMEDOUT`, "the card did not answer in time". A reset through the EN pin (reset button, the DTR/RTS circuit of a USB-UART board) reports the same reason with the card still powered: there a card that held the line low for more than 1 s does get a CMD0, as it always did before this change. A line that never showed a byte but 0x00 gets no second, full run, since nothing would free it. A cut card costs about 1200 bytes (24 ms) plus the busy release.
- `vfs.c` runs it on SPI boards before the first command of every mount (boot and `sd remount`). On `-EBUSY` it runs the full sequence once (its CMD12 frees a CMD18 over zero sectors); still busy, the mount fails without the bring-up, whose two CMD0 would abort a programming card. After a failed bring-up it runs the full sequence again unless the first run said no card, and logs it; the bring-up is retried once only if that run found the card idle. It uses a temporary 400 kHz device with the select driven by hand (level set before the direction), holds the bus for each step (the T-Embed's display and radio on the shared SPI2 never see the select low and their selects are not touched; each step ends with one 0xFF byte after the select rises, so the card lets go of MISO before the bus goes back), holds the command-stream lock for the whole run, and makes each chunk of at most 64 bytes one `sd/wake` liveness section. `sd format` does not run the wake: it works on a card the mount already brought up.
- **The reset path.** Every card command is one `sdspi_host_do_transaction` under the lock, and stopping an app never deletes it inside one (ADR 060), so a reset the kernel chooses can wait. `duneos_vfs_sd_quiesce()` takes the lock for at most 300 ms, once (a flag), and never gives it back. It runs as a shutdown handler (`esp_restart()`: `reboot`, the supervisor) and directly on every reset that skips `esp_restart()`: the USB driver's `usb_restart()` (the P4's and the OTG boards' mode switches), `duneos_reboot_download`, the touch reset and `duneos_usb_set_boot_mode` on the other boards. `tools/dbt/tests/test_sd_quiesce_resets.py` fails a direct reset without it. A panic, the task watchdog, the liveness guard's own reboot and a chip reset from outside (closing the serial port of a script can reset the chip) run none of it; the wake at the next mount covers those.
- **Limit.** A card left in the middle of a write that the wake cannot complete is not recovered if the line then reads busy for longer than 1 s; the mount fails as before and the log says `SD card stays busy, no command sent`.
- SDMMC boards (the Guition, 4 bits) have no SPI mode to drain. `sdmmc_card_init` starts with CMD0, which native mode accepts from every state, and the slot is rebuilt at each bring-up, so the same cut leaves nothing to undo; the LDO is not cycled (it is the card's VDD, see the addendum above).
