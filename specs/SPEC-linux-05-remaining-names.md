# SPEC — LINUX-05: the remaining names follow Linux

Status: APPROVED
Blocking questions: none
Files scope: apps/system/bin/gpio/**, apps/system/bin/gpioinfo/**, apps/system/bin/gpioget/**, apps/system/bin/gpioset/**, apps/system/bin/i2c/**, apps/system/bin/i2cdetect/**, apps/system/bin/i2cget/**, apps/system/bin/i2cset/**, apps/system/bin/i2ctransfer/**, apps/system/bin/i2c_watch/**, apps/system/bin/battery/**, apps/system/bin/usbmode/README.md, apps/system/bin/shot/README.md, apps/system/bin/reboot/README.md, apps/system/bin/fwupdmgr/**, apps/system/bin/sh/**, apps/system/shell_core/**, boards/m5stack-cardputer/etc/**, boards/m5stack-cardputer/ram_budget.yaml, boards/m5stack-core/ram_budget.yaml, boards/lilygo-t-embed-cc1101/ram_budget.yaml, profiles/**, tests/host/**, tests/board/**, tools/dbt/**, docs/**, project/**, mkdocs.yml, CHANGELOG.md, ROADMAP.md, CLAUDE.md, .github/workflows/ci.yml, specs/SPEC-linux-05-remaining-names.md, .knowledge/**, tools/dbt/tests/**, docs/dev/**
Depends on: LINUX-03 and SHELL-RUN-01 merged (`&` is a job, `PATH` finds `/sd/apps`, `run` is gone).
Delivered when: the verifier approves part A, CI is green, and the orchestrator has run AC12 on the CardPuter, the T-Embed and the M5Stack Core. The Guition runs the same script when it is on the bench; until then it is a row in `project/roadmap/board-runs-pending.md`. Part A changes no kernel file.

## Owner decisions (2026-12-23), they win over the rest of this file
1. **A Linux name only when the tool keeps its contract** (ADR 083 as amended by LINUX-02B). Every name of parts A to E is checked against this rule before it is taken; a tool that fails it gets its own name and a written reason.
2. **Part E is `service`** (the init-agnostic front end of sysvinit, not systemd's `systemctl`, refused by the owner because DuneOS has no systemd): `service NAME start|stop|restart|status` and `service --status-all`. It replaces `services`, `start`, `stop` and `restart`. `service NAME start` also starts a service of `init.yaml` that never ran. Q1 is closed.
3. `fwupdmgr` is `companion` and `nano` is `edit`: read every mention below that way (`/data/companion/pending`).

## Context

ADR 083: a command, a daemon or a file takes the Linux name and format, and an invented name needs a written reason. The owner approved the list below on 2026-12-23: old names go at once, with no alias, and every user in the tree moves in the same change. SHELL-RUN-01 removes `run`.

Facts are from `factory/linux-03` e2b53c05. That branch is still being built, so the Builder reads it again after its merge.

**This is more than one cycle. The split, by subject:**

| Part | Subject | Kernel | Why this place |
| --- | --- | --- | --- |
| **A, this spec** | GPIO, I2C and battery commands; `exit`; small names; every written reason | no | no kernel risk, and it brings the old-name gate |
| B | Storage: `lsblk`, `/sys/block`, real device names, `sd` goes | yes | frees flash |
| C | Kernel log: `klog` becomes `dmesg` | yes | changes the bench tool too |
| D | Crash statuses, `/dev/ttyS0`, directories in `/tmp`, `/sd/autoboot` | yes | changes the console node of the M5 Core |
| E | `services`, `start`, `stop`, `restart` | no | waits for Q1 |

- B, C and D each change what every board links, so LEG-37 applies: no merge before their board runs. One bench session can cover the three.
- The old service names (`wifi_daemon`, `logd`, `telnet_shell`) are better removed **in LINUX-03, before it merges**. What goes is `duneos_init_rename_legacy()` and its table in `init.c`, `LEGACY_APP_NAMES` in `tools/dbt/system.py`, their tests and the doc rows. If LINUX-03 merges with them, part D removes them.
- The one-time import of `known.yaml` stays either way. It protects a user's WiFi, it is not an old name.

**Sizes today**

Flash is counted in 4 KiB blocks. "Code" is the `.text` figure of `size`, constants included; it is loaded only while the command runs.

| Command | File | Blocks | Code |
| --- | --- | --- | --- |
| `klog` | 4812 B | 2 | 1643 B |
| `gpio` | 7100 B | 2 | 2785 B |
| `i2c` | 8336 B | 3 | 3383 B |
| `battery` | 4784 B | 2 | 1840 B |
| `sd` | 12912 B | 4 | 5314 B |
| `services`, `start`, `stop`, `restart` | 4064 to 4516 B each | 7 in all | about 1.5 KB each |

- LINUX-03's notes give `cardputer-release` 30 free blocks for a margin of 26. `t-embed-release` has 19 and an owner decision is pending on its partition.
- The M5 Core has about 1.5 to 2 KB of executable memory left beside `bala`: none of these commands loads there today either.

**One file for several commands does not pay here.**
- LittleFS has no links, and the loader opens the file it is given.
- It would need a kernel change, for example `#!/bin/tool` wrappers like BusyBox's.
- Each command would then load the code of the whole family, where memory is shortest.
- It could save about 5 blocks on the I2C family and 3 on GPIO (estimate). Recorded in the ROADMAP, for the day flash is really full.

## Scope

### A1. `gpio` becomes `gpioinfo`, `gpioget`, `gpioset`

**The syntax is libgpiod v2.** The v1 series is closed upstream, v2 is what distributions ship from now on, and its model fits this kernel, which already speaks the v2 interface: a line belongs to a program while that program runs.

| Today | Now |
| --- | --- |
| `gpio info` | `gpioinfo -c gpiochip0` (one row per line: direction, bias, used or not) |
| `gpio get 4` | `gpioget -c gpiochip0 4` |
| `gpio pull 4 up` | `gpioget -b pull-up -c gpiochip0 4` |
| `gpio mode 4 in` | `gpioget -c gpiochip0 4` |
| `gpio set 4 1` | `gpioset -t0 -c gpiochip0 4=1` |
| `gpio mode 4 out` | `gpioset -t0 -c gpiochip0 4=0` |

- **`gpioinfo`:** `[-c CHIP] [LINE...]`.
- **`gpioget`:** `-c CHIP`, `-a` (leave the direction alone), `-b as-is|disabled|pull-up|pull-down`, `-l` (active low), `--numeric`, one or more lines.
- **`gpioset`:** `-c CHIP`, `-b`, `-l`, `-t0`, `LINE=VALUE...` with `0/1`, `inactive/active`, `off/on`.
- `CHIP` is a name, a number or a path. Lines are numbers.
- As in v2, `gpioset` without `-t0` holds the line until Ctrl-C or `kill`. With `&` it is a job.
- Any other flag is refused by name.
- **Named deviations:**
  - A pin keeps its last level and pull after the command ends. Linux promises nothing there.
  - Lines have no names, and `gpioinfo` cannot say which program uses a line.
  - It does not know the pins the kernel drives itself (screen, flash, radio). The page warns about it.

### A2. `i2c read` and `write` become `i2cget`, `i2cset`, `i2ctransfer`

Linux has no 16-bit register in `i2cget`. It uses `i2ctransfer`, so all three are needed.

| Today | Now |
| --- | --- |
| `i2c read 0 0x68 0x75` | `i2cget -y 0 0x68 0x75` |
| `i2c read 0 0x68 0x3b 6` | `i2cget -y 0 0x68 0x3b i 6` |
| `i2c write 0 0x34 0x10 0xff` | `i2cset -y 0 0x34 0x10 0xff` |
| `i2c read -w16 0 0x29 0x010f 2` | `i2ctransfer -y 0 w2@0x29 0x01 0x0f r2` |

- **`i2cget`:** `[-f] [-y] [-a] BUS ADDR [REG [MODE [LENGTH]]]`, modes `b`, `w`, `c`, `i` (1 to 32 bytes). `w` prints one number, low byte first on the wire, as SMBus defines.
- **`i2cset`:** `[-f] [-y] [-a] BUS ADDR REG [VALUE...] [MODE]`, modes `c`, `b`, `w`, `i`. It prints nothing on success.
- **`i2ctransfer`:** `[-f] [-y] [-a] BUS {r|w}LENGTH[@ADDR] [DATA...]...`, sent as one combined transfer. The byte suffix `=` is accepted.
- Without `-y` they refuse, as `i2cdetect` does. `-f` is accepted and changes nothing: no kernel driver claims an address here.
- Refused by name: mode `s`, `-m`, `-r`, and the suffixes `+`, `-`, `p`.

**`i2c watch` becomes `i2c_watch`**, same arguments and output.
- No i2c-tools program has an underscore, and its usage line says "DuneOS tool, not part of i2c-tools".
- **Written reason:** it polls one address every few milliseconds and prints only the changes, with their time, to find a loose wire. The closest on Linux is `watch -n 0.1 i2cget ...`. That starts a program at each poll and shows no history.

### A3. `battery` goes away
`cat /sys/class/power_supply/battery/capacity` (also `status`, `voltage_now`) answers. Its three uses in `tests/board/m5core-01.yaml` move to it.

### A4. `exit` with no number
- `exit` returns the status of the last command. `sh` and scripts already do.
- The resident shells do it when a program started them, because a program can then read the status.
- A shell started by `init.yaml` has no parent, so nobody can read its status, and it ends with 0, as today.
- **This protects the recovery path.** The supervisor counts a non-zero end as a crash and switches a service off at the fourth within 30 s. Passing the status on would let four typed `false; exit` remove `usb_shell`, the only way in on the CardPuter and the T-Embed. `exit 3` typed there already has this defect today and is fixed by the same rule.

### A5. Small names

| Name | Answer |
| --- | --- |
| `.dap` | Stays. FAT has no execute bit, so the suffix is what says "program" on a card and on a PC. You never type it |
| `KEY_*` values | Ticket **INPUT-EVDEV-01**. Not cheap: a key event carries the character itself (`KEY_ENTER` is 13). Linux sends a key number and needs a keyboard layout. Every keyboard app and driver changes, with ADR 019's E1 to E5 |
| `battery_daemon` | Stays. On Linux the kernel reads the gauge. `upower` only publishes what the kernel already knows, the opposite job |
| `/sd/autoboot` | Removed in part D. It is read only when no `init.yaml` exists, and `/sd/init.yaml` does the same |
| `/board.info` | Stays. It describes the hardware (pins, screen), which Linux keeps in the device tree, not in `os-release` |
| `/etc/os-release` | **Added here.** `dbt` writes `NAME`, `ID=duneos`, `VERSION_ID`, `PRETTY_NAME` and `VARIANT_ID` (the profile) into the image |
| `/fwupd.pending` | **Moved here** to `/data/fwupdmgr/pending`, the place of Linux's `/var/lib/fwupd` under ADR 080 |
| `script01.sh`, `selftest.sh` in `/etc` | **Moved here** to `tests/board/scripts/`, out of the flash image. They are test programs |
| `/dev/shot0` | Stays. On Linux you read `/dev/fb0`; here the small boards keep no copy of the screen, so drawing must be recorded (ADR 061) |
| `/dev/logic0` | Stays. Linux has no standard node for a logic analyser; the closest is a debug file of one driver |
| `/dev/raw80211` | Stays. Linux uses a monitor interface and an `AF_PACKET` socket, which the IP stack here does not have. Ticket **NET-MONITOR-01**, in the Phase 34 network work |
| `/dev/companionN` | Stays. It programs a second chip on the board; Linux has one private driver for each such chip (ADR 076) |
| `usbmode` | Stays. It chooses what the USB plug is at the next start; Linux has no command for it |
| `shot` | Stays, for the same reason as `/dev/shot0` |
| `reboot download` | Stays, reason already written: the only software way into the flashing mode on a native-USB board |

ADR 083 gets one table, "Names with no Linux counterpart", holding every "Stays" row and `i2c_watch`. This is the only list; other pages link to it.

### A6. Images and flash

| | Blocks |
| --- | --- |
| Removed: `gpio`, `i2c`, `battery` | -7 |
| `gpioinfo`, `gpioget`, `gpioset`, `i2cget`, `i2cset`, `i2ctransfer`, `i2c_watch`, at most 2 each (estimate) | +14 |
| The two scripts (CardPuter images only) | -2 |

- `cli-core` lists all seven, so the full images grow by 7 blocks (5 on the CardPuter). The M5 Core has a 2 MiB partition for it.
- With Q2's default, the two release images carry only `gpioget`, `gpioset` and `i2ctransfer`: T-Embed -1 block, CardPuter -3. The other four are downloads for the card.
- Nothing stays in RAM. Each new command is no larger, once loaded, than the one it replaces.

### A7. Users, tests, documentation
- **Everything that uses an old name moves:** profiles, `cli-core.yaml`, board scripts, the shell's `help` text, `test_bins_parse_argv.py`, `test_profile_groups.py`, and the word list that keeps network scripts away from pins (`test_net_ram_board_scripts.py`). That list must also refuse the new names.
- **Pages:** each command has its own `README.md` beside its code, example first. No manifest field is added. The rows in `docs/user/commands.md` go, or the page itself if WIKI-01 has merged.
- **ADRs:** addenda to 019, 080 and 083.

**To check against upstream source before coding** (the tests quote the version read):
- **libgpiod v2**, `tools/gpioget.c`, `gpioset.c`, `gpioinfo.c`, `tools-common.c`:
  - the output of `gpioget` (expected `"4"=active`) and of `--numeric`;
  - the row format of `gpioinfo`;
  - what `-t0` does;
  - the exit statuses.
- **i2c-tools**, `tools/i2cget.c`, `i2cset.c`, `i2ctransfer.c`, `i2cbusses.c`:
  - block output, and mode `i` with a length;
  - the address range without `-a`;
  - the statuses (expected 2 for `Error: Read failed`, 1 for `Error: Write failed`).

**Builder rules**
- Never `git reset`, `git restore`, `git checkout -- <path>`, `git stash`, `git worktree remove` or `git commit --amend`. Never commit or restore `dependencies.lock`.
- Every cycle runs `--no-ship`. No worktree and no build under `/tmp`. No serial port.
- Commit before running tests that read the git index.
- Pages for users and developers carry no ticket ID, phase or board run.

### Briefs for the next parts (decisions made; each becomes its own spec)

**B. Storage**

What `lsblk` prints, from the CardPuter's partition table and an example card. The tree characters are the ones util-linux prints without UTF-8 (checked).

```
NAME        MAJ:MIN RM   SIZE RO TYPE MOUNTPOINTS
mtdblock0    31:0    0    24K  0 disk
mtdblock1    31:1    0     4K  0 disk
mtdblock2    31:2    0   1.5M  0 disk
mtdblock3    31:3    0     1M  0 disk /
mtdblock4    31:4    0   5.4M  0 disk /data
mmcblk0     179:0    0  29.7G  0 disk
`-mmcblk0p1 179:1    0  29.7G  0 part /sd
```

- **Flash partitions are shown,** as Linux does with `mtdblock`. `/proc/mtd` gives their names (`sysbin`, `userdata`).
- **Flags:** `-b`, `-f`, `-n`, `-o LIST`. `-f` adds type, FAT version, label and free space. It costs a few hundred bytes in the same file; `blkid` would be another 2 blocks.
- **Sources:** `/sys/block/*` and `/proc/mounts`, as on Linux. The type and label come from `/dev/sdctl`: Linux reads them from the raw card, which an app cannot open here (ADR 055).
- **Kernel cost ceiling:** 64 B of RAM and 3 KB of flash. The tables are constants.
- **Real device names:** `/proc/mounts` names `/dev/mmcblk0p1` and `/dev/mtdblock3`, and `df` and `mount` then print them. These are names only: opening them fails.
- **After `umount /sd`** the card stays listed, as on Linux, until a `mount /sd` finds none.

| `sd info` showed | Now |
| --- | --- |
| state | `lsblk`, `mount` |
| card name, size | `/sys/block/mmcblk0/device/name` and `size`; `lsblk -o NAME,MODEL,SIZE` |
| size of the file system, free space | `df` |
| FAT type, label | `lsblk -f` |
| write protection | `/sys/block/mmcblk0/ro`, and `(ro)` on the kernel's line when the card is mounted, as Linux logs it |
| a failed write | `dmesg` (the kernel already logs it) |
| who holds the card, open files | the message of `umount` when it answers busy |
| cluster size, write-protect groups | dropped |

- **`sd check` is dropped.** `mount` and `ls /sd` already say what it said. `fsck.vfat -n` would be a false name: nothing here can check a FAT, and apps cannot read raw sectors.
- **The two recovery images** carry `sd` but none of `mount`, `umount`, `mkfs.vfat`. They get those three, plus `lsblk`, in the same change.
- The three texts that say `sd format --yes` or `klog` change too.
- Flash: -4 blocks for `sd`, +2 for `lsblk`.

**C. Kernel log**
- **`dmesg`** prints `[   12.340000] duneos/vfs: SD ejected`. The tag becomes the usual `subsystem:` prefix. Flags: `-l LIST`, `-r`, `-t`, `-w`, `-x`. Refused: `-c`, `-C`, `-n`, `-T`.
- **This boot only,** as on Linux. The marker `ring kept from previous boot` disappears. What was kept is read in `/sys/fs/pstore/console-ramoops-0`, exactly where Linux puts the console of the previous boot. The file exists only while such lines remain. Cost: 4 B.
- **Times:** today only the last 64 lines have one. See Q3.
- **`syslogd`** copies the previous boot's file once at start. Without that, the reason of a crash would no longer reach the card.
- **PC tool:** `dbt shell klog` and the script step `kind: klog` (65 uses) become `dmesg`. `this_boot` disappears; `previous: true` reads the pstore file.
- Flash: 2 blocks, as `klog`.

**D. Statuses, serial ports, directories**

| Why the app ended | Today | Now |
| --- | --- | --- |
| Bad memory access, jump to nowhere | 127 | 139 (SIGSEGV) |
| Illegal instruction | 127 | 132 (SIGILL) |
| Division by zero | 127 | 136 (SIGFPE) |
| Failed assert in a system library | 127 | 134 (SIGABRT) |
| Stack overflow | 126 | 139 (SIGSEGV) |
| App watchdog | 125 | 137 (SIGKILL, what `waitpid` already says) |
| `abort()` | 134 | 134 |
| Ctrl-C, `kill`, `kill -9` | 130, 143, 137 | unchanged |
| Would not start, not found | 126, 127 | unchanged, and now only that |

- `waitpid` reports the same signal. An app can itself call `exit(139)`, so the kernel must decide from the reason, never from the number. Today it tests the numbers in `supervisor_policy.c:72,99`, `spawn_core.c:14-31` and `supervisor.c:1383`.
- **`/dev/uart0` and `/dev/uart1` become `/dev/ttyS0` and `/dev/ttyS1`.**
  - `board.yaml` keeps `uart: id:`, which is the number of the hardware block. No HAL file changes.
  - Changes: `drv_uart.c`, the permission row and ADR 047, ADR 019, the pin-group names (`board_facts.py:183`, then regenerate), `uart_shell`, `radar`, `uart_echo`, `test_pinmux`, the three `qemu_*` apps and `qemu.py`, `pinmux-01.yaml`. `/dev/uart/0` is ESP-IDF's own path and stays.
  - The ABI number goes up, as LINUX-04 did for its nodes.
  - **Recovery:** `uart_shell` is the only shell of the M5 Core. Kernel and system image are flashed in the same session; between the two there is no prompt, but its USB chip still allows flashing. The CardPuter and the T-Embed use `/dev/ttyGS0` and are not concerned.
- **Directories in `/tmp`.** Smallest design:
  - A directory is an entry of today's 16-entry table, with a mark in three unused bytes. **0 B of fixed RAM**; each directory uses one of the 16 entries shared with `/run`.
  - `mkdir`, `rmdir`, `ls`, `mv` and `stat` then behave as on tmpfs: a missing parent is `ENOENT`, a full directory is `ENOTEMPTY`. A whole path stays under 64 characters.
  - `ifup` must create `/run/network` before it writes there: it works today only because nothing checks.
- **`/sd/autoboot`** is removed (`loader.c:2194`).

**E. Services**
- One command replaces four: 7 blocks become 2.
- `start NAME` also starts a service listed in `init.yaml` that never ran. Today it only knows services stopped since boot.
- The recovery images get the new command in the same change.

## Acceptance criteria (part A)

Host tests run under `make -C tests/host test` and compile the shipped sources.

- [ ] AC1 — **GPIO parsing and output.** `tests/host/test_gpio_tools.c` asserts, for the three commands:
  - every accepted form of A1, and the exact output strings of the libgpiod version it names;
  - chip given as `gpiochip0`, `0` and `/dev/gpiochip0`;
  - each refused flag gives a message naming it, status 1, and no request to the kernel;
  - `gpioget` without `-c` is refused.
- [ ] AC2 — **GPIO behaviour.** The same test, over a stub of the GPIO v2 calls, asserts:
  - `gpioget -a` asks for no direction, and `-b pull-up` sets that flag;
  - `4=1 5=0` is one request with values 1 and 0;
  - `-t0` returns at once, and without it the command waits.
- [ ] AC3 — **I2C.** `tests/host/test_i2c_tools.c` asserts:
  - the exact message sequence sent for each row of the A2 table;
  - `w` on bytes `34 12` prints `0x1234`;
  - a bus that does not answer gives the i2c-tools message and status;
  - each refused form, and a call without `-y`, sends nothing.

  The `i2c_watch` cases of `test_i2c_cli.c` pass under the new name.
- [ ] AC4 — **Old commands are gone.** `apps/system/bin/{gpio,i2c,battery}` do not exist in the git index, and `apps/system/bin` holds the seven new folders.
- [ ] AC5 — **Old-name gate.** `tools/dbt/tests/test_linux05_names.py`, reading the git index:
  - fails when `gpio`, `i2c` or `battery` stands in command position in `profiles/**`, `boards/**`, `tests/board/**`, or in the strings `tools/dbt` sends to a board;
  - reads no `.md` file;
  - exempts one board script by name, the one that types the old names to prove `not found`;
  - proves on a fixture in `tmp_path` that it catches `command: gpio get 4` and lets `/sys/class/power_supply/battery/capacity` through.
- [ ] AC6 — **`exit`.** Host tests in the three shell builds assert:
  - `sh -c 'false; exit'` and a script ending in `false; exit` return 1;
  - a resident shell with a parent ends with the last status, and with 3 for `exit 3`;
  - a resident shell without a parent ends with 0 in both cases.
- [ ] AC7 — **`/etc/os-release`.** A pytest stages an image into `tmp_path` and asserts the five keys, with `VERSION_ID` equal to `DUNEOS_VERSION_STRING`. The packed image uses no more blocks than without the file.
- [ ] AC8 — **Small moves.** `git grep` finds `/fwupd.pending` in no source file, and the `fwupdmgr` host tests pass with the new path. No `.sh` file remains under `boards/*/etc`.
- [ ] AC9 — **Size,** from the built images, before and after, written in the PR:
  - each new command is at most 8188 B in flash;
  - code of each GPIO command at most 2785 B, of each I2C command at most 3383 B;
  - `cardputer-release` and `t-embed-release` use no more blocks than before;
  - no shell stack or `ram_budget.yaml` capacity is changed;
  - `python3 tools/dbt.py system size --profile <p>` passes wherever the parent passes, and is no shorter where the parent is short.
- [ ] AC10 — **Reasons and pages.** ADR 083 has the table of A5 with a reason in every row. Each new command, `usbmode`, `shot` and `reboot` has a `README.md` in its folder, and no `duneos.yaml` gained a field for it. Checked by the verifier, no test.
- [ ] AC11 — **Gates.** `python3 tools/dbt.py test`, `buildall`, `system check` on every profile, and `python3 tools/dbt.py flash kernel --build-only` for the CardPuter, T-Embed, M5 Core and Guition pass with no new warning. `git diff` against the parent is empty for `kernel/`, `arch/` and `lib/`.
- [ ] AC12 — **Boards, orchestrator.** `tests/board/linux-05a-hardware.yaml`, with full profiles, reading only:
  - all boards: `gpio`, `i2c` and `battery` give 127; `gpioinfo -c gpiochip0` lists the chip's lines; `cat /etc/os-release` names the profile;
  - CardPuter and T-Embed: `gpioget -a -c gpiochip0 0`; M5 Core: line 39 (a button). `gpioset` is never run by the script;
  - T-Embed: `i2cget -y 0 0x55 0x08 w` and `i2ctransfer -y 0 w1@0x55 0x08 r2` give the same voltage, within 20 mV;
  - M5 Core: `i2cget -y 0 0x68 0x75` gives `0x71`;
  - Guition: `i2cget -y 0 0x18 0xfd` gives `0x83`;
  - CardPuter, nothing on the port: `i2cget -y 0 0x3c 0x00` fails with the i2c-tools status;
  - CardPuter and T-Embed: `false`, then `exit`, five times within 30 s; the prompt comes back each time.

  `smoke.yaml` passes on each board. `reboot download` still enters the flashing mode on the CardPuter and the T-Embed, and `dbt` brings each board back.

### Deviation (needs owner ruling)

AC7 says the packed image uses no more blocks than without `/etc/os-release`. It holds for every board that already stages `/etc` (the CardPuter and the T-Embed, the two release images: `test_a_board_with_an_etc_tree_packs_in_no_more_blocks`). It cannot hold for a board with no `boards/<b>/etc` (the M5 Core, the Guition): the path `/etc/os-release` is fixed by os-release(5), the file is inline (under 256 B, no block of its own), but LittleFS gives the new directory `/etc` one metadata pair, 2 blocks. `test_a_board_without_etc_pays_only_the_directory_pair` measures exactly +2 on a staged image. Neither of those boards is a release image; the owner decides whether they accept 2 blocks or the file moves.

## Out of scope

- Parts B to E: the briefs bind them, but nothing of them is built here.
- `kernel/**`, `arch/**`, `lib/**`, the ABI, `third_party/**`, `dependencies.lock`, every `board.yaml` and every bspgen-generated file.
- `gpiodetect`, `gpiomon`, `i2cdump`, `blkid`, `fsck.vfat`.
- The daemons and `init.yaml`.

## Risks

- **`gpioset` on the wrong pin.** The kernel does not refuse the pins of the screen, the flash or the loudspeaker, today or after. On the M5 Core, GPIO25 feeds the amplifier. Scripts only read, and the word list of A7 guards the unattended ones.
- **`gpioget` turns the pin into an input,** as on Linux. `-a` avoids it.
- **`gpioset` waits.** A Linux v1 habit (`gpioset gpiochip0 4=1`) is refused, and a v2 one without `-t0` holds the prompt. The page starts with `-t0`.
- **Flash.** 2 blocks per command is an estimate. If one passes 8188 B, shrink it. If a release image grows, stop and report.
- **Memory.** `gpio_v2_line_request` is 592 B: it stays on the heap, never on a small stack.
- **Shell code is shared by the five shells.** A mistake in A4 can cost the only prompt. AC6 and the last board step cover it.
- **Branches in flight.** Any branch that adds a board script with an old name turns the gate red until it is rewritten.
- **LINUX-03 is not merged.** Its images change the flash figures: measure again on the merged tree.

## Open questions

- Q1 (part E only) — Which command manages services?

  | | At the prompt | Flash | Loaded while it runs |
  | --- | --- | --- | --- |
  | a. `systemctl` (most PCs) | `systemctl` lists all; `systemctl restart launcher` | 2 blocks | about 2.6 KB |
  | b. `sv` (BusyBox runit) | `sv status launcher` prints `run: launcher: (pid 12) 340s`; `sv up`, `sv down`, `sv restart`. It has no command to list everything | 2 blocks | about 2.2 KB |
  | c. `rc-service` (Alpine) | `rc-service launcher restart`; a second command, `rc-status`, lists | 4 blocks | about 2 KB each |

  Sizes are estimates; the four commands of today take 7 blocks. None keeps anything in RAM.
  Default: a, `systemctl`. It is the one people already know, and it lists. `enable` and `disable` are refused with a message that names `/init.yaml`.
- Q2 — Which GPIO and I2C commands go in the flash of the two release images?
  - (a) All seven: +5 blocks on the CardPuter, +7 on the T-Embed, which is already below its margin.
  - (b) `gpioget`, `gpioset`, `i2cdetect`, `i2ctransfer`; the others are downloads for the card.

  Default: (b). `i2ctransfer` can do everything `i2cget` and `i2cset` do, so a board without a card loses only comfort.
- Q3 (part C only) — Where does the kernel keep the time of each log line?
  - (a) As today: a table for the last 64 lines. `dmesg` prints 0 for older ones.
  - (b) In the log itself: every line has its time, 384 B of RAM come back, and the log keeps about 10 % fewer lines.

  Default: (b). Times are the point of `dmesg`, and RAM is the scarce resource.

## What this spec leaves out

Everything that will still differ from Linux after parts A to E:

1. Key numbers differ from Linux under the same names (INPUT-EVDEV-01).
2. One merged input node, with DuneOS's own requests on it (INPUT-EVDEV-01).
3. `/dev/eth0` and its requests (already planned: ETH-DEV-REMOVAL).
4. `/dev/raw80211` instead of a monitor interface (NET-MONITOR-01).
5. `/dev/sdctl`: apps cannot open the card or a flash partition, and `/dev/mmcblk0p1` is only a name.
6. No FAT check: `fsck.vfat` does not exist.
7. `lsblk` shows no UUID and only the partition that is used; cluster size and write-protect groups are no longer shown.
8. `mount`, `umount` and `mkfs.vfat` know only the SD card.
9. `/dev/shot0`, `/dev/logic0`, `/dev/companionN`, `/dev/ledstripN`: no Linux equivalent, reasons written.
10. `shot`, `usbmode`, `i2c_watch`, `reboot download`: no Linux equivalent, reasons written.
11. `battery_daemon`: on Linux this work is in the kernel.
12. `kb_iomatrix` and its YAML file: no Linux equivalent, reason written.
13. `init.yaml` instead of systemd units.
14. `.dap` in file names.
15. `/board.info` at the root.
16. GPIO: lines have no names, the program using a line is not shown, and a pin keeps its level after the command. No `gpiodetect`, `gpiomon`.
17. I2C: no SMBus block mode, no `i2cdump`, and `-y` is required.
18. `dmesg`: no clearing, no console level, no calendar dates.
19. The previous boot's log cannot be deleted from `/sys/fs/pstore`.
20. `waitpid` reports `abort()` as a normal exit with 134, where Linux reports a signal.
21. ESP32-P4 (Guition): the code that turns an app's crash into a status exists only for the Xtensa boards. A crash is expected to restart the board; not verified.
22. `/tmp` and `/run` together hold 16 files and directories, with paths under 64 characters.
23. A shell started at boot always ends with status 0.
24. Jobs: no `fg`, `bg` or Ctrl-Z, three jobs, and `sh` waits for its jobs (SHELL-RUN-01).
25. No users: everything belongs to `root`, and `ps` shows no processor time.
26. Log files exist only on the card, never in flash (owner's rule).
27. Daemons read subsets of their Linux files, and `wpa_supplicant` has no control socket (LINUX-03).
28. The one-time import of the old `known.yaml` stays until its own removal date in the ROADMAP.
29. `nano` uses `Esc`, `route` is always numeric, `iw` shows no access point address (LINUX-02).

## Orchestrator notes

- This cycle builds **part A only** (AC1 to the last criterion of part A). Parts B to E are later cycles. Owner decisions at the top of this file win; every name of part A passes the contract rule of ADR 083 or keeps its own name with a written reason.
- Base: `train/2-services-shell` (LINUX-03 and SHELL-RUN-01 merged). Two flash blocks are already missing on `cardputer-full` there (24 free for a margin of 26, `dbt system size` red before this work): do not raise a margin or drop a service to hide it. New GPIO and I2C commands go to the SD card unless Q2's default puts them in flash; report the blocks before and after for each profile.
- Another cycle trims `apps/system/shell_core/**`, `usb_shell`, `telnet_shell`, `wpa_supplicant`, `settings` and `ntpd` for size. In `shell_core` change only what A4 (`exit`) needs.
- Never drive a pin in a test: board scripts read (`gpioinfo`, `gpioget`), and `gpioset` runs only on a pin the board file names as free. On the M5Stack Core, no command touches GPIO 25 (speaker); on the T-Embed, never GPIO 15 (board power). No I2C write to a charger or PMIC register.
- **Shared build queue.** Several cycles work on this PC (8 threads, 15 GB). Kernel builds, `dbt test`, `buildall`, `system build` and full host-suite runs wait by themselves for one of two slots, then run on 4 threads at low priority; type them as usual (`python3 tools/dbt.py test`). Waiting several minutes is normal, so use a long timeout or the background, one heavy job at a time per cycle, and none for a check a single test file can answer.
- `TMPDIR` is set to a folder on the disk; never write to `/tmp`, no worktree or build there.
- **No board**: never flash, never open a serial or MTP port, never call esptool. Board criteria become rows of `project/roadmap/board-runs-pending.md`, run later by the orchestrator; the Verifier judges the rest, and that the board scripts exist.
- Tests read the git index: commit, then run the gates. Restore a file with `git show <rev>:<path> > <path>`; `git checkout -- <path>`, `git restore`, `git reset` and `git stash` stop the cycle. Leave no background test run behind.
- `docs/` is product documentation in English: no ticket ID, phase or board run in it. The repository is public: no SSID, password or real MAC address anywhere.

## If this cycle starts again

It may be cut by a time limit; its work is then in the tree. When `.harness/runs/` already holds `builder-*.md` or `verifier-*.md` at the start, read them first and close every finding still open instead of starting over.
