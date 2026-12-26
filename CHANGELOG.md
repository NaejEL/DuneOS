# Changelog

All notable changes to DuneOS are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/). The minor number of a
version equals `DUNEOS_ABI_VERSION`; the patch number counts releases with no ABI
change ([release process](docs/dev/release.md)).

## [Unreleased]

### Added

- A second RP2350 board, the Waveshare RP2350-LCD-1.47-A (`waveshare-rp2350-lcd-147`): the same bare images run on both boards, take their pins from the board (the pins no image may drive are listed in each board's `gpio_policy.h`), and show running, passed and failed on its RGB light or, on the 2.8 inch board, the backlight. `dbt flash kernel --ram --conformance=bringup|contract|clauses` builds the test images of a board session.
- DuneOS's own scheduler core (`lib/sched`, ADR 086), run on the PC only: no image links it and `DUNEOS_ABI_VERSION` is unchanged. Its tests include an explorer of interleavings (`make -C tests/host sched-explore`), a page-protection build that reports an access without the scheduler lock (`sched-guard`), 20 recorded mutations that each must be caught (`sched-mutants`), and the measured sizes and locked-section costs in `project/sched-figures.md` (`sched-figures`). The explorer found one real race in the first version of the core (a task suspended between interrupt-off and the lock reached the block call), fixed before delivery.

### Changed

- OSAL-MUTEX-01, ABI unchanged: on a two-core chip, a task that waits for a mutex now lets a lower-priority holder run to its unlock even when the holder is on the other core. ESP-IDF's FreeRTOS donates the waiter's priority to the holder (`xTaskPriorityInherit`) without asking the holder's core to switch, so a holder kept off its core by a task of intermediate priority stayed there until that task blocked, and the waiter waited that long (the clause C10 test `a_waiter_boosts_a_holder_starved_on_the_holders_core` timed out after 4 s on two emulated cores; the other 60 clauses held on the CardPuter and in QEMU). `osal_freertos_esp.c` wraps that call at link time (`-Wl,--wrap=xTaskPriorityInherit`, two-core targets only) and asks each other core that could run the holder to choose again: nothing is added when the mutex is free, a contended wait costs a few reads and at most one inter-core interrupt, and every mutex benefits, recursive or timed, DuneOS's and ESP-IDF's own (lwIP, WiFi, SD host, libc locks). One-core targets and the host backends are unchanged. The conformance kernel (`dbt flash kernel --conformance`, `dbt qemu --conformance`) now also runs the clause once with the request switched off and prints `OSAL-CONFORMANCE-FAULT no_boost_yield CAUGHT`; the clause covers `osal_rmutex` as well. `osal_task_delete` of a task another core is running now stops that task first (as `osal_task_suspend` does), so it no longer returns while the victim still executes a few instructions; self-deletes and one-core backends are unchanged. Reference: [ADR 050](docs/adr/050-osal-boundary.md) addendum, [defect description](project/espressif-freertos-priority-inherit-no-yield.md).
- `gpio` is `gpioinfo`, `gpioget` and `gpioset` (libgpiod v2 syntax), `i2c read` and `i2c write` are `i2cget`, `i2cset` and `i2ctransfer` (i2c-tools syntax and statuses), `i2c watch` is `i2c_watch`, and `battery` is gone (`cat /sys/class/power_supply/battery/capacity`); the old names answer `not found`. `exit` with no number ends with the status of the last command, except in a shell started by `init.yaml`. Every image carries `/etc/os-release`. The companion tool keeps its pending marker in `/data/companion/pending`. The names that stay have their reason in ADR 083.
  Sizes (bytes of the built file, Xtensa, the CardPuter build): `gpioinfo` 6180, `gpioget` 6460, `gpioset` 6548, `i2cget` 6468, `i2cset` 6200, `i2ctransfer` 7044, `i2c_watch` 6924: two flash blocks each, against `gpio` 7100 (2 blocks), `i2c` 8336 (3) and `battery` 4784 (2). On the RISC-V Guition the same commands are 9284 to 16848 bytes (relocation tables), 26 blocks in all against 6 for `gpio` and `i2c`, and its image goes from 395 to 417 of 768 blocks (351 free before, 329 after, margin 77). The sysbin blocks used, before and after, are: `cardputer-default` 187 to 192, `cardputer-full` 232 to 230, `cardputer-net` 203 to 208, `cardputer-recovery` 66 to 64, `cardputer-release` 229 to 226, `t-embed-default` 173 to 180, `t-embed-full` 276 to 283, `t-embed-gfx` 274 to 281, `t-embed-recovery` 75 to 75, `t-embed-release` 244 to 243, `m5stack-core-default` 300 to 309, `m5stack-core-led` 337 to 346, `m5stack-core-netram` 307 to 316.
  `exit` with no number ends with the last command's status; the resident shells carry 17 to 20 bytes more code for it (`usb_shell` and `telnetd` 20 bytes), so the CardPuter's S2a (launcher and iconcache) is short by 6912 bytes instead of 6892, and S3q of `cardputer-net` by 648 instead of 608. The M5 Core's S3q is 44 bytes less short (354 instead of 398) because the shell's help text is shorter.
- The backlight's PWM (`hal_pwm.c`) is written on ESP-IDF's LEDC register layer (`hal/ledc_ll.h`) instead of the LEDC driver, through one thin layer, `arch/xtensa_esp32s3/hal/ll_idf.h`, that refuses any ESP-IDF version but 6.1.1 and takes the clock-gate lock, the clock tree and the pad from ESP-IDF's own owners. `esp_driver_ledc` leaves the kernel's requirements, so no board image carries the LEDC driver. The CardPuter gets 640 B of heap and 5.6 KB of flash back, the Guition 736 B and 8.3 KB, and both stop allocating the driver's 196 B context; the images of the T-Embed and the M5Stack Core, whose backlights use no PWM, do not change. `dbt deps report` lists the `esp_driver_*`, `esp_hal_*` and `esp_adc` archives and the `hal_*.c` objects with their flash, DRAM and IRAM bytes. Behaviour, frequency range and errno values are unchanged; a configure-time environment variable (`DUNEOS_HAL_PWM_BACKEND=idf`, `DUNEOS_HAL_PWM_PROBE=1`) builds the comparison images, never a shipped one. ABI unchanged ([ADR 085](docs/adr/085-hardware-layer-on-ll-headers.md)).

### Fixed

- A write the SD card refused is no longer reported as done: ESP-IDF 6.1.1 returned success for a failed multi-block write when the follow-up status command answered, so FatFS and `cp` believed it. The kernel now answers that follow-up with the original error. ABI unchanged.

### Added

- MEASURE-01: a measurement kernel (`dbt flash kernel --measure`, own build directory, never part of a profile or release) that reports the longest interrupt-off section per core with its address, timer and GPIO interrupt to top-task latency, idle and usable CPU, flash write and erase stops, and a census of tasks and interrupts; a 240 MHz variant (`--cpu-trial 240|240dfs`); load scripts `tests/board/measure-*.yaml`; `tools/measure-report.py` and `project/latency-ledger.md`. Docs: the cycles-per-pixel figures of `sdk/led/README.md` were derived at 240 MHz while every board runs 160 MHz; corrected.

### Changed

- OSAL-MUTEX-01, ABI unchanged: on a two-core chip, a task that waits for a mutex now lets a lower-priority holder run to its unlock even when the holder is on the other core. ESP-IDF's FreeRTOS donates the waiter's priority to the holder (`xTaskPriorityInherit`) without asking the holder's core to switch, so a holder kept off its core by a task of intermediate priority stayed there until that task blocked, and the waiter waited that long (the clause C10 test `a_waiter_boosts_a_holder_starved_on_the_holders_core` timed out after 4 s on two emulated cores; the other 60 clauses held on the CardPuter and in QEMU). `osal_freertos_esp.c` wraps that call at link time (`-Wl,--wrap=xTaskPriorityInherit`, two-core targets only) and asks each other core that could run the holder to choose again: nothing is added when the mutex is free, a contended wait costs a few reads and at most one inter-core interrupt, and every mutex benefits, recursive or timed, DuneOS's and ESP-IDF's own (lwIP, WiFi, SD host, libc locks). One-core targets and the host backends are unchanged. The conformance kernel (`dbt flash kernel --conformance`, `dbt qemu --conformance`) now also runs the clause once with the request switched off and prints `OSAL-CONFORMANCE-FAULT no_boost_yield CAUGHT`; the clause covers `osal_rmutex` as well. `osal_task_delete` of a task another core is running now stops that task first (as `osal_task_suspend` does), so it no longer returns while the victim still executes a few instructions; self-deletes and one-core backends are unchanged. Reference: [ADR 050](docs/adr/050-osal-boundary.md) addendum, [defect description](project/espressif-freertos-priority-inherit-no-yield.md).
- `gpio` is `gpioinfo`, `gpioget` and `gpioset` (libgpiod v2 syntax), `i2c read` and `i2c write` are `i2cget`, `i2cset` and `i2ctransfer` (i2c-tools syntax and statuses), `i2c watch` is `i2c_watch`, and `battery` is gone (`cat /sys/class/power_supply/battery/capacity`); the old names answer `not found`. `exit` with no number ends with the status of the last command, except in a shell started by `init.yaml`. Every image carries `/etc/os-release`. The companion tool keeps its pending marker in `/data/companion/pending`. The names that stay have their reason in ADR 083.
  Sizes (bytes of the built file, Xtensa, the CardPuter build): `gpioinfo` 6180, `gpioget` 6460, `gpioset` 6548, `i2cget` 6468, `i2cset` 6200, `i2ctransfer` 7044, `i2c_watch` 6924: two flash blocks each, against `gpio` 7100 (2 blocks), `i2c` 8336 (3) and `battery` 4784 (2). On the RISC-V Guition the same commands are 9284 to 16848 bytes (relocation tables), 26 blocks in all against 6 for `gpio` and `i2c`, and its image goes from 395 to 417 of 768 blocks (351 free before, 329 after, margin 77). The sysbin blocks used, before and after, are: `cardputer-default` 187 to 192, `cardputer-full` 232 to 230, `cardputer-net` 203 to 208, `cardputer-recovery` 66 to 64, `cardputer-release` 229 to 226, `t-embed-default` 173 to 180, `t-embed-full` 276 to 283, `t-embed-gfx` 274 to 281, `t-embed-recovery` 75 to 75, `t-embed-release` 244 to 243, `m5stack-core-default` 300 to 309, `m5stack-core-led` 337 to 346, `m5stack-core-netram` 307 to 316.
  `exit` with no number ends with the last command's status; the resident shells carry 17 to 20 bytes more code for it (`usb_shell` and `telnetd` 20 bytes), so the CardPuter's S2a (launcher and iconcache) is short by 6912 bytes instead of 6892, and S3q of `cardputer-net` by 648 instead of 608. The M5 Core's S3q is 44 bytes less short (354 instead of 398) because the shell's help text is shorter.
- The I2C master (`hal_i2c.c`) is written on ESP-IDF's I2C register layer (`hal/i2c_ll.h`) instead of the I2C driver, with one transfer engine (`ll_i2c_xfer.h`) tested on the host against a fake of the block. `esp_driver_i2c` leaves the kernel's requirements. The M5Stack Core gets about 10 KB of flash back and, computed, 1412 B of heap at idle. A line held low now reports `ETIMEDOUT` instead of `EIO` (invisible above the bus layer), the 17th distinct address no longer fails with `ENOMEM`, and a NACK no longer resets the controller.
- The GPIO HAL (`hal_gpio.c`) is written on ESP-IDF's GPIO and RTC-pad register layers (`hal/gpio_ll.h`, `hal/rtc_io_ll.h`) instead of the GPIO driver, which takes FreeRTOS spinlocks. It calls the same register functions in the same order as the driver, so the T-Embed's board-power pad and the M5Stack Core's speaker pad keep their boot behaviour. DuneOS is now the only owner of the GPIO interrupt (its own handler table and one interrupt allocation); the three entry points of ESP-IDF's GPIO interrupt service (`gpio_install_isr_service`, `gpio_isr_handler_add`, `gpio_isr_handler_remove`) are linked to that table, so ESP-IDF code still in the image (SDSPI, the Guition's esp_hosted) cannot take the line. No DuneOS file includes `driver/gpio.h` any more. Static RAM is 16 B lower on the two S3 boards and equal elsewhere, the run-time heap does not change, and flash grows by 0.6 to 2.3 KB; the board runs are pending (T-Embed last). `hal_gpio.h`, its errno values and the interrupt modes are unchanged; `get_level` of an out-of-range pad now answers -1/EINVAL as its header says.
- The UART HAL (`hal_uart.c`) is written on ESP-IDF's UART register layer (`hal/uart_ll.h`) instead of the UART driver, and the console UART of a UART-console board (the M5Stack Core, the KinCony A16, the QEMU bench) leaves the driver too: the kernel log goes through the HAL's own writer, so a log line and a shell write never cut each other. ABI unchanged; `hal_uart.h` gains `duneos_hal_uart_console_write`. The receive interrupt threshold is 64 bytes (120 before), a read split between two tasks no longer fails with `-1`, and ESP-IDF's console file, when the HAL owns the port, is read, selected and written through the HAL's ring and writer lock. Kernel image, bytes: M5Stack Core -18784, CardPuter -19648, T-Embed -19600, KinCony A16 -18688, Guition -18384; static RAM equal or lower (CardPuter -336, T-Embed -320, Guition -600); about 1116 B more heap at idle on the Core (computed, board run open).
- The backlight's PWM (`hal_pwm.c`) is written on ESP-IDF's LEDC register layer (`hal/ledc_ll.h`) instead of the LEDC driver, through one thin layer, `arch/xtensa_esp32s3/hal/ll_idf.h`, that refuses any ESP-IDF version but 6.1.1 and takes the clock-gate lock, the clock tree and the pad from ESP-IDF's own owners. `esp_driver_ledc` leaves the kernel's requirements, so no board image carries the LEDC driver. The CardPuter gets 640 B of heap and 5.6 KB of flash back, the Guition 736 B and 8.3 KB, and both stop allocating the driver's 196 B context; the images of the T-Embed and the M5Stack Core, whose backlights use no PWM, do not change. `dbt deps report` lists the `esp_driver_*`, `esp_hal_*` and `esp_adc` archives and the `hal_*.c` objects with their flash, DRAM and IRAM bytes. Behaviour, frequency range and errno values are unchanged; a configure-time environment variable (`DUNEOS_HAL_PWM_BACKEND=idf`, `DUNEOS_HAL_PWM_PROBE=1`) builds the comparison images, never a shipped one. ABI unchanged ([ADR 085](docs/adr/085-hardware-layer-on-ll-headers.md)).
- The repository root keeps one Kconfig file, `sdkconfig.defaults`. The opt-in overlays moved to `kconfig/` under the same names (`sdkconfig.audio-hold-off`, `sdkconfig.no-psram-exec`, `sdkconfig.net-ram-probe`, `sdkconfig.usb-fallback`); the `dbt flash kernel` options and the environment variables that select them are unchanged, and the shipped images are byte-for-byte the same in their loadable sections. The Bluetooth heap-cost measurement build of December 2026 is removed (`sdkconfig.ble-probe`, the probe sources, `CONFIG_DUNEOS_DIAG_BLE_PROBE`, `DUNEOS_BLE_PROBE`); its figures stay in `docs/audit-ble-cost-2026-12.md` and ADR 048, and commit `61dfe079fbd4e4171ee22272d5febe2632c7ad6b` is the last one that holds the build. ABI unchanged.
- **Change of behaviour**, TELNET-LOGIN-01: `telnetd` asks for a login before any shell, and ends at once with one information line (status 0) until a password is set; `cardputer-net` starts it with `restart: on-failure`. ABI unchanged. A board that starts `telnetd` from its `init.yaml` stops offering telnet after this update until you run `passwd` on a local shell (USB or serial) and then `start-stop-daemon -S -b -x /bin/telnetd` or reboot (`start` only relaunches what `stop` stopped, so it cannot start a `telnetd` that ended by itself); there is no default password. New commands `login` (run by `telnetd` on each connection; BusyBox's `telnetd -l /bin/login`) and `passwd` (root's password, asked twice with no echo, written atomically; from a telnet session it asks the current one first; `passwd -d` is refused). The password is a sha512crypt `$6$` hash (5000 rounds) in `/data/etc/shadow`, in the Linux file format and kept across image updates; `/etc/shadow` is read when no `/data` file exists; `rounds=` must be 1000 to 20000 (about 3 s at the top) or the hash is not usable. `login` must be in flash with `telnetd` (fixed path `/bin/login`), so the `-full` profiles' SD copy does not serve it. `telnetd` gains `-b ADDR` and refuses `-l /bin/sh`. Three tries per connection, a delay that grows across connections (2 s from the third wrong password, doubling to 60 s), a 60 s login timeout so a silent client frees the single slot, and nothing typed is echoed or logged. **Telnet still sends the password in clear: use it on a trusted network only.** The `cardputer-net` profile ships `login` and `passwd` with `telnetd`; the shells lend their terminal to `passwd` through `/tmp/.tty.<pid>`.
  Resident cost in the exec pool, measured by `dbt system size` on the CardPuter before and after (bytes): `telnetd` 24380 became 26204 (+1824: the login spawn and wait, the gate, the password check and `-b`; the hash, the file writer and the line reader are linked only into `login` and `passwd`); each serial shell grew 252 (`usb_shell` 23628 became 23880, the terminal it lends to `passwd`); `login` and `passwd` take pool space only while they run (code 6145 and 8208, stack 6384 and 6512). The `cardputer-net` sysbin went from 203 to 213 of 256 blocks (margin 26 kept). The WiFi-up scenario `S3q` of `cardputer-net` was already short of the exec pool by 608 B and is now short by 2684 B; FIT-01's overflow of the S3 scenario closes it once both are merged.
- SD-WAKE-01, ABI unchanged: an SD card on an SPI board that a reset left in the middle of a data block (a card that then answered nothing through any number of warm reboots, `SD mount failed: ESP_ERR_TIMEOUT`) is brought back by the kernel. Before the first command of every mount, and once more after a failed bring-up, the kernel runs a bounded wake sequence at 400 kHz: 80 clocks and CMD0 twice on a healthy card (under 80 bytes); otherwise a drain, CMD12, the stop token and CMD0 again (a cut write block is completed with filler that the card's CRC rejects, so the old sector stays). No CMD0 is sent while the card signals busy (at most 1.02 s of waiting in all, 1.2 s hard bound; a card still busy after that is not mounted (`SD mount skipped: the card stays busy, no command sent`; `mount /sd` says the card did not answer in time), except at power-on, where a line that only reads 0x00 is an undriven line and the mount goes on). The wake turns on the pull-up of the card's data-out line first, so an empty slot costs about 34 ms and a card that does not drive the line before its first CMD0 is not taken for a busy one. A restart through `reboot`, the supervisor, the USB mode switches and the download reset waits up to 300 ms for the SD command in flight and keeps the SD lock; a test fails any new direct reset without it. The Guition (SDMMC) needs neither. Reference: [ADR 055](docs/adr/055-sd-card-administration.md) addendum.
- FIT-01, ABI unchanged: the images of the second train shrink so the CardPuter and the M5Stack Core fit again. `dbt build` drops, from a Xtensa image, the `R_XTENSA_SLOT0_OP` relocation entries whose target is in the section they patch and whose bytes the loader's own arithmetic would write back unchanged (proved per entry at two load addresses; any other entry stays; the loader is untouched and older `.dap` files still load). Xtensa apps and libdune also compile with `-fno-cse-follow-jumps -fno-move-loop-invariants -fno-tree-tail-merge -fno-tree-dominator-opts -fno-tree-loop-im`. A resident shell takes its Tab-completion names only while a Tab is handled, takes its 2.5 KB variable table at the first assignment and gives it back when the last variable is unset (out of memory: `shell: out of memory`, `$?` is 1), and reads the `help` text from `/share/<shell>/help.txt` on demand (without the file, `help` lists the built-in names). `iconcache`'s SVG reader and the shell's `read_line` stay out of line. `wpa_supplicant` builds its reply on the heap for one request (wiped and freed; with no memory the client gets `FAIL`), refuses `-B` by name (`wpa_supplicant: -B is not supported, use 'wpa_supplicant &'`, status 1; DuneOS has no `fork`, see ADR 083) and refuses to start when another `wpa_supplicant` is running or when it cannot tell (`wpa_supplicant: already running`, `out of memory`; status 1). Figures: [ADR 022](docs/adr/022-app-elf-section-optimization.md) addendum.
- The shell command `run` is removed: an app starts by its name (`NAME`, found on `$PATH`, default `/bin:/sd/bin:/sd/apps`, or given as a path) and `NAME &` is a job of the shell that read the line, with the built-ins `jobs` and `wait [%N|PID]`, `$!`, and at most 3 jobs. `start-stop-daemon -S -b -x PATH [-- ARGS...]` is the detached launch. `dbt screenshot --app` starts the app as a job, `dbt shell` tolerates job text beside its end mark, the board scripts and profiles use the new forms, and guards fail a tree that carries `run` again or a search order that disagrees with `/bin:/sd/bin:/sd/apps`.
- **Breaking**, LINUX-03: the daemons take the name, flags and configuration format of the Linux daemon, and `/tmp/state` becomes `/run`. ABI unchanged. `logd` is `syslogd` (`-O`, `-s`, `-b`, `-n`; `/etc/syslog.conf` subset, override `/data/syslogd/syslog.conf`; the YAML keys are refused), `telnet_shell` is `telnetd` (`-p PORT`, `-l /bin/sh`, `-F`), `wifi_daemon` is `wpa_supplicant` (`-B -i -c`; `wpa_supplicant.conf` subset in `/data/wpa_supplicant/`, seeded from `/etc/wpa_supplicant/`; control verbs `PING` to `RECONNECT` through the mailbox, `/run/wpa_req` and `/run/wpa_reply`, plus the extension `DUNEOS_SURVEY_PASSIVE`; `wpa_cli`, `iw`, Settings and the WiFi app use them), and SNTP left it for the separate `ntpd` (`-n -q -p`; `/etc/ntp.conf` `server HOST [iburst]`, override `/data/ntpd/ntp.conf`), which syncs on any link: a profile on an Ethernet board starts it resident (Kincony A16; host-tested only, no bench board has Ethernet), and so does the Guition. Where no profile starts it (the CardPuter, the T-Embed, the M5Stack Core), `wpa_supplicant` runs `ntpd -q` after each link-up and hourly while the station is associated; `dbt system size` reports whether that run fits beside the WiFi stack. `kb_iomatrix` reads `/etc/kb_iomatrix/config.yaml` and merges `/data/kb_iomatrix/config.yaml` over it (an unknown `mode` is refused by name), so a person edits it on the device (`restart kb_iomatrix`). libdune gains `duneos_conf_find()`, and `duneos_app_slot()`/`duneos_app_running()` find a daemon whatever the number of running apps. The ambient and service state files moved from `/tmp/state/*`, `/tmp/net_status` and `/tmp/companions` to `/run/*`, a second mount of the same RAM store (no extra RAM). Reference pages: [wpa_supplicant](apps/system/wpa_supplicant/README.md), [ntpd](apps/system/ntpd/README.md), [syslogd](apps/system/syslogd/README.md), [telnetd](apps/system/telnetd/README.md), [kb_iomatrix](apps/system/kb_iomatrix/README.md).
  Sizes of the renamed daemons (bytes, code, built for the CardPuter, final build): `logd` 1368 became `syslogd` 2524; `wifi_daemon` 6008 became `wpa_supplicant` 7888 (plus `ntpd` 3628 and the one-shot `wpa_migrate`); `telnet_shell` 24144 became `telnetd` 24380 and `usb_shell` 23344 became 23608 (`&` jobs included; the shell's builtin dispatch, help text, redraw and error messages were folded to pay for the new apps); `kb_iomatrix` 2804 became 2652; `iconcache` 18808; `launcher` 20752. Six daemons link `dlog_ring.c`: `wpa_supplicant`, `ntpd`, `kb_iomatrix`, `hostapd`, `battery_daemon` and `iconcache` send warnings and errors to the kernel ring under their name and nothing else (no file of their own, no info line, no `dlog_open()`); `syslogd` copies the ring to the card. `hostapd` no longer logs its "AP up" line (its state is `/run/hostapd`), and a start that keeps failing logs "the AP did not start" three times until the next start that works. No profile drops a boot service or a command to pay for the growth. Merged with BENCH-FIX-01, `cardputer-full` has 37 free sysbin blocks and `cardputer-release` 25 (margin 26), and both exit 1 in `dbt system size` on the daemon stages: Settings (29300 B) beside `wpa_supplicant` (7888 B) is short by 4520 B of exec with the margin and finds no whole extent by 424 B when it is asked back, and beside `hostapd` it is short by 2284 B of margin; FIT-01 is to win them back. Estimates, not builds (`dbt system use` was not run for them): the T-Embed's `wpa_supplicant` is the same Xtensa code, about 8 KB, and the M5 Core's is about 8 KB too, both under the 12288 B overflow bound of the M5 Core. `dbt system size`, with the `&` jobs of the shells included: S2a (launcher + iconcache) is short by 6892 B on `cardputer-full` and `cardputer-release` (the launcher hands off, as before), S3 and S3q fit there; on `cardputer-net` S3q (`ntpd -q` beside the WiFi stack) is short by 608 B and by 398 B of internal RAM on the M5 Core profiles, where the clock stays unset. The T-Embed runs `ntpd -q` from `wpa_supplicant` and not a resident `ntpd`: the estimate leaves too little internal RAM beside the station for a resident daemon.
  - **Migration.** The one-shot `wpa_migrate` (started before `wpa_supplicant`, or by it where no profile orders it) with no `/data/wpa_supplicant/wpa_supplicant.conf` writes it from `/data/wifi/known.yaml`, the board's `/etc/wifi/known.yaml` seed and the legacy `/etc/wifi_daemon/config.yaml`, and logs `migrated N networks from known.yaml`. The old files are never deleted and never read again; a failed write leaves WiFi working from memory. A `/data/wpa_supplicant` or board seed you write yourself must use `wpa_supplicant.conf` syntax; any key outside the subset is refused by name.
  - **No alias.** An `init.yaml` entry that names `wifi_daemon`, `logd` or `telnet_shell` fails like any unknown app, and `dbt system check` refuses a profile that names one. Commands keep no alias either. The `known.yaml` import is removed one release after this change.
  - **Logs.** No log is written to the internal flash any more. `syslogd` and a screen app's `dlog` write `/sd/var/log/<name>` in the BSD syslog line (`Jan  1 00:00:00 duneos wifi[7]: msg`) when a card is mounted; without one, warnings and errors go to the kernel ring (`klog`) and info lines are dropped. `logread` reads `/sd/var/log`. A repeated fault is logged three times until the next success. There is no `/dev/log` (no `AF_UNIX` socket).
- Removed `apps/system/btn_gpio`, a stub no profile started.
- OSAL-05B (ABI unchanged; on a target the only behavioural change is that `osal_mutex_unlock` reads the mutex holder on every unlock, with a few bytes of flash for it; the stack-overflow path gains no frame, and `osal_timer_create` and the self-allocating branch of `osal_task_create_static` now call the out-of-line `osal_mem_alloc` / `osal_mem_aligned_alloc` instead of `heap_caps_*`, one small extra frame; `osal_evgrp_set_from_isr` called from a task now sets the bits at once with `xEventGroupSetBits` on a target, no caller does today): `duneos/osal.h` includes no RTOS or SDK header and tests no platform macro; the critical-section type, the static TCB, the core count and the inline hot-path wrappers come from a backend header the build resolves (`include/duneos/backend/esp_idf/` ahead of `include/` on the ESP-IDF kernel component). `osal_freertos.c` splits into the standard FreeRTOS-API part and `osal_freertos_esp.c`, and a core number the target lacks now falls back to "any core" instead of reaching `xTaskCreatePinnedToCore`. `osal_mutex_unlock` by a task that does not hold the mutex returns `-EPERM` instead of tripping the RTOS's assert. The conformance suite also runs, scheduler tests included, on upstream FreeRTOS-Kernel's GCC/Posix port (`third_party/freertos-kernel`, V11.3.3, MIT, host only): `make -C tests/host test` builds it and fails naming the submodule when it is not checked out.
- DuneOS builds with ESP-IDF v6.1.1 (6.0.1 before). `dbt` accepts only a 6.1.x tree and finds it without `export.sh` (a git clone with its tools directory, or the installer layout with its own activation script); a `build-<board>/` directory configured by another version stops the build with the directory to remove; a kernel flash always writes every region. The ESP-IDF log no longer goes through stdout, which 6.1 puts on fd 1 where a command's output is bound, so a kernel error stays on the console. The Guition's display flip waits on the VSYNC callback, the SD card and the companion share the SDMMC controller without a wrapper, the FatFs buffers stay in PSRAM on a board that has it (`FATFS_ALLOC_PREFER_ALIGNED_WORK_BUFFERS` on there, off elsewhere), and the OWE soft AP is off. The ESP32-C6 companion image is still built with 6.0.1.
- New `board.yaml` key `flash_mode: quad | octal` (ESP32-S3 only). `quad` leaves ESP-IDF's octal flash driver out of the kernel; the CardPuter and the T-Embed declare it and get 2864 B and 2880 B of internal RAM back, which leaves 176 B and 416 B of the RAM the move to 6.1.1 cost them. The M5Stack Core has 2576 B less heap at boot and 1360 B less room for app code than with 6.0.1. A board with no `flash_mode` keeps the driver. ABI unchanged.
- ABI unchanged. Stopping an app never deletes it inside a kernel call that owns a lock, a socket, a file system or the radio: it leaves at the next safe point, and a call with no progress for 15 s reboots the board naming the app. An idle daemon in `duneos_recv` is woken by a stop, `getaddrinfo` and the WiFi association waits end at a stop, and a kernel abort leaves its text, task and backtrace in the log before the reset. A wait inside a kernel call also ends once the grace period of a stop the app handled or ignored is over, so the app is deleted outside the call. A serial write goes out in pieces of 256 bytes, and an infrared or sub-GHz frame is sent whole and waited for in slices, each one reported as progress: a stop cancels the frame cleanly and the next one goes out. `getaddrinfo` takes names up to 255 characters, as before.
- The ESP32-S3 uses RAM ESP-IDF left idle: with a 16 or 32 KB data cache, the 32 KB bank at `0x3FCF0000` goes back to the allocator and serves requests first, so WiFi leaves the main heap's largest free block larger; with a 16 KB data cache (the CardPuter), the 16 KB half of the cache is kept out of the allocator and `/tmp` takes its first chunks from it (8 chunks of 2 KiB, up to 16320 B more `/tmp` capacity). `free` on the CardPuter shows up to 16384 B less INTERNAL RAM, which was a last resort that could not hold a stack. Each boot logs `heap map: ...` or `heap map check failed: <reason>`, and the build stops on an ESP-IDF version other than 6.0.1 until the map is re-verified. ABI unchanged.
- ABI unchanged. A TCP socket is writable in `select()` and `poll()` as soon as one byte of its send buffer is free (lwIP's `TCP_SNDLOWAT` is 0, a compile definition on the lwIP component under `platform/esp_idf/`, recorded in ADR 013), so apps that send small blocks run at link speed instead of waiting for the peer's delayed ACK; a non-blocking `send()` may be short. `test_netmem source` takes a sender mode after the chunk: `fill` (default), `block` or `one`, and its stats line names it.
- Every app and command has its own page, written in a `README.md` beside its code, and the wiki builds the catalogue ("Apps and commands") from them; the SDK libraries' pages sit in `sdk/<area>/README.md` the same way. The first sentence of a page is its line in the catalogue. The command list and the pages of `i2c`, `gpio`, `edit`, Sub-GHz, NFC, infrared, LED strips and the M5Bala moved to their apps, and the reference pages of the network services and daemons to their programs; the shell and running-apps guides were corrected; the wiki menu has two levels, and pull requests now build the wiki (nothing changes on the device).

### Fixed

- Guition USB: the device enumerated on a warm reset and went deaf on a cold start. ESP-IDF's pin functions for the ESP32-P4 switch off the pad of the USB controller their pin number belongs to by default, and the UART1 pins (GPIO26/27) belong, by default, to the controller that now sits on the other PHY. While the PHYs are swapped the pad must never be off, not for a microsecond (the receiver reads it as a bus reset and the core drops its address), so no ESP-IDF pin function is called on GPIO24-27 any more: the kernel configures those pins itself with plain IO MUX and GPIO matrix writes (`duneos_hal_usb_pin_raw_*`), refuses GPIO24/25 (the live D- and D+) with `EBUSY`, and releases UART1 on close. The commissioning build's low-power watchdog fired at twice its time (the hardware multiplies stage 0 by the eFuse delay), it now gives the connector back at 90 s whatever the host did, and it prints the controller's registers in the next mode B boot. ABI unchanged.
- `wpa_cli select_network` (and the WiFi app's choice of another network) on a board that is already connected no longer answers `FAIL`: the late report of our own disconnect was taken for a refusal of the new attempt. `wpa_cli save_config` writes the file again: the writer read the list into a buffer the kernel refuses. `iw dev wlan0 connect NAME` on a board that is already connected joins it: the daemon forgot the temporary network it was about to join, and tried one with no name. A refused join says which step of the radio refused it. ABI unchanged.
- `dbt` never replaces a `.dbt-deploy.json` it could not read, on every SD target (a card reader, MTP and the serial cable): the deploy reports the manifest as failed and leaves the one on the card; a name in an old manifest that is empty, absolute or has `..` is dropped from the next manifest and reported once instead of failing every deploy. Over the serial cable the manifest is sent last and lists only files checked on the board, and a `<name>.part` is removed only when it is provably what the interrupted transfer left (same size and SHA-256 as the start of the file); any other is left and named.
- Owner bench session of 2026-12-23 (ABI unchanged): the Settings action menus (Network, SD card) repaint when the highlight moves; when a handoff cannot bring the app back (a child that fails to load, a parent that fails to return) the supervisor now brings the caller back, then the home app, then a text-only fallback screen (`recover`), and restarts the board after 10 s with no app, instead of leaving a dead screen; on a board without PSRAM Settings, the wifi app and wifiscan run one network daemon at a time (they say what stops, stop it, wait for it, then start the other) and `AP: turn off` stops `hostapd`; daemons and commands (apps of at most 10240 B of code) load at the high end of the exec pool so they stop splitting the room a foreground app leaves; `AP: turn on` with no saved name asks for the name and passphrase first and the panel shows hostapd's reason while the access point is not on. `dbt system size` gains a stage per network daemon with an exec placement row. The `cardputer-release` image no longer carries `evtest` (its sysbin block went to the `recover` fallback screen); it stays on the SD of `cardputer-full`.
- The first command after a boot is no longer refused when another task opens a file at the same moment (`ps: cannot start (Not supported)`, `stdout: expected fd 1, got 12`): the shell's stdout bind puts `/dev/shellpipe` on fd 1 with the fd table's atomic `dup2` instead of closing fd 1 and hoping the next `open()` lands there, and an app's `dup2` replaces its target the same way, so `dup2(fd, n)` returns `n` and `dup2(-1, n)` leaves `n` open. A command now needs one spare fd while the bind runs. ABI unchanged. Known and left: two shells running their very first command together can leave one unused `/dev/shellpipe` fd open until reboot.
- Finding a file in flash costs a fraction of the reads (ABI unchanged, nothing changes on flash): LittleFS reads in 512-byte units instead of 128, `stat` walks the path once instead of twice, and `ls`, `find`, `rm`, `cp`, the shell's Tab completion, `files` and `infrared` use the type `readdir` gives instead of calling `stat` on every entry. On the test image a plain `ls /bin` drops from about 3600 flash reads to about 400, and a worst-case `stat` from 105 to 40. Existing partitions mount and continue unchanged.
- An ordinary boot no longer writes `/board.info` to flash: the kernel reads the file and rewrites it only when it is missing or a fact other than `heap:` changed, or `heap:` moved by 4096 B or more (so `heap:` is accurate to 4 KiB). The rewrite cost 2 to 3 flash programs per boot, a root-log compaction every fifth or sixth boot, and made the time of `stat()` and `ls` vary from boot to boot. The same rule applies to `/sd/board.info` (ABI unchanged).
- An app that exits with a pthread still running now asks that thread to leave through its own exit path at its next safe point (50 ms grace, then the old forced stop), so ESP-IDF's pthread record is returned instead of lost (about 67 B per thread); `dbt shell script` gains `capture` on `run` and a `loss` step, which `posix-suite.yaml` uses for its 1 KiB bound; `system flash` refuses a stale `--port` before building (ABI unchanged).
- Main-branch board-run defects (ABI unchanged): an app stopped at a safe point has its open fds reclaimed with a debug line, not a `leaked` warning, which now means the app ended on its own or the stop was forced; `dbt` refuses an explicit `--port` that is no longer attached (a native-USB board takes a new tty name after a kernel flash) and lists the ports to use; mutexes, rwlocks and conds an app never destroys, and the join record of a thread stopped with its app, are released when the app exits.

### Added

- Files to the SD card over the serial shell, for a board with no USB file transfer (the M5Stack Core): the commands `rx` (XMODEM), `rb` (YMODEM batch), `stty` and `sha256sum`, a serial shell that reads for Ctrl-C only while `ISIG` is set, and a third `dbt` target (`--serial`, `--port`, `--baud`) chosen for such a board by itself: one `rb` session at 460800, every file checked by `sha256sum`, an interrupted deploy resumes. ABI unchanged.
- The Guition's USB connector (the one it is flashed through) now shows the SD card as "DuneOS Storage" over MTP and runs `usb_shell` with the `reboot` and `usbmode` commands, so one cable gives the shell, the files and flashing: `board.yaml` gains `usb.otg_port` (the full-speed port on PHY 0, which bspgen checks), TinyUSB takes PHY 0 from the chip's USB-Serial/JTAG unit and every restart the board asks for gives it back first. `reboot download` and `usbmode jtag` restart into USB-Serial/JTAG with a working `jtag_shell`; two boots in a row that restart within ten seconds of USB starting do the same for one boot (`klog` says why). `dbt reboot --download`, `flash kernel` and `system flash` accept the board's return as 303a:1001 on its own USB port. The Guition's profile starts `usb_shell` (`restart: always`) and keeps `jtag_shell` in flash; `usbmode` is back in its command set. The Guition kernel image grows by 57952 B, to 1062048 B. The CardPuter and T-Embed kernels are unchanged (every loadable section but the application descriptor has the same SHA-256), and so are their apps except `usb_shell` (68 B larger); ABI unchanged ([ADR 052](docs/adr/052-usb-file-transfer-is-mtp-not-msc.md), [ADR 072](docs/adr/072-riscv32-arch-layer.md)).
- `dbt system deploy` removes from the card the programs an earlier deploy recorded that the profile no longer ships, one line each, so a renamed command stops answering under its old name; a file the deploy manifest does not record is left alone.
- `head -N` and `tail -N` (digits only, first option) mean `-n N`, as on Linux: `klog | tail -5` (ABI unchanged).
- Every image profile that ships a shell takes its commands from the `cli-core` group (the `*-recovery` profiles stay minimal on purpose): `sh`, `edit`, `companion` and `usbmode` are members now, and each member declares what it needs (`psram`, `i2c`, `power_supply`, `input_events`, `screen`, `sd_card`, `wifi`, `net`, `usb_cdc`, `companion`), so a board that lacks it skips the member with one printed line. The Guition's shell now finds `sh`, `grep`, `sed`, `head`, `tail`, `find` and the rest; it loses `usbmode`, which answered "not supported on this board" there. `dbt system check` refuses a PSRAM-board profile that starts a shell without `sh`. The T-Embed's sysbin partition is 2 MiB.
- A profile can name a group of apps once: `{ group: cli-core, exclude: [shot] }` in `apps_flash` or `apps_sd` splices the members of `profiles/groups/cli-core.yaml` in place. Every `dbt system` verb, `dbt release`, the RAM budget, the CI matrix and the profile editor read the expanded lists; a group that does not fit is refused, never trimmed. The `cli-core` group holds the shell's command-line bins, and a test fails when a new bin is neither in it nor excluded with a reason. The M5Stack Core profiles now ship `cp`, `mkdir`, `wc`, `rm` and the other file tools (ABI unchanged).
- PWR-03: deep sleep and wake locks. `/dev/power` takes four ioctls (`<duneos/pm_ioctl.h>`: `PM_LOCK_ACQUIRE`, `PM_LOCK_RELEASE`, `PM_GET_STATUS`, `PM_SUSPEND`) behind a **new permission bit, `POWER` (bit 15, value 32768)**. A lock (`PM_LOCK_DISPLAY` holds the screen on, `PM_LOCK_CPU` refuses a sleep that is not forced) belongs to the file descriptor and goes with it. `power sleep [-f] [-t seconds]`, `power status` and `power hold cpu|display` are new commands, and Settings gains a Sleep panel. A board declares its wake button in `board.yaml` `power.wake_pin` (G0 on the CardPuter, the side key on the T-Embed); waking is a reboot that skips the recovery-pin check. No export is added; the new bit is **ABI 22**, additive (an app that declares v21 or lower still loads) ([ADR 067](docs/adr/067-wake-locks-and-deep-sleep.md)).
- NET-SVC-01 (**ABI 21**, additive): the access point, interface addressing and DHCP are Linux-named services over the netdev layer. `hostapd` runs `ap0` from `/etc/hostapd/hostapd.conf` (a documented subset: WPA, WPA2, mixed, WPA3-SAE and the transition mode, TKIP, CCMP, GCMP, GCMP-256, PMF; any other key is refused by name), `ifup`, `ifdown` and the `networking` service apply `/etc/network/interfaces` (static, DHCP, manual, `metric`, `gateway`), `dnsmasq` serves DHCP on an interface `ifup` addressed, `hostapd_cli` reads and drives hostapd, and `wget` fetches a page. A file in `/data/<name>/` overrides `/etc`; nothing starts an access point or a DHCP server at boot, and no image ships a configuration file. `duneos_wifi_ap_start()` takes the security request in three bit fields of `flags` (`duneos_wifi_ap_status_t` reports them in former reserved bytes, size unchanged, flags of 0 behave as before). The SDK gains `httpd_listen_on()` (any address, one address or an interface name, `-EADDRINUSE`), `httpd_parse_port_arg()` and the `web_hello` example app, which serves on whichever link carries the request. Settings' Network panel gains an access-point row with SSID, passphrase and on/off actions.

- The CardPuter's Grove port is `/dev/uart1` or `/dev/i2c-0`, one at a time, with no reflash: a `pin_groups:` entry in `board.yaml` makes each function take the pins when an app opens it and give them back at the last close, the other function answers `EBUSY` with one log line, `/dev/logic0` may observe beside I2C, and radar shows "busy" and retries instead of falling into demo mode.

### Fixed

- ABI unchanged. A connect answered by a reset now fails with `ECONNREFUSED`, blocking or non-blocking (`SO_ERROR`), as on Linux; a reset of an established connection stays `ECONNRESET`. `wget` prints `wget: can't connect to remote host (<host>): Connection refused` and the libc text of other failures, and `ifup`, `ifdown` and `networking` name an errno with its sentence (`set address failed: Operation not permitted`) instead of its symbol. `web_hello` reports a listen failure as `web_hello: bind: Address already in use`; the stack floors of `hostapd`, `web_hello` and `wget` give way to dbt's computed sizes.
- ABI unchanged. `dbt system flash` on a ROM download port makes one esptool session, the write (the kernel staleness read is skipped there), and a failed write gets one read-only recovery attempt and a message that names the port; a `kill` of an app blocked in `poll()` completes at a safe point instead of at the 1 s stop grace; the `ledring` board scripts forbid the verdict word `BAD`, not the `EBADF` of an expected line; `posix-suite.yaml` first checks every suite app is on the SD; run logs and two host test binaries are no longer tracked, and any new test binary is ignored.
- `wifi_daemon` no longer scans or reconnects while `wlan0` is down, `iw status` reads `down` at once after `ifconfig wlan0 down` (the interface flags carry a new `DUNEOS_IFF_ADMIN_DOWN` bit, so a radio the kernel released is not mistaken for a user's down), `ap_smoke` names each refusal with its own exit code, and a JTAG board is reset with `--after watchdog-reset` after a flash.

### Changed

- The LilyGO T-Embed CC1101 gives its system image 2 MiB instead of 1 (`sysbin_size_kb: 2048`). The partition table changes once: flash the kernel, then the system image. The user data partition moves and comes back empty, so copy `/data` to the SD card first (`cp -r /data /sd/data-backup`) and back afterwards.
- The ESP32-S3 boards (CardPuter, T-Embed) give back 6400 B (6.25 KiB) of heap each, measured on the kernel ELFs, and the M5Stack Core's `_iram_end` falls 5496 B, which grows its executable pool by 5488 B (68832 -> 74320 B on the board; capacity, not heap); the Guition and the QEMU images change too (not measured there). The ring buffer, I2C and GDMA interrupt-side code and the libc lock functions now run from flash (`sdkconfig.defaults`), and two typed `board.yaml` keys, `flash_driver: rom | idf` and `dcache_kb: 16 | 32 | 64`, let a board opt in. The CardPuter declares `dcache_kb: 16`, which gives back another 15924 B of heap (measured, 155104 B free at idle against 132800 B before RAM-04) at an unchanged app load time; no board declares `flash_driver: rom`, which made every app load about 60 % slower on the CardPuter. ABI unchanged.
- The M5Stack Core starts WiFi from 42496 B of free internal RAM (`wifi_min_free_internal`, its measured first bring-up plus 8 KiB) instead of the 56320 B default.
- The M5Stack Core's network memory ledger gains an itemised idle, the reclaim levers and a WiFi floor; the klog ring now lives in RTC SLOW memory on the plain ESP32 too, and a probe build can dump one klog line per heap region.
- The README lists every board that has a profile and marks the two the web flasher offers; the tagline now names ESP32-S3, ESP32 and ESP32-P4.

### Removed

- The retired radio apps `ir_read`, `ir_remote`, `nfc_read`, `subghz_replay` and `subghz_scan` are gone, with their profile lines and icon rows; `infrared`, `nfc` and `subghz` replace them.

### Changed

- APP-DATA-01: `data:` in `duneos.yaml` now installs an app's files under `share/<app>/`, in the sysbin for an app in `apps_flash` and on the SD for an app in `apps_sd`; the old `dst` forms (absolute, `sd/...`, the app's own name) are refused with a message naming the new meaning. `i2cscope`'s scenarios moved from `/sd/i2cscope/` to `/sd/share/i2cscope/` (a `.scn` of your own in the old folder is not read any more: move it by hand once).
- SD-FAST-01: every card read is one transaction shorter. ESP-IDF follows each read with a status command whose answer it uses only to explain a failed read; the kernel now answers it for the task that just read successfully, without sending it to the card (0.5 ms of about 2.5 ms per single-sector read). A CardPuter launcher move is 8-16 ms faster, and every app load, file read and icon open gains the same share. No ABI change.
- LAUNCHER-SPEED-01: a launcher move on the CardPuter is about 28 ms faster (apps screen 181 to 153 ms per move, steady state). `gfx_text` sends up to four glyphs of a row as one rectangle instead of one SPI transaction per glyph (every app that draws text), and the launcher rewrites only the "n/N" field of its bottom bar on a move instead of the whole bar. The icon opens (about 19 ms each, 7 single-sector card commands) are the remaining cost. Every app grows by about 170 B of code and `gfx_text` uses 0.5 KB more stack. No ABI change.

### Added

- LED-02: the M5Bala's two SK6812 bars show what the balancing robot is doing. `boards/m5stack-core` declares the strip (GPIO15, 10 pixels, GRB, 100 mA) with two `segments:` (a new optional `leds:` sub-key, emitted to apps only), and `bala` renders from the snapshot its screen already reads, in its main task at 25 fps and never from the control loop: red 2 Hz on a fault, amber on a fall, a tilt gauge green to red while balancing, per-wheel bars while driving, a low-battery marker. `bala_leds demo` and `bala_leds watch` (a separate test bin, so the robot's resident image stays small) check the lights without ever enabling the motors; `bala.conf` gains `leds` and `led_brightness`; `bala_safe` blanks the bars at boot; the `m5stack-core-led` profile adds `ledbench`, `leds` and `bala_leds`. No ABI change.
- NET-RAM-02: WiFi gives its memory back. The driver keeps a table of holders and, when the last one exits or an interface is taken down, cancels a connect in flight, stops and de-initialises the radio and detaches `wlan0`; the next call brings it back (a hosted radio stays up and says so once). `SIOCSIFFLAGS` now carries `IFF_UP` (`ifconfig <if> up|down`, `NET_ADMIN`; `lo` refuses with `EPERM`) and scan, survey, connect and AP start answer `ENETDOWN` while an interface is down. `iw join --temp <ssid>` joins an open network without saving it. The network ledger gains a permanent part (lwIP's TCP/IP thread, NVS and the event loop) and a returned-on-teardown column; the probe build publishes `/tmp/state/lwipstats`; `dbt` tooling for the stock ESP-IDF comparison lives in `tools/netref`. No ABI change.
- APP-DATA-01: one data directory per app. libdune's `duneos_share_path()` and `duneos_share_dir()` (and the `DUNEOS_SHARE_PATH`/`DUNEOS_SHARE_DIR` macros, which pass the app's own name) find a shipped file in `/sd/share/<app>/` first and `/share/<app>/` after, with no kernel export and no ABI change; `data:` accepts `$SDK/` and `$ROOT/` sources and sub-directories; a profile key `data_on_sd` sends a flash app's data to the card; `dbt system size` counts the data in the sysbin gate and prints each app's share; redeploying an app removes the data files it no longer ships; a test refuses assets compiled into an app; `test_share` is the board-run probe. [ADR 080](docs/adr/080-per-app-data-directories.md).
- OSAL-05A: the OSAL has a written backend contract. ADR 050 gains eighteen numbered clauses (task delete and reclaim, suspend, priorities, ISR-safe subset, timers, critical sections, stacks, time, task-local storage, core affinity, idle and tickless), `osal.h` cites them, and `tests/host/osal_conformance_suite.c` tests them against any backend; the host backend runs it (`test_osal_conformance`). The host backend now stops a deleted task blocked in an OSAL call and parks a suspended one, and its `osal_mutex` refuses an unlock by a non-holder, as FreeRTOS does. No target change, no ABI change.
- NET-RAM-01: a network RAM ledger. `ram_budget.yaml` gains a `network:` section (static cost from the linker map, cost per mode, per unit, floors; every figure carries its source and date) that replaces `wifi_stack`; `dbt system size` charges a profile for the modes it ships and refuses an unknown cost; `dbt ram-ledger static|table`; `free` prints a `--- network ---` table from `/tmp/state/netmem`; `dbt flash kernel --net-tune <variant>` builds sizing variants. See `docs/dev/network-memory.md`.
- `/dev/klog` accepts writes, with the semantics of Linux's `/dev/kmsg`: one `write()` is one record, a leading `<0>`..`<7>` sets the level (default info), the record carries the writing app's name, is cut at 160 characters and is limited to 20 records per second per task (the excess is counted and reported once). No export and no ABI change.
- BALA-01: a self-balancing app for the M5Stack Core on the M5Bala base. `bala` balances, drives forward and back, turns and does tricks (turn right or left 90 or 180 degrees, spin 360 degrees, step forward or back) with LQR gains derived from a documented model, a complementary-filter tilt estimator (the Kalman filter, compared in the closed-loop simulation, tracked the tilt less closely and is a configuration choice, not the default), a trimmable balance point, a fall cut-off, a runaway and a lifted-robot fault, and motors that only a person at the device enables (two screens, never remembered). `bala_safe` zeroes the base at every boot. New SDK pieces: `sdk/control` (`<duneos/control.h>`: low-pass, slew limiter, PID, complementary and Kalman filters, dead-zone compensation, state feedback, discrete LQR), `<duneos/imu.h>` with an MPU6050/6500/9250 backend and the `imu.axes` board key, `<duneos/m5bala.h>` for the base, and the `ui_value_row`, `ui_signed_bar` and `ui_tilt_indicator` widgets. No ABI change. Declared deviation from the spec's Q17 defaults: the dead-zone lift of the motor command runs through a 19.5 ms first-order lag (the balance command itself is unfiltered), because the unfiltered lift made the light, strong corners of the simulated plant chatter from one period to the next.
- LED-01: addressable LEDs and a colour-maths SDK. A board that lists a `ws2812` or `sk6812` entry in `leds:` (with `size`, `order`, `max_brightness`, `max_ma`) gets `/dev/ledstrip<N>`: `write()` takes linear R,G,B triplets, the RMT peripheral sends them, the kernel scales every frame to the board's brightness limit and current budget, one opener at a time and a black frame at `close()`. The CardPuter's one LED and the T-Embed's eight are the first strips; the T-Embed's budget is 200 mA. `sdk/led` is pure integer C: gradients in sRGB, linear, OKLab, OKLCh and HSV, nine palettes, blending and fades in linear light, noise, a dithering output stage, a 2-D mapping and seventeen effects. New apps `leds` (a demo) and `ledbench` (measurements), both in the `*-full` profiles of the two boards. Permission is the existing GPIO bit; no ABI change (ADR 077).
- LED-RING-01: the T-Embed's eight LEDs follow the encoder with no app running. A `ring: {around, offset, direction}` key on a `leds:` strip enables a kernel trigger fed by the input driver (five modes: comet, wheel, gauge, rainbow, ambient, and a press ripple), three ioctls on `/dev/ledstrip<N>` to set and read it, theme-derived palettes, a LED ring page in Settings and `led.ring*` preferences applied by the launcher at boot. A write open of the node preempts it; the board's brightness and current limits still apply. The colour engine moved to `lib/ledfx`. No ABI change (ADR 081).
- M5CORE-01: the M5Stack Core (plain ESP32, 16 MB flash, no PSRAM, 320x240 ILI9342C, buttons A/B/C, IP5306 battery, MPU9250) is a board (`boards/m5stack-core`, profile `m5stack-core-default`; shell on its CP2104 port). A and C move through a list, B opens, holding A or C goes back, holding B opens the menu. New board keys: `display.invert` (false sends INVOFF, for panels that show a negative with INVON), `hold_low_pins` (GPIOs driven low from early boot: the speaker amplifier input stays silent), `buttons[].pull_up` (false for input-only pads with an external pull-up) and `imu` (bus and address for SDK libraries, capability `imu`). The IP5306 battery backend reports the charge in quarters. No ABI bump.
- POSIX-07: a POSIX conformance suite that runs. `apps/user/posix_suite/` holds one app per area (threads, sync, time, fs, fdio, signals, spawn, sockets, libc and the math groups), each a table of cases that print `POSIXTS <app> <case> <result> <interfaces>`; the same sources build for the host as an oracle in `make -C tests/host test`, and `tests/board/posix-suite.yaml` runs them on a board through `dbt shell script`. `dbt posix --record <transcript> --board <board>` stores the run in `tools/dbt/posix_results.json`, and the conformance page shows each interface's outcome per board: a failing case turns `provided` into `partial`, a result never raises a status, a result for sources that changed since is stale. ABI unchanged. The board run found and this entry fixes: an app that ended with a thread still running left it executing the app's freed code and heap, which reset the board at a later launch (the supervisor now stops every thread of an exiting app before its memory is freed, `thread_reg.c`); `/dev/null` now reads end of file; `F_GETFD`/`F_SETFD`/`F_DUPFD_CLOEXEC` keep a per-fd close-on-exec flag, and `F_GETFL`/`F_SETFL` work on `/dev` and `/tmp` fds; `pthread_rwlock_init` accepts an initialised attribute object. `kill()` or the shell's Ctrl-C on a child whose task has not started yet is now accepted and ends the child at its first safe point instead of failing with `EAGAIN`; `rename()` onto an existing `/tmp` name replaces it instead of leaving two files of that name. `abort()` in a child is reported by `waitpid` as an exit with status 134, not as a signal, and says so in the inventory.
- IR-03 (slices 3 and 5): infrared on the CardPuter and the Universal Remotes. `/dev/lirc0` delivers a frame of up to 1024 runs (the driver wakes its reader mid-frame), and a mode2 space over 32 767 us is sent in full as idle instead of clamped. `ir:` accepts `tx_pin` alone: the CardPuter declares an emitter on GPIO44 (M5Stack's published pinout, to be confirmed on the board), reports `LIRC_CAN_SEND_PULSE` only and refuses a read-access open with `ENODEV`; a transmit-only build links no receive ring and the transmit path packs symbols from the interrupt, so the T-Embed kernel's static RAM drops by about 6 KiB. The capabilities `ir_rx` and `ir_tx` tell the two sides apart (`ir` is kept). `infrared` gains Universal Remotes (TV, AC, audio and projector sweeps with a k/N counter, back stops) and `run infrared send <file.ir> <button>` / `run infrared learn <seconds>`. `dbt ir library fetch` puts Flipper-IRDB (CC0, pinned commit, digest checked) on the SD card and, with `--with-flipper-universal`, Flipper's GPL-3.0 universal files; neither is ever part of a release image. No ABI change.
- IR-03: Flipper-level infrared. The decoders and encoders cover fourteen protocols (NEC, NECext, NEC42, NEC42ext, Samsung32, RC5, RC5X, RC6, SIRC 12/15/20, Kaseikyo, RCA, Pioneer); `ir_file.c` is a streaming reader (any line length, no allocation), an exact serializer and crash-safe edits of Flipper `.ir` files; the new `infrared` app learns remotes (decoded or raw), saves them under `/sd/infrared`, browses, sends and edits them, and supersedes `ir_read` and `ir_remote`, which stay in the tree until the owner removes them. `ir_frame_t` lost its `extended` field (NECext and SIRC20 now carry their full width in `address`/`command`); this is SDK source, not the kernel ABI, so no `DUNEOS_ABI_VERSION` change. The CardPuter is unchanged.
- SUBGHZ-04 (slices 3 and 4): one `subghz` app replaces `subghz_replay` and `subghz_scan` on the T-Embed CC1101, in the manner of Flipper's Sub-GHz app: Read (decodes Princeton, CAME, Nice FLO, Linear, GateTX and Holtek remotes, with optional frequency hopping, and labels a KeeLoq rolling code without ever sending or showing a key), Read RAW (named saves, up to 16384 samples), Saved (sorted, with Send, Info, Rename and Delete after a confirmation), Frequency Analyzer (hands the strongest frequency to Read or Read RAW), Spectrum over a selectable span, Add Manually (a Key file from a protocol, frequency and hex key) and Settings (transmit power, default preset). A Key file is sent five times over. No region setting and no kernel change; the old apps are removed with `git rm` as an owner step. No ABI change.
- NFC-02: the `nfc` app (T-Embed, side-loaded) clones a saved MIFARE Classic dump onto a magic Gen1a or Gen2 card behind a confirmation screen and block 0 and access-bit checks, and plays a saved NDEF message as a Type 4 tag until Back. `run nfc probe` prints the PN532 firmware and the type and UID length of a card on the reader, for a headless check.
- SUBGHZ-04 (slices 1 and 2): sub-GHz recording that works and replay that keeps its timing, on the T-Embed. `/dev/lirc1` wakes its reader mid-frame and resumes after an overflow instead of latching in noise (ring 2048 words), the app keeps only what is heard above an RSSI threshold, captures hold up to 16384 samples, `.sub` files of any size read and write in chunks, including Key files and `Custom` presets; transmit is one `write()` on `/dev/lirc1` keyed by the RMT with no carrier, with the four presets loading their full CC1101 register sets. No region lock: every frequency the chip tunes is allowed, the user follows local rules. A KeeLoq-shaped capture is flagged and sent only after a warning and a second confirmation. A file name of 48 characters or more no longer opens the wrong path. No ABI change.
- PORT-P4-10: companion firmware. A board declares its companion chips (`companions:` in `board.yaml`); `firmware/catalogue.yaml` lists every image DuneOS ships or plans, and the Guition's ESP32-C6 esp_hosted slave 2.11.7 is rebuilt from pinned Apache-2.0 source (`dbt companion build`, reproducible, hash pinned). `/dev/companion<N>` (new permission bit `DUNEOS_PERM_FIRMWARE`, no ABI change) and the `fwupd` bin (`list`, `check`, `apply`) update it with a dry run, a typed confirmation, a hash checked again while streaming, a battery rule and downgrade and no-recovery refusals that only `--force --reason` lifts; `dbt companion list/update` drives it over USB. The catalogue and image reach the SD card and the flash image. The other boards and every Xtensa byte are unchanged.
- PORT-P4-09: audio on the Guition JC4880P443C. `/dev/dsp` plays through the ES8311 codec and the NS4150 amplifier and records from the on-board mic (`audio: {speaker, mic: {type: codec}, codec: {chip: es8311}}` in `board.yaml`, declared by that board only). No ABI change; other boards link identical audio code.
- PORT-P4-05: WiFi on the Guition JC4880P443C, through its ESP32-C6 companion over SDIO (`wifi: {transport: esp_hosted_sdio, ...}` in `board.yaml`, ESP32-P4 only): scan, join, DHCP and TCP/IP work as on the other boards; the access-point mode and the raw 802.11 frames are not available on the companion. The SD card and the companion share the one SDMMC controller.
- PORT-P4-02: the SD card of the Guition JC4880P443C works over SDMMC slot 0, 4-bit, powered from the on-chip LDO (`sd_card: {interface: sdmmc, ...}` in `board.yaml`, ESP32-P4 only); the other boards keep SPI and their bytes. No ABI change.

### Fixed

- `ledbench math` rebooted the board on the task watchdog: its timed loops never blocked, so IDLE0 starved beside `battery_daemon` (both priority 2). The loops now run in batches of 4096 operations with a 1 ms sleep between them, left out of the figure. The LED board script starts `ledbench` with `run`, since a bare command resolves only in `/bin` and `/sd/bin`. No ABI change.
- A shell line that reached the board as exactly 64 bytes (a whole USB packet; `dbt shell run` hung on every 38-character command) waited for the next keystroke: TinyUSB armed the CDC OUT endpoint for 512 bytes, and a full-speed transfer only ends on a short packet. bspgen now sets the CDC endpoint buffer to the 64-byte packet on the ESP32-S2/S3. No ABI change.
- `tetris` moved on the T-Embed only under the pause overlay: it drew into `/dev/fb0` and never flushed. It now presents the well and the score after each frame, and a dbt test fails any app that draws but never presents. No ABI change.
- `radar` no longer offers "demo" in its control line when no sensor is attached (it is already in demo and cannot leave it). No ABI change.
- The CardPuter UI draws faster: a launcher move took 570 ms and now takes 265 ms (bench of 12 moves, same icons). `libst7789` sends several rows per SPI write and fills a rectangle in one window (`disp_fill_area`, an optional `fill_area` in the chip vtable), `gfx_rect` uses it on a panel the app drives (a full-screen fill went from 150 ms to 41 ms), and `duneos_image_blit_dr` borrows 4 KiB of heap for the call (it returns `-3` when the heap cannot lend it), reads the file through it in whole card sectors and blits several rows at a time; its 1 KiB stack row is gone. `libgfx` compiles only the display backend of the board an app is built for, which pays for the rest: the launcher's code is 100 B smaller than before on the CardPuter and 424 B smaller on the T-Embed, and the CardPuter's launcher and `iconcache` now fit the exec pool together. No ABI change.
- PROC-01: `kill usb_shell` (or any shell above the `kill`) now answers `is this shell` instead of stopping the shell: since commands run as foreground children the caller's own task never matched the target, so the check walks up the chain of parents. The RISC-V loader now honours section alignment (up to 16 B), which a double constant needs. No ABI change.
- `radar` no longer resets a T-Embed by task watchdog when no LD2450 is attached: the main loop waits at least one tick in `select()` even when a frame outlasts its 40 ms period, so the idle task runs. No ABI change.
- A service with `after:` could be left unstarted (the T-Embed launcher and `battery_daemon` after a fast `splash`): `duneos_init_run` queued the dependents and registered the exit observer only after launching the earlier services, so a predecessor that exited meanwhile was missed. It now registers first, and a predecessor that fails to launch releases its dependents. No ABI change.
- PURELIBC-DUP-01: an app that names `setenv` and also needs a libc member reaching `getenv` (`mktime`, `tzset`) no longer fails its link with `multiple definition of 'environ'`. Pass 1 now keeps the libdune function the libc member needs (`--undefined`) instead of pass 2 taking `libdune_env.o` a second time; CI builds every app with `dbt buildall` per board, so an app no profile ships is no longer unbuilt. No ABI change.

### Changed

- INPUT-ISR-01: input waits on interrupts and is ready to sleep. The T-Embed's two buttons are read by the kernel on edge interrupts with a 10 ms timestamp debounce, so the `btn_gpio` daemon and its app slot are gone and no task wakes 100 times a second. When the screen goes off every input source enters a sleep-ready state: the encoder stops its PCNT counter (which held the CPU awake) and, like the buttons, arms its lines as wake sources; a key held down lights the screen even if no interrupt reached the kernel. The CardPuter keyboard still scans every 10 ms (its matrix cannot raise an interrupt) but a full scan now costs 16 GPIO calls instead of 80, one set and one read of a line request per row. No ABI change ([ADR 069](docs/adr/069-event-driven-input-and-light-sleep.md)).
- ICONS-PACK-01: `dbt system deploy` and `dbt release` write one `icons.pack` per theme beside the per-file icon images; the launcher reads icons from it with one open per redraw instead of one per slot, and falls back to the per-file chain. `iconcache` is unchanged. On the CardPuter the launcher's code is 1.2 KB larger, so the launcher hands off to `iconcache` when an icon is missing instead of running beside it. No ABI change.

- CI checks out without submodules and fetches them in a step that retries three times with `--depth 1` (the picolibc clone timed out the checkout twice).
- The status bar's clock sits in the middle of the bar on every board, and moves to the left of the indicators only when they reach the middle. No ABI change.
- LAUNCHER-03: the home screen is split into a front-end-neutral core and its front. The catalogue, the saved selection, the requires check, the launch and the icon-cache trigger live in `apps/user/launcher_core/` and take an app index; the carousel (`launcher`) is the front that ships, unchanged to the eye, and a grid or touch front can be added over the same core ([writing a launcher front](docs/dev/writing-a-launcher-front.md)). No ABI change; the launcher takes no more RAM than before.
- SDK-SLIM-01: apps are smaller without any visible change. Glyphs are drawn through `gfx_blit`, `gfx_open_mode(GFX_MODE_STREAM)` links no buffer set-up, the ST7789 sequences, the input intent tables, the prefs reader and the status bar's battery cell are rebuilt from tables or shared helpers, and Xtensa apps compile with `-mno-target-align -fno-jump-tables -fno-tree-sra`. The CardPuter's `cardputer-full` apps take 17.4 KB less exec RAM in all (-5.4%), the launcher 1.4 KB and settings 0.9 KB less, so settings fits beside the launcher and WiFi. No ABI change.
- SDK-SLIM-02: apps carry fewer resident bytes, with no visible change. The 8x8 font is stored once (the T-Embed launcher carried it twice), and the theme palettes leave the apps: `dbt system build` writes them to `/share/themes.bin` and an app reads only the active record. `cardputer-full` is 10900 B smaller (exec + data), `t-embed-full` 11672 B. A theme added to `ui_themes_table.h` reaches every app without rebuilding them. **API change, no ABI change:** `ui_theme_def_at()` and `ui_theme_def_find()` fill a caller's `ui_theme_def_t` and return 0 / -errno instead of returning a pointer, `ui_theme_def_t.name` is an inline `char[UI_THEME_NAME_MAX]`, `ui_theme_count()` replaces `UI_THEME_COUNT`, and `ui_theme_save()` gives `-ENOENT` for an unknown name (it was `-EINVAL`). An app run on an older sysbin without the file shows the navy palette until `dbt system flash`.
- RAM-GC-01: Xtensa apps are garbage-collected at link time. `dbt` compiles with per-function sections and links with `--gc-sections` from `app_main` plus a merge script, so a function or datum nothing reaches is no longer loaded: the CardPuter boot set takes 11.4 KB less RAM (launcher -6.6 KB), the load-time section tables shrink, and the release images need about 34 fewer flash blocks. RISC-V apps keep today's link. No ABI change.
- Phase 28.5: the boot sequence is the SDK-neutral `kernel/duneos_boot/duneos_boot.c`; `main/` is replaced by `platform/esp_idf/` (entry component, `setup.cmake`, console passthrough). The root `CMakeLists.txt` dispatches on the board's `sdk:`, and `dbt` reaches ESP-IDF only through its toolchain plugin (`REQUIRED_MEMBERS` enforced). The boot's `launch failed` line now prints `strerror` of the error instead of a raw code. No ABI change ([ADR 065](docs/adr/065-sdk-boundary.md)).

### Added

- SCRIPT-04: `&` jobs, `jobs`, `wait`, `$!` and `( list )` subshells come with a new `/bin/sh` app (`sh FILE [ARGS]`, `sh -c TEXT`), and the shell is built per board ([ADR 074](docs/adr/074-script-interpreter-is-a-bin.md)). A board with PSRAM (T-Embed) gets a thin line runner that hands `sh` any line with `if`/`for`/`while`/`case`, `$(...)`, `( list )`, a `.sh` word or a `&` that is not the end of one plain command; there `usb_shell` shrinks from 19508 to 15032 B of exec and its stack from 11264 to 6656 B, functions last for one line at the prompt and a script run by name is a subshell. A board without PSRAM (CardPuter, KinCony) keeps the SCRIPT-01 shell unchanged and ships no `sh`: its shells are byte-identical to the previous release and `&` jobs, `jobs`, `wait`, `$!` and `( list )` are a PSRAM-board capability. A command word with a `/` runs an app by path (`./tool`, `/sd/apps/tool`). `sh` is added to the profiles of boards with PSRAM that start a shell.
- PORT-P4-08: apps built for the ESP32-P4 are hard-float (`-mabi=ilp32f`), like its kernel, so a `float` can cross the export table and Espressif's prebuilt codec libraries can be linked. `dbt build` fails an app whose float ABI differs from the cpu's and the loader refuses it with `-ENOTSUP` and one `float ABI` line; the loader now applies the four RISC-V branch relocations (`BRANCH`, `JAL`, `RVC_BRANCH`, `RVC_JUMP`), so an app that pulls a libgcc member builds instead of being skipped. The `float` and `double` functions of `math.h` link into an app from the app libc (`sinf`, `sqrtf`, `powf` ...), on the P4 as FPU code (PicoLibc's float-only `*f` functions, not the double-based ones that ran as software double); the stack recommendation counts the 132 B FPU save area. New app `test_float` (Guition profile). No ABI change.
- PORT-P4-01: the Guition JC4880P443C (ESP32-P4, the vendor spells it P443C) boots headless: `boards/guition-jc4880p443c` and profile `guition-jc4880p443c-default` start `jtag_shell` on the USB-Serial/JTAG port. `arch/riscv32/` gets its `arch.cmake` and a host-tested `reloc/loader_reloc_riscv.c`; the RISC-V loader runs loaded code from the data pool and writes it back and invalidates the instruction cache; `dbt build` refuses a RISC-V relocation the loader would refuse; `buildall` builds RISC-V apps and skips an app that needs a WiFi or USB CDC driver the board lacks. bspgen gains `psram_type: hex` (the P4's default) and `chip_rev_min`. `esp32p4-devkitm` and `esp32c3-devkitc` join the CI kernel matrix. No display, touch, audio, WiFi (the C6), SD (SDMMC) or app crash containment on the P4 yet. RISC-V apps are compiled with `-msmall-data-limit=0` (a global in `.sdata`/`.sbss` relocated to address 0 and faulted the first boot), and the board declares `main_task_stack: 5120` from its measured boot-stack peaks. On a RISC-V core without the A extension (the ESP32-C3) the kernel exports the `__atomic_*` calls GCC emits for atomics. No ABI change ([ADR 072](docs/adr/072-riscv32-arch-layer.md)).
- EDIT-01: `edit <file>`, a minimalist text editor ([Editing text](apps/system/bin/edit/README.md)). On a keyboard board you type into the file; on the T-Embed you edit one line at a time through the on-screen keyboard. Files up to 12 KiB open, with about 4 KiB of room to add; a save goes through `<file>.tmp` and a rename, so a failure or a crash never loses the file. The text viewer of `files` opens the file in `edit` on Enter, and returns to the same folder. `ui_text_entry_prefill()` and `ui_vkbd_prefill()` start an entry from an existing string. `files` now declares FS_WRITE (it writes the path it hands over). No ABI change.
- 25.7: `dbt shell` drives a running board's serial shell with no person: `shell run "<cmd>"` prints the output and exits with the board's status (124 on a timeout, 125 on a dbt-side error), `shell wait`, `shell klog [--this-boot]`, and `shell script FILE` runs a checked-in board run (`tests/board/*.yaml`, first one `smoke.yaml`) with expectations and a PASS/FAIL report. `dbt reboot` and the shell family take `--usb <path>` to pick one of two attached boards by the USB port it is plugged into, and `reboot --wait-prompt` waits for the prompt again. **Rebuild your apps once:** `dbt build` now records the board an `app.elf` was built for, and `dbt system deploy`, `dbt deploy` and the sysbin staging refuse an ELF built for another board, or built before the record existed. No ABI change.
- SUBGHZ-03: `subghz_replay` records a sub-GHz signal on the T-Embed CC1101 and saves it as a Flipper RAW `.sub` file (`/sd/subghz/raw_NNN.sub`), which the same app then replays from its browser. The kernel gains `/dev/lirc1`, a receive-only LIRC mode2 node fed by an RMT receiver on the chip's GDO2 pin (`lora.gdo2_pin`); it opens beside `/dev/lirc0` and a silence longer than 32767 us is saved as one space of that length ([ADR 071](docs/adr/071-subghz-raw-capture.md)). libcc1101 gains `cc1101_config_rx_async()` and `cc1101_force_gdo2()`, the SDK gains `sub_capture`, and `run subghz_replay selftest` checks the whole path headless. The app now asks for FS_WRITE. The CardPuter image is unchanged. No ABI change.
- SCRIPT-01: the shell runs the rest of the `sh` subset. Positional parameters (`$1`…`$9`, `$#`, `$@`, `"$@"`, `shift`), functions with `local` and `return` (their output can be redirected, piped or captured), `case … esac` and `\<newline>` continuation. Typing an unfinished block shows the `> ` prompt in `usb_shell`, `uart_shell`, `telnet_shell`, `jtag_shell` and `g_shell`, and Ctrl-C at it drops the block. A text file named `NAME.sh` runs by name (`script.sh args`, `run script.sh`) from `/bin`, `/sd/bin` or `/sd/apps`, and `source FILE ARGS` passes arguments too. Functions, scripts and `$(...)` share one nesting bound of three levels. On the CardPuter `usb_shell` takes 4.8 KB more exec RAM and 656 B more data; its stack is unchanged. No ABI change ([ADR 037](docs/adr/037-shell-scripting.md), [Shell scripting](docs/user/shell-scripting.md)).
- UI-ALPHA-01: the T-Embed launcher shows its wallpaper through the whole screen. The bars are a translucent grey tinted by the theme, labels have no box (a one-pixel shadow keeps them readable) and the icons' corners are transparent. Each of the eleven themes carries the bar colour, its opacity and the text shadow (`bar`, `bar_pct`, `shadow` in `ui_themes_table.h`); with no wallpaper the bars stay opaque, and the CardPuter, which streams the wallpaper and cannot read the screen back, keeps its solid look. `.dr` gains an optional 4-bit alpha plane (format 1; every format 0 file loads as before), `libgfx` gains `gfx_blit_alpha`, `gfx_rect_alpha`, `gfx_text_over` and `gfx_can_blend` (`$SDK/display/gfx_alpha.c`), libui gains `ui_set_blend()` and `ui_set_over()`, and `dbt img convert --alpha keep` writes the plane. No ABI change. The SD icon cache is now transparent outside the rounded tile and a quarter larger (5.6 MB to 7.0 MB for 38 icons and eleven themes on a 170 px panel): run `dbt system deploy` to draw the cache again, an older card keeps its opaque icons until then. The launcher's PSRAM pool grows by 134,400 B for the icons' alpha planes.
### Changed

- 24.12: SPI is Linux's spidev. `/dev/spi-N`, `SPI_SET_MODE`, `SPI_SET_SPEED`, `SPI_SET_CS`, `SPI_TRANSFER` and `spi_xfer_t` (`<duneos/spi_ioctl.h>`) are **removed with no compatibility period**; each chip-select a board declares on a raw SPI bus is a node, `/dev/spidev<B>.<C>` (`/dev/spidev1.0` on both the CardPuter and the T-Embed), driven with `<duneos/spidev.h>` (`struct spi_ioc_transfer`, `SPI_IOC_MESSAGE(n)`, `SPI_IOC_WR_MODE`, `SPI_IOC_WR_MAX_SPEED_HZ`). The board macro `DUNEOS_DISPLAY_DEV_INDEX` becomes `DUNEOS_DISPLAY_SPI_DEV` (a path), and `DUNEOS_RADIO_SPI_DEV` names the new node. The kernel ABI version does not change, and the loader does not refuse an old app: a `.dap` built against the old interface loads and gets `ENOENT` on `/dev/spi-1`, so **rebuild every app that opens an SPI node**.

### Added

- 24.12: termios on `/dev/uart*` and `/dev/ttyUSB0`. `<termios.h>` compiles in an app, with Linux's values (`B115200` is `010002`, custom rates such as 256000 through `BOTHER` and `c_ospeed`), and libdune implements `tcgetattr`, `tcsetattr`, `cfgetispeed`, `cfgetospeed`, `cfsetispeed`, `cfsetospeed`, `cfsetspeed`, `cfmakeraw`, `tcflush` and `tcdrain`. `tcsetattr` changes the live line (rate, size, parity, stop bits) until reboot; the board's `default_baud` is the boot value. A `read()` still returns within 100 ms whatever `VMIN` and `VTIME` say. The LD2450 library sets its 256000 8N1 line itself. No ABI change.

## [0.22.0]

Kernel ABI 22. The entries are under Unreleased until the release is cut.

## [0.21.0]

Kernel ABI 21. The entries are under Unreleased until the release is cut.

## [0.20.0]

Kernel ABI 20. The entries above under Unreleased ship in this version.

### Changed

- Kernel ABI 20: the commands take their Linux names, flags and output, and the old names are removed with no alias (a script or profile that uses one gets `not found`). `logs` is `logread`, `input` is `evtest`, `fwupd` is `companion` (`list`, `check`, `update`), a name of its own because `fwupdmgr` needs the fwupd service and `edit` keeps its name because `nano` is driven by Ctrl chords (ADR 083), `kill NAME` is `killall NAME` and `kill` takes the pid `ps` prints, `i2c scan` is `i2cdetect -y BUS`, `iw` is `iw dev wlan0 scan|link|disconnect|connect SSID` and the saved networks move to the new `wpa_cli`; `route`, `sleep`, `du -s`, `ls -l -p -F`, `tail -n N [FILE|stdin]`, `ping -c -W -q` and `reboot -d -f` are new or reshaped, and `ps`, `free`, `df`, `du`, `ifconfig` print the Linux layouts. `free` no longer prints the boot stack peak and the network ledger: the memory detail is in `/proc/meminfo` and `/proc/<pid>/status`, and `/proc/<pid>` is now the pid `ps` prints. `duneos_supervisor_signal_pid` is exported; `duneos_slot_info_t` keeps its 76 B row (the pid is read from `/proc`), so an app built before this change still lists slots safely. Board scripts and profiles use the new names. See the [command reference](apps/system/bin/).
- `ps`, `killall` and `/proc` list every running process, with no limit of 16, and a process started or ended while `/proc` is read is never listed twice or skipped; pids above 9999 work. `df` leaves out `/proc` and `/sys` (`df -a` lists them), `ls /` lists every mount point, `tail -n N` on an empty file prints nothing and exits 0, `logread -f` follows a truncated or rotated file from its start, and `route -n` ends its lines with a bare newline like every other command.

## [0.19.0]

Kernel ABI 19.

### Changed

- The device interfaces follow Linux, and the old ones are removed with no alias. GPIO is the Linux v2 uAPI (`GPIO_GET_LINE_IOCTL`, a line request is an fd, edge events with monotonic timestamps) and the `GPIOCHIP_SET_DIR`, `GPIOCHIP_GET_VALUE`, `GPIOCHIP_SET_VALUE`, `GPIOCHIP_SET_PULL`, `GPIOCHIP_SET_IRQ` ioctls and `gpio_req_t` are gone; the battery is `/sys/class/power_supply/battery/` (`/dev/battery0`, `BATTERY_GET_INFO` and `/tmp/battery` are gone, and `battery_pub` with them) and the backlight `/sys/class/backlight/backlight0/` (`/dev/backlight0` and `BACKLIGHT_GET`/`BACKLIGHT_SET` are gone); `/dev/klog` is `/dev/kmsg` (so `kernel.log` carries the kmsg record format) and `/dev/ttyUSB0` is `/dev/ttyGS0`; `DUNEOS_SIOCGDEFROUTE` is `/proc/net/route`. `/proc` gains `meminfo`, `mounts`, `net/route` and `<pid>/status`. New commands `mount`, `umount` and `mkfs.vfat` for the SD card. An app that used a removed interface is rebuilt; one that reads the battery, the backlight or `/proc` declares `FS_READ`.

## [0.18.0]

Kernel ABI 18.

### Changed

- The shell and the `/bin` commands follow POSIX sh and BusyBox: `echo -n/-e/-E`; `2>`, `2>>`, `2>&1` (any other descriptor is refused); diagnostics go to fd 2 and a child's stderr is no longer captured by `>`; exit statuses 0/1/2 as BusyBox; every bin refuses unknown flags and extra operands; `test` gains `!`, `-s`, `-r`, `-w`, `-x` and returns 2 on an unknown operator; `exit N`; `PATH`, `HOME`, `export`, `unset`, `env`; a `for` list, a command line or an argv that does not fit is refused instead of cut. New export `duneos_child_wait_err` (ABI 18, additive).

## [0.17.0]

Kernel ABI 17.

### Added

- NET-CORE-02a: one lwIP start for every link and the network layer on any link. `netdev_stack_start()` is safe against concurrent callers and `hal_lwip_start()` no longer starts a second TCP/IP thread when one runs, so the WiFi and the Ethernet drivers can start the stack in either order; `drv_eth.c` starts it before the HAL. A new Kconfig symbol, `CONFIG_DUNEOS_NET` (WiFi or Ethernet), now builds the interface registry, the socket layer and the socket exports (`bind` to `inet_pton`, `duneos_netif_wait_ip`, the real `getifaddrs` family), so an Ethernet-only board has sockets (**ABI 17**, additive: an app that declares v16 or lower still loads). `SIOCETHTOOL` with `ETHTOOL_GLINK` (`<linux/ethtool.h>`) reads the carrier of any interface, `struct ifreq` gains `ifr_data`, and `ifconfig` lists a registered `eth0` from `getifaddrs` and `SIOCGIFHWADDR` instead of opening `/dev/eth0`. The `eth0` link driver unit (non-transient, DHCP and metric 100 by default, keeps its stanza across any number of replugs) is built and tested on the host; NET-CORE-02b moves the Ethernet HAL onto it. An administrator gateway on a non-transient DHCP interface is kept as a pending route while the address is gone, so one `dhcp` + `gateway` stanza holds across a replug.

### Deprecated

- `/dev/eth0`, `ETH_GET_MAC`, `ETH_GET_LINK_STATUS` (`<duneos/eth_ioctl.h>`) and the `duneos_eth_get_info` export have no Linux equivalent. They keep working, for apps built against that header and for boards whose `eth0` is not in the interface registry yet, and are removed, with an ABI bump, in the first release after the wired link is on the registry. Use `SIOCGIFHWADDR`, `IFF_RUNNING` or `SIOCETHTOOL`/`ETHTOOL_GLINK`.

## [0.16.0]

Kernel ABI 16.

### Added

- NET-RAM-04: WiFi beside `bala` on the M5Stack Core. On the plain ESP32 the exec pool is the IRAM-only range of internal RAM (the part data cannot use, from the end of the kernel code to the D/IRAM alias, 68832 B on the M5 Core), reserved from the heap by the HAL and capped by `CONFIG_DUNEOS_EXEC_POOL_KB` (128 on the ESP32), and the loader writes code with 32-bit accesses only; the D/IRAM region is touched only for an overflow of at most 12 KiB, taken when a load needs it and given back when the app exits. The staging copy of a load is gone. A new export, `duneos_meminfo_exec_split`, reports the IRAM-only part (**ABI 16**, additive: `duneos_meminfo_t` keeps its layout and an app that declares v15 or lower still loads), and `free` prints it apart. The WiFi largest-block pre-flight is per board (`wifi_min_largest_block` in `board.yaml`, next to `wifi_min_free_internal`), and `wifi_static_rx_buffers` sets `CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM` per board (2 on the Core).

### Fixed

- NET-RAM-04: the radio is released inside a kernel I/O section, so a stop request that lands while `wifi_daemon` tears the radio down waits (at most 4 s) instead of deleting the task half way, the wait for a call still inside the radio gives way to a pending stop, and the transmit path to the radio is shut before the driver is released (a frame handed down by the TCP/IP thread afterwards used to be posted to a queue the release had freed); `test_netmem`'s source ends every run with its sockets closed and no longer blocks in `write()` when the peer stops reading.
- `dbt shell run` and `script` pulse EN (DTR low, RTS high 200 ms, RTS low) before a session on a USB-UART bridge board such as the M5Stack Core's CP210x, never on a native-USB board; `--no-reset` skips it. `tools/netref` finds esptool outside dbt's venv, resolves a relative `--build-root` against the current directory and finds the port again after a flash.

## [0.15.0]

Kernel ABI 15.

### Added

- BALA-02: a web remote for `bala`. `bala --remote [--port <n>]` (or the menu's remote row) serves a page on the robot's own address, whatever network the board is on; the URL and a fresh eight-character token appear on the screen and once on stdout. The page and the commands are plain HTTP GETs at 10 Hz, each one also the deadman heartbeat: a silent driver zeroes the command after 300 ms. A person at the device still enables the motors; nothing the remote sends can. The remote has one driver at a time (a second client is refused with 409 until the lease of 2 s ends) and locks a client out for 10 s after five wrong tokens. New: `getentropy()` (**ABI 15**, additive; apps declare the prototype themselves, as `<unistd.h>` does not, at most 256 bytes) behind the new `hal_random.h`; `sdk/net` gains a shared wait for the HTTP server (`httpd_fd_set`/`httpd_service`/`httpd_busy`), file responses streamed in fixed pieces (`httpd_file_response`), a pure command-protocol unit (`drive_remote`) and an HTTP/1.0 client (`httpc`); `test_bala_remote` is a browser-less client for the peer boards. The network ledger gains a `services` section and `dbt system size` a `NET bala remote` scenario for a profile that names `network.with: [bala]`.

## [0.14.0]

Kernel ABI 14.

### Changed

- NET-FIX-01: netdev follow-ups. A frame racing the removal or re-add of `ap0` is dropped and counted instead of reaching a half-removed interface; switching to DHCP removes a static address from the stack at once; a gateway set by `SIOCADDRT` on a DHCP interface survives renewals until `SIOCDELRT`, and is dropped when it goes off-link; `ifconfig` loads on boards without WiFi (`socket` is exported everywhere and answers `EAFNOSUPPORT` there, **ABI 14**, additive); interface names the ioctls read are validated for their full length; `netdev_dhcps_lease` answers `ENODEV` for an unknown interface. `ping` reads datagrams until its one-second deadline, ignores ICMP that is not its echo reply and prints each ignored one with `-v`, so a timeout means no reply arrived. Static RAM cost of the kernel changes: 32 B (`netdev` slot table).

## [0.13.0]

Kernel ABI 13.

### Added

- NET-CORE-01: one network-interface layer under every link. WiFi station (`wlan0`), the soft access point (`ap0`) and, when lwIP has one, its loopback (`lo`, read-only) are named interfaces; the kernel owns their addresses, flags, metric and default route, and apps read and set them with Linux's interface ioctls on any socket (`SIOCGIFFLAGS`, `SIOCGIFADDR`/`SIOCSIFADDR`, netmask, MTU, hardware address, metric, `SIOCADDRT`/`SIOCDELRT`) plus `getifaddrs`, `freeifaddrs`, `if_nametoindex` and `if_indextoname`. DuneOS requests at `SIOCDEVPRIVATE` select the address method (none, DHCP, static), run a DHCP server per interface and read its leases. Reading needs `NET`; changing needs the new permission `NET_ADMIN` (bit 14), judged at call time. `ifconfig` lists every interface from `getifaddrs`, with its counters and the default route; it has no setting form. `duneos_wifi_ap_start` accepts `DUNEOS_WIFI_AP_LINK_ONLY`, and the station no longer forces itself as the default route. **ABI 13.**

### Fixed

- A request handed to the TCP/IP thread no longer lives on the caller's stack: a caller that timed out or was killed mid-request left the stack pointing at freed memory. Requests are driver-owned, bounded and completed by sequence number.

## [0.12.0]

Kernel ABI 12.

### Added

- WIFI-AP-01: a soft access point. `duneos_wifi_ap_start`, `duneos_wifi_ap_stop`, `duneos_wifi_ap_status` and `duneos_wifi_ap_clients` (permission `NET`, additive: **ABI 12**) open a WPA2 or open network at 192.168.4.1/24 with a DHCP server (pool .2 to .9, no router, no DNS, at most 4 stations) next to the station connection; the station keeps the default route. One app owns the access point and the kernel stops it when that app ends. The SDK gains `httpd` (a small poll-driven HTTP server, `GET`/`HEAD`, at most 2 connections) and `psk_file` (the passphrase is read from a file, never from a command line), and `ap_smoke` shows both. The ESP32-C6 companion board answers `ENOTSUP`. The WiFi credentials are now kept in RAM, not in flash.

## [0.11.0]

Kernel ABI 11.

### Changed

- SMALL-FIXES-01: the shell has `true` and `false` builtins (`cmd && true`, `false || echo x`); `free` prints a `PSRAM` row on a board with PSRAM (`duneos_meminfo_t` gains three fields: **ABI 11**, apps that call `duneos_meminfo` must be rebuilt); `iconcache` no longer runs out of heap rendering large icons; `DUNEOS_SD_FREQ_KHZ` from `board.yaml` is applied to the SD host (every board keeps its current clock); `dbt system flash` packs the sysbin in sorted order, so one tree always gives the same image bytes.

## [0.10.0]

Kernel ABI 10. One bump for the POSIX-03..06 series; each slice adds to this entry.

### Added

- POSIX-03 (threads and clocks): an app can use `pthread_cond_*` (a `CLOCK_MONOTONIC` cond via `pthread_condattr_setclock` times out against the monotonic clock, so SNTP in `wifi_daemon` no longer stretches or shrinks the wait), `pthread_rwlock_*`, `pthread_once`, `pthread_key_*` (keys live in the app, not in the kernel's key list), `pthread_attr_*` (stack size, detach state), `pthread_mutexattr_*`, `pthread_detach`, `pthread_equal`, `pthread_mutex_timedlock`, `sched_yield`, `sem_timedwait`, `sem_getvalue`, `clock_getres`, `clock_nanosleep` and `clock_settime` (permission `TIME`). `<semaphore.h>` is now in the app include path; `time`, `gmtime`, `gmtime_r` and `difftime` are linked into the app. `pthread_cancel` always fails with `ENOSYS`; `pthread_setcancelstate`, `pthread_setcanceltype` and `pthread_testcancel` keep and report the state, and no request is ever pending. `apps/user/test_posix_threads` is the board check. Calendar time (slice B): `localtime`, `localtime_r`, `mktime`, `timegm`, `strftime`, `tzset`, `asctime`, `asctime_r`, `ctime` and `ctime_r` are linked into the app. The zone is read from `TZ` (a POSIX string such as `CET-1CEST,M3.5.0,M10.5.0/3`, `EST5` or `<+03>-3`); unset means UTC, and a set but empty `TZ` is the libc's `EST5EDT`. `dbt build` now links a libc member that needs `getenv` or the lock layer against libdune. **ABI 10, `0.10.0`**: additive, apps declaring 9 or lower still load.

- POSIX-04 (environment and signals): `getenv`, `setenv` and `unsetenv` over an app-owned `environ`, which a child inherits from the app that starts it (bounded to 512 bytes, `E2BIG` past it). `signal`, `sigaction` (flags 0 and `SA_RESETHAND`), `raise`, `abort`, `sigemptyset` and its four siblings, and the kernel exports `kill` (the caller's children; 0, `SIGINT`, `SIGTERM`, `SIGKILL`), `pause` and `duneos_signal_register`. A signal is a stop request: its handler runs at a safe point on the app's own task, and the stop deadline still forces the exit if the app does not leave (a handler or `SIG_IGN` never cancels it). An app that ends on a signal reports 128 plus its number (130, 143, 137, 134). `sigprocmask`, `sigpending`, `sigsuspend`, `sigwait`, `sigqueue`, `sigtimedwait` and `sigwaitinfo` fail with `ENOSYS`; `alarm`, `pthread_kill` and `pthread_sigmask` stay absent. libdune now carries the libc's locks (`__retarget_lock_*`) over `pthread` mutexes. `apps/user/test_posix_env` and `apps/user/test_posix_signals` are the board checks.

- POSIX-05 (processes the nommu way): `posix_spawn` and `posix_spawnp` (searching `/bin`, `/sd/bin`, `/sd/apps` for `NAME.dap`), the `posix_spawn_file_actions_*` and `posix_spawnattr_*` objects, `waitpid` (a pid or -1, options 0 and `WNOHANG`), `wait`, `getpid`, `getppid`, `exit`, `_exit` and `_Exit`. The child is a foreground child of the caller with its own task, stack and manifest; arguments (511 bytes, `E2BIG`) and environment reach it through the kernel, which writes `/tmp/.exec_args.<pid>` itself, so the parent needs no file permission. A file action sets where the child's fd 0, 1 or 2 goes (any other target is `EBADF`, an `addopen` is judged by the child's manifest); the global descriptor table never changes. A child's default output reaches the console while its parent sleeps, not only inside a wait. Every launch has a pid from one counter (pid 1 is the boot context, a relaunch is a new pid). `waitpid` reports PicoLibc's status encoding: an app's own `exit(127)` is `WIFEXITED`, a Ctrl-C, stop, `kill`, fault, stack overflow or app watchdog is `WIFSIGNALED`; the shell's `$?` keeps its numbers. Attribute flags other than 0 are `EINVAL`. New exports `getpid`, `getppid`, `waitpid` and `duneos_spawn`; the four `duneos_child_*` calls are unchanged. `apps/user/test_spawn` is the board check.

- POSIX-06 (sockets): an app includes the standard names, `<sys/socket.h>`, `<netinet/in.h>`, `<netinet/tcp.h>`, `<arpa/inet.h>`, `<netdb.h>` and `<sys/uio.h>`; they carry what `<duneos/socket.h>` always did, which keeps working. New: `getsockname`, `getpeername`, `sendmsg` and `recvmsg` (permission `NET`, WiFi builds), `gai_strerror`, `inet_ntoa` (one buffer per app), the `EAI_*` codes, `FIONREAD`, `FIONBIO`, `MSG_TRUNC`, `MSG_CTRUNC`, `struct iovec` and `struct msghdr`, each frozen against the compiled lwIP. `socket()` before WiFi is initialised answers `ENETDOWN` and `getaddrinfo` `EAI_FAIL`. The resolver stays lwIP's: IPv4, numeric service names only, servers from DHCP, no hosts file. `apps/user/test_posix_sock` is the board check, over loopback.

### Changed

- POSIX-06: `recv`, `recvfrom`, `recvmsg`, `send`, `sendto`, `sendmsg`, `accept`, `connect`, and `read`/`write` on a socket are stop and signal safe points: a blocking call ends with `EINTR` within 50 ms of a delivered signal, and a stop completes there instead of being forced after a second. `recv`, `recvfrom`, `send` and `sendto` refuse a buffer outside the app with `EFAULT`. The `getaddrinfo` lists an app never frees are released when it is reaped.
- POSIX-04: `select`, `poll`, `usleep`, `sleep`, `nanosleep`, `clock_nanosleep`, `pthread_cond_*`, `sem_wait`, `sem_timedwait`, `pthread_join` and `duneos_recv` return `EINTR` (sleeps with the time left) when a signal handler ran at their safe point. `select`/`poll` keep ready descriptors over a late delivery.
- POSIX-03: a stop request completes at a safe point, not by force, while the app's own task waits in `pthread_cond_wait`, `pthread_cond_timedwait`, `sem_wait`, `sem_timedwait`, `pthread_join`, `clock_nanosleep`, `sleep`, `usleep` or `nanosleep`: the wait is cut in 50 ms slices (`DUNEOS_STOP_SLICE_MS`). Threads of an app are not stopped with it, as before. The sleeps no longer return early with a remainder.

### Fixed

- POSIX-03: `pthread_exit()` on an app's main task asserted inside ESP-IDF and rebooted the board; it now ends the instance with code 0 like a return from `app_main`. `pthread_self()` on that task asserted too; it answers with the task's own id.

## [0.9.0]

Kernel ABI 9.

### Changed

- The `MSG_PEEK`, `MSG_WAITALL`, `MSG_OOB` and `MSG_DONTWAIT` values of `<duneos/socket.h>` are lwIP's (0x01, 0x02, 0x04, 0x08), not Linux's: the old ones made `MSG_PEEK` ask lwIP for `MSG_WAITALL` and left `MSG_DONTWAIT` unknown to it. **ABI 9, `0.9.0`**: rebuild every app that passes a `MSG_*` flag to `recv`/`send` (no app in the tree did).

## [0.8.0]

Kernel ABI 8.

### Added

- N4: `poll()` waits on `/dev` fds as well as sockets, on every board and with no permission (it was the WiFi-only lwIP `poll`, behind `NET`); `<poll.h>` is new, and `apps/user/poll_smoke` checks it on a board. A stop request leaves `poll()` at the same safe point as `select()`. The `duneos_vfs_*` functions of `vfs.h` return 0 or `-errno`. **ABI 8, `0.8.0`**: rebuild every app and replace `/sd/apps` with the `sd.zip` of the same release; an app that calls `poll()` declares `required_abi_version: 8`.
- SHOTS-01: `dbt screenshot [--app NAME]` captures a board's screen as a PNG, through the new `shot` command and the `/dev/shot0` node (ADR 061). No ABI change. See [Screenshots](docs/dev/screenshots.md).

### Fixed

- SHOTS-01: killing an app inside an SD read/write/open/close (an armed `snake`) no longer leaves the SD bus owned by a deleted task and reboots the board on the `sd/xfer` liveness section: a forced stop now waits, for 4 s at most, for the call to end (ADR 060 addendum).

- SHOTS-01: a CardPuter capture waits for the mirror to go quiet (400 ms without an area, 20 s at most), `shot arm` on an armed mirror blanks it (no stale pixels of the previous app), and full-width areas are mirrored in one write, so it no longer lacks the last areas an app was still drawing.

- SHOTS-01: a capture ends the arm (one capture per arm) and an arm left alone disarms after 90 s, so a board is no longer slow after `dbt screenshot`; `dbt screenshot` sends `shot off` when it fails or is interrupted, and fails when `run -b` did not answer `[bg] NAME` instead of capturing a blank screen.
- TEMBED-UI-02: the T-Embed launcher no longer reads the SD card on every frame. With a wallpaper it decodes it
  once into a screen-sized buffer (`ui_wallpaper_cache`) and keeps the icon pixels in an LRU cache
  (`ui_icon_cache`), both in the launcher's PSRAM pool (`heap_size_psram`, a dbt-only manifest field embedded as
  `heap_size` on a board with PSRAM; the CardPuter keeps 6,144 B and streams). The launcher composes in a back-buffer there, warms the icon cache while the input is idle and remembers an unusable
  icon, so after one pass no frame opens a file; the `frame:` line gains `bg_us`, `bar_us`, `icon_us`, `flush_us` and `drain_us`.
  A selection move repaints the icon
  band, the label and the bottom bar and presents those rectangles with the new `gfx_region` (`FB_FLUSH_RECT`)
  instead of the full frame, and a status-bar repaint now reaches the panel on fb0. `dlog_sd()` writes only to the
  SD card: the launcher's INFO lines and frame statistics no longer wear the internal flash on a board with no card,
  and `wifi_daemon` logs "no known network" only while the backoff is below its 60 s cap. `dbt system size` charges a pool routed to PSRAM
  to PSRAM. The `frame:` line is per screen and gains `flush_px` and `sd_opens`.

### Fixed

- MTP-03: every board reported the USB serial `000001`, so two boards on one PC looked like one device to
  libmtp and gvfs; the serial is now the chip MAC. A host that drops a data phase and sends its next
  command in place of the data is answered instead of leaving the responder reading commands as data until
  the next bus reset.
- TEMBED-UI-01: on the T-Embed, `tone`, `nfc_read`, `ir_read`, `ir_remote`, `tvbgone` and `subghz_scan` drew
  into the kernel framebuffer and never flushed it, so the launcher image stayed on the panel. Each now
  flushes once per finished update, and `test_gfx_apps_flush.py` fails any app that opens libgfx and never
  presents. The launcher applies every queued knob detent before it repaints (one frame instead of one per
  detent), resolves each icon path once per (item, size) instead of probing the card on every frame
  (`ui_icon_path_cached`), and its `frame:` log line now includes the icon and flush time, with session
  n/avg/max.

### Changed

- DAP-SLIM-01: `dbt build` also drops the `R_XTENSA_NONE` and `R_XTENSA_ASM_EXPAND` entries `ld -r` leaves in
  every `.rela.*` (a quarter of `.rela.text`, which the loader skips). The CardPuter release sysbin goes
  from 230 to 200 of 256 blocks. ABI unchanged.
- ICONS-04: every app has its own Material Design Icons glyph instead of a copy of its category's,
  and a test refuses an app icon equal to a category icon or to another app's. An SD cache
  deployed before this change keeps the old glyphs until `dbt system deploy` is run again.
- FULL-01: the `*-full` profiles ship every app that runs on their board (`tone`, `audio_player`, `radar`,
  the samples and `execbench` were in no profile on the CardPuter), a new `t-embed-full` ships the T-Embed's whole
  set (radio, NFC, IR, audio, every shell command on the SD), and a test fails when a new app is missing from them.

- DBT-BUILDDIR-01: `dbt` builds the kernel in `build-<board>/` with its own `sdkconfig`
  (`flash kernel`, `system`, `release`, `qemu`, the TUI), so switching `.duneos_board` needs
  no clean. A root `sdkconfig` or `build/` from an older checkout is ignored and announced.
- RAM-02: heap code runs from flash (`CONFIG_HEAP_PLACE_FUNCTION_INTO_FLASH=y`, every board) and
  the autoboot app list is a heap block instead of 12928 B of `.bss`: `_heap_start` 29056 B lower
  on the CardPuter, measured as +28236 B of heap and +28632 B idle free, so WiFi starts without shrinking the app arena (ADR 008 addendum). No
  ISR registered with `ESP_INTR_FLAG_IRAM` and no `IRAM_ATTR` function may call the heap.

- RAM-03: four more internal-RAM levers on the CardPuter (ADR 008 addendum). The klog ring moves
  to RTC SLOW memory on the ESP32-S3 (7680 B instead of 16 KiB of `.bss`, so the heap starts about
  16 KB lower, and `klog` survives a warm or panic reboot behind a `ring kept from previous boot`
  line); `app_main` returns after boot so ESP-IDF frees `main_task`; the supervisor stack is a
  Kconfig (`CONFIG_DUNEOS_SUPERVISOR_STACK_SIZE`, default 24576 -> 7168 after a measured peak of 3676 B) and logs its peak; the MTP
  SendObject buffer (8 KiB) exists only during a transfer, and a refused one answers General_Error;
  `wifi_daemon` takes its survey buffer (about 3 KB) only while a SURVEY runs. ABI unchanged.

- DOCS-SYNC-01: the 2026-09 legacy audit moved from `ROADMAP.md` section 5 to
  [`project/legacy-audit.md`](project/legacy-audit.md) (the roadmap keeps the open rows), and the
  wiki, README and `CLAUDE.md` were resynced with the code (ABI 7, 61 ADRs, the shell's built-ins,
  spawned children, `duneos_input_select`, the HEAP-PSRAM-01 RAM-gate note).

### Fixed

- `restart: no` written unquoted in a profile (YAML `False`) was printed as `restart: False` by
  `dbt system flash`, `deploy` and the staging of `/init.yaml`; it is now `restart: no` (RAM-03).
- `iw scan` timed out and `/tmp/net_status` stayed empty with WiFi up (RAM-02): tmpfs refused a new
  chunk under its reserve, so a truncated state file could not be rewritten. `open(O_TRUNC)` keeps
  the file's first chunk, and `wifi_daemon` writes each published file once at start, logs every
  failed write, and seeds the scan sequence so a restart cannot re-issue a stale one.
- SHELL-ARGS-01: the shell no longer runs a command whose arguments it could not write. With
  `/tmp` full, every bin used to start with argc 0 (`ls` warned `exec_args missing`, `kill` and
  `stop` printed a usage). It now prints `<cmd>: cannot pass arguments (...) — command not run`
  (status 126), and the exec-args file may use the heap below the `/tmp` reserve down to 8 KiB, so
  `kill`, `start` and `ps` still work. `kill`, `stop`, `start` and `restart` refuse argc 0.
- TWDT-01: a killed app no longer leaks its devfs select registration (the table filled after four kills, `select()` then failed at once, and launcher, settings, wifi and wifiscan spun until the task watchdog reset the board). A stop (`kill`, `stop`, `restart`, Ctrl-C) now completes at the app's next `select`/sleep/`duneos_recv` and is forced after 1 s (ADR 060); apps wait out their timeout when `select` fails (`duneos_input_select`); a task-WDT reset is explained on the next boot (`previous reset: task watchdog — starved: ...`).
- Streaming pipelines (SHELL-SPAWN-01): a middle stage now reads the previous stage's output,
  `/bin` commands read a pipe or `<` file as stdin and print no file name for it, and `ls`
  prints one entry per line (so `ls /bin | wc -l` counts entries and `| grep` filters them). A
  stage keeps its input on a descriptor of its own: the fd table is global, so moving it onto fd 0
  made concurrent stages close each other's input.
- Per-app heap pools above 8 KiB come from PSRAM on PSRAM boards (HEAP-PSRAM-01, ADR 008
  and 025 addenda): the T-Embed no longer refuses `radar` (49152 B pool) for want of a
  contiguous internal block. CardPuter unchanged.

## [0.7.0]

Kernel ABI 7.

### Added

- libgfx banded drawing and AUTO mode (GFX-AUTO-01, [ADR 058](docs/adr/058-gfx-drawing-models.md)):
  `gfx_open_mode(GFX_MODE_AUTO)` takes the kernel framebuffer when `/dev/fb0` opens and a 3.75 KiB
  band buffer (8 lines on 240 px) otherwise; `gfx_frame()` / `gfx_frame_region()` draw a frame through a callback run
  once per band, so no partial drawing is visible. Settings, radar and snake use it (`heap_size`
  sized to measured need: settings 12 KiB, snake unchanged, radar 56 KiB); the launcher and the other apps stay STREAM. `gfx_describe()` / `gfx_first_frame_us()` give each app a one-line `dlog` record of the mode chosen and its first-frame time. `game_open_mode()` in libgame. ABI
  unchanged.
- App code runs from PSRAM on the T-Embed (PSRAM-EXEC-01, [ADR 057](docs/adr/057-app-code-in-psram.md),
  [write-up](docs/dev/psram-app-exec.md), owner decision 2026-12-15): `board.yaml` `psram_app_exec: true`
  (new key; ESP32-S3 with PSRAM only) makes bspgen emit `CONFIG_DUNEOS_PSRAM_APP_EXEC=y`, and the loader places
  each app's code in PSRAM and runs it through the instruction-bus alias, with no IRAM exec pool. Measured on
  the T-Embed: internal free 84.9 to 150.4 KB, the exec-pool limit gone; code larger than the 16 KiB instruction
  cache runs about 4x slower and flash writes 8.6% slower. The CardPuter (no PSRAM) is unchanged. The A/B build is
  `dbt flash kernel --no-psram-exec` (its own `build-<board>.no-psram-exec/`). A build directory configured before
  this change is refused by the stale-`sdkconfig` check: delete it once. Every load logs
  `exec: '<name>' <n> B at 0x<hex> (<iram|psram>) load <n> us`; `execbench` ships in `t-embed-gfx`.
  Board runs of the default image pending. ABI unchanged.
- Every shell command runs as a foreground child in its own task (SHELL-SPAWN-01, [ADR 059](docs/adr/059-shell-spawn-and-wait.md)):
  four new exports `duneos_child_spawn`, `duneos_child_spawn_piped`, `duneos_child_wait` and
  `duneos_child_stop` (additive; apps declaring <= 6 still load). The shell waits for the exit code, shows the
  child's output and sets `$?` (126 cannot start, 127 not found, 130 Ctrl-C, 143 `kill`/`stop`).
- Streaming pipelines: two to four plain `/bin` commands run together, each stage feeding the next through a
  512 B buffer read as `/dev/shellpipe`, so `klog | grep x` works on the CardPuter in a few KiB instead of
  needing the whole dump in `/tmp`. Mixed or redirected pipelines keep the `/tmp` path.
- Ctrl-C stops a running command on the USB, UART and telnet shells; keys typed meanwhile are kept for the
  next prompt. `g_shell` and `jtag_shell` have none: `kill <name>` from another shell still works.
- Launch memory (MEM-01, [ADR 008](docs/adr/008-memory-fragmentation.md) and
  [023](docs/adr/023-app-icon-assets.md) addenda): the CardPuter launcher starts again and
  `iconcache` runs on both boards. Every launch `ENOMEM` logs `alloc failed` with the
  source's largest free block and every launch logs `launch mem:`; relocations are read in
  1020 B chunks instead of one buffer per section; the exec pool reuses and coalesces freed
  extents; an app that declared a heap and cannot get its pool is refused instead of run
  without one; `iconcache` reports `unreadable` apps and exits non-zero on failures, with a
  26624 B heap; the launcher hands off to it when it cannot run beside it; `dbt system size`
  gates the boot set against `boards/<board>/ram_budget.yaml`, WiFi floor included. The
  launcher no longer starts `iconcache` when `/sd` is not mounted; the shell's `run` says
  it waits for the app; a failed `/tmp/.exec_args` write no longer leaves the previous
  command's arguments to the next bin. The launcher is slimmer: it keeps a directory index
  and a file name per app instead of a 288 B path (`.bss` -8160 B) and declares a 6144 B heap;
  the RAM gate models WiFi as boot-time init (S1) and as the launcher loading beside a running
  WiFi stack (S3), not as a launcher resident during WiFi init. `ram_budget.yaml` takes
  `known_shortfalls`: a row short for a tracked reason prints ⚠ with its reason and does not fail, and a
  stale entry asks to be removed. WiFi cannot start on `cardputer-full`, `-release` or `-net` until
  SHELL-SPAWN-01 (board 2026-12-15: 42012 free, 31744 largest, floor 55 KiB). ABI unchanged.

- `run -b <app> [args]` and a trailing `&` start an app in the background (SHELL-BG-01): the shell prints
  `[bg] <name>`, returns to the prompt and sets `$?`. Foreground `run` now behaves like a `/bin` command:
  its output reaches the shell, its arguments reach the app and `$?` is the app's exit code.
  `/dev/shellpipe` forwards only the writes of the task that holds the captured run, so a background
  app's output is dropped instead of leaking into another command. `iw` points at `run -b`. ABI unchanged.

- `kill <name>...` (PROC-01): stops running apps by the name `ps` shows, without relaunching them
  whatever their `restart:` policy (`start <name>` brings one back). Every profile that ships a
  shell, the recovery ones included, now lists `ps`, `kill`, `stop`, `services` and `start`, and
  `dbt system check` refuses a shell profile without `ps`, `kill`, `stop` or `services`. ABI
  unchanged.

- Recover a hung TinyUSB board from the PC (RESET-01): the CDC port answers a 1200-baud touch
  (DTR drop at exactly 1200 baud) with a reboot into ROM download mode, and 2400 baud with a plain
  reboot, from the TinyUSB task, so a blocked `usb_shell` no longer needs a battery pull or the
  buttons. New `dbt reboot [--download] [--port P]`; `dbt flash kernel` and `dbt system flash`
  now take a running DuneOS CDC board to download mode themselves (shell command first, then the
  touch) instead of refusing. New `apps/user/test_block` fixture. ABI unchanged.

- `dbt` writes the SD card over MTP, MSC or a mounted directory (DEPLOY-01): `deploy`, `flash sd`,
  `buildall` and `system deploy` take `--to <path>` and `--mtp [bus:devnum|serial]`, and with no
  target find the board, a DuneOS MSC drive, a volume holding `.dbt-deploy.json`, or `.duneos_sd`.
  libmtp is loaded through ctypes (no pip dependency; not on Windows). A file is replaced by
  delete then send, skipped when the `.dbt-deploy.json` kept on the card says it is unchanged
  (`--force` sends all), and every run prints sent, skipped and failed counts and exits non-zero on
  a failure. ABI unchanged.

- `sd` shell command (SDTOOL-01, [ADR 055 addendum](docs/adr/055-sd-card-administration.md)):
  `sd info`, `eject`, `remount`, `check` and `format [--label NAME] [--yes]` from any shell, with a
  message for every refusal and exit status 0, 1 (refused or failed) or 2 (usage, `format` without
  `--yes`). It ships in every CardPuter and T-Embed image, the recovery ones included. FORMAT now
  also works on a card that is present but cannot be mounted (reported as the new
  `SDCTL_STATE_UNMOUNTABLE`, which Settings shows and offers Remount and Format for); `sdctl_info_t`
  gains `cluster_bytes` in the former `reserved1` slot and FORMAT takes an optional label. ABI
  unchanged.

- Stable MTP handles, faster SendObject, MTP identity (MTP-02): the object table is now an index
  in `/data/.mtp/index` (a handle is never evicted nor reused in a boot, so `mtp-getfile` after
  a full enumeration and gvfs browsing no longer hit InvalidObjectHandle; a 64-record RAM store
  stands in when `/data` is absent), SendObject payload is written in 8 KiB aligned blocks
  (`CONFIG_DUNEOS_MTP_WRITE_BUF`) instead of unaligned 512-byte writes, and DeviceInfo advertises
  VendorExtensionID 6 with the USB manufacturer, product and serial so libmtp no longer takes the
  board for plain PTP. `CONFIG_DUNEOS_MTP_IDX_OBJECTS` sets the index capacity. ABI unchanged.

- Launcher wallpaper (SETTINGS-08): Settings → Wallpaper picks a `.dr` from
  `/sd/share/wallpapers/` (or "None"), saved as the `wallpaper` pref; the launcher streams it
  behind the carousel one row at a time, with no frame buffer, and falls back to the plain theme
  background when the file or the card is gone. `dbt system deploy` and `dbt release` convert
  `assets/wallpapers/*.png` to panel-sized `.dr` files on the SD card; one sample ships. New
  `sdk/ui/ui_wallpaper.c` and an optional background hook on `ui_carousel_t`. ABI unchanged.

- Backlight brightness (SETTINGS-04, [ADR 056](docs/adr/056-backlight-brightness.md)): the kernel
  node `/dev/backlight0` (FB permission, percent 0-100, `BACKLIGHT_GET_INFO`/`GET`/`SET`) owns the
  display's BL line on every board with a `bl_pin`, so a screen-off wake restores the level and a
  `/dev/gpiochip0` write to the pin no longer detaches the dimmer. `board.yaml`
  `display.backlight` picks `pwm` (LEDC behind a new `hal_pwm`, the CardPuter), `pulse` (AW9364 step
  counting, the T-Embed) or `switch`. Settings gets a Brightness entry that saves the `brightness`
  pref; splash re-applies it before the panel lights. ABI unchanged.

- Input preferences (SETTINGS-07): the `input.encoder_invert` and `input.long_ms` prefs flip
  the wheel direction (relative to the board's own) and set the long-press threshold of the
  keys that already have one (300-2000 ms). `duneos_input_open()` reads them, so every
  libinput app follows with no source edit; a missing or bad value keeps the board's
  behaviour. Settings → Input offers both where the board has a wheel or a long key. Apps
  that link `libinput_fd.c` now need FS_READ (`tvbgone` declares it). ABI unchanged.

### Changed

- `usb_shell` stack 20480 to 11264 B, so it fits the CardPuter app arena instead of spilling to the kernel
  heap; every shell declares `required_abi_version: 7`. `source` no longer nests and reads into a static buffer.
- A command's exec-args file is per child (`/tmp/.exec_args.<pid>`, served under the old name).
- A normal exit of a command logs at debug level, not as an error. The captured-run API stays exported for the
  QEMU payload; no shell calls it.

## [0.6.0]

Kernel ABI 6.

### Added

- `/board.info` grows (SETTINGS-03): `version:` (from `DUNEOS_VERSION_STRING`) and
  `sd_slot:`, `battery:`, `wifi:`, `backlight:` as `true`/`false`, written on every
  board, display-less ones included, from always-defined `DUNEOS_HAS_*` macros that
  bspgen generates. Settings 0.2.0 shows the kernel version, the PSRAM and the
  backlight, and tells "no hardware" (hidden) from "service off" and "no card".
  The text is built by a pure, header-only, host-tested `board_info.h`. ABI unchanged.
- Persisted preferences and a system-wide theme (SETTINGS-02): libdune's
  `duneos_pref_get()`/`duneos_pref_set()` keep `key: value` lines in
  `/data/settings/prefs` (atomic rewrite, `-ENODEV` and nothing written without
  `/data`). The `theme` pref is the system theme: every `sdk/ui` app starts on it
  (`dune` by default, no longer the old navy), the launcher, `iconcache` and `drview`
  follow it, and Settings gets a Theme panel that saves the choice through
  `ui_theme_save()` (Settings now declares FS_WRITE). ABI unchanged.
- Wall-clock time over SNTP (SETTINGS-06): `wifi_daemon` sets the clock after each connect and
  hourly, through a userspace SNTPv4 client (`<duneos/sntp.h>`, host-tested) and the new
  `settimeofday` export, gated by the new permission bit `DUNEOS_PERM_TIME` (ABI 6, additive). The
  status-bar clock and Settings → Time come alive once a network is up. The timezone preference
  stays open until SETTINGS-02 lands ([ADR 053](docs/adr/053-wall-clock-sntp-in-userspace.md)).
- SD card panel in Settings (SETTINGS-05, [ADR 055](docs/adr/055-sd-card-administration.md)): card
  info (state, name, size, free, FAT type, label, open files, USB), Eject, Remount and Format
  (behind a confirmation naming the size). Run-time administration is a `/dev/sdctl` node with
  four ioctls (`duneos/sd_ioctl.h`): opening it needs FS_READ, the actions FS_WRITE. An action is
  refused with `EBUSY` while a file or directory on `/sd` is open (a kernel-wide ledger fed by the
  app wrappers and the loader), while an MTP session is open (OpenSession answers `Device_Busy`
  during an action) and under `usb.msc`. None of them frees the SPI bus, so the T-Embed's display
  and CC1101 keep working. Settings 0.3.0 is the SD card panel. No export added, ABI unchanged.
- POSIX conformance inventory (POSIX-01): `dbt posix` generates
  `docs/dev/posix-conformance.md`, one row per interface of the target (IEEE 1003.13 PSE52,
  extended with BSD sockets and `posix_spawn`), from the export table, libdune and a recorded
  PicoLibc header probe (`dbt posix --probe` refreshes it with the Xtensa compiler). Provided,
  partial and absent counts per PSE51, PSE52, sockets and spawn; `dbt posix --check` and a test
  fail when the page is stale. Host-only, ABI unchanged.
- Port inventory (PORT-INV-01): `project/port-inventory.md` lists every ESP-IDF, FreeRTOS and
  Xtensa touchpoint in the kernel, SDK, libraries and dbt with its interface and what the ESP32-P4
  port must do; `dbt port-inventory` prints the live `path:line:kind` and `--check` gates the doc
  against the tree.
- SVG icons rendered once per theme and size, cached on the SD (ICONS-02): an app's icon is
  the manifest `icon_svg` (or an `icon.svg` beside `duneos.yaml`), a path-only SVG whose fills
  are theme roles. `dbt system deploy` and `dbt release` render
  `/sd/share/icons/<theme>/<size>/<name>.dr` for eleven themes (`dune` by default) with the
  device's own renderer; the new `iconcache` bin renders what is missing on the device, never
  while the USB host owns the card. The carousel blits 1:1 and no longer scales. Flash keeps
  only `application.dr` per size. ABI unchanged. This removes the 48x48 `icon.png` to
  `icon.dr` conversion, the per-app `<name>.dr` next to a `.dap` and the `cat_<slug>.dr`
  icons in flash.
- Icon renderer prototype (ICONS-03): a path-only SVG parser and a trimmed, single-precision
  nanosvg rasterizer under `tools/iconproto/` and `third_party/nanosvg/`, with a host harness
  that writes the style-B launcher icons and carousels as PNGs. Host-only; the launcher is
  unchanged ([docs](project/icon-renderer-prototype.md)).
- Watchdog reboot (BRICK-01): a hung board now reboots itself. The task
  watchdog panics (`CONFIG_ESP_TASK_WDT_PANIC`), the interrupt watchdog and
  print-and-reboot are explicit, and no board can override them. An app that
  spins past 5 s without `wdt_timeout_ms` reboots the board. The next boot logs
  `previous reset: task watchdog` (or `interrupt watchdog`, `panic`).
- `dbt system check`, `build` and `flash` refuse a TinyUSB profile that leaves no
  software path to ROM download mode (`usb_shell` with `restart: always` in
  `init_flash`, `reboot` in `apps_flash`).
- Kernel liveness sections (BRICK-01): one SD command (which covers FatFS, app
  I/O and the USB MSC sectors) or one CDC TX flush that makes no progress for
  its own 5 s budget reboots the board and the next boot names the section.
- `apps/user/test_hang`: reboots the board by design, for the board run.
- "If the board seems frozen" in the flashing guide.
- USB mass-storage sectors are bounded (USB-04): a sector transfer waits at most 1 s for
  the SD card and answers the host with a SCSI CHECK CONDITION on a timeout or an SD error
  (a failed write reaches the host on that command, not only the log); device-side SD
  commands fail (as `EIO`, not yet `-EBUSY`: the app-facing wrappers are outside USB-04's
  scope, open item in ROADMAP) from the host's first sector transfer until the bus is
  unconfigured (an eject is not seen). Shared with the CardPuter.

- MTP file transfer (SD-BUSY-01): a responder in the kernel USB driver (`mtp.c`, host-tested) lets
  the PC list, read, write and delete files on `/sd` by object while the board keeps using the
  card. Not yet run on a target; board run pending ([docs](docs/dev/usb-mtp.md),
  [ADR 052](docs/adr/052-usb-file-transfer-is-mtp-not-msc.md)).

### Changed

- `.dap` files are stripped after the link (`dbt build`): `.xt.prop`, `.xt.lit`, `.xtensa.info`,
  `.comment`, their relocations and the local symbols no relocation names are removed, none of
  which the loader reads. Apps are about a third smaller, which brings the CardPuter flash image
  back under the `dbt system size` margin. ABI unchanged.

- USB file transfer is MTP, not MSC (SD-BUSY-01): both boards declare `usb.mtp` in `board.yaml`
  and the card no longer appears as a disk on the PC (Windows and Linux open MTP natively, macOS
  needs a client such as OpenMTP). `usb.msc` stays as an explicit option, exclusive with `usb.mtp`;
  with it the board cannot use `/sd` while the PC holds the medium.
- The release ships the whole SD tree (RELEASE-04): `duneos-<board>-v<version>-sd.zip`
  replaces the apps-only zip and holds the apps, `share/icons` and `etc/` (the splash logo), members
  at the card root. `dbt system deploy` builds the same tree on the PC, converts the
  `etc/` PNGs there, and copies it; a card that drops mid-copy gives one error line
  naming the file, not a traceback.
- The T-Embed shows its SD card to the PC as a USB drive by default (USB-04): it runs
  TinyUSB OTG with `usb_shell` on the CDC port, and has no USB-Serial-JTAG auto-reset any
  more. Enter download mode with `reboot download` or by holding the knob at reset. All
  four `t-embed-*` profiles start `usb_shell`. Board run pending.
- The SD command timeout is 2 s (was 5 s for a write): sdspi's busy poll spins without
  yielding and a 5 s spin would trip the task watchdog.

- `cardputer-recovery` also stages `reboot`.
- The web flash page is one compact form: board, version and install mode
  selectors, one install button. Every published release is flashable, not only
  the newest.

## [0.5.0] - 2026-12-14

First versioned baseline: kernel ABI 5.

### Added

- `dbt release --profile <p>`: merged flash image, ESP Web Tools `manifest.json`
  (full install, erases) and `manifest-update.json` (update, keeps `/data`), `.dap`
  catalogue (`apps/index.json`, `apps/index.md`), `apps.zip` to unzip at the SD
  root, and `SHA256SUMS` for one board. `--check-only` checks the tag without
  building.
- Tag-triggered release workflow (`.github/workflows/release.yml`): a `v*` tag
  builds both release profiles and publishes a GitHub Release, a pre-release
  while the major version is 0.
- Web flasher on the documentation site ("Flash from your browser", Chromium
  only), full install or update, fed by the newest release at every docs deploy.
- `cardputer-release` and `t-embed-release` profiles: flash-minimal images.
- Optional `description` field in `duneos.yaml` (dbt-only, not embedded in the
  binary); every catalogued app carries one.

- ET_REL loader for `.dap` applications, per-app permissions and heap pools.
- Declarative boards (`board.yaml` → generated C header and Kconfig fragment).
- Boards: M5Stack CardPuter, LilyGo T-Embed CC1101, ESP32-S3-DevKitC and others.
- `dbt` build tool: apps, system images from profiles, QEMU smoke bench.
- SDK: graphics, input intents, UI toolkit, sensors, audio, radio and NFC drivers.

### Changed

- TLSF-03: PSRAM boards carve the captured-run pool too (32 KiB from PSRAM,
  `CONFIG_DUNEOS_CAPTURED_POOL_KB` defaults to 32 with `SPIRAM`), so a leaking
  captured app no longer loses PSRAM on every run. The CardPuter keeps its 8 KiB
  arena pool. A captured app that needs more than 32 KiB declares `heap_size`.

### Fixed

- DBT-SDKCONFIG-02: a changed Kconfig default reaches an existing build tree with
  no manual clean. `dbt` (CLI and `dbt tui`) runs every ESP-IDF command with
  `KCONFIG_DEFAULTS_POLICY=kconfig`, so a cached `# default:` entry (the TMPFS
  reserve stuck at 8 KiB instead of 32) follows the source; values set in
  menuconfig are kept.
- SUP-03 (restart keeps the arena): a service with `restart: always` no longer loses its
  20 KiB task stack to the kernel heap on relaunch (free RAM fell by ~22 KB and `/tmp`
  filled). The supervisor keeps the stack across the relaunch, and an app-arena fallback
  of 4 KiB or more logs one warning with its size.
- TMPFS-03: `ls /tmp` and `find /tmp` list every file (the directory context of tmpfs
  did not begin with a `DIR`, so ESP-IDF overwrote its cursor), and the shell's
  `run <name>` searches `/bin`, `/sd/bin` then `/sd/apps` instead of `/sd/apps` only,
  so `run test_crash` works on a board whose SD card holds no apps.
- LOADER-01: the loader refuses an app that imports a symbol the kernel does not
  export (`-ENOENT`) or exports behind a permission bit its manifest lacks
  (`-EACCES`), every name logged, instead of relocating it to address 0, and
  `dbt build` fails on the same condition. `wifi_daemon` no longer calls the
  unexported `strpbrk` (`known_yaml_serialize` used to crash when saving a network). The gate also found
  `ir_remote` (`strcasecmp`), `nfc_bridge` (`fprintf`/`stderr`) and `sdk/radio/sub_file.c`
  (`memchr`), now rewritten on exported calls.
- A failed pipe or redirect into `/tmp` no longer leaves the shell unable to load a
  command (TMPFS-02): the pipeline stops at the failed write and removes its
  scratch files, a failed `>` into `/tmp` removes the partial file and a failed `>>`
  cuts it back, and `CONFIG_DUNEOS_TMPFS_RESERVE_KB` defaults to 32 so the largest
  `/bin` command (`iw`) still loads after `/tmp` fills up. On the CardPuter the largest pipe is about 24 KB.

- `/tmp` files grow in 2 KiB chunks instead of one contiguous realloc (TMPFS-01), so
  a pipe larger than the CardPuter's largest free block (about 31 KiB) no longer
  stops short; a write refused for lack of memory (`ENOSPC`, floor
  `CONFIG_DUNEOS_TMPFS_RESERVE_KB`) makes `cat` and the shell's `>` report an
  error instead of silently truncating.

- `dbt flash kernel` and `dbt system flash` resolve the serial port the same way,
  once per command: a stale `.duneos_port` (the ACM number changes after
  `reboot download`) is replaced by the attached ROM download device, which gets
  the no-reset flags on every esptool call; a board still running DuneOS is told
  to `reboot download`; two candidates are refused. `flash kernel` gains `--port`.
- DBT-FLASH-02: a configured port that is a listed, running DuneOS CDC is refused,
  never swapped for another attached board (a CardPuter image could have been written
  to a T-Embed); a CDC plus a JTAG board with no configured port is refused as
  ambiguous. `system flash` waits for a ROM download port to re-enumerate between the
  staleness read and the write instead of failing with "No such file or directory".
- Captured runs no longer lose stdout after some runs or a shell restart (SHELL-02):
  fd 1 is bound once to `/dev/shellpipe` instead of being closed and reopened after
  every run, fds a captured app leaves open are closed when its run ends,
  `shell_open_above_stdio()` never returns fd 0-2, and `exit` closes the shell's
  console.
- CardPuter: `main_task_stack` raised from 4608 to 5120 B (5632 B real). The 2026-12-13
  board run measured the boot stack at 732 B free, below the 844 B floor; it now has
  1244 B at the same peak. Costs 512 B of internal DRAM. A new test holds every board
  declaring `main_task_stack` to the floor.

