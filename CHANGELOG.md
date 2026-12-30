# Changelog

All notable changes to DuneOS are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/). The minor number of a
version equals `DUNEOS_ABI_VERSION`; the patch number counts releases with no ABI
change ([release process](docs/dev/release.md)).

## [Unreleased]

### Breaking

- The daemons take their Linux names and configuration files: `logd` is `syslogd`, `wifi_daemon` is `wpa_supplicant`, `telnet_shell` is `telnetd`. No alias.
- `/tmp/state` is `/run`.
- `gpio` is `gpioinfo`, `gpioget` and `gpioset`; `i2c` is `i2cget`, `i2cset`, `i2ctransfer` and `i2c_watch`; `battery` and `run` are gone.
- `klog` is `dmesg`, with Linux's lines and `-l`, `-r`, `-t`, `-w`, `-x`. No alias. It shows this start only; the previous one's log is `/sys/fs/pstore/console-ramoops-0`.
- `service NAME start|stop|restart|status` and `service --status-all` replace `services`, `start`, `stop` and `restart`. No alias.
- `/dev/uart0` and `/dev/uart1` are `/dev/ttyS0` and `/dev/ttyS1`. No alias.
- An app the kernel ends reports 128 plus the signal, as on Linux: 139, 132, 136, 134 or 137, no longer 125 to 127.
- `/tmp` and `/run` have real directories: `mkdir` before you write inside one.
- `/sd/autoboot` is no longer read.
- `sd` is gone: `lsblk` lists the disks, `mount`, `umount` and `mkfs.vfat` do the rest. `df` and `mount` name the devices.
- SPI is Linux's spidev: `/dev/spidev<B>.<C>` replaces `/dev/spi-N` and its ioctls.
- `telnetd` asks for a login, and refuses every session until a password is set.
- The T-Embed's system image is 2 MiB: flash the kernel, then the system image.

### Added

- DuneOS runs on two RP2350 boards from Waveshare, on its own scheduler, with the launcher and the shell over USB: touch on the 2.8 inch one, the BOOT key as the only button on the 1.47 inch one.
- Boards: Guition JC4880P443C (ESP32-P4: screen, SD, audio, WiFi through its ESP32-C6), M5Stack Core and LilyGO T-Watch 2020 V1.
- Touch screens: tap, swipe and long press drive every app, and the launcher follows the finger.
- Deep sleep and wake locks: `/dev/power` and the `power` command.
- Access point, addressing and DHCP: `hostapd`, `dnsmasq`, `ifup`.
- `/bin/sh` scripts: jobs, functions, positional parameters, subshells.
- `edit`, a text editor.
- termios on serial ports; `stty`, `rx`, `rb` and `sha256sum`.
- `infrared`: learn, send and universal remotes, with Flipper's files.
- `subghz`: read, record and replay, with Flipper's files.
- `nfc`: write a saved dump to a magic card.
- `bala`: a self-balancing robot on the M5Bala base.
- An app's thread can ask for its priority and core.
- Addressable LEDs, with a colour library; the T-Embed's ring follows the encoder.
- `/dev/klog` accepts writes, as Linux's `/dev/kmsg`.
- One data directory per app, `share/<app>/`.
- A POSIX conformance suite, `posix_suite`.
- Analogue inputs under `/sys/bus/iio/devices`, as Linux: the CardPuter's battery and Grove pins.
- DuneOS's own scheduler, with test images for two RP2350 boards; no DuneOS image uses it yet.
- The ESP32-S3 kernel on that scheduler, as an option: `dbt flash kernel --sched dsched`. FreeRTOS stays the default.
- `dbt flash kernel --ram --arch riscv` runs the same test images on the RP2350's RISC-V cores.
- `dbt flash kernel --ram` runs the scheduler's test images on an ESP32-S3, from RAM: flash is not written.
- `dbt shell` drives a board's shell from the PC.
- `dbt flash kernel --measure` builds a kernel that measures interrupt and scheduling delays.
- Firmware updates for companion chips: `dbt companion`.
- `flash_read`, `flash_mhz`, `optimize` and `asserts` in `board.yaml`: how fast the flash is read and how the kernel is compiled, per board.
- A release carries the kernel's ELF of each board.
- App groups in profiles: `base`, `network` and `diagnostics`, with a `when:` list for the commands that need a capability.
- A board script lists the commands it needs with `needs:`; `dbt shell script` refuses it, naming them, when the board lacks one.

### Changed

- Images carry every command their board can run: `edit`, `shot`, `iw`, `ping` and the diagnostics are in flash on the CardPuter and the T-Embed, and the RP2350 images drop the network commands they could not use.
- The CardPuter's system partition is 3 MiB and `/data` 3.4 MiB. Full install required: `/data` is lost at the first boot of the new kernel, so save it, flash the kernel, then the system image.
- `dbt system size` warns, and passes, when less than 10 % of the system partition is free. It fails only for an image that does not fit, and says which `sysbin_size_kb` to set.
- The kernel of the ESP32 boards runs on our own build of PicoLibc, as apps do.
- ESP-IDF 6.1.1.
- lwIP runs on DuneOS's own operating system layer, no longer on ESP-IDF's.
- Small reads from a TCP socket are faster.
- GPIO, UART, I2C, PWM, ADC, the rotary encoder, infrared, LED strips and sound no longer go through ESP-IDF's drivers.
- Interrupt lines, clock gates, the analog side and the ESP32-P4's display no longer go through ESP-IDF's code.
- SPI and the SD card have drivers of our own on the ESP32 and the ESP32-S3: a slow card no longer keeps a core busy, and a write cut half way is sent again.
- USB on the ESP32-S3 and the ESP32-P4 no longer goes through Espressif's components, and an ESP32-S3 board whose USB start crashes twice in a row comes back once as USB-Serial/JTAG, for `esptool`.
- Ethernet is DuneOS's own driver: `eth0` in `ifconfig`, `route` and `ifup`, faster, with less RAM.
- The flash of the ESP32-S3 and the ESP32 is DuneOS's own driver: a read stops no core on the ESP32-S3, and on the ESP32 inside the window over the first partition opened only (`/data` and `nvs` are read by commands, both cores stopped for each piece); a write is checked against the data partitions, and ESP-IDF's flash driver leaves the image.
- The shell over USB-Serial/JTAG loses no pasted byte: the PC waits while the board is busy.
- The SD card's file system, the console and ESP-IDF's log no longer go through ESP-IDF's components; its warnings and errors show in `dmesg`. On a board whose console is a UART, the text of a kernel panic is printed there as well. The ESP32-P4 keeps `dmesg` over a warm reset, with the cause of the panic that led to it.
- Memory allocation on the ESP32, ESP32-S3 and ESP32-P4 is DuneOS's own, no longer ESP-IDF's: more free RAM, in one larger piece.
- WiFi gives its memory back when the last user leaves.
- WiFi's cryptography no longer goes through mbedTLS: about 110 KB less flash and 1 KB more free RAM.
- WiFi on the ESP32-S3 no longer goes through ESP-IDF's event loop, and takes less RAM.
- WiFi on the Guition no longer goes through Espressif's esp_hosted; it can host an access point, and finds its companion chip again after a restart of it.
- More free RAM on the ESP32-S3 boards, and smaller apps.
- Faster file lookup, SD reads and screen drawing.
- Logs go to the SD card, never to the internal flash.
- Stopping an app never cuts a kernel call that holds a lock.
- Ctrl-C stops any command, a pipeline or a loop on every serial console.
- Ctrl-C between two commands, two stages of a pipeline or two passes of a loop is no longer lost: the line ends and `$?` is 130.
- The clock sits in the middle of the status bar.

### Fixed

- A command no longer fails with status 126 when `/tmp` and `/run` hold about a dozen files: they take more than 16, and a running command holds none.
- A board asked for its WiFi state every few seconds, by `wpa_cli status` or an app, joins its network all the same.
- Joining a WiFi network ends at once when the access point stops in the middle of it, not after 30 seconds.
- An I2C device that does not answer holds the bus for a few milliseconds, not 50.
- `battery_daemon` asks a gauge that does not answer less and less often.
- `tail -f` carries on when the file is truncated.
- `bala` stands with no settings file, and lets the wheels go when a sensor reading is missing and stays where it is moved.
- An app started at the moment another one ended could lose its stack and crash the board.
- A write the SD card refused is reported as an error.
- An SD card left in the middle of a transfer by a reset is recovered.
- An app stopped with a directory open no longer leaks it.
- A task waiting for a mutex held on the other core is no longer kept waiting.
- The Guition's USB works after a cold start.
- `dbt flash kernel --usb` and `dbt system flash --usb` reach a board that is in its ROM download mode.
- Two tasks that read one socket at the same time take turns; they corrupted the kernel's memory.
- A refused connection answers `ECONNREFUSED`.
- A peer that closes its half of a connection behind many unread small segments can still be answered.
- `wpa_cli select_network` works on a board already connected.
- A path with `../` in it works for every command, and `sha256sum` reads its input.
- A 64-byte command line no longer waits for the next key.
- `ledbench` and `radar` no longer reset the board; `tetris` draws on the T-Embed.
- A file sent over the serial line survives an answer that comes late or twice: a transfer ends complete or says that it failed.

### Removed

- `ir_read`, `ir_remote`, `nfc_read`, `subghz_replay`, `subghz_scan` and `btn_gpio`.

## [0.23.0]

Kernel ABI 23. The entries are under Unreleased until the release is cut.

## [0.22.0]

Kernel ABI 22. The entries are under Unreleased until the release is cut.

## [0.21.0]

Kernel ABI 21. The entries are under Unreleased until the release is cut.

## [0.20.0]

Kernel ABI 20. The entries above under Unreleased ship in this version.

### Changed

- The commands take their Linux names, flags and output, and the old names are removed with no alias (a script or profile that uses one gets `not found`).
- `ps`, `killall` and `/proc` list every running process, with no limit of 16, and a process started or ended while `/proc` is read is never listed twice or skipped.

## [0.19.0]

Kernel ABI 19.

### Changed

- The device interfaces follow Linux, and the old ones are removed with no alias.

## [0.18.0]

Kernel ABI 18.

### Changed

- The shell and the `/bin` commands follow POSIX sh and BusyBox: `echo -n/-e/-E`; `2>`, `2>>`, `2>&1`; diagnostics go to fd 2 and a child's stderr is no longer captured by `>`; exit statuses 0/1/2 as BusyBox.

## [0.17.0]

Kernel ABI 17.

### Added

- One lwIP start for every link and the network layer on any link.

### Deprecated

- `/dev/eth0`, `ETH_GET_MAC`, `ETH_GET_LINK_STATUS` (`<duneos/eth_ioctl.h>`) and the `duneos_eth_get_info` export have no Linux equivalent.

## [0.16.0]

Kernel ABI 16.

### Added

- WiFi beside `bala` on the M5Stack Core.

### Fixed

- The radio is released inside a kernel I/O section, so a stop request that lands while `wifi_daemon` tears the radio down waits instead of deleting the task half way, the wait for a call still inside the radio gives way to a pending stop, and the transmit path to the radio is shut before the driver is released.
- `dbt shell run` and `script` pulse EN before a session on a USB-UART bridge board such as the M5Stack Core's CP210x, never on a native-USB board; `--no-reset` skips it.

## [0.15.0]

Kernel ABI 15.

### Added

- A web remote for `bala`. `bala --remote [--port <n>]` serves a page on the robot's own address, whatever network the board is on.

## [0.14.0]

Kernel ABI 14.

### Changed

- A frame racing the removal or re-add of `ap0` is dropped and counted instead of reaching a half-removed interface.

## [0.13.0]

Kernel ABI 13.

### Added

- One network-interface layer under every link.

### Fixed

- A request handed to the TCP/IP thread no longer lives on the caller's stack: a caller that timed out or was killed mid-request left the stack pointing at freed memory.

## [0.12.0]

Kernel ABI 12.

### Added

- A soft access point. `duneos_wifi_ap_start`, `duneos_wifi_ap_stop`, `duneos_wifi_ap_status` and `duneos_wifi_ap_clients` open a WPA2 or open network at 192.168.4.1/24 with a DHCP server next to the station connection.

## [0.11.0]

Kernel ABI 11.

### Changed

- The shell has `true` and `false` builtins.

## [0.10.0]

Kernel ABI 10. One bump for the POSIX-03..06 series; each slice adds to this entry.

### Added

- An app can use `pthread_cond_*`, `pthread_rwlock_*`, `pthread_once`, `pthread_key_*`, `pthread_attr_*`, `pthread_mutexattr_*`, `pthread_detach`, `pthread_equal`, `pthread_mutex_timedlock`, `sched_yield`, `sem_timedwait`, `sem_getvalue`, `clock_getres`, `clock_nanosleep` and `clock_settime`.
- `getenv`, `setenv` and `unsetenv` over an app-owned `environ`, which a child inherits from the app that starts it (bounded to 512 bytes, `E2BIG` past it).
- `posix_spawn` and `posix_spawnp`, the `posix_spawn_file_actions_*` and `posix_spawnattr_*` objects, `waitpid`, `wait`, `getpid`, `getppid`, `exit`, `_exit` and `_Exit`.
- An app includes the standard names, `<sys/socket.h>`, `<netinet/in.h>`, `<netinet/tcp.h>`, `<arpa/inet.h>`, `<netdb.h>` and `<sys/uio.h>`; they carry what `<duneos/socket.h>` always did, which keeps working.

### Changed

- `recv`, `recvfrom`, `recvmsg`, `send`, `sendto`, `sendmsg`, `accept`, `connect`, and `read`/`write` on a socket are stop and signal safe points.
- `select`, `poll`, `usleep`, `sleep`, `nanosleep`, `clock_nanosleep`, `pthread_cond_*`, `sem_wait`, `sem_timedwait`, `pthread_join` and `duneos_recv` return `EINTR` when a signal handler ran at their safe point.
- A stop request completes at a safe point, not by force, while the app's own task waits in `pthread_cond_wait`, `pthread_cond_timedwait`, `sem_wait`, `sem_timedwait`, `pthread_join`, `clock_nanosleep`, `sleep`, `usleep` or `nanosleep`.

### Fixed

- `pthread_exit()` on an app's main task asserted inside ESP-IDF and rebooted the board; it now ends the instance with code 0 like a return from `app_main`.

## [0.9.0]

Kernel ABI 9.

### Changed

- The `MSG_PEEK`, `MSG_WAITALL`, `MSG_OOB` and `MSG_DONTWAIT` values of `<duneos/socket.h>` are lwIP's, not Linux's.

## [0.8.0]

Kernel ABI 8.

### Added

- `poll()` waits on `/dev` fds as well as sockets, on every board and with no permission; `<poll.h>` is new, and `apps/user/poll_smoke` checks it on a board.
- `dbt screenshot [--app NAME]` captures a board's screen as a PNG, through the new `shot` command and the `/dev/shot0` node (ADR 061).

### Fixed

- Killing an app inside an SD read/write/open/close no longer leaves the SD bus owned by a deleted task and reboots the board on the `sd/xfer` liveness section.
- A CardPuter capture waits for the mirror to go quiet, `shot arm` on an armed mirror blanks it, and full-width areas are mirrored in one write, so it no longer lacks the last areas an app was still drawing.
- A capture ends the arm and an arm left alone disarms after 90 s, so a board is no longer slow after `dbt screenshot`; `dbt screenshot` sends `shot off` when it fails or is interrupted, and fails when `run -b` did not answer `[bg] NAME` instead of capturing a blank screen.
- The T-Embed launcher no longer reads the SD card on every frame.

### Fixed

- Every board reported the USB serial `000001`, so two boards on one PC looked like one device to libmtp and gvfs.
- On the T-Embed, `tone`, `nfc_read`, `ir_read`, `ir_remote`, `tvbgone` and `subghz_scan` drew into the kernel framebuffer and never flushed it, so the launcher image stayed on the panel.

### Changed

- `dbt build` also drops the `R_XTENSA_NONE` and `R_XTENSA_ASM_EXPAND` entries `ld -r` leaves in every `.rela.*` (a quarter of `.rela.text`, which the loader skips).
- Every app has its own Material Design Icons glyph instead of a copy of its category's, and a test refuses an app icon equal to a category icon or to another app's.
- The `*-full` profiles ship every app that runs on their board, a new `t-embed-full` ships the T-Embed's whole set, and a test fails when a new app is missing from them.
- `dbt` builds the kernel in `build-<board>/` with its own `sdkconfig` (`flash kernel`, `system`, `release`, `qemu`, the TUI), so switching `.duneos_board` needs no clean.
- Heap code runs from flash and the autoboot app list is a heap block instead of 12928 B of `.bss`: `_heap_start` 29056 B lower on the CardPuter, measured as +28236 B of heap and +28632 B idle free, so WiFi starts without shrinking the app arena.
- The 2026-09 legacy audit moved from `ROADMAP.md` section 5 to [`project/legacy-audit.md`](project/legacy-audit.md), and the wiki, README and `CLAUDE.md` were resynced with the code.

### Fixed

- `restart: no` written unquoted in a profile was printed as `restart: False` by `dbt system flash`, `deploy` and the staging of `/init.yaml`; it is now `restart: no`.
- `iw scan` timed out and `/tmp/net_status` stayed empty with WiFi up: tmpfs refused a new chunk under its reserve, so a truncated state file could not be rewritten.
- The shell no longer runs a command whose arguments it could not write.
- A killed app no longer leaks its devfs select registration (the table filled after four kills, `select()` then failed at once, and launcher, settings, wifi and wifiscan spun until the task watchdog reset the board).
- Per-app heap pools above 8 KiB come from PSRAM on PSRAM boards: the T-Embed no longer refuses `radar` for want of a contiguous internal block.

## [0.7.0]

Kernel ABI 7.

### Added

- Streaming pipelines.
- Libgfx banded drawing and AUTO mode: `gfx_open_mode(GFX_MODE_AUTO)` takes the kernel framebuffer when `/dev/fb0` opens and a 3.75 KiB band buffer otherwise.
- App code runs from PSRAM on the T-Embed.
- Every shell command runs as a foreground child in its own task.
- Ctrl-C stops a running command on the USB, UART and telnet shells; keys typed meanwhile are kept for the next prompt.
- Launch memory.
- `run -b <app> [args]` and a trailing `&` start an app in the background: the shell prints `[bg] <name>`, returns to the prompt and sets `$?`.
- `kill <name>...`: stops running apps by the name `ps` shows, without relaunching them whatever their `restart:` policy (`start <name>` brings one back).
- Recover a hung TinyUSB board from the PC.
- `dbt` writes the SD card over MTP, MSC or a mounted directory: `deploy`, `flash sd`, `buildall` and `system deploy` take `--to <path>` and `--mtp [bus:devnum|serial]`, and with no target find the board, a DuneOS MSC drive, a volume holding `.dbt-deploy.json`, or `.duneos_sd`. libmtp is loaded through ctypes.
- `sd` shell command: `sd info`, `eject`, `remount`, `check` and `format [--label NAME] [--yes]` from any shell, with a message for every refusal and exit status 0, 1 or 2.
- Stable MTP handles, faster SendObject, MTP identity.
- Launcher wallpaper: Settings → Wallpaper picks a `.dr` from `/sd/share/wallpapers/`, saved as the `wallpaper` pref.
- Backlight brightness.
- Input preferences: the `input.encoder_invert` and `input.long_ms` prefs flip the wheel direction and set the long-press threshold of the keys that already have one.

### Changed

- `usb_shell` stack 20480 to 11264 B, so it fits the CardPuter app arena instead of spilling to the kernel heap; every shell declares `required_abi_version: 7`.
- A command's exec-args file is per child (`/tmp/.exec_args.<pid>`, served under the old name).
- A normal exit of a command logs at debug level, not as an error. The captured-run API stays exported for the QEMU payload; no shell calls it.

## [0.6.0]

Kernel ABI 6.

### Added

- `/board.info` grows: `version:` and `sd_slot:`, `battery:`, `wifi:`, `backlight:` as `true`/`false`, written on every board, display-less ones included, from always-defined `DUNEOS_HAS_*` macros that bspgen generates.
- Persisted preferences and a system-wide theme: libdune's `duneos_pref_get()`/`duneos_pref_set()` keep `key: value` lines in `/data/settings/prefs`.
- Wall-clock time over SNTP: `wifi_daemon` sets the clock after each connect and hourly, through a userspace SNTPv4 client and the new `settimeofday` export, gated by the new permission bit `DUNEOS_PERM_TIME`.
- SD card panel in Settings: card info, Eject, Remount and Format.
- POSIX conformance inventory: `dbt posix` generates `docs/dev/posix-conformance.md`, one row per interface of the target, from the export table, libdune and a recorded PicoLibc header probe.
- Port inventory: `project/port-inventory.md` lists every ESP-IDF, FreeRTOS and Xtensa touchpoint in the kernel, SDK, libraries and dbt with its interface and what the ESP32-P4 port must do.
- SVG icons rendered once per theme and size, cached on the SD: an app's icon is the manifest `icon_svg`, a path-only SVG whose fills are theme roles.
- Watchdog reboot: a hung board now reboots itself.
- `dbt system check`, `build` and `flash` refuse a TinyUSB profile that leaves no software path to ROM download mode.
- Kernel liveness sections: one SD command or one CDC TX flush that makes no progress for its own 5 s budget reboots the board and the next boot names the section.
- `apps/user/test_hang`: reboots the board by design, for the board run.
- "If the board seems frozen" in the flashing guide.
- USB mass-storage sectors are bounded.
- MTP file transfer: a responder in the kernel USB driver lets the PC list, read, write and delete files on `/sd` by object while the board keeps using the card.

### Changed

- `.dap` files are stripped after the link: `.xt.prop`, `.xt.lit`, `.xtensa.info`, `.comment`, their relocations and the local symbols no relocation names are removed, none of which the loader reads.
- USB file transfer is MTP, not MSC: both boards declare `usb.mtp` in `board.yaml` and the card no longer appears as a disk on the PC.
- The release ships the whole SD tree: `duneos-<board>-v<version>-sd.zip` replaces the apps-only zip and holds the apps, `share/icons` and `etc/`, members at the card root.
- The T-Embed shows its SD card to the PC as a USB drive by default: it runs TinyUSB OTG with `usb_shell` on the CDC port, and has no USB-Serial-JTAG auto-reset any more.
- The SD command timeout is 2 s (was 5 s for a write): sdspi's busy poll spins without yielding and a 5 s spin would trip the task watchdog.
- `cardputer-recovery` also stages `reboot`.
- The web flash page is one compact form: board, version and install mode selectors, one install button. Every published release is flashable, not only the newest.

## [0.5.0] - 2026-12-14

First versioned baseline: kernel ABI 5.

### Added

- `dbt release --profile <p>`.
- Tag-triggered release workflow: a `v*` tag builds both release profiles and publishes a GitHub Release, a pre-release while the major version is 0.
- Web flasher on the documentation site ("Flash from your browser", Chromium only), full install or update, fed by the newest release at every docs deploy.
- `cardputer-release` and `t-embed-release` profiles: flash-minimal images.
- Optional `description` field in `duneos.yaml` (dbt-only, not embedded in the binary); every catalogued app carries one.
- ET_REL loader for `.dap` applications, per-app permissions and heap pools.
- Declarative boards (`board.yaml` → generated C header and Kconfig fragment).
- Boards: M5Stack CardPuter, LilyGo T-Embed CC1101, ESP32-S3-DevKitC and others.
- `dbt` build tool: apps, system images from profiles, QEMU smoke bench.
- SDK: graphics, input intents, UI toolkit, sensors, audio, radio and NFC drivers.

### Changed

- PSRAM boards carve the captured-run pool too, so a leaking captured app no longer loses PSRAM on every run.

### Fixed

- A changed Kconfig default reaches an existing build tree with no manual clean.
- A service with `restart: always` no longer loses its 20 KiB task stack to the kernel heap on relaunch (free RAM fell by ~22 KB and `/tmp` filled).
- `ls /tmp` and `find /tmp` list every file, and the shell's `run <name>` searches `/bin`, `/sd/bin` then `/sd/apps` instead of `/sd/apps` only, so `run test_crash` works on a board whose SD card holds no apps.
- The loader refuses an app that imports a symbol the kernel does not export or exports behind a permission bit its manifest lacks, every name logged, instead of relocating it to address 0, and `dbt build` fails on the same condition.
- A failed pipe or redirect into `/tmp` no longer leaves the shell unable to load a command.
- `/tmp` files grow in 2 KiB chunks instead of one contiguous realloc, so a pipe larger than the CardPuter's largest free block no longer stops short.
- `dbt flash kernel` and `dbt system flash` resolve the serial port the same way, once per command.
- A configured port that is a listed, running DuneOS CDC is refused, never swapped for another attached board.
- Captured runs no longer lose stdout after some runs or a shell restart.
- CardPuter: `main_task_stack` raised from 4608 to 5120 B (5632 B real).

