# SPEC — LINUX-02: commands take their Linux / BusyBox name, flags and output

Status: APPROVED (owner 2026-12-22); depends on LINUX-04 (/proc)
Blocking questions: none
Files scope: libdune/**, sdk/**, kernel/duneos_kernel/src/**, kernel/duneos_kernel/include/duneos/**, docs/**, tools/dbt/**, apps/system/**, kernel/duneos_boot/duneos_boot.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/vfs/**, apps/user/files/**, docs/user/**, docs/adr/033-cli-coreutils-conventions.md, sdk/input/include/duneos/input.h, tests/host/**, tests/board/**, apps/system/bin/**, apps/system/shell_core/**, kernel/duneos_kernel/include/duneos/supervisor.h, kernel/duneos_kernel/include/duneos/libdune.h, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/include/duneos/usb_boot_mode.h, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/symbols.c, libdune/src/**, boards/*/etc/shell/renamed, boards/*/init.yaml, profiles/**, tests/host/**, tools/dbt/**, tests/board/**, docs/user/**, docs/dev/**, docs/adr/033-cli-coreutils-conventions.md, docs/adr/076-companion-firmware.md, docs/adr/083-linux-userland-names-and-formats.md, ROADMAP.md, CHANGELOG.md, .github/workflows/ci.yml, kernel/duneos_kernel/src/vfs/vfs_procfs.c, kernel/duneos_kernel/src/vfs/vfs_procfmt.c, kernel/duneos_kernel/src/vfs/vfs_procfmt.h, apps/user/files/**, apps/user/poll_smoke/**, apps/user/sock_smoke/**, apps/user/test_posix_sock/**, apps/system/wifi_daemon/**, sdk/input/include/duneos/input.h, sdk/log/include/**, docs/adr/064-*.md, docs/adr/079-*.md, mkdocs.yml, CLAUDE.md
Depends on: LINUX-01 merged (stderr, exit statuses, argv refusal, the compatibility-name hook). NET-SVC-01 does not overlap (its scope excludes `bin/iw` and `bin/ifconfig`). If NET-SVC-01 merges first, rebase on its ABI number.
Delivered when: the verifier approves AND the orchestrator has run `tests/board/linux-02-commands.yaml` green on the CardPuter (USB 3-2), the T-Embed (USB 3-4) and the M5Stack Core (CP2104), and on the Guition (3-1) for the commands its profile ships, plus 3 cold boots per board with no overflow or watchdog record (LEG-37: `kill` and `ps` change supervisor code).
Verified: factory-run-20261223-134602

## Context

ADR 083 §1: a command takes the Linux (BusyBox where it differs) name, flags and output shape; an existing different name is a debt, and each rename keeps a compatibility path. Re-verified on origin/main e03ad620:

- **`kill`** (apps/system/bin/kill/kill_cli.c:6,40-50) takes names only and refuses any `-x` ("signals are not supported").
  - PIDs exist (ADR 066; `duneos_getpid`, supervisor.h:271-279).
  - `kill(2)` exists but reaches only the caller's children with 0/INT/TERM/KILL (`duneos_kill`, supervisor.h:263-265; ADR 064).
  - Stopping by name is `duneos_supervisor_stop_by_name` (no relaunch).
- **`ps`** (ps.c:24-35) prints a memory table `NAME DATA STACK use/rsv HEAP use/rsv` with no PID, from `duneos_proc_mem_t` (libdune.h:144-151). Neither that struct nor `duneos_slot_info_t` (:136-141) carries a pid.
- **`free`** (free.c:52-126) prints ESP heap regions in bytes and never reads argv.
- **`df`** (df.c:49,66) prints header `Mounted Size Used Avail` in bytes, with no `Use%`.
- **`du`** (du.c:77-84) prints one total, in bytes.
- **`ping`** (ping.c:63-90,187):
  - the count is positional and only `-v` is parsed;
  - default 4 pings;
  - prints `cannot resolve` and `Request timeout for icmp_seq N` (BSD/macOS style);
  - has no `round-trip` line.
- **`iw`** (iw.c:1-13,34,151-235) speaks wpa_cli verbs (`scan|status|join [--temp] ssid [psk]|disconnect|reconnect`) and writes the PSK into known.yaml. The header comment still calls it `wifi`.
- **`fwupd`** (fwupd.c:1-12) is a one-shot CLI `list|check|apply <id>`. On Linux, fwupd is a daemon and `fwupdmgr` is its CLI.
- **`logs`** (logs.c:1-75) lists log sizes and prints one file; it is not in ADR 083's debt list. BusyBox has `logread`.
- **`edit`** (edit.c:2) is "nano-style" under another name.
- **`input`** (input.c:40-64) dumps `/dev/input/event0` in its own format and stops on ESC. The Linux tool is `evtest`.
- **`ls`** (ls.c:41,46) suffixes directories with `/` by default (that is `-p`). `-l` prints `d  SIZE  name/`.
- **`tail`** (tail.c:21,50-58):
  - `-n` is capped at 32 (`RING_MAX`) and `-n 0` becomes 1;
  - a FILE is required (no stdin);
  - `-f` prints a banner.
- **`ifconfig`** (ifconfig_fmt.c; ifconfig.c:80-125):
  - prints extra `ssid:` and `link:` lines and a trailing `default via X dev Y` line, which is `ip route`/`route` output;
  - prints no `mtu`;
  - `ifconfig X` for an unknown interface returns 0 (ifconfig_fmt.c:~96-108).
- **`i2c scan`** (i2c.c:28-36) prints one `0xNN` per line plus a count. The Linux tool is the `i2cdetect -y N` grid.
- **`reboot`** (reboot.c:30; usb_boot_mode.h:94-97) acts on `download` and reboots on any other argument. `reboot download` is the BRICK-01 recovery path (`system.recovery_path_error()` requires `reboot` in `apps_flash`).
- **Where the old names appear.** Profiles (`profiles/*/profile.yaml`) list `iw`, `input`, `logs` and `edit` by name. `tests/board/smoke.yaml` runs `ps` and `free` and expects status 0. `docs/user/editing-text.md` documents `edit`.

## Scope

Every new name follows the BusyBox applet. Every accepted flag keeps its Linux meaning, and the rest are refused (LINUX-01). Every rename keeps the old name working through LINUX-01's compatibility-name file for one tagged release after merge; the removal is a ROADMAP.md row.

1. **`kill [-s SIG | -SIG | -n NUM] PID...` and `kill -l [NUM]`.**
   - Signals: `0`, `INT`/`2`, `TERM`/`15` (the default) and `KILL`/`9` (ADR 064). Any other signal is refused with `kill: unsupported signal 'X'`, status 1.
   - `kill -l` lists the supported names.
   - The kernel lets the command signal any app's pid, not only its children (Q2 for who may). A non-numeric operand prints `kill: bad pid 'X'` and a hint to use `killall`, status 1.
   - **`killall [-SIG] NAME...`**, a new bin, does what `kill NAME` did, delivered as a signal (default TERM). The restart policy then applies like any exit (Q3). `stop NAME` stays as the "stop without relaunch" command.
2. **`ps`** prints BusyBox's `PID USER TIME COMMAND`:
   - `USER` is `root`;
   - `TIME` is `0:00` until run-time stats exist (named placeholder);
   - `COMMAND` is the app name.
   - The memory table moves to its own command (Q1).
   - Flags: `-o` with `pid,ppid,user,comm,args`; anything else is refused.
   - The pid needs a kernel listing with pids. If an exported struct changes, `DUNEOS_ABI_VERSION` is bumped, and libdune.h and supervisor.h copies stay in sync.
3. **`free [-b|-k|-m|-h]`** prints the `total used free shared buff/cache available` header and the `Mem:` and `Swap:` rows (Q4 for what Mem sums). The unit defaults to KiB. The region-by-region report moves with the memory view (Q1).
4. **`df [-h] [-k] [PATH...]`** prints `Filesystem 1K-blocks Used Available Use% Mounted on`, in 1K blocks. The Filesystem column is the backend type name (Q5).
5. **`du [-s] [-h] [-k] [PATH...]`** lists every directory under PATH in 1K blocks, rounded up per file, then PATH. `-s` prints the PATH total only.
6. **`ping [-c N] [-W SEC] [-q] HOST`.**
   - Without `-c`, it runs until stopped (stop request / Ctrl-C).
   - Output lines follow BusyBox:
     - `PING h (a.b.c.d): 56 data bytes`;
     - `64 bytes from a.b.c.d: seq=N ttl=T time=X.XXX ms`;
     - nothing printed for a lost packet;
     - `--- h ping statistics ---`;
     - `N packets transmitted, M packets received, P% packet loss`;
     - `round-trip min/avg/max = a/b/c ms`;
     - `ping: bad address 'h'`.
   - Exit status as LINUX-01 Q3.
   - The positional count goes away. `ping host 3` is refused as an extra operand; this is the compatibility break, documented.
7. **`iw` takes `iw dev`, `iw dev <if> scan`, `iw dev <if> link` and `iw dev <if> disconnect`, plus `iw dev <if> connect <ssid>` for an open network** (what `join --temp` did, never saved).
   - Scan output is `BSS` blocks with `freq:`, `signal:` and `SSID:` lines, plus the security line `iw` prints. `link` prints `Connected to <bssid> (on <if>)` with `SSID`/`freq`/`signal`, or `Not connected.`
   - **`wpa_cli [-i IF]`**, a new bin, takes the wpa_cli verbs:
     - `scan`, `scan_results`, `status`, `list_networks`;
     - `add_network`, `set_network N ssid|psk|key_mgmt VALUE`, `select_network N`, `enable_network N`, `remove_network N`, `save_config`;
     - `disconnect`, `reconnect`.
   - In this spec `wpa_cli` maps onto the daemon's current protocol and known.yaml. LINUX-03 switches it to wpa_ctrl verbs 1:1.
   - No command ever prints a PSK: `status` and `list_networks` omit it, and `get_network N psk` answers `FAIL`, as wpa_supplicant does.
8. **`fwupd` becomes `fwupdmgr`**: `get-devices` (was `list`), `get-updates` (was `check`) and `update [ID]` (was `apply <id>`). The log path is LINUX-03's, and `/fwupd.pending` stays (Out of scope).
9. **`logs` becomes `logread [-f]`.**
   - It prints the log files of the current log root (Q6) and `-f` follows them.
   - The per-app listing has no logread equivalent; the doc says to use `ls -l` and `cat` on the log directory.
10. **`edit` becomes `nano FILE`.**
    - Every key binding it already has that exists in nano keeps nano's meaning, and the help line uses nano's names (`^O Write Out`, `^X Exit`, `^W Where Is`, `^K Cut`, `^U Paste`, ...).
    - A binding nano does not have is either removed or listed in the reference page with its ADR 083 §4 reason.
    - Any flag is refused.
11. **`input` becomes `evtest [DEVICE]`** (default `/dev/input/event0`).
    - Header lines: `Input driver version`, `Input device name`, `Supported events:` with the types the topology reports, and `Testing ... (interrupt to exit)`.
    - Event lines: `Event: time S.UUUUUU, type 1 (EV_KEY), code C (NAME), value V` and `type 2 (EV_REL)`.
    - Codes are DuneOS's values until ADR 019 E2 is done; the reference page says so.
    - No `SYN_REPORT` lines (ADR 019 E3). Stopping: Q7.
12. **`ls [-1alhpF]`.**
    - With no flag, no suffix.
    - `-p` suffixes `/`; `-F` suffixes `/` and `*` (executables per `st_mode`).
    - `-l` prints `mode links owner group size month day hh:mm name`. Fixed placeholders where the VFS has no data: links `1`, owner/group `root`, and the date from `st_mtime` (the epoch where the fs has none).
13. **`tail [-n N] [-f] [FILE]`.**
    - With no FILE or `-`, it reads stdin.
    - `-n 0` prints nothing.
    - On a regular file any N is honoured. On stdin an N above the line ring is refused with a message, status 1, never capped silently.
    - `-f` prints no banner.
14. **`ifconfig`.**
    - The `ssid:` and `link:` lines and the `default via` line go away.
    - The flags line carries `mtu N` as net-tools prints it.
    - `ifconfig X` for an unknown interface prints `ifconfig: X: error fetching interface information: Device not found` and exits 1.
    - The default route moves to a new `route -n` (net-tools `Kernel IP routing table` subset, Q8).
    - The ssid/signal view is `iw dev <if> link`.
15. **`i2c scan` becomes `i2cdetect [-y] [-l] BUS`**, printing the 0x03-0x77 grid with `--` and the address in hex as i2cdetect does. Without `-y` it refuses with a message (Q9). `i2c read|write|watch` stay as they are (Out of scope).
16. **`reboot [-d N] [-f]`.**
    - `-d N` delays N seconds; `-f` is accepted (DuneOS reboots immediately anyway).
    - `reboot download` stays, with an ADR 083 §4 reason (Linux `reboot` has no download mode; the closest form is systemd/Android `reboot bootloader`, and BRICK-01 needs it).
    - Any other argument is refused.
17. **Compatibility and removal.**
    - LINUX-01's rename file lists `fwupd fwupdmgr`, `logs logread`, `edit nano` and `input evtest`.
    - `iw`'s old verbs (`scan`, `status`, `join`, `disconnect`, `reconnect` as the first argument) print `iw: '<verb>' moved to wpa_cli <equivalent>` and exit 1. They do not run silently.
    - `kill NAME` behaves as Scope 1 says.
    - Profiles, `boards/*/init.yaml`, `tests/board/*.yaml` and docs are updated to the new names in the same change.
    - ROADMAP.md records the removal of the old names one tagged release after merge.
18. **Docs.**
    - docs/user gets a command reference page listing every command of this spec with its Linux counterpart, the accepted flags and the named deviations.
    - docs/user/editing-text.md says `nano`.
    - ADR 083 gets an addendum listing the debts this spec closes; ADR 076 names `fwupdmgr`.
    - CHANGELOG.md lists the renames and output changes as breaking.

**Builder rules.**
- **Git:**
  - Never `git reset`, `git restore`, `git checkout -- <path>`, `git stash`, `git worktree remove` or `git commit --amend`.
  - Never commit or restore `dependencies.lock`.
  - Every cycle runs `--no-ship`.
  - Commit before running the tests that read the git index.
- **Docs:** `docs/` is product documentation (no ticket IDs, phases or board runs).
- **Disk:** no worktree or build under `/tmp`.
- **Secrets:** never print a WiFi secret anywhere, including test fixtures' expected output.

## Acceptance criteria

Each command's formatting and argument logic lives in a pure unit (the `kill_cli.c` / `ifconfig_fmt.c` pattern) so it is host-testable. Host tests below run under `make -C tests/host test`.

- [ ] AC1 — **`kill`.** `tests/host/test_kill_cli.c` (extended) asserts:
  - `kill 12` sends TERM to pid 12;
  - `kill -9 12`, `kill -s KILL 12` and `kill -KILL 12` send 9;
  - `kill -HUP 12` gives status 1 and `unsupported signal`;
  - `kill foo` gives status 1 and `bad pid`;
  - `kill -l` lists INT, KILL, TERM.

  `tests/host/test_killall_cli.c` asserts `killall a b` signals every instance named a or b with TERM, and gives status 1 when none matched.
- [ ] AC2 — **`ps`.** `tests/host/test_ps_fmt.c` asserts the header is exactly `  PID USER       TIME COMMAND` (BusyBox column widths), one row per process with its pid, `-o pid,comm` prints two columns, and `ps aux` gives the usage status.
- [ ] AC3 — **`free`.** `tests/host/test_free_fmt.c` asserts:
  - the header `              total        used        free      shared  buff/cache   available`;
  - a `Mem:` row and a `Swap:` row of zeros;
  - KiB by default; `-b` bytes, `-m` MiB, `-h` human units;
  - `-x` gives the usage status.
- [ ] AC4 — **`df` and `du`.**
  - `tests/host/test_df_fmt.c` asserts the header `Filesystem           1K-blocks      Used Available Use% Mounted on` and a `Use%` computed as Linux does (rounded up).
  - `tests/host/test_du_walk.c` asserts that a tree a/{b/,c/} prints a/b, a/c, then a, in KiB rounded up per file, and that `-s` prints only a.
- [ ] AC5 — **`ping`.** `tests/host/test_ping_fmt.c` asserts:
  - `-c 2` sends 2 and stops;
  - the reply line format;
  - no line for a loss;
  - the statistics and `round-trip min/avg/max` lines;
  - `ping: bad address 'x'`;
  - `ping host 3` gives the usage status.
- [ ] AC6 — **`iw` and `wpa_cli`.**
  - `tests/host/test_iw_cli.c` asserts `iw dev wlan0 scan` formats `BSS` blocks from a scan fixture, `iw dev wlan0 link` prints `Not connected.` with no link, and `iw scan` prints the moved-to hint with status 1.
  - `tests/host/test_wpa_cli.c` asserts the verb mapping onto the current daemon commands, and that with a fixture network whose psk is `s3cr3t-fixture`, no command output contains `s3cr3t-fixture` (`status`, `list_networks`, `get_network 0 psk` → `FAIL`).
- [ ] AC7 — **Renames.**
  - `boards/*/etc/shell/renamed` (or Q6's path in LINUX-01) contains `fwupd fwupdmgr`, `logs logread`, `edit nano` and `input evtest`.
  - tools/dbt/tests/test_linux02_names.py, reading the git index, fails if any `profiles/*/profile.yaml`, `boards/*/init.yaml`, `tests/board/*.yaml` or `docs/user/*.md` names an old command as a command.
  - `apps/system/bin/` has `killall`, `wpa_cli`, `fwupdmgr`, `logread`, `nano`, `evtest`, `i2cdetect` and `route`, and no `fwupd`, `logs`, `edit` or `input` directory.
- [ ] AC8 — **`evtest`.** `tests/host/test_evtest_fmt.c` asserts that an `EV_KEY` press of DuneOS `KEY_ENTER` prints `Event: time 1.234000, type 1 (EV_KEY), code 13 (KEY_ENTER), value 1` (the DuneOS code value), and that an `EV_REL` wheel event prints `type 2 (EV_REL), code 8 (REL_WHEEL)`.
- [ ] AC9 — **`ls` and `tail`.**
  - `tests/host/test_ls_fmt.c` asserts plain `ls` prints `dir` with no `/`, `-p` prints `dir/`, `-F` marks `/` and `*`, and the `-l` line matches `^[d-][rwx-]{9} +1 root +root +[0-9]+ [A-Z][a-z]{2} [ 0-9]{2} [0-9]{2}:[0-9]{2} name$`.
  - `tests/host/test_tail_cli.c` asserts `-n 0` prints nothing, `-n 100` on a 200-line file prints 100 lines, stdin is read with no FILE, `-n 1000` on stdin gives status 1 and a message, and `-f` prints no banner.
- [ ] AC10 — **`ifconfig`, `route`, `i2cdetect`, `reboot`.**
  - `tests/host/test_netdev_ifconfig.c` (extended) asserts: no `default via`, `ssid:` or `link:` line; `mtu` on the flags line; unknown interface gives status 1 and the net-tools message.
  - `tests/host/test_route_fmt.c` asserts the `Kernel IP routing table` header and a `0.0.0.0 <gw> 0.0.0.0 UG ... <if>` row.
  - `tests/host/test_i2c_cli.c` (extended) asserts the grid for devices at 0x34 and 0x51.
  - A host test of the reboot argument parser asserts `download` and `-f` are accepted, `-d 2` delays 2 s, and `-x` / `foo` are refused.
- [ ] AC11 — **Board script.** `tests/board/linux-02-commands.yaml` runs `ps`, `free`, `free -h`, `df`, `du -s /bin`, `ls -l /`, `ls -p /`, `kill -l`, `i2cdetect -y 0` (on boards with I2C), `ifconfig lo`, `ifconfig nosuch` (status 1), `route -n`, `reboot -x` (refused, no reboot) and `logs` (rename notice, then logread output). Each is checked with `expect` regexes for the headers above. `tests/board/smoke.yaml` still passes.
- [ ] AC12 — **Gates.**
  - `python3 tools/dbt.py test` is green.
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning on CardPuter and T-Embed.
  - `python3 tools/dbt.py buildall` passes.
  - `python3 tools/dbt.py system size --profile <p>` exits 0 for every cardputer-*, t-embed-*, m5stack-core-* and guition-* profile.
  - `python3 tools/dbt.py system check --profile <p>` passes for every profile (the recovery-path check still finds `reboot`).
- [ ] AC13 — **ABI.** If the pid listing or `kill` change any export, `abi.h` carries the next free `DUNEOS_ABI_VERSION` with a comment, and docs/dev/abi.md has the row.

## Out of scope

- **Commands not listed:**
  - `klog` → `dmesg` (an ADR 083 debt; the owner did not list it here, see Q10);
  - `services`/`start`/`stop`/`restart`, `sd`, `usbmode`, `battery`, `gpio`;
  - `i2c read|write|watch` → `i2cget`/`i2cset`;
  - `shot` (audit #48);
  - `run` (audit #27).
- **Changes that belong to other specs:**
  - the daemon side of WiFi (wpa_ctrl verbs, wpa_supplicant.conf): LINUX-03;
  - `/fwupd.pending` and other FHS paths: LINUX-03;
  - `/proc` or `/sys` readers for `ps`/`free`/`df`: LINUX-04 Q1 (if it adds them, switching readers is LINUX-04's job, output unchanged).
- **The input key-code values (ADR 019 E2).**
- **Files and areas this spec does not touch:** bspgen-generated files, `dependencies.lock`, and `arch/**`.

## Risks

- **RAM.**
  - Eight new bins and a larger `ps`/`free` add sysbin blocks; `cardputer-release` is near its 10% margin (tools/dbt/system.py:543). Drop renamed old bins in the same change, so a rename costs no block.
  - The memory-view tool (Q1) is a new bin.
- **Kernel (supervisor).**
  - Letting `kill` reach any pid changes ADR 064's "children only" rule. That needs an ADR 064 addendum, and a guard so a shell cannot kill itself silently (today `-EBUSY`).
  - A pid listing touches the supervisor's slot lock.
  - LEG-37 applies.
- **ABI.** A pid field in an exported snapshot struct is a layout change: bump to the next free number at merge (main 16; PWR-03 and BALA-03 are at 17; NET-SVC-01 plans 17).
- **Scripts and tests.** `ping host 3`, `kill NAME`, `iw join`, `logs` and `edit` in board scripts, profiles or docs break. AC7's guard and the in-tree sweep are the mitigation.
- **Secrets.**
  - `wpa_cli set_network N psk ...` passes the PSK in argv, which the shell writes to `/tmp/.exec_args` (bin_args.h:33). That is the same exposure as `iw join ssid psk` today.
  - No output, klog line or test log may contain it.
- **Exit statuses.** `evtest` and `ping` without `-c` run until stopped. Board scripts must always pass `-c` or a bounded stop.

## Open questions

- Q1 — Where does the per-app memory view of `ps` (data, stack used/reserved, heap used/reserved) and `free`'s region report go?
  Default: `pmap PID` (Linux's per-process memory map) for one app, plus a DuneOS-own `meminfo` bin for the region report and the whole table. `meminfo` carries the ADR 083 §4 reason: Linux exposes this as `/proc/meminfo`, a file, and DuneOS has no `/proc` unless LINUX-04 Q1 adds one.
- Q2 — Who may `kill` a pid that is not the caller's child?
  Default: whoever may call `duneos_supervisor_stop_by_name` today (no new permission bit). Killing the calling shell itself is refused as today (`-EBUSY` → `kill: (PID) - Operation not permitted`, status 1).
- Q3 — After `killall NAME` (TERM), should a `restart: always` service be relaunched?
  Default: yes. The signal ends it with 143 and the policy applies, as systemd does. `stop NAME` stays the way to stop without relaunch, documented.
- Q4 — `free`'s `Mem:` total on a PSRAM board: internal only, or internal + PSRAM?
  Default: internal + PSRAM, since Linux counts all RAM. `available` = largest-usable is not Linux's meaning, so `available` = free.
- Q5 — `df` Filesystem column: backend type (`littlefs`, `vfat`, `tmpfs`) or a device-like name (`/dev/mmcblk0p1`)?
  Default: the type name, as Linux shows for tmpfs. No block-device node exists (see LINUX-04).
- Q6 — `logread` before LINUX-03 lands: which files?
  Default: every `*.log` in the current log root (`/sd/log` or `/log`), in name order. LINUX-03 points it at its `/var/log/messages`.
- Q7 — `evtest` stop key: interrupt only (Linux), or keep ESC as well?
  Default: interrupt (stop request, Ctrl-C) only, as evtest. The doc says how to stop it from the device keyboard (g_shell's Ctrl-C).
- Q8 — Add `route -n`, or keep the default route in `ifconfig`?
  Default: add `route -n` (net-tools subset, read-only). Linux's ifconfig prints no route, and dropping the line without a replacement would lose information.
- Q9 — `i2cdetect` without `-y`: prompt "Continue? [Y/n]" as Linux, or refuse?
  Default: refuse with `i2cdetect: use -y (interactive confirmation not supported)`, status 1. A prompt needs stdin from the console, which a pipeline stage does not have.
- Q10 — Rename `klog` to `dmesg` here too?
  Default: no, it is not in the owner's list. It is recorded as the next item of ADR 083's debt list.

## Decisions (2026-12-22)
- Old names are removed in the same change, no alias, no compatibility path: profiles, scripts, tests/board, docs migrate together.
- Q1 (owner): the memory detail moves to /proc: `/proc/meminfo` carries free's region report (Linux keys first: MemTotal, MemFree, MemAvailable; DuneOS regions as extra named keys with their ADR 083 reason), and the per-app view goes to `/proc/<pid>/status` (Vm*-style lines) read by `ps`/`cat`; no `meminfo` or `pmap` bin. `free` reads `/proc/meminfo`, `df` reads `/proc/mounts` where useful, `route -n` reads `/proc/net/route`. This spec depends on LINUX-04 delivering /proc.
- Other defaults kept (Q2-Q10).
- Builders never run git reset/restore/checkout -- <path>/stash/worktree remove/commit --amend; never commit or restore dependencies.lock; board runs are the orchestrator's. ABI: take the next free number at merge (PWR-03, BALA-03, NET-SVC-01, NET-CORE-02a also bump it).

## Orchestrator notes before the first cycle (2026-12-23)
- Base: this branch already holds origin/main 4545f527, factory/linux-04 and factory/linux-01 (head c67293f9). Their ABI entries are numbered 18 and 19 here and will be renumbered at merge; take the next number for this spec only if it changes the ABI.
- **`sleep` is missing** (`sleep 1` gives 127, bench 2026-12-23). Add it as BusyBox has it: `sleep N[smhd]...`, operands added up, usage error on none or a bad one. It must block, not spin, and end at once on an interrupt.
- **RAM:** `dbt system size` puts the exec pool 5360 B short in stage S2a (launcher + iconcache) on `cardputer-release` and `cardputer-full` with both branches in (LINUX-04 alone recorded 1796 B). RAM is the owner's priority. This spec must not add to it; report the figure before and after, and say what each holder costs.
- **`sd eject|remount|format`:** the "hint: ... goes away" line is a diagnostic and goes to fd 2.
- **Usage-error status:** `sd` and `ifconfig` return 2 where `docs/dev/.../shell-scripting.md` says 1 for everything but `grep` and `test`. Align the commands with the table.
- **`Files scope`:** plain paths only; a note after a path is not matched by the harness.
- Board runs are the orchestrator's. No serial port in the cycle.

## Verifier findings of the first run, carried to the next one (2026-12-23)
The partial edits of the stopped second round are committed as a starting point; they were never verified. Fix every point, or say why not.
- **critical** `apps/system/bin/ifconfig/ifconfig.c`: int app_main returns the exit status, but the loader calls void (*entry)(void) and app_task_entry reports exit(0): on a board `ifconfig nosuch` and usage errors exit 0 (Scope 14, AC10, AC11 board step `ifconfig nosuch` status 1 will fail). Use duneos_exit(rc).
- **critical** `apps/system/bin/iw/iw.c`: Same int app_main return problem: the old verbs' moved-to hint, an unknown interface and usage errors all exit 0 on a board (Scope 17 and AC6 require 1).
- **critical** `apps/system/bin/wpa_cli/wpa_cli.c`: New bin with int app_main: every FAIL and usage error exits 0 on a board.
- **critical** `tests/host/test_tail_cli.c`: AC9 criteria not covered: stdin read with no FILE, `-n 1000` on stdin giving status 1 with a message, and `-f` printing no banner live in tail.c (tail_stream, follow) and no test exercises them.
- **major** `apps/system/bin/free/free.c`: Boot-stack peak and network ledger removed with no replacement readout. m5core-01.yaml says free feeds WORST_PEAK in test_main_task_stack_floor.py (LEG-37/STACK-01 floor); /proc/meminfo has no boot-stack key and /tmp/state/netmem is binary. The net_ram_* scripts still expect INTERNAL free/largest/low-water and the network section from free, so the ROADMAP line is wrong. Decision Q1 moves this detail into /proc: add the keys and switch the scripts to cat /proc/meminfo.
- **major** `apps/user/files/files.c`: EDIT_APP is still "edit": opening a text file from the explorer now gives `edit is not installed`, a path docs/user/editing-text.md documents. Outside the Files scope; the scope must be extended.
- **major** `tests/host/test_wpa_cli.c`: AC6: the mapping onto daemon commands (SCAN, JOIN ssid, DISCONNECT, RECONNECT) and the printed FAIL for get_network 0 psk are in wpa_cli.c and untested; the test checks parse kinds and the pure helpers only. Same for AC5 `-c 2 sends 2 and stops` (ping.c loop).
- **minor** `apps/system/bin/ifconfig/ifconfig.c`: New -Wunused-function warning: `outf` defined but not used (buildall).
- **minor** `docs/user/running-apps.md`: Still documents `i2c scan [bus]`, which was removed; test_linux02_names.py does not scan docs/user/*.md as AC7 requires.
- **minor** `docs/adr/033-cli-coreutils-conventions.md`: Still says sd, ifconfig, iw and fwupd use 2 for usage errors; they now use 1.
- **minor** `sdk/input/include/duneos/input.h`: Comment still says the side key's KEY_ESC ends bin/evtest; evtest now stops on interrupt only.
- **minor** `apps/system/bin/logread/logread_cli.c`: `.log` matched with strcmp (FAT 8.3 uppercase names are skipped, CLAUDE.md lesson); -f follows only the last file, while the spec says it follows them.
- **minor** `apps/system/bin/tail/tail.c`: A zero-size pseudo file (/proc/*) gives tail_start 0, so `tail -n 2 /proc/meminfo` prints the whole file; -f with stdin is silently ignored.
- **minor** `apps/system/bin/du/du.c`: do_scan keeps a 512 B child buffer per recursion level (the old du shared one buffer): a 16-deep tree can exceed the 8 KiB default stack.
- **minor** `apps/system/bin/reboot/reboot.c`: argc 0 (exec args unreadable) parses as no arguments and reboots instead of refusing like the other bins.
- **minor** `apps/system/bin/nano/nano.c`: Keyboard mode lost save-without-exit: the quit menu is Yes/No/Cancel only, although Write Out (^O) is a nano binding the editor had.
- **minor** `apps/system/bin/iw/iw_cli.c`: `iw dev wlan0 link` prints no freq line (Scope 7: SSID/freq/signal).
- **minor** `apps/system/bin/kill/kill_cli.c`: killall reports per-pid failures with the `kill:` prefix.
- **minor** `kernel/duneos_kernel/src/vfs/vfs_procfs.c`: vfs_procfs.c and vfs_procfmt.[ch] are outside the Files scope (justified by decision Q1 and the pid change). Also out of scope, comment/doc-only renames: CLAUDE.md, wifi_daemon.c, apps/user/{poll_smoke,sock_smoke,test_posix_sock}, sdk/input and sdk/log headers, ADR 064, ADR 079, mkdocs.yml.
Rulings:
- **Boot-stack peak:** it stays readable (LEG-37 and STACK-01 depend on it), as a DuneOS key of `/proc/meminfo`; the board scripts and `test_main_task_stack_floor.py` read it there. `duneos_boot.c` may be changed only to expose the mark it already takes: no new local, buffer or call frame on the boot path.
- **Network memory ledger:** its figures move to `/proc` too, and the `net_ram_*` scripts follow.
- The two flaky tests of the gate are fixed on origin/main (TEST-FLAKE-01), merged here: a red gate is now a real failure.
- `Files scope` was widened at the top. If another file is needed, stop editing it and report, rather than touching it.

## Verifier findings of the third run, carried to the next one (2026-12-23)
- **major** `tests/board/linux-02-commands.yaml`: New step `kill $(ps | grep usb_shell | sed 's/^ *\([0-9][0-9]*\) .*/\1/')` is wrong: DuneOS sed has no capture groups (re.c:56-69 compiles `\(` as a literal '(', sed.c:73 emits `\1` as a literal '1'), so sed passes the ps line through unchanged and the command becomes `kill <pid> root 0:00 usb_shell`. It passes on the CardPuter and the T-Embed only by accident (EBUSY plus three bad pids). On the M5Stack Core (uart_shell) and the Guition (jtag_shell), both in 'Delivered when', grep finds nothing, bare `kill` prints usage, and 'Operation not permitted' never appears: the step fails.
- **major** `kernel/duneos_kernel/src/child_table.c`: child_table.c and include/duneos/child_table.h are outside the spec's Files scope, and the 2026-12-23 ruling says to stop and report rather than touch another file. The new duneos_child_signal_guard only wraps duneos_child_chain_reaches, already tested by test_chain_reaches_ancestor_shell, so the guard could have been covered within scope.
- **minor** `docs/dev/network-memory.md`: Says '`MemFreeBytes:` closes the file', but on a CONFIG_DUNEOS_NET board the NetStep/NetSockets lines come after it (vfs_procfs.c:98-101).
- **minor** `apps/system/bin/wpa_cli/wpa_cli.c`: env_pending first creates /tmp/state/wpa_cli_pending at add_network time, typically with WiFi up, when /tmp is below its chunk threshold (CLAUDE.md lesson: create state files once at start). If the create fails, the code quietly goes back to handing out duplicate add_network ids.
Ruling: the own-shell guard stays in `child_table.c`/`.h`, where a host test reaches it; the `Files scope` now covers the kernel component, `docs/`, `tools/dbt/` and `apps/system/`. The point about the scope is therefore closed. Outside those paths, stop and report.
Finish what is left and nothing else: this branch is large enough.

## Merge and M5 Core runs (orchestrator, 2026-12-23)
Merged factory/linux-04 bbdb8096 (f33db4fa), then factory/linux-01 315afca6 with MAIN-FIX-02 and origin/main 7cdc9082 (36d6e413). ABI: 18 LINUX-04, 19 LINUX-01, 20 this spec (renumbered since: 18 LINUX-01, 19 LINUX-04, 20 this spec, the order of landing).
- `free` prints each line in one write, never past its buffer; `test_free_output` checks it with six-digit values under AddressSanitizer.
- Board scripts read their memory figures from `/proc/meminfo` (`MemFreeBytes` where the bound is 1 KiB or less) and use no removed name or form (`ping HOST N` and the `default via` line of `ifconfig` included, now in `test_linux02_names.py`). `test_netmem logs` writes to `/dev/kmsg`.
- Gates on 3c171125: pytest 4390 passed, 16 skipped; host suites green; `buildall` and the four kernel builds (CardPuter, T-Embed, M5 Core, Guition) pass. The pytest floor is 3531 (main 3296, MAIN-FIX-02 11, LINUX-01 124, LINUX-04 34, LINUX-02 66).
- Static RAM, CardPuter against main 4545f527: heap start -944 B, objects -954 B (`drv_gpio` -4108, `gpio_v2` +2568, `klog` +390).
- `dbt system size`, launcher + iconcache stage (S2a) on `cardputer-release` and `cardputer-full`: exec pool short by 5480 B, against 5360 B before this cycle. Still open.

M5Stack Core, `m5stack-core-default`, kernel and sysbin of f5575ee3; the scripts marked * are those of 3c171125 on the same image. No canary, watchpoint, panic or task-watchdog record. The boot-stack peak is 4364 of 5632 B (margin 1268 B), internal free 142500 to 144552 B.
| Check | Result |
| --- | --- |
| smoke ×3 | 8/8 each |
| `linux-02-commands` | 24/26, then 28/28 * |
| `linux-02-commands-net` (new) | 9/9 * |
| `linux-04-devices-noacm` | 14/14 |
| `linux-01-shell`, `-resident`, `-grep` | 11/11, 4/4, 3/3 |
| `m5core-01` (three boots) | 21/21 |
| `net_ram_idle` | 5/5 * |

The two failures of the first run were the script's. The own-shell `kill` step had a pipeline inside `$( )`, which a no-PSRAM shell does not support. `ifconfig lo` needs a started network stack, which this profile does not start.

Product defects seen, not fixed here:
- **`ps` in a pipeline prints processes twice** (10 of 10 runs of `ps | cat` and `ps | cat | cat | cat`). `/proc`'s `readdir` walks the pids by position while the slot list changes. `killall` uses the same walk, so by the code it can signal a process twice or miss one.
- **`/proc` handles pids of four digits only** (`ATTRFS_NAME_DIGITS`, read from the code, not run). Pids grow with each command, so past 9999 `ps` and `killall` would no longer see new apps.
- **A `|` inside `$( )` splits the outer line** in the no-PSRAM shells. main has the same code.
- `df` shows `/sys` and `/proc` with the root file system's size and use. `ls /` does not list `proc` and `sys`.
- `lo` is absent until the network stack starts, and then shows `mtu 0` and a zero `ether` line.

Open: the CardPuter, T-Embed and Guition runs.

## Orchestrator ruling after the M5 Core runs (2026-12-23) — changes requested
1. **`/proc` lists a process twice** (`ps` in a pipeline, 10 of 10 runs on the M5 Core): readdir walks the slots by position while the slot list changes. `killall` uses the same walk, so it could signal a process twice or miss one. Give the walk a stable order that a birth or a death cannot disturb (e.g. "the smallest pid greater than the last one returned", as Linux's `next_tgid` does), with no allocation and no lock held between two readdir calls. Host test: births and deaths between every two reads; no pid twice, no pid alive throughout missed. `killall` signals each matching pid once. The board script's `kill` step goes back to a plain `ps | grep`.
2. **Pids above 9999:** `/proc` parses four digits only, and every command takes a new pid, so a long-lived board would lose its new processes from `ps` and `killall`. Accept the whole pid range the kernel hands out; say in the reference page what happens at the wrap. Host test at 9999, 10000 and the wrap.
3. **The 16th process:** `ps`, `killall` and `/proc` drop any process beyond the 16th without a word. No fixed count: the walk of point 1 needs none. If a consumer must bound its own table, it says so on fd 2 and returns a status that is not 0.
4. **Small ones:** `df` does not list `/sys` and `/proc` (Linux hides zero-block file systems without `-a`); `ls /` lists every mount point, `/proc` and `/sys` included; `tail -n N` on an empty regular file prints nothing and exits 0; `logread -f` goes on after a rotation or a truncation; `route -n` ends its lines like every other command.
5. RAM: `dbt system size` now reads 5480 B short at the launcher + iconcache stage, 5360 B before the last merge. Say where the 120 B went and give them back if you can.
Not here: a `|` inside `$( )` on the no-PSRAM shells (main has it too), `lo` absent until the stack starts.
Board runs are the orchestrator's.

## RAM finding (point 5)
- **Where:** not in this spec's code. The figure was 5480 B on 3c171125 already, and between 26d93dea (5360 B, this branch before the merges) and 3c171125 the only change to the sources of the apps in the stage (usb_shell, launcher, iconcache and the two small boot services) is LINUX-01's `apps/system/shell_core` edit (`shell_errline.h`, `sh_write_eol`, the 126 B echo window, `fd_line`), which `usb_shell` compiles in. Nothing under `libdune`, `sdk`, `lib`, the launcher or `iconcache` differs. The cause is read from that diff; the 120 B were not measured per app, and the staged work of this cycle (bins and kernel only) leaves the figure at 5480 B (`dbt system size --profile cardputer-release`, this cycle).
- **Given back:** no. The 120 B are the price of LINUX-01's features in `shell_core` (the console line's one-write guarantee, the echo window, `fd_line`): no duplicated string or shrinkable buffer carries them, and trimming the code would undo those features.
- **`attrfs_handle_t`:** 10 B to 12 B (`pid` is an `int32_t` since pids reach INT_MAX), 6 handles in each of `/proc` and `/sys`: 24 B of kernel static RAM. Not given back: a 10 B layout needs a packed struct, whose unaligned `pid` access costs more code than the 24 B it saves.

## Orchestrator note (2026-12-23, after the stop on a worktree removal)
- **Never create a worktree or a clone, never remove one.** To compare with a base, use `git show <rev>:<path>`, `git diff <rev>` or `git archive` into `.harness/tmp/`. The leftover one is not yours to clean.
- The round 2 corrections are in the tree, unverified: start from them.
- The 120 B come from `apps/system/shell_core`, which is in scope: give them back if a simple change does it (a duplicated string, a buffer that can shrink); otherwise state them as the price of LINUX-01's features and stop there.

## M5 Core runs on the final tree (orchestrator, 2026-12-23), bd3908e3
smoke 8/8 ×3; `linux-02-commands` 29/29 (run from a copy whose `logread` step sends its output to `/dev/null`: the log files may sit on a personal SD card); `-net` 9/9; `linux-04-devices-noacm` 14/14; `linux-01-shell` 11/11, `-resident` 4/4, `-grep` 3/3; `m5core-01` 21/21.
Open: the CardPuter, the T-Embed and the Guition. The T-Embed was not flashed: dbt refuses while another board sits in ROM download mode.

## Orchestrator ruling (2026-12-23) — a struct the kernel writes into app memory grew
`duneos_slot_info_t` went from 76 to 80 B with `pid` (ABI 20). `duneos_supervisor_list_slots(out, count)` fills an array the APP allocates. Any caller built with the old layout reads shifted rows from the second one on, and a full table is written past the end of its buffer:
- in the tree, two private copies stayed at 76 B: `apps/system/shell_core/shell_cmds.c` (`shell_slot_t`, used by `bg_name_running`) and `apps/system/bin/services/services.c`;
- every already-built app that calls it. The CHANGELOG and `abi.h` say apps declaring an older ABI still load: for this call that is not safe.
Do:
1. `duneos_supervisor_list_slots` keeps its 76 B row, byte for byte, for ever. The pid reaches apps through a new additive export (its own row type with a size argument or a versioned name, so it can grow again), or through `/proc` alone if nothing in the tree needs more: choose the smaller. The two header copies of the old struct return to the old layout.
2. The two private copies go: `services` and the shell include the header.
3. Tests: `sizeof` and every offset of the old row pinned in the kernel and in the app header (host and static assert); a host test calls the old entry with an array of the old size between two guard zones, table full, and finds them intact; a pytest fails if a file under `apps/` or `sdk/` declares its own copy of a struct the kernel fills (shown red on a planted one). Look for the same defect in the other structs an app allocates and the kernel fills that this chain changed (LINUX-01, LINUX-04, NET-CORE): report each, fix those of this branch.
4. `abi.h`, `docs/dev/abi.md` and the CHANGELOG say what really happens. The ABI number stays 20 on this branch.
Nothing else in this cycle. No worktree, no clone. Board runs are the orchestrator's.
