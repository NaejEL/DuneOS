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
| `kincony-A16` | `kincony-a16-default` | UART shell, WiFi, Ethernet, 4x PCF8574 | The cable runs of NET-CORE-02b |

ESP32-P4 and RISC-V:

| Board | Profiles | What runs | Waits on a board |
| --- | --- | --- | --- |
| `guition-jc4880p443c` | `guition-jc4880p443c-default` | `usb_shell` and the SD card over USB (MTP) on the one connector (code delivered, board runs open), the 480x800 display apps, SD on the SDMMC slot, WiFi through the ESP32-C6, no input; headless runs of 2026-12-18 and 2026-12-19 | PORT-P4-03 by eye, PORT-P4-09 audio, PORT-P4-10 first C6 update |
| `esp32p4-devkitm` | `esp32p4-devkitm-default` | Empty image, no boot service | No run recorded |
| `esp32c3-devkitc` | `esp32c3-devkitc-default` | Empty image, no boot service | No run recorded |

Test bench: `esp32s3-qemu` and `esp32s3-qemu-psram` have no profile; the QEMU gate boots them (ADR 039).

## Now

- [~] **FIT-01**, priority 1: the second train fits the CardPuter and the M5Stack Core again (ABI unchanged). Delivered on `factory/fit-01`: `dbt build` drops the Xtensa `SLOT0_OP` relocation entries whose bytes the loader would write back unchanged (proved per entry), five more size flags, the shell's Tab table and variable table taken on demand, the `help` text read from a data file, `iconcache` and `read_line` kept out of line, `wpa_supplicant` building its reply on the heap, refusing `-B` by name and refusing a second copy. Open: the board runs AC13 to AC16 (LEG-37: every app image changes; [row](project/roadmap/board-runs-pending.md)).
- [~] **SERIAL-RX-01**, priority 1: files to the SD card over the serial shell (ABI unchanged). Delivered on `factory/serial-rx-01`: `rx`, `rb`, `stty`, `sha256sum` on the M5Stack Core images, a serial shell that reads for Ctrl-C only while `ISIG` is set, and a `dbt` serial target for a board with a UART console and no USB file transfer. `uart_shell` costs 96 B more of exec pool on the M5 Core than the train (72796 B against 72700 B for `bala` beside the remote, 74320 B available); the spec's 64 B bound is not met. Open: the board runs AC9 to AC12 on the M5 Core and the CardPuter ([row](project/roadmap/board-runs-pending.md)).
- [~] **TELNET-LOGIN-01**, priority 1: `telnetd` asks for a login before any shell (ABI unchanged, **a change of behaviour**: a board that starts `telnetd` from `init.yaml` stops offering it until `passwd` is run). Delivered on `factory/telnet-login`: `login` and `passwd` bins, `/data/etc/shadow` in the Linux format (sha512crypt `$6$`, 5000 rounds), three tries, a delay that grows across connections, a 60 s login timeout, `-b ADDR`, `lib/auth/`, the host suite `test_auth`, `tests/board/telnet-login-01.yaml` and its PC half. The headless run passed on the CardPuter on 2026-12-25; `passwd` typed by hand is open ([row](project/roadmap/board-runs-pending.md)).
- [~] **SHELL-RUN-01**, priority 1: `run` is removed and an app starts by its name (ABI unchanged). Delivered on `factory/shell-run-01`: one search path `/bin:/sd/bin:/sd/apps` for commands, scripts, Tab completion, the hand-off to `sh` and `posix_spawnp`; `cmd &` is a job of the shell that read it in all five resident shells (`[1] PID`, `$!`, `jobs`, `wait`, at most three, ended with the shell); `start-stop-daemon -S -b -x PATH` for a program that must outlive its shell; the board scripts, `dbt screenshot` and the docs migrated, with the guards `test_app_search_order.py` and `test_no_run_command.py`. Open: the board runs AC14 to AC17 on the CardPuter, the T-Embed and the M5Stack Core (LEG-37: the spawn path and the resident shells changed; [row](project/roadmap/board-runs-pending.md)).
- [~] **LINUX-03**, priority 1: the daemons take the Linux daemon's name, flags and configuration format (ABI unchanged, breaking). Delivered on `factory/linux-03`: `logd` to `syslogd`, `telnet_shell` to `telnetd`, `wifi_daemon` to `wpa_supplicant` (with `wpa_supplicant.conf` and the wpa_ctrl verbs, `known.yaml` migrated once and never deleted), SNTP split into `ntpd`, `/tmp/state` to `/run`, no log on flash, `kb_iomatrix` editable on the device, `btn_gpio` removed; reference pages and ADR addenda written. Open: the orchestrator's board run of `tests/board/linux-03-daemons.yaml` on the CardPuter, T-Embed and M5 Core with 3 cold boots each ([row](project/roadmap/board-runs-pending.md)). Ethernet `ntpd` sync has no bench board and stays host-tested. Measured with SHELL-RUN-01 merged (CardPuter exec bytes): `wpa_supplicant` 7888 (ceiling 7000), `syslogd` 2524 (2400), `telnetd` 24380 (base 24144), `usb_shell` 23608. Open: Merged with BENCH-FIX-01, `cardputer-full` has 37 free sysbin blocks and `cardputer-release` 25 (margin 26), and both exit 1 in `dbt system size` on the daemon stages: Settings (29300 B) beside `wpa_supplicant` (7888 B) is short by 4520 B of exec with the margin and finds no whole extent by 424 B when it is asked back, and beside `hostapd` it is short by 2284 B of margin; FIT-01 is to win them back; S2a (launcher + iconcache) is short by 6892 B, `ntpd -q` does not fit beside the WiFi stack on `cardputer-net` (608 B of exec) and on the M5 Core profiles (398 B of internal RAM).
- [~] **IDF-611-01**, priority 1: DuneOS moves from ESP-IDF v6.0.1 to v6.1.1 (ABI unchanged). Code and host gates delivered on `factory/idf-611-01`: dbt takes 6.1.x only and activates it without `export.sh`, a full flash, the log off stdout (fd 1 is the bound stdout in 6.1), the DSI VSYNC callback, no SDMMC wrapper, the Kconfig defaults, the pins of `third_party/DEPENDENCIES.yaml`, the companion built with its own 6.0.1. Build proofs done on 2026-12-24: every board builds without a new warning, one `esp_wifi_remote` on the Guition, all `.dap` files identical to 6.0.1. The owner accepted the static RAM cost on 2026-12-24 (M5Stack Core 2576 B of heap and 1360 B of exec pool, CardPuter 176 B, [ledger](project/net-ram-ledger.md)). Open: the headless board campaign AC19-AC25 ([row](project/roadmap/board-runs-pending.md)).
- [x] **BENCH-FIX-01** (merged with `train/2026-12-24`, board runs passed), priority 1: the Settings menu highlight redraws, a handoff never leaves a dead screen, one network daemon at a time on a no-PSRAM board (ABI unchanged). Code and host gates delivered on `factory/bench-fix-01`: `sm_menu_feed`, a recovery ladder in the supervisor (caller, home app, `recover`, board restart), a two-zone exec pool, a per-daemon stage in `dbt system size`, `net_exclusive` in the wifi, wifiscan and Settings apps, the access point asking its name first. Open: the board runs and the owner's check ([row](project/roadmap/board-runs-pending.md)).
- [x] **STOP-FORCE-01** (merged with `train/2026-12-24`, board runs passed), priority 1: the kernel never force-deletes a task inside a kernel section (ABI unchanged). Code and host gates delivered on `factory/stop-force-01`: sections around every export, `duneos_recv` woken by a stop, `getaddrinfo` and the association waits end at a stop, the bound is 15 s without progress then a liveness reboot naming the app, an abort report in the ring (ADR 060 addendum). Board runs AC14-AC17 pending.
- [x] **NET-SEND-01** (merged with `train/2026-12-24`, board runs passed), priority 1: small-block TCP senders run at link speed (ABI unchanged). Code and host gates delivered on `factory/net-send-01`: lwIP is built with `TCP_SNDLOWAT=0` through a compile definition on the lwIP component under `platform/esp_idf/`, so a TCP socket is writable as soon as one byte is free; `test_netmem source` takes a sender mode (`fill`, `block`, `one`). Open: the board runs ([row](project/roadmap/board-runs-pending.md)).
- [~] **MAIN-FIX-02**, priority 1: defects of the 2026-12-22 board runs (ABI unchanged). Delivered on `factory/main-fix-02`: `free` writes only what it formatted, the USB CDC console queues every byte and waits for the host within a bounded no-progress window, the shell writes a line and its CRLF at once, the `test_netmem` source fills the send buffer on each wake, a stop ending a thread at a cond wait releases the cond's mutex, the three flaky host tests made deterministic, no `SD_HOST` error line on a Guition remount. Open: the board runs ([row](project/roadmap/board-runs-pending.md)).
- [x] **RAM-05** (merged with `train/2026-12-24`, board runs passed), priority 1: the ESP32-S3's idle 48 KB serves the heap and `/tmp` instead of sitting empty. Code and host gates delivered on `factory/ram-05`: the 32 KB bank at `0x3FCF0000` returns to the allocator and is served first, the 16 KB half of a 16 KB data cache stays out of the allocator as a fixed pool of 8 `/tmp` chunks, build and boot checks fail loudly when ESP-IDF changes. Open: the headless board runs (CardPuter largest block, `/tmp`, flash and SD load, T-Embed, Core, Guition, LEG-37) ([row](project/roadmap/board-runs-pending.md)).
- [~] **RAM-04**, priority 1: ISR-side code out of IRAM on every ESP-IDF board, plus typed `flash_driver` and `dcache_kb` keys. Code and host gates delivered on `factory/ram-04` (CardPuter -6368 B, T-Embed -6324 B, Core `_iram_end` -5496 B); the CardPuter declares `dcache_kb: 16` (+15924 B, load time unchanged), `flash_driver: rom` is rejected (apps load ~60 % slower). Board runs passed on the CardPuter, T-Embed, Core and Guition; open: the owner's responsiveness check AC16 ([row](project/roadmap/board-runs-pending.md)).
- [~] **MAIN-FIX-01**, priority 1: defects of the 2026-12-21/22 headless board runs (ABI unchanged). Delivered on `factory/main-fix-01`: one esptool session on a ROM port for `system flash` with a failure message, a `poll()` stop that completes at a safe point, the `ledring` and `posix-suite` board-script fixes, the tracked run logs and host binaries removed with ignore rules and a gate. Open: the board runs and the AC24 cause ([row](project/roadmap/board-runs-pending.md)).
- [~] **PROFILE-GROUPS-02**, priority 2: every profile that ships a shell takes its commands from the `cli-core` group, members declare the capability they need (ABI unchanged). Delivered on `factory/profile-groups-02`: `sh`, `edit`, `companion` and `usbmode` join the group, the Guition gains `sh`, `grep`, `sed`, `head`, `tail`, `find`, `dbt system check` refuses a PSRAM shell with no `sh`, a gate fails on a member named by hand, the T-Embed sysbin is 2 MiB. Open: the board run of `tests/board/profile-groups-02.yaml` on the four default profiles, three boots each ([row](project/roadmap/board-runs-pending.md)).
- [~] **WDT-LS-01**, priority 1: a shell loop of spawned bins reset the T-Embed on the task watchdog (ABI unchanged). Delivered on `factory/wdt-ls-01`: the kernel's file and device I/O boundary blocks two ticks when IDLE0 has not run for 1000 ms (`idle_guard`, ADR 060 addendum), the host suite `test_idle_guard`, `tests/board/wdt-ls-01.yaml` (T-Embed) and `wdt-ls-01-cardputer.yaml` (CardPuter); the watchdog is as strict as before. The board runs passed on 2026-12-23 ([row](project/roadmap/board-runs-passed.md)): the unfixed reproduction, the fixed run on both boards and the LEG-37 boots (`reboot`s).
- [~] **PROFILE-GROUPS-01**, priority 2: named app groups for image profiles, `{ group: cli-core }` in `apps_flash`/`apps_sd` (ABI unchanged). Delivered on `factory/profile-groups-01`: the one expansion every `dbt system` verb, `dbt release`, the RAM budget, the CI matrix and the profile editor read, the `cli-core` group of the shell's bins, adopted by the M5Stack Core trio (which gains `cp`, `mkdir`, `wc`, `rm`...) and by the four full and release profiles with their sets unchanged. Open: the M5 board run (`tests/board/profile-groups-m5.yaml`) and the owner's OK on any sysbin growth ([row](project/roadmap/board-runs-pending.md)).
- [~] **NET-RAM-04**, priority 1: WiFi beside `bala` on the M5Stack Core (ABI 16). Code and host gates delivered on `factory/net-ram-04`: the exec pool in the IRAM-only range (reserved from the heap, 68832 B on the M5) with word-only loader writes and no staging copy, a bounded 12 KiB overflow, per-board WiFi thresholds, the radio release as a kernel I/O section, the `test_netmem` fd fix, the EN reset and the netref fixes. Board run of 2026-12-21: AC16, AC17 and LEG-37 on the Core, CardPuter and T-Embed passed; idle 154664 B free (target 98304 B). Open: bala's control loop faults with the remote serving (AC18, BALA-02 AC23 R5), stops miss the grace (AC20), the CardPuter residue (1188 B over 1024 B), tetris beside the station, the itemisation rows, Guition and kincony-A16 LEG-37 ([row](project/roadmap/board-runs-pending.md)).
- [ ] **NET-RAM-03**, priority 1: WiFi fits on the M5Stack Core, plus the NET-RAM-02 teardown and measurement gaps. Merged (PR #283); board run of 2026-12-21: the Core station starts and holds 10 min, its soft-AP serves `GET /`, down is down on both boards, LEG-37 passed on the three boards. Open: the RAM targets (idle 78968 of 98304 B, associated 21424 of 33792 B), the Core transfer stall, the restart after a soft-AP, the CardPuter residue (2096 B over the 1024 B bound), a crash on `stop wifi_daemon` (now `wpa_supplicant`) on the Core ([row](project/roadmap/board-runs-pending.md)).
- [ ] **LED-02**, priority 2: the M5Bala's SK6812 bars show the balancing robot's state. Merged (PR #281); headless run passed 66/66 and LEG-37 (2026-12-21); only the owner's visual checks (AC21) are open.
- [ ] **LED-RING-01**, priority 3: the T-Embed's LED ring follows the rotary encoder. Verified, PR #280; board runs next.
- [ ] **PINMUX-01**, priority 3: the CardPuter's Grove port is a UART or an I2C bus, taken at open and released at close (ADR 082). Merged (PR #287); headless board runs and LEG-37 passed 2026-12-21 on the CardPuter, T-Embed and M5Stack Core; only the owner's i2cscope view (AC21 point 3) is open.
- [~] **HAL-LL-01**, priority 3: DuneOS's hardware layer on the vendors' register headers, one peripheral per stage (`specs/SPEC-hal-ll-01.md`, [ADR 085](docs/adr/085-hardware-layer-on-ll-headers.md), ABI unchanged). Stages LL-0 and LL-1 delivered on `factory/hal-ll-01`: the cost of each ESP-IDF driver per board in [`project/hal-ll-ledger.md`](project/hal-ll-ledger.md) and in `dbt deps report`, the thin layer `arch/xtensa_esp32s3/hal/ll_idf.h` (ESP-IDF 6.1.1 pinned, one owner for the clock gates), the confinement and surface gates, and the PWM (`hal_pwm.c`) on `ledc_ll` instead of the LEDC driver, with a comparison build of both backends. The board run of LL-1 is open ([row](project/roadmap/board-runs-pending.md)); LL-6 (the UART and the console port, `hal_uart.c` on `uart_ll`) is staged on `factory/hal-ll-06`, its board run open; the later stages are ordered in the ledger; the encoder, the RMT, the general DMA and the I2S are delivered on `factory/periph-ll`, their probes run on the four boards on 2026-12-27, the shipped images and a short session by hand open ([row](project/roadmap/board-runs-pending.md)). Board runs 2026-12-25 and 26 of the I2C, UART and GPIO stages: the M5Stack Core, the Guition and the T-Embed are done (the Guition's UART excepted: its `idf` backend is refused in OTG mode; the T-Embed ran on 70534adc, margin 996 B), the CardPuter runs again with 70534adc; the ESP32-P4 and ESP32-S3 fault after a NACK on a write (the T-Embed showed it too before 70534adc; fixed by resetting the state machine on the P4 and the whole block on the S3) is explained by deduction, no register trace was taken; the S3 fix passed the T-Embed's table five times on 2026-12-26; the CardPuter (S3) runs again with it.
- [~] **CAT-CTRLC-01**, stage 1 of 3 (`specs/SPEC-cat-ctrlc-01.md`, [ADR 087](docs/adr/087-terminal-line-discipline.md), ABI unchanged): the console is a kernel terminal, Ctrl-C stops the foreground whoever reads on `uart_shell` and `jtag_shell`, host suites `test_n_tty`, `test_tty_session`, `test_tty_jtag` and the QEMU scenarios delivered; the board runs (AC14 on the Core, AC15 on the Guition in mode B) are open ([row](project/roadmap/board-runs-pending.md)). Stage 2 (canonical mode and echo) and stage 3 (the USB and telnet shells) wait for the owner.

## Next

- [~] **BALA-02**: a web remote for bala; verified, PR #285; board runs after NET-RAM-03's M5 figures (ABI 15 with `getentropy`).
- [ ] **WIFI-BLOB-01**: approved, WiFi on the blob alone; removes NVS and the event loop, 5292 B on the CardPuter ([spec](specs/SPEC-wifi-blob-01-blob-only-wifi.md)).
- [~] **NET-SVC-01**, ABI 21: the access point, interface addressing and DHCP as Linux services (`hostapd`, `ifup`/`ifdown`/`networking`, `dnsmasq`, `hostapd_cli`, `wget`), the AP security request (WPA, WPA2, WPA3-SAE, ciphers, PMF), `httpd_listen_on`, Settings AP row, `web_hello`; delivered on the host and build gates, board runs open (spec, [row](project/roadmap/board-runs-pending.md)). Follow-up: a per-path / group permission model for `/data` secrets.
- [~] **NET-CORE-02a**: one lwIP start for every link, the network layer and sockets on any link (`CONFIG_DUNEOS_NET`), `eth0` on the registry (host only), `SIOCETHTOOL`, `ifconfig` on the Linux faces (**ABI 17**, spec). Code and host gates delivered; board runs on the CardPuter and the T-Embed open (LEG-37, WiFi regression: [row](project/roadmap/board-runs-pending.md)).
- [~] **NET-CORE-02b**: `eth0` on the interface registry and DuneOS's own Ethernet driver for the plain ESP32 (EMAC, DMA and PHY without `esp_eth`, [ADR 085](docs/adr/085-hardware-layer-on-ll-headers.md)). Runs on the `kincony-A16` since 2026-12-26; the cable and WiFi-beside runs are open ([row](project/roadmap/board-runs-pending.md)).
- [ ] **ETH-DEV-REMOVAL**: remove `/dev/eth0`, `ETH_GET_MAC`, `ETH_GET_LINK_STATUS` and the `duneos_eth_get_info` export (deprecated by NET-CORE-02a, no Linux equivalent) in the first release after NET-CORE-02b, with an ABI bump.
- [~] **SCHED-01**: DuneOS's own scheduler core on the PC, no image change (spec, [ADR 086](docs/adr/086-own-scheduler-core.md)). S1-S3 (core, objects and OSAL backend, classes and placement) and S4 (the explorer, 122 mutations, the page-guard build, the figures in [`project/sched-figures.md`](project/sched-figures.md)) delivered on the host; CI runs `sched-explore-fast` (bounded explorer, 2 and 3 cores) and `sched-guard`; `sched-explore` (complete up to 2 preemptions, never called exhaustive) and `sched-mutants` run on demand and before any change of `lib/sched` merges. No board runs it.
- [~] **OSAL-05**: the OSAL contract, hermetic header and pthread layer ([spec](specs/SPEC-osal-05-scheduler-swap-readiness.md)). A merged (PR #271); B delivered on the host and build gates, its boot run open ([row](project/roadmap/board-runs-pending.md)); C, D, E open.
- [ ] **NET-RAM-04 board-run follow-ups, 2026-12-21 (to spec):** bala's 10 ms loop overruns to 50-63 ms and faults while the remote serves on the M5; a background app's stdout (bala's URL, `test_netmem`'s figures) is no longer dropped once it is a `&` job (SHELL-RUN-01); `stop wifi_daemon` (now `wpa_supplicant`) 3 s after a disconnect or after a scan is forced or misses the 1000 ms grace; `bala --remote` announces nothing on a soft-AP; tetris exits with code 11 beside the station; `dbt shell --port` and `netref --port` get no port record (no EN reset on the Core, no re-resolution after a CardPuter flash); `dbt system flash` with no `--port` flashed another board after a kernel flash re-enumerated; `free` garbles its `services` line on the Core; apply the M5 `wifi_min_largest_block` 10752 B from AC16.
- [ ] **Board-run follow-ups, 2026-12-21 (to spec):** `bala_safe` logs when the base does not answer; `dbt flash --flash-only` refuses an image older than a refused or failed build; `dbt test` passes on a fresh clone without a prior `buildall`; from the PINMUX-01 runs: a killed radar leaves a thread running and radar and i2cscope leave 5 fds open each when killed, radar writes one klog line a second while the port is busy, and on the CardPuter i2cscope's code does not fit the exec pool beside the launcher.
- [ ] **STOP-FORCE-01 follow-up (to spec):** a `jtag_shell` killed while it is inside the console passthrough's write can leave the SDK's USB serial JTAG lock held; the write runs in a section since STOP-FORCE-01, which makes it rare, not impossible (a CPU fault inside it). The Guition answers on `usb_shell` since PORT-P4-11; `jtag_shell` is its shell in USB mode B only.

- [ ] **SHELL-RUN-01 follow-up (Q4)**: on a PSRAM board `sh` waits for the jobs of a script or a list before it ends, where BusyBox leaves them running; fixing it needs the kernel to hand a child over to another parent. Until then a script starts a long-lived program with `start-stop-daemon`; the deviation is written in `docs/user/shell-scripting.md`.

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
- `/tmp` and `/run` together hold 16 files and directories, with paths under 64 characters.
- Shell: no `fg`, `bg` or Ctrl-Z, at most three jobs, and `sh` waits for its jobs. A shell started at boot always ends with status 0.
- `init.yaml` stands in the place of init scripts. A service that `service NAME start` takes from it runs without its `restart:` rule until the next boot.
- Log files are only on the card, never in flash (owner's rule). Daemons read subsets of their Linux files, and `wpa_supplicant` has no control socket. `route` is always numeric, `iw` shows no access point address.
- Names of our own, each with its reason in ADR 083 or its own ADR: `.dap`, `/board.info`, `battery_daemon`, `kb_iomatrix`, `edit`, `companion`, `power`, `shot`, `usbmode`, `i2c_watch`, `iconcache`, `execbench`, `reboot download`, `/dev/shot0`, `/dev/logic0`, `/dev/sdctl`, `/dev/companion<N>`, `/dev/ledstrip<N>`.

## Waiting on the owner

Specs merge on green CI and their hardware runs are done together. M = CardPuter, T = T-Embed. Each line is one open check, marked headless (a script over serial) or owner (a person at the board), and links the detail row.

### Pending board runs

CardPuter, T-Embed and M5Stack Core:

- headless: **MEASURE-01** the measurement kernel (`flash kernel --measure`) and the 240 MHz trial run on all four boards, in the order and with the scripts of `project/latency-ledger.md`; the tables stay "not measured" until then ([row](project/roadmap/board-runs-pending.md)).
- headless: **SHELL-RUN-01** AC14 `tests/board/shell-run-01.yaml`, AC15 lookup time, AC16 RAM per job, AC17 telnet session end and LEG-37 boots ([row](project/roadmap/board-runs-pending.md)).

CardPuter and T-Embed:
- headless: **LINUX-03** `tests/board/linux-03-daemons.yaml` on the CardPuter, T-Embed and M5 Core with 3 cold boots each, the orchestrator's run; owner: the `kb_iomatrix` FN check on the CardPuter ([row](project/roadmap/board-runs-pending.md)).

- headless: **HAL-LL-01** LL-1, the PWM on `ledc_ll`: the register comparison of both backends on the CardPuter and the Guition, then 3 boots of the shipped image on each board ([row](project/roadmap/board-runs-pending.md)).
- headless: **NET-RAM-01** AC17-AC21 ledger runs, **NET-RAM-02** AC15-AC21 teardown figures ([row](project/roadmap/board-runs-pending.md)).
- owner: **TELNET-LOGIN-01** `passwd` typed by hand on the USB shell ([row](project/roadmap/board-runs-pending.md)).
- owner: **NET-SVC-01** AC35, WPA3 and the mixed modes with a phone, turning the AP off (WPA2 passed 2026-12-24) ([row](project/roadmap/board-runs-pending.md)).
- headless: **Phase 28.5** release profiles, boot-stack margin ([row](project/roadmap/board-runs-pending.md)).
- headless + owner: **EDIT-01** the rest of AC19-AC21 ([row](project/roadmap/board-runs-pending.md)).
- headless: **SCRIPT-01** AC22 `sh` subset on both boards ([row](project/roadmap/board-runs-pending.md)).
- headless + owner: **LED-RING-01** `tests/board/ledring.yaml` on the T-Embed and CardPuter, AC17 ring visuals ([row](project/roadmap/board-runs-pending.md)).
- headless + owner: **LED-01** AC27 T-Embed 480.9 fps against at least 500, AC28 ([row](project/roadmap/board-runs-pending.md)).
- owner: **PWR-01** screen off on idle, wake on input ([row](project/roadmap/board-runs-pending.md)).
- owner: **AUDIO-01** AC17-AC20 audible tone, `/dev/dsp` EBUSY ([row](project/roadmap/board-runs-pending.md)).
- headless: **SD-01** power-off boots, CC1101 probe ([row](project/roadmap/board-runs-pending.md)).
- headless: **SD-ESP32-01** `tests/board/sd-write-01.yaml` on the T-Embed and the Guition; the M5Stack Core run is in the spec's Findings (spec).
- owner: **RELEASE-01** merged image boots, catalogue `.dap` on the SD ([row](project/roadmap/board-runs-pending.md)).
- owner: **RELEASE-02** web flasher from Chromium ([row](project/roadmap/board-runs-pending.md)).
- headless: **LINUX-01** `tests/board/linux-01-shell.yaml` in four scripts (the base plus `-resident`, `-sh` and `-grep`) on the CardPuter, the T-Embed, the M5Stack Core and the Guition (spec).
- headless: **LINUX-02** `tests/board/linux-02-commands.yaml` and, on a WiFi profile, `linux-02-commands-net.yaml` on the CardPuter, the T-Embed, the M5Stack Core and, for the commands its profile ships, the Guition, plus 3 cold boots per board (LEG-37); the boot-stack margin check and the network-ledger board scripts read the `BootStack*`, `NetStep` and `NetSockets` keys of `/proc/meminfo` now that `free` prints neither (spec).
- headless: **OSAL-05B** 3 cold boots per board (CardPuter, T-Embed, M5Stack Core, Guition if connected) on the hermetic-header kernel ([row](project/roadmap/board-runs-pending.md)).
- headless: **POSIX-04** env and signals AC12 ([row](project/roadmap/board-runs-pending.md)).
- headless: **POSIX-07** conformance suite apps ([row](project/roadmap/board-runs-pending.md)).
- headless + owner: **TLSF-01** AC12 handoff path, ten boots ([row](project/roadmap/board-runs-pending.md)).
- owner: **MEM-01** B0-B9 launcher and iconcache memory ([row](project/roadmap/board-runs-pending.md)).
- owner: **ICONS-04**, **ICONS-02** per-app glyphs, style-B icons ([row](project/roadmap/board-runs-pending.md)).
- owner: **SETTINGS-02**, **SETTINGS-04**, **SETTINGS-07**, **SETTINGS-08** theme, brightness, input, wallpaper ([row](project/roadmap/board-runs-pending.md)).
- owner: **SETTINGS-05** AC12-AC17 SD card panel, **SDTOOL-01** `sd` command ([row](project/roadmap/board-runs-pending.md)).
- owner: **SETTINGS-03** `board.info` seen by eye, one kincony-A16 point ([row](project/roadmap/board-runs-pending.md)).
- owner: **UI-ALPHA-01** translucent bars over a wallpaper ([row](project/roadmap/board-runs-pending.md)).
- headless: **SHELL-SPAWN-01** board run 4 ([row](project/roadmap/board-runs-pending.md)).
- owner: **ASSETS-01** SD assets, card removed ([row](project/roadmap/board-runs-pending.md)).
- owner: **DUP-02** panel colours and orientation ([row](project/roadmap/board-runs-pending.md)).
- headless + owner: **RESET-01** reboot to download mode ([row](project/roadmap/board-runs-pending.md)).
- headless: **SD-BUSY-01**, **MTP-02**, **DEPLOY-01** MTP transport and deploy ([row](project/roadmap/board-runs-pending.md)).
- headless + owner: **GFX-AUTO-01** radar on the T-Embed ([row](project/roadmap/board-runs-pending.md)).
- headless: **VFS-NATIVE-01** S3 AC17 ([row](project/roadmap/board-runs-pending.md)).
- headless: **24.12** spidev and termios, rest of AC ([row](project/roadmap/board-runs-pending.md)).
- headless + owner: **N4** `poll()` human part ([row](project/roadmap/board-runs-pending.md)).
- headless + owner: **LAUNCHER-03**, **SDK-SLIM-01**, **SDK-SLIM-02** LEG-37 and screenshots ([row](project/roadmap/board-runs-pending.md)).
- owner: **24.14** criteria 18/19 rotary direction, vkbd ([row](project/roadmap/board-runs-pending.md)).

T-Embed:

- owner: **NFC-02** AC21-AC25 with the owner's cards ([row](project/roadmap/board-runs-pending.md)).
- owner: **IR-03** learn, send, rename on the owner's TV ([row](project/roadmap/board-runs-pending.md)).
- owner: **SAFE-01** hold the side key at boot ([row](project/roadmap/board-runs-pending.md)).
- owner: **USB-04** 20 MB copy to the SD drive, plus the CardPuter regression row ([row](project/roadmap/board-runs-pending.md)).
- headless: **SUBGHZ-03**, **SUBGHZ-04** slices 1 to 4 selftest and noisetest ([row](project/roadmap/board-runs-pending.md)).
- headless: **PSRAM-EXEC-01** launcher median, load-time table ([row](project/roadmap/board-runs-pending.md)).

CardPuter:

- owner: **APP-DATA-01** AC20 i2cscope Scenarios with no I2C device ([row](project/roadmap/board-runs-pending.md)).
- owner: **MAGIC-05** battery reading against a multimeter ([row](project/roadmap/board-runs-pending.md)).
- owner: **DUP-05** WiFi known networks, **DUP-01** launcher grid ([row](project/roadmap/board-runs-pending.md)).
- headless + owner: **BRICK-01** partial, hang recovery ([row](project/roadmap/board-runs-pending.md)).
- headless: **NET-RAM-03** AC19 residue remainder (2096 B open), the `mem` line of `lwipstats` ([row](project/roadmap/board-runs-pending.md)).
- headless: **M5CORE-01** the LEG-37 smoke with `--usb 3-2` ([row](project/roadmap/board-runs-pending.md)).
- owner: **PINMUX-01** AC21 point 3, i2cscope on screen after the radar ran ([row](project/roadmap/board-runs-pending.md)).

M5Stack Core:
- headless: **NET-RAM-03** the Core's RAM targets, transfer stall, restart after a soft-AP and the crash on `stop wifi_daemon` (now `wpa_supplicant`), carried by NET-RAM-04; the itemisation rows ([row](project/roadmap/board-runs-pending.md)).
- owner: **LED-02** AC21 bar visuals on profile `m5stack-core-led` ([row](project/roadmap/board-runs-pending.md)).
- headless: **BALA-02** AC23 web remote over an open network with motors off; ran inside NET-RAM-04 AC18 on 2026-12-21, R3 (no URL with `run -b`) and R5 (control-loop overruns) failed ([row](project/roadmap/board-runs-pending.md)).
- owner: **BALA-02** AC24 the session with a phone and a PC ([row](project/roadmap/board-runs-pending.md)).
- headless: **BALA-02** AC25 LEG-37, three boots each on the Core, T-Embed, CardPuter and Guition ([row](project/roadmap/board-runs-pending.md)).

- owner: **M5CORE-01** AC17 launcher colours, buttons, silence ([row](project/roadmap/board-runs-pending.md)).
- owner: **BALA-01** AC32-AC37 sessions at the bench, motors only by the owner ([row](project/roadmap/board-runs-pending.md)).
- headless: **BALA-01** LEG-37 on the T-Embed and CardPuter, three boots each ([row](project/roadmap/board-runs-pending.md)).
- headless: **NET-FIX-01** station points: ping, `tcp_client`, AP loop; needs a saved network ([row](project/roadmap/board-runs-pending.md)).

Guition:

- headless: **PORT-P4-01** R4 SD, **PORT-P4-02** rest ([row](project/roadmap/board-runs-pending.md)).
- headless: **PORT-P4-11** B0-B4, R1-R7 on the Guition, then the regression on the CardPuter and the T-Embed; B1 and B2 only with the owner at hand, who may have to press RESET if a guard fails ([row](project/roadmap/board-runs-pending.md)).
- owner: **PORT-P4-03** AC17 H1-H6 by eye, then LEG-37 on M and T ([row](project/roadmap/board-runs-pending.md)).
- owner: **PORT-P4-09** audible tone, PA, microphone ([row](project/roadmap/board-runs-pending.md)).
- owner: **PORT-P4-10** R6-R8 first C6 update ([row](project/roadmap/board-runs-pending.md)).

Other hosts:

- owner: **DBT-FLASH-01/02** the `COMn` port check on a Windows host ([row](project/roadmap/board-runs-pending.md)).

## Where the detail lives

- [`project/roadmap/delivered.md`](project/roadmap/delivered.md): delivered phases 17 to 25.6 and the closed workstreams.
- [`project/roadmap/platform.md`](project/roadmap/platform.md): Phases 26 to 34, M5CORE-01, the ports.
- [`project/roadmap/apps.md`](project/roadmap/apps.md): the pocket multitool and the app collection.
- [`project/roadmap/milestone-xtensa.md`](project/roadmap/milestone-xtensa.md): the Finished Xtensa product milestone.
- [`project/roadmap/workstreams.md`](project/roadmap/workstreams.md): SCRIPT, POSIX, DOC-IN-DEPTH, Phases 25.9 and 25.10.
- [`project/roadmap/board-runs-pending.md`](project/roadmap/board-runs-pending.md): every open check; [`board-runs-passed.md`](project/roadmap/board-runs-passed.md): the rows that passed.
- [`project/legacy-audit.md`](project/legacy-audit.md): the 2026-09 audit and its open rows; [`project/roadmap-archive.md`](project/roadmap-archive.md): moved detail.

Process rule: at each merge the orchestrator updates Now, Next and Waiting on the owner in the same PR or the merge commit: tick or remove the delivered line, move the next item up, record the board-run outcome. No test enforces it.
