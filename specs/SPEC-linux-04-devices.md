# SPEC — LINUX-04: /dev nodes and ioctls follow Linux (ADR 019), with a minimal Linux-shaped attribute tree

Status: APPROVED (owner 2026-12-22)
Verified: factory-run-20261223-000457 (board runs and the owner session of "Delivered when" still open)
Blocking questions: Q1
Files scope: kernel/duneos_kernel/src/klog_ring.h, kernel/duneos_kernel/src/klog.c, kernel/duneos_kernel/src/drivers/net/netdev_ioctl.c, kernel/duneos_kernel/include/duneos/ambient.h, kernel/duneos_kernel/include/duneos/dev_driver.h, kernel/duneos_kernel/include/duneos/termios*.h, libdune/include/**, profiles/**, boards/m5stack-cardputer/board.yaml (comments only), project/port-inventory.md, CLAUDE.md, boards/*/ram_budget.yaml, kernel/duneos_kernel/include/duneos/gpio_ioctl.h, kernel/duneos_kernel/include/duneos/battery_ioctl.h, kernel/duneos_kernel/include/duneos/backlight_ioctl.h, kernel/duneos_kernel/include/duneos/sd_ioctl.h, kernel/duneos_kernel/include/duneos/klog.h, kernel/duneos_kernel/include/duneos/net.h, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/include/duneos/fs_perm.h, kernel/duneos_kernel/include/duneos/vfs_mount.h, kernel/duneos_kernel/src/drivers/gpio/**, kernel/duneos_kernel/src/drivers/battery/**, kernel/duneos_kernel/src/drivers/backlight/**, kernel/duneos_kernel/src/drivers/drv_klog.c, kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc.c, kernel/duneos_kernel/src/drivers/usb/drv_usb.c, kernel/duneos_kernel/src/drivers/storage/**, kernel/duneos_kernel/src/vfs/**, kernel/duneos_kernel/src/vfs_dev.c, kernel/duneos_kernel/src/fs_perm.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, apps/system/**, apps/user/**, sdk/**, libdune/src/**, tools/dbt/**, tests/host/**, tests/board/linux-04-devices.yaml, docs/**, ROADMAP.md, CHANGELOG.md, .github/workflows/ci.yml
Depends on:
- Q1 answered by the owner. It is a structural choice (a new kernel pseudo-filesystem), which needs owner validation.
- LINUX-01 (stderr, exit statuses).
- LINUX-03 if battery state moves to `/run` first; otherwise this spec edits `/tmp/battery` readers itself.
- NET-CORE-02a owns `/dev/eth0` (`ETH_GET_*`, audit #15) and Ethernet link attributes. This spec does not touch them; it references them.

Delivered when: the verifier approves AND the orchestrator has run `tests/board/linux-04-devices.yaml` green on the CardPuter (USB 3-2: keyboard matrix over GPIO, ADC battery, backlight, CDC console), the T-Embed (USB 3-4: buttons, display, BQ27220 through battery_daemon, CDC), the M5Stack Core (CP2104: buttons, display) and the Guition (3-1: backlight, display). It also needs 3 cold boots per board with no overflow or watchdog record (LEG-37: every display app, the keyboard and the console node change), and a human check of keyboard, display and backlight on each board, batched into one session.

## Context

ADR 019: when a Linux interface exists, the device interface copies its structs, ioctl numbers and model, and each deviation is named in its header. ADR 005:38 reserves `/sys` for "Linux-style sysfs" knobs, and ADR 021:16 records that "DuneOS has no sysfs". Re-verified on origin/main e03ad620:

- **GPIO.**
  - `gpio_ioctl.h:25-30` defines bare `GPIOCHIP_GET_INFO`/`SET_DIR`/`GET_VALUE`/`SET_VALUE`/`SET_PULL`/`SET_IRQ` = 0x01-0x06 on `gpio_req_t {line,dir,val,pull}`.
  - ADR 019's table marks only events "done", with "the broader gpiod line-request model a later refinement".
  - Consumers: bin/gpio, btn_gpio, kb_iomatrix (the CardPuter keyboard), sdk/display/libst7789.c (every SPI display app), sdk/radio/libcc1101.c, sdk/nfc/libpn532.c, apps/user/test_audio, drv_gpio and the SX1509/PCF8574 gpiochips, and tests/host/test_btn_gpio_pullup.c.
- **Battery.**
  - `/dev/battery0` with `BATTERY_GET_INFO` (battery_ioctl.h:6,21-31: mV, %, status 0/1/2) exists only on ADC boards (drv_battery_adc_simple: the CardPuter).
  - On the T-Embed (BQ27220) the userspace `battery_daemon` publishes `/tmp/battery`, and battery_pub copies `/dev/battery0` to the same file.
  - Linux's interface is the power_supply class: `/sys/class/power_supply/<n>/{status,capacity,voltage_now (uV),present,type}` as text.
- **Backlight.** `/dev/backlight0` with `BACKLIGHT_GET`/`SET` in percent 0-100 (backlight_ioctl.h:6,17-25). Linux's interface is `/sys/class/backlight/<n>/{brightness,max_brightness,actual_brightness}`. Consumers: settings, sdk/display/backlight.c and test_fb.
- **Kernel log.** `/dev/klog` (drv_klog.c:91, klog.h:60): writes already follow `/dev/kmsg` semantics; reads return plain text. Linux's `/dev/kmsg` read returns `pri,seq,ts_us,-;text` records. Writers: bala_safe, bala, bala_leds, logd, the qemu_* apps and test_posix_signals.
- **USB console.** The CDC-ACM console is `/dev/ttyUSB0` (drv_usb_cdc.c:232). On Linux, `ttyUSB*` is a USB-serial converter; a device-side CDC-ACM port is `ttyGS0` (gadget). Users: usb_shell, nfc_bridge, shell_core, fs_perm.c:91 (`numbered("ttyUSB")`), termios.h and the termios tests, tools/dbt/capabilities.py:115,264, and docs. Audit addition: the `--usb /dev/ttyUSB0` in `tests/board/*.yaml` is the PC's serial device (M5Stack Core over CP2104), not this node; it must not be renamed.
- **Default route.** `DUNEOS_SIOCGDEFROUTE` (net.h; netdev_ioctl.c; ifconfig.c:164) is a private ioctl for the default route. Linux reads `/proc/net/route` or netlink `RTM_GETROUTE`.
- **SD administration.** `/dev/sdctl` with `SDCTL_EJECT/REMOUNT/FORMAT` (sd_ioctl.h:27-30) and the `sd` command (ADR 055). Linux's command shape is `umount`/`mount`/`mkfs.vfat -n LABEL`. No block-device node is exposed to apps.
- **ABI.** ADR 019's Consequences says a device-protocol change "does not necessarily bump `DUNEOS_ABI_VERSION`". CLAUDE.md requires a bump for an ABI struct change. Note: a bump does not refuse old apps (the loader refuses only `required_abi_version > DUNEOS_ABI_VERSION`); it refuses new apps on old kernels.
- **Mounts.** The native VFS has a static mount table of 12 (`DUNEOS_VFS_MOUNT_MAX`, vfs_mount.h:16) and one global 64-entry fd table (ADR 062 §1, ~1.1 KiB already resident).

## Scope

1. **Attribute tree (Q1, blocking).**
   - Under the recommended option A, a read-mostly kernel pseudo-filesystem serves `/sys/class/power_supply/<n>/` and `/sys/class/backlight/<n>/`.
   - Its node table is const (flash). Values are rendered as text into the reader's buffer at `read()`, and the only state is per open.
   - Its rows in `fs_perm.c`: `power_supply` needs BATTERY to read; `backlight` needs FB to read and FB|FS_WRITE to write `brightness`. Any other path is refused (ADR 047 fail-closed).
   - It gets a row in ADR 047's table and in `test_dev_nodes` (tests/host/test_fs_perm.c).
   - Measured RAM cost: AC2.
2. **GPIO v2 character device.** `gpio_ioctl.h` provides Linux's `<linux/gpio.h>` v2 uAPI with Linux's numbers and layouts:
   - `GPIO_GET_CHIPINFO_IOCTL`;
   - `GPIO_V2_GET_LINEINFO_IOCTL`;
   - `GPIO_V2_GET_LINE_IOCTL`, which returns a line-request fd in `req.fd`;
   - `GPIO_V2_LINE_SET_CONFIG_IOCTL`, `GPIO_V2_LINE_GET_VALUES_IOCTL` and `GPIO_V2_LINE_SET_VALUES_IOCTL`;
   - flags `INPUT`, `OUTPUT`, `ACTIVE_LOW`, `BIAS_PULL_UP`/`PULL_DOWN`/`DISABLED` and `EDGE_RISING`/`FALLING`;
   - edge events read from the line fd as `struct gpio_v2_line_event`.

   Every consumer listed in Context migrates in the same change, and the old 0x01-0x06 ioctls and structs are removed (ADR 019's SPI precedent: no compatibility period; Q2). Named deviations go in the header: no anon_inode (the line fd is an fd of the global table), no debounce, and whatever event timestamp clock the HAL gives (Q3).
3. **power_supply.**
   - `/sys/class/power_supply/battery/` (Q4) holds:
     - `type` (`Battery`);
     - `status` (`Charging`, `Discharging`, `Full` or `Unknown`);
     - `capacity` (0-100);
     - `voltage_now` (µV);
     - `present` (0/1).
   - On ADC boards the kernel driver fills it. On gauge boards `battery_daemon` fills it (Q5).
   - `/dev/battery0` and `BATTERY_GET_INFO` are removed.
   - The readers (bin/battery, battery_pub, the status bar, `/tmp/battery` or LINUX-03's `/run/battery`) move to the attributes, or are deleted where the attribute replaces them.
4. **backlight.**
   - `/sys/class/backlight/backlight0/` holds `brightness` (read/write), `max_brightness` and `actual_brightness`, in raw units with `max_brightness` = 100 (Q6).
   - `/dev/backlight0` and its ioctls are removed.
   - sdk/display/backlight.c, settings and test_fb move.
5. **`/dev/klog` becomes `/dev/kmsg`.**
   - Writes keep their semantics (`<N>text`).
   - Reads return Linux records `pri,seq,ts_us,-;text\n`, one per `read()`, and `lseek(SEEK_END)` / `SEEK_DATA` behave as Linux's.
   - `/dev/klog` remains, unchanged, for one tagged release (Q7).
   - The `klog` command keeps its output format, which the `dbt shell` `klog` step parses.
6. **CDC console naming.**
   - The CDC-ACM node becomes `/dev/ttyGS0` (Q8).
   - `/dev/ttyUSB0` remains as an alias for one tagged release.
   - Kconfig help, capabilities.py, fs_perm (`ttyGS` row), termios.h deviations, usb_shell, nfc_bridge and docs move.
7. **Default route.**
   - If Q1 picks option A, `DUNEOS_SIOCGDEFROUTE` stays, recorded in ADR 019's table as a named extension, with its reason (no `/proc/net/route`, no netlink).
   - Option B replaces it with `/proc/net/route`, read by `route -n` (LINUX-02) and `ifconfig`.
8. **SD administration CLI.**
   - `/dev/sdctl` stays, recorded in ADR 019 as a named deviation (no block-device node is exposed to apps; Linux's eject/remount/format are spread over the block layer).
   - New bins with Linux's command shape:
     - `mount` with no operand lists mounts as `<fs> on <dir> type <type> (rw)`;
     - `mount /sd` remounts;
     - `umount /sd` ejects;
     - `mkfs.vfat [-n LABEL] /dev/mmcblk0p1` formats. That device name is the only accepted operand (named deviation, Q9).
   - `sd` stays through LINUX-01's rename file as `sd eject` → `umount /sd` and the other verbs, with a hint, for one release.
9. **ADR 019 update.**
   - The rollout table gets rows for GPIO v2, power_supply, backlight, kmsg, ttyGS0, the default-route extension, sdctl, and NET-CORE-02a's `/dev/eth0` decision as a reference.
   - A new ADR or an ADR 019 addendum (Q1) records the attribute tree and its RAM cost.
   - ADR 005 `/sys`, ADR 021 ("DuneOS has no sysfs"), ADR 027, ADR 055 and ADR 056 get addenda.
   - Per CLAUDE.md's "correct everywhere": every claim of "no sysfs" in docs is fixed.
10. **ABI.**
    - `DUNEOS_ABI_VERSION` is bumped to the next free number at merge, with a comment listing the removed ioctls and nodes (Q2).
    - docs/dev/abi.md says that apps built against the old interfaces must be rebuilt, because the loader will not refuse them.

**Builder rules.**
- **Git:**
  - Never `git reset`, `git restore`, `git checkout -- <path>`, `git stash`, `git worktree remove` or `git commit --amend`.
  - Never commit or restore `dependencies.lock`.
  - Every cycle runs `--no-ship`.
  - Commit before running the tests that read the git index.
- **Docs:** `docs/` is product documentation (no ticket IDs, phases or board runs).
- **Disk:** no worktree or build under `/tmp`.
- **Secrets:** never print a WiFi secret.
- **Generated files:** never hand-edit bspgen-generated files. If a node needs a board fact, fix `board.yaml`/bspgen and regenerate.

## Acceptance criteria

- [ ] AC1 — **Attribute tree, host side.** `tests/host/test_sysattr.c`, run by `make -C tests/host test`, mounts the pseudo-filesystem over host stubs and asserts:
  - `capacity` reads `87\n` for a stub at 87%;
  - `voltage_now` reads `3912000\n` for 3912 mV;
  - `status` reads `Charging\n`;
  - writing `40\n` to `brightness` calls the backlight stub with 40, and `120` gives `EINVAL`;
  - writing `capacity` gives `EACCES`/`EPERM`;
  - `opendir("/sys/class/power_supply")` lists `battery`;
  - an unknown path is `ENOENT`.

  `tests/host/test_fs_perm.c` asserts the BATTERY/FB rows and fail-closed for any other `/sys` path.
- [ ] AC2 — **RAM measurement.**
  - On the CardPuter kernel build, the internal-RAM delta (`.data` + `.bss` + `.dram0` per `xtensa-esp32s3-elf-size -A` of the kernel ELF, before vs after) caused by the attribute tree is ≤ 512 B.
  - It is recorded with the measured number in the ADR of Scope 9.
  - `python3 tools/dbt.py system size --profile <p>` exits 0 for every cardputer-*, t-embed-*, m5stack-core-* and guition-* profile, with `ram_budget.yaml` unchanged.
- [ ] AC3 — **GPIO v2 numbers.** `tests/host/test_gpio_v2_abi.c` asserts that `sizeof` and `offsetof` of `struct gpiochip_info`, `gpio_v2_line_request`, `gpio_v2_line_config`, `gpio_v2_line_values`, `gpio_v2_line_info` and `gpio_v2_line_event`, and each ioctl number, equal Linux's values (constants transcribed from `<linux/gpio.h>` in the test, with the Linux version cited).
- [ ] AC4 — **GPIO v2 behaviour.** `tests/host/test_gpio_v2.c` over the drv_gpio host stub asserts:
  - a request of 2 output lines gives an fd ≥ 0;
  - `SET_VALUES` with mask 0b11, bits 0b01 drives line 0 high and line 1 low;
  - an `EDGE_FALLING` input produces one `gpio_v2_line_event` with `id == GPIO_V2_LINE_EVENT_FALLING_EDGE` on `read()` of the line fd;
  - closing the line fd releases the lines (a second request succeeds);
  - the old `GPIOCHIP_SET_VALUE` number gives `-ENOTTY`.

  `tests/host/test_btn_gpio_pullup.c` passes, migrated.
- [ ] AC5 — **No old GPIO names.** tools/dbt/tests/test_linux04_no_old_ioctls.py, reading the git index, fails on any use outside the compatibility map of:
  - `GPIOCHIP_SET_DIR`, `GPIOCHIP_GET_VALUE`, `GPIOCHIP_SET_VALUE`, `GPIOCHIP_SET_PULL` or `GPIOCHIP_SET_IRQ`;
  - `gpio_req_t`;
  - `BATTERY_GET_INFO`, `/dev/battery0`;
  - `BACKLIGHT_GET`/`SET`, `/dev/backlight0`.
- [ ] AC6 — **kmsg.** `tests/host/test_kmsg.c` asserts that a written `<3>boom` produces a read record matching `^3,[0-9]+,[0-9]+,-;boom\n$`, sequence numbers increase by 1, a reader opened after N records and `lseek(SEEK_END)` reads only newer ones, and `/dev/klog` reads still return today's plain text. tools/dbt/tests/test_shell_klog.py passes unchanged.
- [ ] AC7 — **Console naming.** `tests/host/test_fs_perm.c` maps `ttyGS0` and `ttyUSB0` to UART. tools/dbt/tests/test_devfs_rows.py and test_devfs_table_fits.py pass with the aliases counted. A pytest asserts that `tests/board/*.yaml` `--usb` host paths are untouched.
- [ ] AC8 — **SD CLI.** `tests/host/test_sd_cli.c` (or the existing `test_sd_admin.c`, extended) asserts:
  - `umount /sd` issues `SDCTL_EJECT`;
  - `mount /sd` issues `SDCTL_REMOUNT`;
  - `mkfs.vfat -n DUNE /dev/mmcblk0p1` issues `SDCTL_FORMAT` with `DUNE`;
  - `mkfs.vfat /dev/sda1` is refused with status 1;
  - `mount` with no operand prints `vfat on /sd type vfat (rw)` when mounted.
- [ ] AC9 — **Default route.** Under option A, ADR 019's table has a `DUNEOS_SIOCGDEFROUTE` row with a reason. Under option B, `tests/host/test_proc_net_route.c` asserts the Linux header line and a little-endian hex row for 192.168.1.1 via wlan0.
- [ ] AC10 — **Gates.**
  - `python3 tools/dbt.py test` is green.
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for the CardPuter, the T-Embed, the M5Stack Core and the Guition.
  - `python3 tools/dbt.py buildall` passes.
  - `abi.h` carries the next free `DUNEOS_ABI_VERSION` with its comment.
- [ ] AC11 — **Board script.** `tests/board/linux-04-devices.yaml` checks:
  - `cat /sys/class/power_supply/battery/capacity` gives a 0-100 integer (CardPuter and T-Embed);
  - `cat /sys/class/backlight/backlight0/max_brightness` gives `100`;
  - after `echo 30 > /sys/class/backlight/backlight0/brightness`, `cat .../actual_brightness` gives `30`;
  - `ls /dev` lists `ttyGS0` and `kmsg` (on CDC boards);
  - `mount` lists `/sd`;
  - `gpio` (migrated) toggles a free bench pin;
  - `klog` shows no new alert;
  - display apps start and draw (human check);
  - the CardPuter keyboard types and latches modifiers (human check).

## Out of scope

- **`/dev/eth0`, `ETH_GET_*` and Ethernet link attributes:** NET-CORE-02a.
- **Other device interfaces:**
  - input evdev drift E1-E8 and fbdev F1-F6 (ADR 019's table, "later");
  - `/dev/uinput`;
  - PWM (ADR 021);
  - `/sys/class/net`, `/sys/class/leds` and LED triggers (ADR 081).
- **Renaming the `gpio`/`battery` commands** to `gpioget`/`gpioset`/upower-like tools (ADR 083 debt): the bins only migrate to the new interfaces here.
- **Out of reach on this hardware:** a block-device node for the SD card, and per-slot fd tables.
- **Files and areas this spec does not touch:**
  - bspgen-generated files and `dependencies.lock`;
  - `arch/**`, except if a HAL call is needed for a GPIO v2 flag (then stop and report: no file outside Files scope).

## Risks

- **Stack and RAM.**
  - `struct gpio_v2_line_request` is 592 B in Linux's layout. Allocated on a task stack in libst7789's init, kb_iomatrix or btn_gpio, it can overflow a tight stack (LEG-37's lesson: the symptom is heap corruption, never a stack report). Request structs go on the heap or in a static of a spawned app, never on a captured run's stack.
  - Each line request takes one of the 64 global fds; count the fds held per board in the board run.
- **The display and keyboard paths.** libst7789 toggles DC/RST through GPIO on every frame setup. A slower v2 path (fd lookup, mask handling) can cost frame time. Measure the gfx_demo frame time before and after on the CardPuter and the T-Embed and record it in the PR.
- **Power-supply data from userspace.** On gauge boards the attribute is written by `battery_daemon`, a named deviation from Linux, where the kernel driver owns it. Writing it needs BATTERY|FS_WRITE, so a misbehaving app with those bits can fake the battery level.
- **ABI.**
  - Removed ioctls break out-of-tree apps silently, since the loader does not refuse older apps (Context).
  - The ABI bump takes the next free number at merge (main 16; PWR-03 and BALA-03 are at 17; NET-SVC-01 plans 17).
  - CHANGELOG.md must list every removed interface.
- **devfs table.** The aliases (`klog`, `ttyUSB0`) consume devfs registrations; tools/dbt/tests/test_devfs_table_fits.py is the guard.
- **Hard-Won Lessons that apply:**
  - every new `/sys` path needs an fs_perm row, or every app is refused it;
  - a `#if CONFIG_*`-guarded check can compile to nothing: objdump the shipped build for the permission check;
  - never call the heap from an IRAM ISR (the GPIO edge path, RAM-02, test_ram02_static_ram.py).

## Open questions

- Q1 — (blocking: a new kernel structure needs owner approval) The Linux face for battery and backlight?
  - A. A minimal `/sys` pseudo-filesystem serving only `power_supply` and `backlight`. Estimated ≤ 128 B of internal RAM: one entry of the existing static mount table, a const node table in flash, a few bytes per open file. The ceiling is 512 B, measured by AC2. Kernel flash grows by about 2-3 KiB.
  - B. Option A plus `/proc` with `net/route`, `meminfo` and `mounts`. That replaces `DUNEOS_SIOCGDEFROUTE` and gives LINUX-02's `free`/`df` a Linux source. Estimated about the same RAM, plus about 2-4 KiB more kernel flash and more surface to keep exact.
  - C. No tree. Keep `/dev/battery0` and `/dev/backlight0` with power_supply-named fields and units in their ioctl structs, recorded as named deviations in ADR 019.

  Default (if the owner delegates): A. ADR 005 already reserves `/sys`, it is the interface Linux users and tools expect, and its cost is bounded and measured. `/proc` can follow when a consumer needs more than the route.
- Q2 — Remove the old GPIO/battery/backlight ioctls in the same change, or keep them one release?
  Default: remove them in the same change, as ADR 019 did for SPI ("no compatibility period"). In-tree consumers migrate together, and CHANGELOG.md lists the break. Node aliases (Q7, Q8) are the only kept names, because scripts and profiles name them.
- Q3 — GPIO v2 event timestamps: `CLOCK_MONOTONIC` ns from `duneos_hal_monotonic_us() * 1000`, or the HAL's ISR timestamp?
  Default: monotonic µs × 1000, a named precision deviation in the header. Linux's default clock is monotonic.
- Q4 — power_supply node name: `battery` (Android, many embedded boards) or `BAT0` (laptops)?
  Default: `battery`.
- Q5 — On gauge boards (BQ27220 on the T-Embed, IP5306 on the M5Stack Core), who fills the attributes?
  Default: the gauge daemon writes them through the tree (BATTERY|FS_WRITE). It is a named deviation: Linux's kernel driver owns them, but DuneOS gauges are userspace libraries by design (CLAUDE.md "Adding a battery backend"). `/tmp/battery` (or `/run/battery`) is retired.
- Q6 — `max_brightness`: 100 (today's percent, so settings keep their meaning) or the PWM's raw resolution?
  Default: 100, the same unit as today, which is still Linux-shaped: Linux leaves `max_brightness` per driver.
- Q7 — `/dev/klog` after the rename: alias for one release, or removed at once?
  Default: kept one tagged release with today's read format, then removed (a ROADMAP row). bala_safe and other writers move to `/dev/kmsg` in this change.
- Q8 — CDC-ACM node: `ttyGS0` (the gadget side, which is what the board is) or `ttyACM0` (the host side's name)?
  Default: `ttyGS0`, the name Linux gives the device-side port. `/dev/ttyUSB0` is kept as an alias for one release.
- Q9 — `mkfs.vfat` confirmation: none (Linux), or keep `sd format`'s `--yes`?
  Default: none, as Linux. The operand must be exactly `/dev/mmcblk0p1` and the card must be unmounted first (`umount /sd`), as Linux requires. Both are documented.

SPEC_TEXTS_END

## Decisions (2026-12-22)
- Q1 (owner): B. A minimal /sys (power_supply, backlight) plus /proc with meminfo, mounts, net/route and /proc/<pid>/status for LINUX-02; DUNEOS_SIOCGDEFROUTE replaced by /proc/net/route. RAM measured (AC2 ceiling applies to the pair).
- Q7/Q8 (owner, 'removed straight away'): no aliases. /dev/klog becomes /dev/kmsg and /dev/ttyUSB0 becomes /dev/ttyGS0 in the same change, every in-tree user migrated. Do not rename the PC-side `/dev/ttyUSB0` in tests/board (the M5's CP2104).
- Other defaults kept (Q2-Q6, Q9).
- Builders never run git reset/restore/checkout -- <path>/stash/worktree remove/commit --amend; never commit or restore dependencies.lock; board runs are the orchestrator's. ABI: take the next free number at merge (PWR-03, BALA-03, NET-SVC-01, NET-CORE-02a also bump it).

## Orchestrator review of round 1 (2026-12-22)
The first run stopped on a scope drift (klog_ring.h); the scope is widened above to the paths the work needs. Resume from the staged work. Rulings on its departures:
- `max_brightness` 1 on an on/off panel, 100 on a dimmable one: accepted (Linux leaves it per driver).
- `/dev/kmsg`: the timestamp field must be the real monotonic µs (Linux format `prio,seq,usec,flags;msg`), and a read that has caught up must block (or return EAGAIN with O_NONBLOCK), as Linux does. Fix.
- `battery_pub` deletion and the BATTERY bit on manifests: the verifier checks that nothing still needs `battery_pub` (profiles, init.yaml, docs, tests) and that every manifest gaining BATTERY reads the battery.
- `CLAUDE.md` and `ram_budget.yaml`: update every mention of `/dev/klog`, `/dev/ttyUSB0` (device side), `/tmp/battery` and `battery_pub` (CLAUDE.md lesson: correct a claim everywhere).
- `system size` stage shortfall on `cardputer-release`/`cardputer-full` (2288 B in launcher + iconcache): must be resolved or explained by a measured cause before approval; the CardPuter RAM is the priority.
- Build the T-Embed, M5Stack Core and Guition kernels too, by passing the board without editing `.duneos_board` if dbt allows it; otherwise report and leave it to the orchestrator.

## Orchestrator rulings after round 2 (2026-12-22)
- The scratch worktree `.harness/tmp/base` stays until the owner removes it; never create another worktree, never try to remove one.
- CardPuter exec pool: the launcher grew 716 B in this change and the launcher+iconcache stage shortfall went from 1844 B to 2280 B. Remove this change's growth (the 716 B) or offset it in the launcher path; RAM is the priority. Record the before/after figures.
- `/sys` and `/proc` read permission: pending an owner decision; keep the current model (device bit to read) until it comes.
- **Owner decision 2026-12-22 (replaces the pending line above):** `/sys` and `/proc` follow Linux: reading any attribute or `/proc` file needs only FS_READ (like Linux's world-readable 0444 attributes); writing an attribute (e.g. `brightness`) needs the node's device bit (BACKLIGHT, BATTERY…). `cat /sys/class/power_supply/battery/capacity` works from the shell; the board script uses `cat` again instead of the workarounds, and the backlight read steps go back to automated ones. Update ADR 047's addendum and the fs_perm tests.

## Board runs round 1 (orchestrator, 2026-12-23)
Tree 0dd7d825 (origin/main 4545f527 merged). Boots are `reboot`s on the CardPuter and the T-Embed. No canary, watchpoint or task-watchdog record.
| Board | Profile | smoke ×3 | Devices script | Boot-stack margin | Internal free |
| --- | --- | --- | --- | --- | --- |
| T-Embed | t-embed-default | 8/8 each | 14/14 | 1096 B | 264451 |
| CardPuter | cardputer-default | 8/8 each | 14/14 | 1192 B | 124860 |
| M5Stack Core | m5stack-core-default | 8/8 each | 14/14 (`-noacm`) | 1356 B | 151336 |
- `linux-04-devices.yaml` expects `ttyGS0`, which exists only where the console is a USB CDC gadget. `linux-04-devices-noacm.yaml` is the same script without that line, for the M5Stack Core and the Guition. `m5core-01.yaml` also passes 21/21.
- The six host suites a clean checkout skipped are now built (6234bbbe).
- Open: the Guition (`-noacm` script and three boots); the human session (keyboard, display, backlight on each board); the launcher + iconcache stage on the CardPuter, where `dbt system size` reports the exec pool short.

## Board runs round 2 (orchestrator, 2026-12-23)
Tree 98517de0: factory/linux-01 b9a1423b (origin/main 67b6ca3b) and factory/tembed-sysbin 54ced008 merged, ABI 19. Boots are `reboot`s; opening the port also resets the M5. No `previous reset:`, canary, watchpoint or watchdog record on any board.
| Check | Guition | T-Embed | CardPuter | M5Stack Core |
| --- | --- | --- | --- | --- |
| Profile | guition-jc4880p443c-default | t-embed-default | cardputer-default | m5stack-core-default |
| smoke ×3 | 8/8 each | 8/8 each | 8/8 each | **7/8**, 8/8, 8/8; six more, 8/8 each |
| Devices script | `-nobattery` 14/14 (`-noacm` 12/14) | 14/14 | 14/14 | `-noacm` 14/14 |
| `linux-01-shell` | 11/11 | 11/11, `-sh` 5/5 | 11/11, `-resident` 4/4 | 11/11, `-resident` 4/4, `-grep` 3/3 |
| `wdt-ls-01` | not run | 5/5 | 5/5 (`-cardputer`) | not run |
| `free-output` | 2/2 | 2/2 | 2/2, `-arena` 2/2 | not run |
| `m5core-01` | — | — | — | 21/21 |
| Boot-stack margin, lowest | 1848 B | 1096 B | 1016 B | 1260 B |
| Internal free at smoke 3 (LINUX-01 alone) | 448451 (447487) | 262831 (261951) | 124572 (123596) | 144892 (147436) |
- **Defect, open: the first command after a boot can be refused.** M5 Core, smoke 1, 12.5 s after boot, while the launcher was starting: `ps: cannot start (Not supported)`, status 126, and `stdout: expected fd 1, got 12` in the log. Once in the board's boots of this round; the next command worked. From the code, `stdout_bind()` (`kernel/duneos_loader/src/captured_stdout.c`) closes fd 1 and then opens `/dev/shellpipe`, expecting the lowest free fd; the table is shared by every task, so another task's `open()` in between takes fd 1. Were that fd a long-lived one, the following commands would be refused with `fd 1 is held by another task` until it is closed. The file is the same on LINUX-01 and no earlier log of the bench has the message, but this change makes the race more likely where it adds opens (the battery is three attribute files instead of one, a GPIO line request is an fd). Not reproduced on purpose, not fixed here.
- The two `-noacm` failures on the Guition were the script's: the board declares no battery, so `/sys/class/power_supply` is empty, as on Linux. `linux-04-devices-nobattery.yaml` expects that.
- M5 Core, 2544 B less internal heap than LINUX-01 alone: the services hold 244 B more of the arena, whose largest block (5120 B) no longer takes the 5552 B stack of `free`, so that stack is in the internal heap while `free` runs. The arena has 5080 B more free at that moment.
- Displays, headless only: `gfx_demo` starts, runs and stops on the Guition and the M5 Core, the launcher runs on the M5 Core, `splash` exits 0 on the CardPuter. The launcher exits with code 11 on the Guition, which has no input device. No screenshot was taken: `shot` writes to `/sd/shots`, outside the only SD directory these runs may write.
- Open: the human session (keyboard, display, backlight on each board), and the refused first command.
