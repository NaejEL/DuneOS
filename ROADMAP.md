# DuneOS Roadmap

The front page: what DuneOS is, where it runs, what is in cycle, what is next and what waits on a board. Detail lives in `project/roadmap/` (see the last section).

## What DuneOS is and where it is going

NuttX and Zephyr offer strong POSIX conformance at the price of a steep learning curve (Kconfig, device trees). DuneOS aims for the sweet spot: a POSIX-flavoured RTOS with the developer experience of a console such as the Playdate or the Flipper Zero.

The user must never have to touch CMake or the kernel internals. One YAML file and some C code compile, link and deploy an application on any supported board, as a `.dap` loaded at runtime from flash or an SD card.

Owner priorities, 2026-12-20: 1. RAM. 2. The network (Phase 34). 3. The Finished Xtensa product milestone. 4. Ports: finish the Guition, then the Flipper Zero. 5. Robots: bala, then a spider robot.

The current ABI is 23 and the version 0.23.0 (`kernel/duneos_kernel/include/duneos/abi.h`); the latest tag is `v0.5.0`.

## Where it runs today

ESP32-S3 handhelds:

| Board | Profiles | What runs | Waits on a board |
| --- | --- | --- | --- |
| `m5stack-cardputer` | `cardputer-release`, `-full`, `-default`, `-net`, `-recovery` | Launcher, settings, WiFi, shell, apps from the SD card; offered by the web flasher | The owner checks below |
| `lilygo-t-embed-cc1101` | `t-embed-release`, `-full`, `-default`, `-gfx`, `-recovery` | The same plus CC1101 sub-GHz, NFC, IR, audio; offered by the web flasher | The owner checks below |
| `esp32s3-devkitc` | `esp32s3-devkitc-default` | Empty image, no boot service | No run recorded |

Plain ESP32:

| Board | Profiles | What runs | Waits on a board |
| --- | --- | --- | --- |
| `m5stack-core` | `m5stack-core-default`, `m5stack-core-netram` | `uart_shell` on the CP2104 port, the 320x240 display apps, three buttons, WiFi, `bala` for the M5Bala base; headless smoke 21/21 on 2026-12-20 | Owner check AC17, the bala sessions, the NET-FIX-01 station points |
| `lilygo-t-watch-2020-v1` | `lilygo-t-watch-2020-v1-default` | `uart_shell` on the CP2104 port, launcher and apps in flash, touch, WiFi | Whether a touch wakes the dark screen |
| `kincony-A16` | `kincony-a16-default` | UART shell, WiFi, Ethernet, 4x PCF8574 | Nothing |

ESP32-P4 and RISC-V:

| Board | Profiles | What runs | Waits on a board |
| --- | --- | --- | --- |
| `guition-jc4880p443c` | `guition-jc4880p443c-default` | `usb_shell` and the SD card over USB (MTP) on the one connector (code delivered, board runs open), the 480x800 display apps, SD on the SDMMC slot, WiFi through the ESP32-C6, no input; headless runs of 2026-12-18 and 2026-12-19 | PORT-P4-03 by eye, PORT-P4-09 audio, PORT-P4-10 first C6 update |
| `esp32p4-devkitm` | `esp32p4-devkitm-default` | Empty image, no boot service | No run recorded |
| `esp32c3-devkitc` | `esp32c3-devkitc-default` | Empty image, no boot service | No run recorded |

Test bench: `esp32s3-qemu` and `esp32s3-qemu-psram` have no profile; the QEMU gate boots them (ADR 039).

## Now

One rule: finish before starting. The first unticked line is the one to take; a line is done when its code is in main, CI is green and its board run passed.

**1. Written, not proven**

- [ ] DuneOS's scheduler on the ESP32-S3, today an option (`--sched dsched`): the session on the CardPuter with the owner, then the shell step `cat | wc`.
- [ ] lwIP from its authors instead of ESP-IDF's copy: one alternated download measure on the Core, four downloads at once, Ethernet beside WiFi on the `kincony-A16`.
- [ ] Guition: our own SD controller driver, reading first, then writing on a spare card.

**2. Known faults**

- [ ] `/data` is formatted when it cannot be mounted, whatever it holds.
- [ ] WiFi does not come back after `ifconfig wlan0 down` then `up`.
- [ ] `networking` ends with status 1 at boot on the Guition.
- [ ] Pings are lost during the first minute on the T-Watch's access point.
- [ ] `wget` refuses a server whose headers exceed 512 bytes.
- [ ] Guition: no start-up logo of its own, and no way to move in the launcher while its touch panel is silent.
- [ ] `sched-s3` fails once in a while in CI: one measure of six of the S3's curve code is off by 95 000 ticks.
- [ ] `flash kernel --measure` does not link: the measurement kernel calls `open_memstream`, which the kernel's C library does not export.

**3. Linux names**: the yes or no of each open name under "What still differs from Linux", then the ones accepted.

**4. Leave FreeRTOS and ESP-IDF**: Phase 35 below and the figures of [`project/hal-ll-ledger.md`](project/hal-ll-ledger.md). The CardPuter first, then the T-Embed, the plain ESP32 boards and the Guition.

### Delivered, a check left

- [~] **PROFILES-01**, priority 1: images made of three groups (`base`, `network`, `diagnostics`) with a `when:` list per command, board scripts that list their commands with `needs:`, the CardPuter's system partition at 3 MiB, and a size check that warns under the margin and fails only for an image that does not fit (ABI unchanged). Open: the board runs on the CardPuter (new partition table, `/data` saved first), the T-Embed and both RP2350 boards.
- [~] **FIT-01**, priority 1: the second train fits the CardPuter and the M5Stack Core again (ABI unchanged). Delivered on `factory/fit-01`: `dbt build` drops the Xtensa `SLOT0_OP` relocation entries whose bytes the loader would write back unchanged (proved per entry), five more size flags, the shell's Tab table and variable table taken on demand, the `help` text read from a data file, `iconcache` and `read_line` kept out of line, `wpa_supplicant` building its reply on the heap, refusing `-B` by name and refusing a second copy. Passed on the T-Embed. Open: `fit-01.yaml` again on the CardPuter and the Core ([row](project/roadmap/board-runs-pending.md)).
- [~] **SERIAL-RX-01**, priority 1: files to the SD card over the serial shell (ABI unchanged). Delivered on `factory/serial-rx-01`: `rx`, `rb`, `stty`, `sha256sum` on the M5Stack Core images, a serial shell that reads for Ctrl-C only while `ISIG` is set, and a `dbt` serial target for a board with a UART console and no USB file transfer. `uart_shell` costs 96 B more of exec pool on the M5 Core than the train (72796 B against 72700 B for `bala` beside the remote, 74320 B available); the spec's 64 B bound is not met. Open: AC12 on the CardPuter ([row](project/roadmap/board-runs-pending.md)).
- [~] **TELNET-LOGIN-01**, priority 1: `telnetd` asks for a login before any shell (ABI unchanged, **a change of behaviour**: a board that starts `telnetd` from `init.yaml` stops offering it until `passwd` is run). Delivered on `factory/telnet-login`: `login` and `passwd` bins, `/data/etc/shadow` in the Linux format (sha512crypt `$6$`, 5000 rounds), three tries, a delay that grows across connections, a 60 s login timeout, `-b ADDR`, `lib/auth/`, the host suite `test_auth`, `tests/board/telnet-login-01.yaml` and its PC half. The headless run passed on the CardPuter on 2026-12-25; `passwd` typed by hand is open ([row](project/roadmap/board-runs-pending.md)).
- [~] **SHELL-RUN-01**, priority 1: `run` is removed and an app starts by its name (ABI unchanged). Delivered on `factory/shell-run-01`: one search path `/bin:/sd/bin:/sd/apps` for commands, scripts, Tab completion, the hand-off to `sh` and `posix_spawnp`; `cmd &` is a job of the shell that read it in all five resident shells (`[1] PID`, `$!`, `jobs`, `wait`, at most three, ended with the shell); `start-stop-daemon -S -b -x PATH` for a program that must outlive its shell; the board scripts, `dbt screenshot` and the docs migrated, with the guards `test_app_search_order.py` and `test_no_run_command.py`. `shell-run-01.yaml` passed 28/0 on the three boards. Open: the timings and memory of AC15 to AC17 ([row](project/roadmap/board-runs-pending.md)).
- [~] **LINUX-03**, priority 1: the daemons take the Linux daemon's name, flags and configuration format (ABI unchanged, breaking). Delivered on `factory/linux-03`: `logd` to `syslogd`, `telnet_shell` to `telnetd`, `wifi_daemon` to `wpa_supplicant` (with `wpa_supplicant.conf` and the wpa_ctrl verbs, `known.yaml` migrated once and never deleted), SNTP split into `ntpd`, `/tmp/state` to `/run`, no log on flash, `kb_iomatrix` editable on the device, `btn_gpio` removed; reference pages and ADR addenda written. Passed 19/0 on the T-Embed. Open: `tests/board/linux-03-daemons.yaml` on the CardPuter and the Core ([row](project/roadmap/board-runs-pending.md)). Ethernet `ntpd` sync has no bench board and stays host-tested. Measured with SHELL-RUN-01 merged (CardPuter exec bytes): `wpa_supplicant` 7888 (ceiling 7000), `syslogd` 2524 (2400), `telnetd` 24380 (base 24144), `usb_shell` 23608. Open: Merged with BENCH-FIX-01, `cardputer-full` has 37 free sysbin blocks and `cardputer-release` 25 (margin 26), and both exit 1 in `dbt system size` on the daemon stages: Settings (29300 B) beside `wpa_supplicant` (7888 B) is short by 4520 B of exec with the margin and finds no whole extent by 424 B when it is asked back, and beside `hostapd` it is short by 2284 B of margin; FIT-01 is to win them back; S2a (launcher + iconcache) is short by 6892 B, `ntpd -q` does not fit beside the WiFi stack on `cardputer-net` (608 B of exec) and on the M5 Core profiles (398 B of internal RAM).
- [~] **NET-RAM-04**, priority 1: WiFi beside `bala` on the M5Stack Core (ABI 16). Code and host gates delivered on `factory/net-ram-04`: the exec pool in the IRAM-only range (reserved from the heap, 68832 B on the M5) with word-only loader writes and no staging copy, a bounded 12 KiB overflow, per-board WiFi thresholds, the radio release as a kernel I/O section, the `test_netmem` fd fix, the EN reset and the netref fixes. Board run of 2026-12-21: AC16, AC17 and LEG-37 on the Core, CardPuter and T-Embed passed; idle 154664 B free (target 98304 B). Open: bala's control loop faults with the remote serving (AC18, BALA-02 AC23 R5), stops miss the grace (AC20), the CardPuter residue (1188 B over 1024 B), tetris beside the station, the itemisation rows, Guition and kincony-A16 LEG-37 ([row](project/roadmap/board-runs-pending.md)).
- [ ] **NET-RAM-03**, priority 1: WiFi fits on the M5Stack Core, plus the NET-RAM-02 teardown and measurement gaps. Merged (PR #283); board run of 2026-12-21: the Core station starts and holds 10 min, its soft-AP serves `GET /`, down is down on both boards, LEG-37 passed on the three boards. Open: the RAM targets (idle 78968 of 98304 B, associated 21424 of 33792 B), the Core transfer stall, the restart after a soft-AP, the CardPuter residue (2096 B over the 1024 B bound), a crash on `stop wifi_daemon` (now `wpa_supplicant`) on the Core ([row](project/roadmap/board-runs-pending.md)).
- [ ] **LED-02**, priority 2: the M5Bala's SK6812 bars show the balancing robot's state. Merged (PR #281); headless run passed 66/66 and LEG-37 (2026-12-21); only the owner's visual checks (AC21) are open.
- [ ] **LED-RING-01**, priority 3: the T-Embed's LED ring follows the rotary encoder. Verified, PR #280; board runs next.
- [ ] **PINMUX-01**, priority 3: the CardPuter's Grove port is a UART or an I2C bus, taken at open and released at close (ADR 082). Merged (PR #287); headless board runs and LEG-37 passed 2026-12-21 on the CardPuter, T-Embed and M5Stack Core; only the owner's i2cscope view (AC21 point 3) is open.
- [~] **HAL-LL-01**, priority 3: DuneOS's hardware layer on the vendors' register headers, one peripheral per stage (`specs/SPEC-hal-ll-01.md`, [ADR 085](docs/adr/085-hardware-layer-on-ll-headers.md), ABI unchanged). Stages LL-0 and LL-1 delivered on `factory/hal-ll-01`: the cost of each ESP-IDF driver per board in [`project/hal-ll-ledger.md`](project/hal-ll-ledger.md) and in `dbt deps report`, the thin layer `arch/xtensa_esp32s3/hal/ll_idf.h` (ESP-IDF 6.1.1 pinned, one owner for the clock gates), the confinement and surface gates, and the PWM (`hal_pwm.c`) on `ledc_ll` instead of the LEDC driver, with a comparison build of both backends. The board run of LL-1 is open ([row](project/roadmap/board-runs-pending.md)); LL-6 (the UART and the console port, `hal_uart.c` on `uart_ll`) is staged on `factory/hal-ll-06`, its board run open; the later stages are ordered in the ledger; the encoder, the RMT, the general DMA and the I2S are delivered on `factory/periph-ll`, their probes run on the four boards on 2026-12-27, the shipped images and a short session by hand open ([row](project/roadmap/board-runs-pending.md)). Board runs 2026-12-25 and 26 of the I2C, UART and GPIO stages: the M5Stack Core, the Guition and the T-Embed are done (the Guition's UART excepted: its `idf` backend is refused in OTG mode; the T-Embed ran on 70534adc, margin 996 B), the CardPuter runs again with 70534adc; the ESP32-P4 and ESP32-S3 fault after a NACK on a write (the T-Embed showed it too before 70534adc; fixed by resetting the state machine on the P4 and the whole block on the S3) is explained by deduction, no register trace was taken; the S3 fix passed the T-Embed's table five times on 2026-12-26; the CardPuter (S3) runs again with it.
- [~] **CAT-CTRLC-01**, stage 1 of 3 (`specs/SPEC-cat-ctrlc-01.md`, [ADR 087](docs/adr/087-terminal-line-discipline.md), ABI unchanged): the console is a kernel terminal, Ctrl-C stops the foreground whoever reads on `uart_shell` and `jtag_shell`, host suites `test_n_tty`, `test_tty_session`, `test_tty_jtag` and the QEMU scenarios delivered; its board runs passed (42/0 on the Core, 6/0 on the Guition); stages 2 and 3 are open ([row](project/roadmap/board-runs-pending.md)). Stage 2 (canonical mode and echo) and stage 3 (the USB and telnet shells) wait for the owner.

## Next

- [ ] **WIFI-BLOB-01**: approved, WiFi on the blob alone; removes NVS and the event loop, 5292 B on the CardPuter ([spec](specs/SPEC-wifi-blob-01-blob-only-wifi.md)).
- [~] **NET-SVC-01**, ABI 21: the access point, interface addressing and DHCP as Linux services (`hostapd`, `ifup`/`ifdown`/`networking`, `dnsmasq`, `hostapd_cli`, `wget`), the AP security request (WPA, WPA2, WPA3-SAE, ciphers, PMF), `httpd_listen_on`, Settings AP row, `web_hello`; delivered on the host and build gates, board runs open (spec, [row](project/roadmap/board-runs-pending.md)). Follow-up: a per-path / group permission model for `/data` secrets.
- [ ] **ETH-DEV-REMOVAL**: remove `/dev/eth0`, `ETH_GET_MAC`, `ETH_GET_LINK_STATUS` and the `duneos_eth_get_info` export (deprecated by NET-CORE-02a, no Linux equivalent) in the first release after NET-CORE-02b, with an ABI bump.
- [~] **OSAL-05**: the OSAL contract, hermetic header and pthread layer ([spec](specs/SPEC-osal-05-scheduler-swap-readiness.md)). A merged (PR #271); B delivered on the host and build gates, its boot run open ([row](project/roadmap/board-runs-pending.md)); C, D, E open.
- [ ] **NET-RAM-04 board-run follow-ups, 2026-12-21 (to spec):** bala's 10 ms loop overruns to 50-63 ms and faults while the remote serves on the M5; a background app's stdout (bala's URL, `test_netmem`'s figures) is no longer dropped once it is a `&` job (SHELL-RUN-01); `stop wifi_daemon` (now `wpa_supplicant`) 3 s after a disconnect or after a scan is forced or misses the 1000 ms grace; `bala --remote` announces nothing on a soft-AP; tetris exits with code 11 beside the station; `dbt shell --port` and `netref --port` get no port record (no EN reset on the Core, no re-resolution after a CardPuter flash); `dbt system flash` with no `--port` flashed another board after a kernel flash re-enumerated; `free` garbles its `services` line on the Core; apply the M5 `wifi_min_largest_block` 10752 B from AC16.
- [ ] **Board-run follow-ups, 2026-12-21 (to spec):** `bala_safe` logs when the base does not answer; `dbt flash --flash-only` refuses an image older than a refused or failed build; `dbt test` passes on a fresh clone without a prior `buildall`; from the PINMUX-01 runs: a killed radar leaves a thread running and radar and i2cscope leave 5 fds open each when killed, radar writes one klog line a second while the port is busy, and on the CardPuter i2cscope's code does not fit the exec pool beside the launcher.
- [ ] **STOP-FORCE-01 follow-up (to spec):** a `jtag_shell` killed while it is inside the console passthrough's write can leave the SDK's USB serial JTAG lock held; the write runs in a section since STOP-FORCE-01, which makes it rare, not impossible (a CPU fault inside it). The Guition answers on `usb_shell` since PORT-P4-11; `jtag_shell` is its shell in USB mode B only.
- [ ] **SHELL-RUN-01 follow-up (Q4)**: on a PSRAM board `sh` waits for the jobs of a script or a list before it ends, where BusyBox leaves them running; fixing it needs the kernel to hand a child over to another parent. Until then a script starts a long-lived program with `start-stop-daemon`; the deviation is written in `docs/user/shell-scripting.md`.
- [~] **BALA-02**: a web remote for bala; verified, PR #285; board runs after NET-RAM-03's M5 figures (ABI 15 with `getentropy`).

## Later

In priority order.

- **Users and groups for processes and files (level b)**, from the 2026-12-24 study: credentials in the app slot, `id`, `whoami`, `su`, a `user:` key in `init.yaml`, owner and mode on LittleFS (no attribute means `root:root` 0644, 0755 for directories) and fixed `uid=,gid=,umask=` on FAT, checks at open, unlink, rename, kill and service control, with `chmod`, `chown`, `umask` and `access` (the PSE52 table lists them absent). Start it when an interpreter runs other people's scripts or an SSH account exists for someone else; native code walks around it (ADR 011).
- **A rule for the files that hold secrets under `/data`** (`hostapd.conf`, `wpa_supplicant.conf`, `known.yaml`, `shadow`): reading or renaming them needs one more manifest bit, in `fs_perm.c`; about seven manifests change; writing stays open so `echo ... >> hostapd.conf` still works.
- **Authentication for `httpd` and what uses it** (`web_hello`, the bala remote): a session token, since hashing every request would cost half a second.
- **A right for service stop, restart and reboot calls** (`stop_by_name`, `restart_by_name`, launch and `esp_restart` carry no permission bit today).
- **SSH on the PSRAM boards**, the encrypted replacement of `telnetd`.
- **`stat` on LittleFS returns no permission bits** (FAT returns 0777): return 0644 for a file and 0755 for a directory. Small.
- **A real `-B` for daemons** (FIT-01, Q1): a kernel call like `daemon(3)` that lets a running program leave its parent, serving `wpa_supplicant -B` and `hostapd -B`; it changes the ABI and the supervisor. Until then `-B` is refused by name and a daemon starts with `NAME &` or `start-stop-daemon`.
- **LINUX-03 compatibility removal**, one tagged release after LINUX-03 merges: delete the `known.yaml` migration reads (`/data/wifi/known.yaml`, the `/etc/wifi/known.yaml` seed and the legacy `/etc/wifi_daemon/config.yaml`, with `sdk/net/known_yaml.c` once nothing else uses it). The init name mapping and the dbt `LEGACY_APP_NAMES` check are already gone (no alias).

- **One file for several commands** (idea, LINUX-05A): LittleFS has no links and the loader opens the file it is given, so a family such as the I2C tools or the GPIO tools could share one binary only with a kernel change (BusyBox-style `#!/bin/tool` wrappers). It would save about 5 blocks on the I2C family and 3 on GPIO (estimate) but load the whole family's code for each command, where memory is shortest. For the day flash is really full.
- The rest of Phase 34: TLS, name services, protocols in the SDK, IPv6 and NAT, network update, Bluetooth, LoRa ([platform.md](project/roadmap/platform.md)).
- Open items of the Finished Xtensa product milestone: PWR-02, PWR-03 and wake locks, SETTINGS-03..08, the board runs ([milestone-xtensa.md](project/roadmap/milestone-xtensa.md)).
- The POSIX section, POSIX-04 to POSIX-07 board runs, and the first announced release RELEASE-02 ([milestone-xtensa.md](project/roadmap/milestone-xtensa.md)).
- Phase 28: finish the Guition (GT911 touch, battery, USB HS OTG, crash containment on RISC-V), the C6 reference board ([platform.md](project/roadmap/platform.md)).
- Phase 29: the Flipper Zero (STM32WB55), the first port off ESP-IDF, then Cortex-M ([platform.md](project/roadmap/platform.md)).
- Phase 35, the owner's horizon: leave FreeRTOS and the ESP-IDF drivers. DuneOS's own LK-style micro-scheduler as an OSAL backend, and HALs on the vendors' `*_ll.h` register layers. The path: OSAL-05, WIFI-BLOB, LL HALs, the scheduler on the RP2350, then on the ESP32-S3 with an adapter for the radio blobs, then an install without ESP-IDF ([platform.md](project/roadmap/platform.md)).
- Robots and apps: bala; the spider robot, an 8-servo quadruped moved from its ESP8266 to an ESP32-S3 DevKitC on the owner's adapter PCB (PWM HAL on LL, a `/dev/pwm` node, servo and gait libraries in the SDK, its `board.yaml` once the PCB pinout exists); the app collection ([apps.md](project/roadmap/apps.md)).
- Acquisition and instruments, owner 2026-12-21: sampled ADC capture, a real multi-channel logic analyser with triggers and protocol decoders, recordings in sigrok's `.sr` format that waves opens, and later the board as a USB instrument: a sigrok logic analyser, or a socketCAN or Cyphal/canard CAN adapter, which matters most on the SAM and STM32 ports ([apps.md](project/roadmap/apps.md)).
- Phases 30 to 33: audio and multimedia, power, security, research ([platform.md](project/roadmap/platform.md)).
- Workstreams: SCRIPT, DOC-IN-DEPTH, Phase 25.9 config layering, Phase 25.10 distribution ([workstreams.md](project/roadmap/workstreams.md)).
- Audit row NET-STACK-01 ([legacy-audit.md](project/legacy-audit.md)).

## What still differs from Linux

The names and formats of [ADR 083](docs/adr/083-linux-userland-names-and-formats.md) are done; this is what a Linux user still finds different.

Not decided, each needs a yes or a no from the owner:

- [ ] **INPUT-EVDEV-01**: the `KEY_*` names have Linux's names but not its numbers, and all keys, buttons and touches come through one merged input node with requests of its own. It touches every keyboard app and driver. ADR 083 gives today's reason.
- [ ] **NET-MONITOR-01**: a monitor interface and its socket instead of `/dev/raw80211`.
- [ ] **MULTI-RUN-01**: `hostapd`, `dnsmasq`, `syslogd`, `telnetd` and `ntpd` refuse a second copy, as `wpa_supplicant` does.
- [ ] Four missing tools: `fsck.vfat`, `gpiomon`, `gpiodetect`, `i2cdump`.

Planned above: ETH-DEV-REMOVAL, the removal of the `known.yaml` import, `-B` for daemons, users and groups, crash containment on RISC-V.

Known, with no work planned:

- Storage: no program opens the card or a flash partition, `/dev/mmcblk0p1` is only a name. `mount`, `umount` and `mkfs.vfat` know only the SD card. `lsblk` has no UUID and lists only the partition in use.
- GPIO: lines have no names, the program using a line is not shown, and a pin keeps its level after the command. I2C: no SMBus block mode, and `-y` is required.
- `dmesg` cannot clear the ring, has no console level and no calendar dates. The previous boot's log cannot be deleted.
- `waitpid` reports `abort()` as an exit with status 134, not as a signal.
- `/tmp` and `/run`: paths under 64 characters, and 16 files open at once.
- Shell: no `fg`, `bg` or Ctrl-Z, at most three jobs, and `sh` waits for its jobs. A shell started at boot always ends with status 0.
- `init.yaml` stands in the place of init scripts. A service that `service NAME start` takes from it runs without its `restart:` rule until the next boot.
- Log files are only on the card, never in flash (owner's rule). Daemons read subsets of their Linux files, and `wpa_supplicant` has no control socket. `route` is always numeric, `iw` shows no access point address.
- Names of our own, each with its reason in ADR 083 or its own ADR: `.dap`, `/board.info`, `battery_daemon`, `kb_iomatrix`, `edit`, `companion`, `power`, `shot`, `usbmode`, `i2c_watch`, `iconcache`, `execbench`, `reboot download`, `/dev/shot0`, `/dev/logic0`, `/dev/sdctl`, `/dev/companion<N>`, `/dev/ledstrip<N>`.

## Waiting on the owner

Nothing untested reaches main: CI green, then the boards the change touches, once per gathered branch.

### Pending board runs

Every row, with its commands, is in [board-runs-pending.md](project/roadmap/board-runs-pending.md).

- **Automatic, 23 rows**, run together once per board: Own heap, SPI and SD card drivers of our own, OSAL-05 AC15, SHELL-RIGHTS, SD-WAKE-01, FIT-01, EXEC-OVERFLOW-S3, PORT-P4-11 AC14-AC16, SERIAL-RX-01 AC9-AC12, HAL-LL-01, LINUX-03 AC11, SCRIPT-01, PWR-03, DBT-FLASH-01/02, RESET-01, BRICK-01, MTP-02, VFS-NATIVE-01 S3, 24.12 spidev and termios, SUBGHZ-03, SUBGHZ-04 slices 3+4, SUBGHZ-04, SD-LOST-WRITE-01.
- **With the owner, 40 rows**, one session: HAL-LL-01 LL-3, RAM-04 AC1, TELNET-LOGIN-01 AC10, PINMUX-01 AC21 point 3, APP-DATA-01 AC20, LED-RING-01, NET-SVC-01 AC35, NFC-02 AC21-AC25, Phase 28.5, EDIT-01, IR-03, LED-01 AC27-AC28, PWR-01, SAFE-01 criterion 13 / 24.7, AUDIO-01 AC17-AC20, SD-01, RELEASE-01, RELEASE-02, MAGIC-05, INPUT-ISR-01 AC9, 24.14 criteria 18/19, MEM-01 B0-B9, ICONS-04, ICONS-02, SETTINGS-02, SETTINGS-07, UI-ALPHA-01, SETTINGS-08, SETTINGS-04, ASSETS-01, DUP-02, SETTINGS-05 AC12-AC17, SDTOOL-01, SETTINGS-03, GFX-AUTO-01, N4, PORT-P4-03, PORT-P4-09, PORT-P4-10, M5CORE-01 AC17.
- Measurements wait until they are asked for. The balancing robot is paused.

## Where the detail lives

- [`project/roadmap/delivered.md`](project/roadmap/delivered.md): delivered phases 17 to 25.6 and the closed workstreams.
- [`project/roadmap/platform.md`](project/roadmap/platform.md): Phases 26 to 34, M5CORE-01, the ports.
- [`project/roadmap/apps.md`](project/roadmap/apps.md): the pocket multitool and the app collection.
- [`project/roadmap/milestone-xtensa.md`](project/roadmap/milestone-xtensa.md): the Finished Xtensa product milestone.
- [`project/roadmap/workstreams.md`](project/roadmap/workstreams.md): SCRIPT, POSIX, DOC-IN-DEPTH, Phases 25.9 and 25.10.
- [`project/roadmap/board-runs-pending.md`](project/roadmap/board-runs-pending.md): every open check; [`board-runs-passed.md`](project/roadmap/board-runs-passed.md): the rows that passed.
- [`project/legacy-audit.md`](project/legacy-audit.md): the 2026-09 audit and its open rows; [`project/roadmap-archive.md`](project/roadmap-archive.md): moved detail.

Process rule: at each merge the orchestrator updates Now, Next and Waiting on the owner in the same PR or the merge commit: tick or remove the delivered line, move the next item up, record the board-run outcome. No test enforces it.
