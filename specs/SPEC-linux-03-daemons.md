# SPEC — LINUX-03: daemons take the Linux daemon's name, flags and configuration format

Status: APPROVED (owner 2026-12-22)
Verified: .harness/runs/factory-run-20261223-224653.jsonl
Blocking questions: none
Files scope: apps/system/**, apps/user/settings/**, apps/user/wifi/**, sdk/log/**, sdk/net/**, profiles/**, boards/m5stack-cardputer/ram_budget.yaml, boards/m5stack-core/ram_budget.yaml, boards/lilygo-t-embed-cc1101/ram_budget.yaml, kernel/duneos_kernel/include/duneos/**, tests/host/**, tests/board/**, tools/dbt/**, docs/**, project/**, CHANGELOG.md, ROADMAP.md, CLAUDE.md, mkdocs.yml, .github/workflows/ci.yml, apps/system/logd/**, apps/system/syslogd/**, apps/system/telnet_shell/**, apps/system/telnetd/**, apps/system/wifi_daemon/**, apps/system/wpa_supplicant/**, apps/system/ntpd/**, apps/system/kb_iomatrix/**, apps/system/bin/wpa_cli/**, apps/system/bin/logread/**, apps/system/bin/fwupdmgr/**, apps/system/bin/iw/**, apps/system/battery_daemon/**, apps/system/battery_pub/**, apps/system/bin/battery/**, apps/user/wifi/**, apps/user/wifiscan/**, apps/user/settings/**, sdk/log/**, sdk/net/**, kernel/duneos_kernel/include/duneos/libdune.h, kernel/duneos_kernel/include/duneos/ambient.h, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/src/init.c, kernel/duneos_kernel/src/vfs/**, kernel/duneos_kernel/src/vfs_tmp.c, kernel/duneos_kernel/src/symbols.c, libdune/src/**, boards/*/etc/**, boards/*/init.yaml, profiles/**, tools/dbt/**, tests/host/**, tests/board/**, docs/**, ROADMAP.md, CHANGELOG.md, .github/workflows/ci.yml, .gitignore, arch/xtensa_esp32s3/hal/hal_companion_hosted.c, kernel/duneos_kernel/src/drivers/net/drv_raw80211.c, kernel/duneos_kernel/src/drivers/net/drv_wifi.c, kernel/duneos_kernel/src/drivers/net/wifi_netif.c, kernel/duneos_kernel/src/diag/ble_probe.c, kernel/duneos_kernel/src/diag/ble_probe_model.h, kernel/duneos_kernel/Kconfig, platform/esp_idf/setup.cmake, apps/user/sock_smoke/**, apps/user/tcp_client/**
Depends on:
- LINUX-01 (stderr, exit statuses, rename hook) and LINUX-02 (`wpa_cli`, `logread`, `fwupdmgr` exist).
- NET-SVC-01 owns `hostapd`, `dnsmasq` and ifupdown and excludes `apps/system/wifi_daemon/**`. Merge it first, or rebase on it: its `/tmp/state/hostapd`, `/tmp/state/dnsmasq`, `/tmp/state/ifstate` and its ifdown-vs-wifi_daemon behaviour (ADR 079 addendum) must follow this spec's renames and `/run`.
- `ntpd` on Ethernet needs NET-CORE-02a's any-link export.

Delivered when: the verifier approves AND the orchestrator has run `tests/board/linux-03-daemons.yaml` green on the CardPuter (USB 3-2), the T-Embed (USB 3-4) and the M5Stack Core (CP2104). That covers WiFi join from a migrated known.yaml, ntpd sync, syslogd rotation, telnetd on a set port, and a kb_iomatrix override, plus 3 cold boots per board with no overflow or watchdog record (LEG-37: boot paths, init and the kernel's state-file path change). Ethernet sync has no bench board and stays host-tested; ROADMAP records that.

## Context

ADR 083 §2 asks two things of a daemon. It takes the name of the Linux daemon that does the same job. It reads that daemon's own configuration path and format, as a subset in which unknown keys are refused by name, with a `/data/<daemon>/` override. §3 adds that a person must be able to configure on the device. Re-verified on origin/main e03ad620:

- **The `/etc/<app>/config.yaml` rule.** libdune.h:202-217 states it as "DuneOS standard" and claims it "mirrors /etc on Linux". `logd` (logd.c:62-76), `wifi_daemon` (legacy merge, wifi_daemon.c:102) and `kb_iomatrix` use it.
- **`logd`.**
  - It reads YAML keys `file_cap_kb`, `dir_cap_kb` and `interval_s` from `/etc/logd/config.yaml`.
  - It writes under `/sd/log` or `/log` (logd.c:170), and apps append their own files through `dlog` (sdk/log/dlog.c:36-41).
  - Its line format is `[sec.ms] L app: msg`.
  - It drains the kernel log and rotates (ADR 038).
  - `fwupd` writes `/sd/var/log/fwupd.log` (fwupd.c:39,372), a second log root.
- **`telnet_shell`** listens on fixed port 23 (telnet_shell.c:27) and starts its built-in shell. It has no flags.
- **`wifi_daemon`** (wifi_daemon.c:1-31, 95-106, 466-492):
  - Its verbs are `SCAN`/`DISCONNECT`/`RECONNECT`/`STATUS`, which match wpa_ctrl, plus the invented `JOIN`/`JOINTEMP`/`SURVEY [PASSIVE]`.
  - Known networks live in `/data/wifi/known.yaml`, seeded from `/etc/wifi/known.yaml`, and the legacy `/etc/wifi_daemon/config.yaml` is merged in.
  - SNTP runs inside it against the constant `pool.ntp.org` (:68, :286-308) with no config, so an Ethernet board never syncs (ADR 053).
- **Who talks to the daemon by its mailbox name `"wifi_daemon"`.**
  - The apps `bin/iw`, `bin/fwupd`, `apps/user/wifi` and `apps/user/wifiscan`.
  - The tests tools/dbt/rambudget.py, test_main_fix_01.py, test_net_services_ledger.py, test_rambudget.py and test_temp_join_never_saves.py.
  - Profiles: cardputer-default, cardputer-net, cardputer-full and cardputer-release.
- **`kb_iomatrix`.** Its config (boards/m5stack-cardputer/etc/kb_iomatrix/config.yaml) says "Edit + re-flash the sysbin to change", which breaks §3. It has no Linux counterpart (keymaps and sticky keys live in kbd/XKB), so YAML is allowed with a reason.
- **Runtime state.**
  - Binary state files live under `/tmp/state/*` (ambient.h), with the outliers `/tmp/battery`, `/tmp/net_status` and `/tmp/companions`.
  - The kernel itself writes `AMBIENT_STACK_PATH`.
  - ADR 027 justifies the binary format but not the path; Linux uses `/run`.
  - NET-SVC-01 adds `/tmp/state/{hostapd,dnsmasq,ifstate}` and notes "DuneOS has no /run".

## Scope

1. **The config rule.**
   - libdune.h's comment says `/etc/<app>/config.yaml` is the convention for DuneOS-own apps with no Linux counterpart only, overridden by `/data/<app>/config.yaml` (ADR 080).
   - A daemon with a Linux counterpart reads that daemon's path and format.
   - `duneos_config_path` stays; a `/data`-first lookup helper is added if the Builder needs one.
   - ADR 083 gets an addendum stating this.
2. **`logd` becomes `syslogd`.**
   - **Flags:** BusyBox `-O FILE` (default `/var/log/messages`, Q2), `-s SIZE` (KiB before rotation), `-b N` (rotated files kept) and `-n` (accepted; DuneOS daemons always run in the foreground). Everything else is refused.
   - **`/etc/syslog.conf` subset:** `<selector> <file>` lines with facility `*` or `kern`/`user`/`daemon` and priority `.*`/`.err`/`.warning`/`.info`/`.debug`. Any other syntax is refused naming the line. The override is `/data/syslogd/syslog.conf`.
   - **Line format:** `Mmm dd hh:mm:ss <host> <tag>[<pid>]: <msg>`. `<host>` is from `/etc/hostname` (Q3) and the time is the wall clock, or the epoch before sync.
   - The `dlog` API keeps its calls and changes its line format and root.
   - `/dev/log`: Q1.
   - The old YAML keys are refused with a message pointing at the flags.
3. **One log root.**
   - Every writer (`syslogd`, `dlog`, `fwupdmgr`) uses one `/var/log`-shaped root: `/sd/var/log` when the SD is mounted, else `/var/log` on flash, capped as today.
   - `logread` (LINUX-02) reads `messages` there.
4. **`telnet_shell` becomes `telnetd [-p PORT] [-l PROG] [-F]`.**
   - `-p` defaults to 23.
   - `-l` accepts only its built-in shell, named `/bin/sh` (Q4).
   - `-F` is accepted (foreground is the only mode).
   - Other flags are refused.
5. **SNTP leaves `wifi_daemon` and becomes `ntpd [-n] [-q] [-p SERVER]...`.**
   - `-p` may repeat. With no `-p`, it reads `/etc/ntp.conf`'s `server` lines (subset: `server HOST [iburst]`; other keywords refused by name), overridden by `/data/ntpd/ntp.conf`.
   - `-q` syncs once and exits.
   - It syncs whenever any interface has a default route (WiFi or Ethernet).
   - `wifi_daemon`/`wpa_supplicant` no longer calls `sntp_*`. The `sdk/net/sntp.c` scheduler moves with it.
   - Profiles that start the WiFi daemon start `ntpd` too.
6. **`wifi_daemon` becomes `wpa_supplicant`.**
   - **Invocation:** `wpa_supplicant [-i IF] [-c FILE] [-B]`. `-B` is accepted, `-i` defaults to `wlan0`, and `-c` defaults to `/data/wpa_supplicant/wpa_supplicant.conf`, else `/etc/wpa_supplicant/wpa_supplicant.conf`.
   - **`wpa_supplicant.conf` subset:** `ctrl_interface=` (accepted, ignored, named), `update_config=1`, and `network={ ssid="..." psk="..." | psk=<64 hex> key_mgmt=WPA-PSK|SAE|NONE priority=N scan_ssid=1 disabled=1 }`. Any other key is refused by name.
   - **Control verbs,** sent through the mailbox (named deviation: no `/var/run/wpa_supplicant/<if>` socket): `PING`, `STATUS`, `SCAN`, `SCAN_RESULTS`, `LIST_NETWORKS`, `ADD_NETWORK`, `SET_NETWORK`, `GET_NETWORK`, `SELECT_NETWORK`, `ENABLE_NETWORK`, `DISABLE_NETWORK`, `REMOVE_NETWORK`, `SAVE_CONFIG`, `DISCONNECT`, `RECONNECT`.
     - `JOIN` becomes `SELECT_NETWORK` on a saved network.
     - `JOINTEMP` becomes `ADD_NETWORK` + `SET_NETWORK key_mgmt NONE` + `SELECT_NETWORK` without `SAVE_CONFIG` (not saved, not retried).
     - `SURVEY [PASSIVE]` becomes `SCAN_RESULTS` per BSSID; the passive mode is Q5.
   - `GET_NETWORK N psk` answers `FAIL`, as wpa_supplicant does.
   - `wpa_cli`, `iw`, `apps/user/wifi`, `apps/user/wifiscan`, settings and every test that names the slot move to the new verbs and name.
7. **Migration from known.yaml.**
   - At start, when no `/data/wpa_supplicant/wpa_supplicant.conf` exists and `/data/wifi/known.yaml` (or the `/etc/wifi/known.yaml` seed, or the legacy `/etc/wifi_daemon/config.yaml`) does, the daemon writes the `.conf` once with every network and logs `migrated N networks from known.yaml`. It never logs an SSID's key.
   - The old files are left in place and no longer read (Q6).
   - Board seeds move to `boards/*/etc/wpa_supplicant/wpa_supplicant.conf`.
8. **`kb_iomatrix`.**
   - It reads `/data/kb_iomatrix/config.yaml` first, then `/etc/kb_iomatrix/config.yaml`.
   - A `restart kb_iomatrix` applies an edit.
   - The header comment says how to edit on the device (`nano /data/kb_iomatrix/config.yaml`).
   - Its ADR 083 §4 reason (no Linux tool configures a GPIO matrix's latch modes per modifier) is written in the reference page.
9. **`/tmp/state` becomes `/run`.**
   - Runtime state files move to `/run/<name>` (`/run/wifi`, `/run/wifi_scan`, `/run/kbd`, `/run/battery`, `/run/net_status`, `/run/companions`, the kernel's stack record, and NET-SVC-01's `/run/hostapd`, `/run/dnsmasq` and `/run/network/ifstate`).
   - `/run` is served from the same tmpfs RAM as `/tmp`, with no second pool (Q7).
   - `ambient.h` macros are the single source. The binary formats keep ADR 027's reason.
10. **Renames and compatibility.**
    - The old app names (`logd`, `telnet_shell`, `wifi_daemon`) in an on-device `/init.yaml` or `/sd/init.yaml` start the new app with one `klog_w` naming the rename.
    - `dbt system check` refuses a profile that names an old one, with the new name in the message.
    - Both compatibility paths are removed one tagged release after merge (a ROADMAP.md row).
11. **Docs.**
    - docs/user/ gets reference pages for `syslogd`/`syslog.conf`, `telnetd`, `ntpd`/`ntp.conf` and `wpa_supplicant`/`wpa_supplicant.conf`, each with every accepted key and every named deviation. They also cover the migration and the `/run` layout.
    - ADRs 027, 038, 044, 053 and 080 get addenda.
    - ROADMAP.md and CHANGELOG.md mark these as breaking.

**Builder rules.**
- **Git:**
  - Never `git reset`, `git restore`, `git checkout -- <path>`, `git stash`, `git worktree remove` or `git commit --amend`.
  - Never commit or restore `dependencies.lock`.
  - Every cycle runs `--no-ship`.
  - Commit before running the tests that read the git index.
- **Docs:** `docs/` is product documentation (no ticket IDs, phases or board runs).
- **Disk:** no worktree or build under `/tmp`.
- **Secrets:**
  - Never print, log or commit a WiFi secret.
  - Fixtures use obviously fake keys, and every test asserts they never reach output.

## Acceptance criteria

- [ ] AC1 — **`syslog.conf` and flags.** `tests/host/test_syslogd_conf.c` asserts:
  - `*.* /var/log/messages` and `kern.err /var/log/kern` parse;
  - `mail.* x` and `*.* @host` are refused naming line N;
  - `-s 64 -b 2` rotates at 64 KiB keeping 2 files;
  - `-x` gives the usage status;
  - a YAML `file_cap_kb:` file is refused with the hint.
- [ ] AC2 — **Line format.** `tests/host/test_dlog_format.c` asserts a record from app `wifi` pid 7 at 1767225600 s formats as `Jan  1 00:00:00 duneos wifi[7]: msg`, and that both dlog and syslogd resolve the same root for SD present and absent.
- [ ] AC3 — **`telnetd`.** `tests/host/test_telnetd_args.c` asserts:
  - no flags gives port 23;
  - `-p 2323` gives 2323;
  - `-p 0` and `-p 70000` are refused;
  - `-l /bin/sh` is accepted, `-l /bin/ls` refused;
  - `-F` is accepted.
- [ ] AC4 — **`ntpd`.**
  - `tests/host/test_ntpd_conf.c` asserts `server a iburst` and `server b` give [a, b], `driftfile x` is refused by name, and `-p c` overrides the file.
  - `tests/host/test_sntp.c` still passes, against its new home.
  - tools/dbt/tests/test_ntpd_out_of_wifi.py, reading the git index, fails if any `apps/system/wpa_supplicant/` source calls `sntp_`.
  - A host test of the scheduler asserts a sync is due when only `eth0` has a default route.
- [ ] AC5 — **`wpa_supplicant.conf`.** `tests/host/test_wpa_conf.c` asserts:
  - two `network={}` blocks parse with ssid, psk, priority and key_mgmt;
  - `psk=` with 64 hex is accepted;
  - `eap=PEAP` and `pairwise=CCMP` are refused by name with the line;
  - `SAVE_CONFIG` round-trips a file byte-identically for the accepted subset.
- [ ] AC6 — **Control verbs.**
  - `tests/host/test_wpa_ctrl.c` asserts each Scope 6 verb's reply shape against wpa_supplicant's (`OK`/`FAIL`/the network id, `SCAN_RESULTS` header `bssid / frequency / signal level / flags / ssid`).
  - It asserts that `GET_NETWORK 0 psk` gives `FAIL`.
  - It asserts that the `JOINTEMP` equivalent never writes the file. tools/dbt/tests/test_temp_join_never_saves.py is ported to the new verbs and passes.
- [ ] AC7 — **Migration.** `tests/host/test_wpa_migrate.c`:
  - builds a known.yaml with 3 networks, one with key `fake-secret-AC7`, plus a legacy `ssid:/password:` file;
  - asserts the written `.conf` holds 4 networks;
  - asserts a second start does not rewrite it;
  - asserts the captured log and stdout never contain `fake-secret-AC7`.
- [ ] AC8 — **No old names.** tools/dbt/tests/test_linux03_names.py, reading the git index, fails if:
  - any source, profile, `init.yaml` or `tests/board/*.yaml` sends to or starts `wifi_daemon`, `logd` or `telnet_shell`, except the compatibility map and its test;
  - any source opens a `/tmp/state/` or `/tmp/battery`, `/tmp/net_status` or `/tmp/companions` path;
  - any non-own daemon calls `duneos_config_path`.
- [ ] AC9 — **`kb_iomatrix` override.** A host test of the kb_iomatrix config loader asserts the `/data` file wins over `/etc`, and that a key outside the four modifiers is refused by name. The CardPuter seed's header no longer says "re-flash".
- [ ] AC10 — **Init compatibility.** A host test of init.c's name mapping asserts an entry named `wifi_daemon.dap` starts `wpa_supplicant.dap` with one warning. `dbt system check` on a fixture profile listing `logd` exits non-zero with `syslogd` in the message.
- [ ] AC11 — **Board script.** `tests/board/linux-03-daemons.yaml` checks:
  - `cat /run/wifi` exists after boot on a WiFi profile;
  - `wpa_cli status` reports `wpa_state=COMPLETED` on the bench AP from a migrated file;
  - `wpa_cli get_network 0 psk` gives `FAIL`;
  - `ntpd -q -p pool.ntp.org` gives status 0 and `date` shows a year ≥ 2026;
  - `logread` shows a line matching `^[A-Z][a-z]{2} [ 0-9]{2} \d\d:\d\d:\d\d \S+ \S+\[\d+\]: `;
  - `telnetd -p 2323` is reachable from the bench PC (orchestrator step);
  - after `echo 'fn: momentary' > /data/kb_iomatrix/config.yaml; restart kb_iomatrix`, the status bar no longer latches FN (a human check, batched).
- [ ] AC12 — **Gates.**
  - `python3 tools/dbt.py test` is green.
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning on CardPuter and T-Embed.
  - `python3 tools/dbt.py buildall` passes.
  - `python3 tools/dbt.py system size --profile <p>` exits 0 for every cardputer-*, t-embed-* and m5stack-core-* profile with `ram_budget.yaml` unchanged.
  - `python3 tools/dbt.py system check` passes for every profile.

## Out of scope

- **Owned by other specs:**
  - `hostapd`, `dnsmasq`, ifupdown and `ap_smoke`'s passphrase file (audit #47): NET-SVC-01;
  - `/dev/log` as a kernel node beyond Q1's default, and `/dev/kmsg`: LINUX-04.
- **Not changed here:**
  - time zones (`TZ`, `/etc/localtime`): UTC stays;
  - `/fwupd.pending`, `/board.info` and the `/etc/*.sh` scripts (audit #45): a follow-up;
  - `battery_daemon`'s name (no Linux daemon does exactly this; upower is the closest; a follow-up);
  - the `services`/`start`/`stop` names.
- **Files and areas this spec does not touch:**
  - bspgen-generated files and `dependencies.lock`;
  - `boards/*/board.yaml`;
  - `arch/**`, and every kernel driver.

## Risks

- **RAM on the CardPuter.**
  - `ntpd` is a new resident task with a stack and data pool where SNTP used to share `wifi_daemon`'s. Size it with the auto-sizing rules (ADR 029) and keep `ram_budget.yaml` unchanged (AC12). If it does not fit, `ntpd -q` started on link-up and exiting is the fallback (Q8).
  - The wpa_supplicant.conf parser is larger than the known.yaml one: keep its buffers on the heap during a parse.
- **Kernel paths.** `/run` touches the tmpfs mount and the kernel's own state write at boot: LEG-37 applies. With WiFi up, `/tmp` is below its chunk threshold (CLAUDE.md, ADR 034 addendum), so moving files must not add a second write of a state file.
- **Secrets.**
  - The migration reads every stored key. A debug log, a failed-parse message that echoes the line, or a test diff could leak one.
  - Parse errors name the key and line number, never the value.
- **Users' existing setup.**
  - A user's `/data/wifi/known.yaml` must keep working through the first boot (migration).
  - A user's `/sd/init.yaml` naming `wifi_daemon` must keep working (Scope 10).
- **NET-SVC-01 ordering.** Both specs edit profiles, settings and state paths. Whichever merges second rebases and carries the other's renames.
- **ABI.** If `/run` needs a new exported path helper or ambient struct change, bump to the next free number at merge (main 16; PWR-03 and BALA-03 are at 17; NET-SVC-01 plans 17).
- **Sysbin.** New daemon and conf files vs the `cardputer-release` margin. Delete the old `.dap` and YAML seeds in the same change.

## Open questions

- Q1 — `/dev/log`?
  Default: not in this spec, recorded as a named deviation. Linux's `/dev/log` is an `AF_UNIX` datagram socket and DuneOS has no `AF_UNIX`, while a devfs node would add a kernel driver and a ring in internal RAM. Apps keep writing through `dlog`, which now emits the syslog line format. Revisit with LINUX-04's `/dev/kmsg`.
- Q2 — One `/var/log/messages` for everything, or keep per-app files under `/var/log/`?
  Default: per-app files keep working (dlog's behaviour, which logread can still read). `syslogd` writes `messages` for the kernel log and for `*.*` selectors.
- Q3 — `<host>` in log lines?
  Default: the first line of `/etc/hostname` if present, else `duneos`. A board seed may ship `/etc/hostname` with the board name.
- Q4 — `telnetd -l`: accept any bin path, or only the built-in shell?
  Default: only `/bin/sh`, meaning the built-in shell (on PSRAM boards it already hands interpreter lines to `/bin/sh`). Another program cannot own a socket as its console today.
- Q5 — `SURVEY PASSIVE` has no wpa_ctrl equivalent.
  Default: keep it as `DUNEOS_SURVEY_PASSIVE`, a prefixed extension verb with its ADR 083 §4 reason (wpa_ctrl has no passive-scan request; Linux does it with `iw dev <if> scan passive`). `iw dev <if> scan passive` is wired to it.
- Q6 — After migration, delete known.yaml or leave it?
  Default: leave it, unread, and document that the user may delete it. Silent deletion of user data is not acceptable.
- Q7 — `/run` as its own tmpfs mount, or a directory of the existing tmpfs reachable at `/run`?
  Default: the existing tmpfs, reachable at `/run`, with no second pool: one mount-table entry of 12 (`DUNEOS_VFS_MOUNT_MAX`) and no new RAM. If the Builder finds a second mount of one backend impossible without new state, it stops and reports.
- Q8 — `ntpd` resident, or `ntpd -q` run on each link-up?
  Default: resident, as BusyBox `ntpd` is, unless AC12's RAM budget fails; then `-q` on link-up is used, with the reason recorded.

## Decisions (2026-12-22)
- Renamed daemons and commands keep no alias. Every default kept (Q1-Q8).
- Builders never run git reset/restore/checkout -- <path>/stash/worktree remove/commit --amend; never commit or restore dependencies.lock; board runs are the orchestrator's. ABI: take the next free number at merge (PWR-03, BALA-03, NET-SVC-01, NET-CORE-02a also bump it).

## Orchestrator ruling (2026-12-23): no log in flash
Owner's rule: a log line is never written to flash. Today `sdk/log/dlog.c:36` falls back to `/log` on the flash file system when no card is mounted, for every daemon, and once a file passes 512 B each line costs about one erase (host figures in `specs/SPEC-flash-boot-01.md`). `wifi_daemon` alone writes one line a minute while a known network refuses the board.
- Without a card there is no log file: `syslogd` and `dlog` never create or append to anything under `/log`, `/var/log` or `/data` on flash. Warnings and errors go to the kernel ring (`/dev/kmsg`), info lines are dropped; `logread` then shows the ring.
- With a card the files live on the card, as today.
- Repeated faults (connect, scan, clock sync) log a bounded number of lines until the next success, whatever the destination: a pure function, host test over 1000 failures.
- A test fails if any in-tree app or SDK file opens a path for writing whose name matches a log on a flash mount.

## Orchestrator notes before the first cycle (2026-12-23)
- Base: e1c8afcf holds origin/main 7cdc9082 and the whole unmerged chain (MAIN-FIX-02, WDT-LS-01, LINUX-04, LINUX-01, LINUX-02, NET-SVC-01 with 01B, INPUT-ISR-01, FLASH-BOOT-01). ABI 21 here; take 22 only if this spec changes the ABI.
- **Never create or remove a worktree or a clone.** To compare with a base, `git show <rev>:<path>` or `git archive` into `.harness/tmp/`.
- **RAM and flash are tight:** `cardputer-release` has 30 free blocks for a margin of 26, `t-embed-release` 19 (an owner decision is pending on its partition), the launcher + iconcache stage is 5428 B short, and the M5 Core has 1544 B of exec pool left beside `bala`. Splitting SNTP out into `ntpd` must not add a resident stack where one can be avoided: Q8's fallback (`ntpd -q` on link-up) is the default on boards without PSRAM unless the figures show the resident form costs under 1 KB. State every daemon's stack, data and image size before and after.
- Secrets: a passphrase is never printed, logged, or put in a test, a doc or a commit; tests use the fixed fake values the tree already has.
- `known.yaml` migration: read once, never deleted, and a failure to write the new file leaves WiFi working from the old one.
- The `hostapd_cli` and Settings lookups that stop at 16 slots are fixed here, since both look for a daemon.
- `apps/system/btn_gpio` is an empty stub that nothing starts: remove it.
- `Files scope`: outside it, stop and report.
- Board runs are the orchestrator's.

## Orchestrator notes, fix round 3 (2026-12-23)
- Files scope extended to `.gitignore` (the new `wpa_supplicant.conf` credential seed must stay ignored) and to the comment/string-only renames in `hal_companion_hosted.c`, `drivers/net/{drv_raw80211,drv_wifi,wifi_netif}.c`, `diag/ble_probe*`, `Kconfig`, `platform/esp_idf/setup.cmake`, `apps/user/sock_smoke`, `apps/user/tcp_client`. `boards/m5stack-core/board.yaml` stays excluded.
- Recover RAM by shrinking code, never by dropping boot services or commands from a profile: the profile changes of round 2 are reverted.

## Orchestrator ruling after three rounds (2026-12-23): resident code has a budget
Linux's names and file formats must not cost the CardPuter its launcher or its clock. What stays loaded does only what must stay loaded; everything that runs once is a program that starts, works and exits.
**Ceilings on the CardPuter, exec bytes as `dbt system size` counts them:** `wpa_supplicant` 7000 (`wifi_daemon` was 6008), `syslogd` 2400 (`logd` was 1368), `telnetd` and `kb_iomatrix` no larger than on the base. `cardputer-net`, `-release` and `-full` pass every gating stage; `ntpd -q` loads beside the launcher and WiFi (S3q fits); the launcher + iconcache stage is no worse than the base's 5428 B; the sysbin margins hold.
How:
1. **Migration out of the daemon.** Reading `known.yaml` and the older `config.yaml` is done once per board: a separate program (`wpa_migrate`) that `wpa_supplicant` or the service list starts only when `/data/wpa_supplicant/wpa_supplicant.conf` is absent and an old file is present. It accepts keys in ANY order, as `known_yaml_merge_legacy` did, writes the new file, reads it back, never deletes the old one, never prints a value. Host tests: `password` before `ssid`, several networks, quotes, CRLF, a full flash.
2. **One small parser.** `wpa_supplicant.conf` is read by one tokenizer shared with what writes it (`SAVE_CONFIG`); no table of messages in the resident image: an unsupported key is reported by name and line with one format string. Validation that needs text goes to a checking program or to `wpa_cli`.
3. **`syslogd`:** facility.level selectors and a path, the ring to a file on the card, rotation by size. No remote target, no unused syntax: anything else in `syslog.conf` is refused with its line number.
4. **Logging helper (`dlog`):** with a card mounted, an app's lines go to its own file on the card, as today, whether or not `syslogd` runs. Without a card, warnings and errors go to the ring and info lines are dropped. Never flash. The ring keeps room for panic output: info lines never enter it.
5. Before writing code, list in this spec the exec bytes of each function group of the two daemons (link map), then what each step gave back. Shrink, do not drop a boot service or a command from a profile.
Also close the verifier's remaining findings in `.harness/runs/verifier-3.md` (the ported test, the unknown-key message, `duneos_temp`, the streak byte, the ROADMAP rows). The `boards/` false alarm of `test_net_core_02a` goes away once the tree is committed: commit before the gate.
The orchestrator measures the T-Embed and M5 Core profiles.

## Link map and what each step gave back (round 4)

Exec bytes = `.text` + `.literal` rounded to 4, as `dbt system size` counts them. The per-object figures are the compiled objects before the link's `--gc-sections` (an object's unused functions go at the link); the last column is the app's figure after the link. Measured on the CardPuter with `.harness/tmp/mo.py` (section sizes of `build/*.o`) before any round-4 code.

| App | Object (exec B before gc) | Linked |
| --- | --- | --- |
| `wpa_supplicant` | `wpa_supplicant.c` 4104 (`app_main` 2064, `connect_net` 412, `op_status` 220), `wpa_conf.c` 3376 (`feed_line` 584, `wpa_net_set` 424, `emit` 272, `wpa_conf_save` 248, `wpa_conf_each_line` 236), `wpa_ctrl.c` 2148 (`exec_line` 1424, `wpa_parse_args` 220), `known_yaml.c` 1864, `wpa_migrate.c` 1092 (`mig_line` 476, `wpa_boot_load` 420), `logfmt.c` 588, `wpa_scan.c` 756, `wifi_policy.c` 520, `dlog_ring.c` 276 | 10440 (`wifi_daemon` 6008) |
| `syslogd` | `syslogd.c` 2400 (`app_main` 2024, `snapshot` 148), `syslogd_cli.c` 1992 (`syslogd_conf_parse` 788, `syslogd_parse_kmsg` 364, `syslogd_parse_args` 320, `syslogd_rotate` 164), `logfmt.c` 588 (`log_format_line` 500) | 5256 (`logd` 1368) |
| `kb_iomatrix` | `kb_iomatrix.c` 1960, `kb_config.c` 680, `dlog_ring.c` 276 | 3244 (base 2804, measured by building the base source with the base `dlog.c`) |
| `telnetd` | `telnetd_args.c` 180, shell | 24808 (`telnet_shell` 24144, same method) |
| `ntpd` | `ntpd.c` 1652, `ntpd_conf.c` 892, `sntp.c` 1032, `dlog.c` 1216 | 4940 |

Reading: `wpa_supplicant` carries 2956 B (before gc) of the one-time migration (`known_yaml.c` + `wpa_migrate.c`); `syslogd` carries the directory scan and cap (`snapshot`, `rotate_big`, `dir_total`, `file_size`, `is_rotated`, about 700 B) and a general selector parser; `kb_iomatrix` carries a second parser beside the loader.

### What each step gave back (exec bytes, CardPuter, as `dbt system size` counts them)

| Step | App | Before | After | Gave back |
| --- | --- | --- | --- | --- |
| The known.yaml / config.yaml migration moves out into the one-shot `wpa_migrate` | `wpa_supplicant` | 10440 | 9488 | 952 |
| No `DLOGI` in a ring-only daemon, no write-failure text beyond the RAM-02 guard | `wpa_supplicant` | 9488 | 9292 | 196 |
| Arguments through `duneos_bin_args_flags`, one usage message, `wpa_parse_args` in one pass | `wpa_supplicant` | 9292 | 8904 | 388 |
| One `wpa_supplicant.conf` error form (`line N: cannot use 'KEY'`), the writer shares the key table with the reader and writes line by line (no callback layer); the in-memory text parse and serialize leave the library (the host suite round-trips through `wpa_conf_load` and `wpa_conf_save`) | `wpa_supplicant` | 8904 | 8620 | 284 |
| One fault streak for every cause, one `warn()` | `wpa_supplicant` | 8620 | 8596 | 24 |
| The conf path is `/data/wpa_supplicant/` and a `mkdir`, no `duneos_data_path()` (which pulled in the slot listing) | `wpa_supplicant` | 8596 | 8176 | 420 |
| The checks the RAM-02 guard asks for stay (`short write`, `cannot wipe`) | `wpa_supplicant` | 8176 | 8192 | -16 |
| Directory scan and cap, the general selector parser and the old rotation leave; one `facility.level path` line parser, in place | `syslogd` | 5256 | 3012 | 2244 |
| Arguments through `duneos_bin_args_flags` | `syslogd` | 3012 | 2976 | 36 |
| A line is stamped when it is drained (no record-age arithmetic, no second clock) | `syslogd` | 2976 | 2856 | 120 |
| The date is a loop over years and months (no 64-bit-sized constants), one stderr message for a refusal | `syslogd` | 2856 | 2736 | 120 |
| A rule's file is opened per line (no descriptor table); the size is read after the write and rotates there (no stat pass); one pass over a conf line; one `die()` | `syslogd` | 2736 | 2604 | 132 |
| One config loader, no callback; the ring-only logger | `kb_iomatrix` | 3244 | 2632 | 612 |
| Arguments through `duneos_bin_args_flags`, one usage message, a one-pass option parser | `telnetd` | 24808 | 24344 | 464 |
| The daemon logs to the kernel ring (`dlog_ring.c`), arguments through `duneos_bin_args_flags` | `ntpd` | 4940 | 3704 | 1236 |
| `dlog.c` rotates its own file with `unlink` and `rename`, the date is the loop above | launcher | 21012 | 20808 | 204 |

### Where the ceilings stand after round 4

| App | Ceiling | Measured | Left over |
| --- | --- | --- | --- |
| `wpa_supplicant` | 7000 | 8192 | 1192 |
| `syslogd` | 2400 | 2604 | 204 |
| `kb_iomatrix` | 2804 (base) | 2632 | -172 |
| `telnetd` | 24144 (base) | 24344 | 200 |
| `ntpd` | none | 3704 | |
| `wpa_migrate` | none | 4196 (13108 B ELF) | |

Of `wpa_supplicant`'s 8192 B, `ntp_step` is 372 B (the spawn, the wait, and `duneos_app_running()` with the slot listing it pulls in, about 200 B), `exec_line` and its reply formatting 1424 B before the link, the conf reader and writer about 1800 B, the daemon's own link, publish and policy glue about 3000 B. No behaviour of the contract (a verb, a published file, the `ntpd -q` fallback, the secret handling) was dropped to buy bytes.


## Fix round 5 (2026-12-23): the logger, the migration fallback, what is left over the ceilings

Closed (host tests in `tests/host`): the daemons that logged to the ring only (`wpa_supplicant`, `ntpd`, `kb_iomatrix`, `iconcache`) link `dlog.c` again, so with a card each writes its own `/sd/var/log/<app>.log` whether or not `syslogd` runs and without a card only warnings and errors reach the ring (`test_dlog`: level gate, `<3>`/`<4>` prefix, a long record cut, card vs no card); `dlog_ring.c` is no longer listed by any app. A failed migration (the data copy cannot be written) leaves the networks in `/run/wpa_supplicant.conf`, which the daemon reads before the board seed (`wpa_conf_source`, `test_wpa_ctrl`), and a migration that did not finish (spawn failure, no pool room) is retried three times while the link is down. When every old network is skipped `wpa_migrate` still writes a conf (the board's seed networks), so it runs once, and it names `config.yaml` as the source when only that file held networks. A blank CRLF line is not a `syslog.conf` rule; a bare `-` no longer reads past telnetd's argument; `kb_config` reads in a loop and reports a file over 1023 B. `boards/*/ram_budget.yaml` are back to the base's bytes.

### Measured after round 5 (exec bytes, CardPuter, `dbt system size`; ELF in brackets)

| App | Ceiling | Measured | Over |
| --- | --- | --- | --- |
| `wpa_supplicant` | 7000 | 8960 (28104) | 1960 |
| `syslogd` | 2400 | 2604 (8432) | 204 |
| `telnetd` | 24144 | 24344 | 200 |
| `kb_iomatrix` | 2804 | 3524 | 720 |
| `ntpd` | none | 4488 | |
| `wpa_migrate` | none | 4308 (13644) | |
| `iconcache` / `launcher` | | 19576 / 20748 | |

Stages: `cardputer-net` S3q needs 63740 B of 61440 B (short 2300 B; round 4: 748 B); `cardputer-release` and `-full` S2a short 8356 B (base 5428 B); `cardputer-release` 23 and `-full` 22 sysbin blocks free against the 26 margin. These figures got worse than round 4 for one reason: ruling point 4 (a per-app file on the card) puts `dlog.c` (about 1000 B after the link: line formatter, host name, rotation, the card path) back into four apps that carried 176 B of ring writer. Round 5 did not find the 2 KB the ceilings ask of `wpa_supplicant` on top of that; what is left to try, in order of size: the `ntpd -q` spawn and `duneos_app_running()` (about 370 B), `SAVE_CONFIG`'s writer as a one-shot program like `wpa_migrate` (about 480 B), the reply formatters of `exec_line` (about 400 B), and a decision of the owner on whether the daemons keep a per-app file at all (ruling point 4 against the ceilings of the same ruling).

## Orchestrator ruling (2026-12-23, evening): it replaces point 4 of the ruling above
**Point 4 was wrong and is withdrawn.** A file per daemon is a DuneOS invention: on Linux a daemon hands its lines to syslog and `syslogd` alone writes them (ADR 083). It also cost about 1000 B in each daemon.
1. **Daemons** (`wpa_supplicant`, `ntpd`, `telnetd`, `kb_iomatrix`, `hostapd`, `dnsmasq`, ...) send warnings and errors to `/dev/kmsg` with their priority and name (`dlog_ring.c`, as in round 4), and nothing else: no own file, no `dlog.c` in a resident daemon, no info lines. `syslogd` copies what the ring receives to the card, by `syslog.conf`. Without a card, or without `syslogd`, the ring is what `logread` shows. The verifier's round-1 finding "four daemons wrote no log file of their own" is settled this way and is not a defect.
2. The ring keeps room for panic output: the bounded fault streaks stay, info lines never enter it.
3. **Apps with a screen** keep `dlog` as it is on the base; not this spec's subject.
4. **Keep the two round-2 fixes** (the failed migration that lost the saved networks, and the five smaller ones) with their host tests. Take the logger back out of the four daemons.
5. **What decides is what fits, not a round number.** The gates are: every gating stage passes on `cardputer-net`, `-release` and `-full`; `ntpd -q` loads beside the launcher and WiFi; the launcher + iconcache stage is no worse than 5428 B short; the sysbin margins hold. The per-daemon ceilings are targets: apply the three candidates listed for `wpa_supplicant` (the `ntpd -q` spawn, the `SAVE_CONFIG` writer as a one-shot program, the reply formatting) and stop when the gates hold. If they do not hold after these, hand back with the remaining bytes and the next candidates; never drop a boot service or a command.
6. **Old service names go now** (owner, 2026-12-23: no old name, no alias): remove `duneos_init_rename_legacy()` and its table from `init.c`, `LEGACY_APP_NAMES` from `tools/dbt/system.py`, their tests and their doc rows. An `init.yaml` that names `wifi_daemon`, `logd` or `telnet_shell` fails like any unknown name, with a log line. The one-time import of `known.yaml` stays.
7. `boards/*/ram_budget.yaml` are back at the base's content (done by the orchestrator): do not edit them.
8. **To put a file back:** `git show <rev>:<path> > <path>`. Never `git checkout <rev> -- <path>`, `git restore`, `git reset`, `git stash`, `git commit --amend`, `rm -f`: even a refused attempt ends the run. The orchestrator repeats this in every brief to a Builder.
9. The full pytest run takes about 17 minutes and more on a loaded PC: give it time, run it with TMPDIR=/home/naej/repos/DuneOS.harness-wt/_tmp, after a commit, and name its failures.

## Fix round 6 (2026-12-23): ring-only daemons, no alias, the shrink candidates

Done: point 4 of the earlier ruling is out. `wpa_supplicant`, `ntpd`, `kb_iomatrix` and `iconcache` link `dlog_ring.c` again (`logfmt.c` only where `log_repeat_failed` is used): warnings and errors to `/dev/kmsg`, nothing else, and their `DLOGI` lines (dead since the ring drops them) are removed; `dlog.c` stays for the screen apps; `hostapd` and `battery_daemon` link `dlog_ring.c` too (their `DLOGI` lines are gone; hostapd's "AP up" line is dropped, its state is `/run/hostapd`; the other two hostapd lines are warnings). The streaks, the round-2 fixes and their host tests are unchanged. `duneos_init_rename_legacy()`, `LEGACY_APP_NAMES`, `legacy_names_errors()` and their tests are gone; the docs and CLAUDE.md say "no alias". `SAVE_CONFIG`'s writer is now `wpa_migrate -w FILE` (the daemon hands the list over raw in `/run/wpa_save`, then overwrites and removes it; host tests `test_save_config_*` in `test_wpa_migrate`). The `ntpd -q` spawn kept `duneos_app_running()` (it costs 216 B; dropping it would start a second `ntpd -q` beside a resident `ntpd`); the reply formatters gained 8 B at best from `noinline` and were left alone.

### Measured after round 6 (exec bytes, CardPuter, `dbt system size`)

| App | Round 5 | Round 6 | Ceiling |
| --- | --- | --- | --- |
| `wpa_supplicant` | 8960 | 7932 | 7000 |
| `ntpd` | 4488 | 3660 | none |
| `kb_iomatrix` | 3524 | 2700 | 2804 |
| `syslogd` | 2604 | 2604 | 2400 |
| `iconcache` | 19576 | 18840 | |
| `wpa_migrate` | 4308 | 4472 | none |
| `telnetd` | 24344 | 24344 | 24144 |

Fix round 6b (verifier findings): `SAVE_CONFIG` creates `/run/wpa_save` 0600 and a daemon start wipes and removes a stale one (+56 B with the `noinline` attributes of `wpa_ctrl.c` removed); a failed spawn answers FAIL, leaves the conf alone and logs one warning (documented in `wpa-supplicant.md`); `test_dlog_ring` and `test_resident_daemons_ring_only.py` added; ADR 083 says "no alias".

Gates, as measured before the third pass (superseded by "Fix round 6, third pass" below): `cardputer-net` exit 0, S3q short 444 B (telnetd 24344, usb_shell 23344, wpa_supplicant 7932, ntpd 3660, syslogd 2604 = 61884 of 61440); `cardputer-release` exit 1 and `-full` exit 1: S2a short 6796 B against the base's 5428 B (1368 B too many), sysbin blocks free 25 (release) and 24 (full) against a margin of 26. S3 and S3q of release and full fit.

Where the 1368 B sit: `syslogd` +1236 on `logd` (2604 against 1368), the launcher +340 for the syslog line in `dlog.c` (`log_format_line` 245, `log_read_host` 88, the ring branch), less 208 B that `kb_iomatrix` and `iconcache` give back. Tried and not kept: a 4-year-cycle date in `log_format_line` (8 B for a wrong date after 2099), `ntpd_conf_parse` rewritten with `strspn`/`strcspn` (+48 B: gcc's output was smaller for the loop version). What is left is feature-sized, not micro: the launcher's `dlog.c` carrying the syslog line (AC2 asserts it), `syslogd`'s `-O/-s/-b` flags and rotation (about 500 B with the conf parser), `duneos_app_running` (216 B), telnetd's `-p/-l/-F` parser (192 B). Handed back under ruling point 5: no boot service or command dropped.

### Fix round 6, third pass (final): the size gates

Measured after `dbt buildall` with `dbt system size`, CardPuter, exec bytes. What gave bytes back, in the order it was found. Exec bytes count `.text` and `.literal` only, so moving text and tables into `.rodata` is free for the gates.

| Step | Where | Gave back |
| --- | --- | --- |
| `builtin_index()` + a `switch` replace the 22 `strcmp` of `dispatch()`, and `is_builtin()` shares the same name table | every resident shell | 184 B (usb_shell 23344 to 23160) |
| The `test`/`[` numeric operators are one table walk | shells | 48 B |
| `cmd_help()` prints a NUL-separated text table in a loop (22 `sh_emitln` calls gone) | `usb_shell`, `telnetd`, `uart_shell` | 220 B |
| The line editor redraws at one label (`goto redraw`), not 13 `refresh_line` calls | shells | 76 B |
| `sayf()` (one `vsnprintf` + `sh_outln`) replaces 21 `snprintf` + `sh_outln` pairs | shells | 180 B |
| `syslogd`: `syslogd_file_ok` without libc, `-O` kept as a pointer (no `memset`/`memcpy`/`strlen`), `word_index` without `strlen`/`memcmp`, `memchr` gone, the ` TAG=` test by hand, the card path by one `snprintf` | `syslogd` | 80 B exec, 244 B ELF |
| A daemon that links `dlog_ring.c` no longer calls `dlog_open()` (a no-op there) | `kb_iomatrix`, `iconcache`, `wpa_supplicant`, `ntpd`, `hostapd`, `battery_daemon` | 12 to 44 B each |
| `kb_iomatrix`: one `die()` for the three open failures; `kb_config` reads in one loop with no second probe read | `kb_iomatrix` | 24 B exec, 204 B ELF |
| `log_stamp` + `snprintf` into the caller's buffer, one `log_slurp` for the host name and `syslog.conf` | `dlog`, `syslogd` | 0 to 4 B (kept for the smaller stack: no 144 B message copy) |

Tried and not kept: a hand-written line stamp (`log_copy()` + a two-digit helper) was 150 B larger than the one `snprintf` it replaced, since every call costs a literal and a call.

Because the ELF is mostly relocations (12 B each, two per external reference), every `.dap` image sits at a LittleFS block boundary: `syslogd` went from 8424 to 8180 B and `kb_iomatrix` from 8360 to 8156 B (both now fit two blocks, 8188 B), which brought the sysbin margins back.

Final, `dbt system size`:

| Profile | Exit | Sysbin free (margin 26) | S1 | S2a (launcher + iconcache, base short 5428 B) | S3 | S3q |
| --- | --- | --- | --- | --- | --- | --- |
| `cardputer-net` | 0 | 85 | fits | - | - | fits, 1112 B headroom (was short 444 B) |
| `cardputer-release` | 0 | 27 | fits | short 5932 B: 504 B over the base | fits | fits, 6668 B headroom |
| `cardputer-full` | 0 | 26 | fits | short 5932 B: 504 B over the base | fits | fits, 6668 B headroom |

Apps (exec B, base in brackets): `usb_shell` 22636 (23344), `telnetd` 23652 (24144), `syslogd` 2524 (`logd` 1368), `kb_iomatrix` 2652 (2804), `iconcache` 18808 (18944), `launcher` 20752 (20408), `wpa_supplicant` 7888 (`wifi_daemon` 6008), `ntpd` 3628, `hostapd` 5652.

Open: S2a is 504 B over the base's shortfall. The stage is not a gating row (the launcher hands off, as it did on the base) and `dbt system size` exits 0, but ruling point 5 asks for no worse. The remaining S2a excess is `syslogd` +1156 over `logd` (the conf parser, the flags, the date, the host name) and the launcher's `dlog.c` +344 (the syslog line and the host name, AC2). Candidates not done: the `sh` tables of `shell_cmds.c` that still hold `sh_outln("literal")` pairs (about 25 sites, 8 B each), `cmd_echo`'s escape switch as a table (about 40 B), `duneos_app_running` in `wpa_supplicant` (216 B, not in S2a), and a `syslog.conf` parser that lives in a one-shot program like `wpa_migrate` (about 700 B out of the resident image, one more app in the sysbin and about 3 blocks).

Also in this pass: `hostapd` logs "the AP did not start" at most `LOG_REPEAT_LIMIT` times until the next start that works (`log_repeat_t` in `hostapd_t`, host test `test_a_start_that_keeps_failing_logs_a_bounded_number_of_lines`, 1000 failed retries); `wpa-supplicant.md` no longer claims mode 0600 for `/run/wpa_save` (the `/run` store keeps no modes; the file lives for one save, is zeroed and removed after it, and a stale one is wiped at start); `battery_daemon.c` syntax-checked with the host `gcc -fsyntax-only` against the kernel and SDK headers with `DUNEOS_CHARGER_DRIVER` defined (the CardPuter skips the app, and `.duneos_board` stays untouched).

## Fix round 7 (2026-12-23): S2a back to the base's shortfall

Target: launcher + iconcache stage (S2a) no worse than the base's 5428 B short. It was 5932 B. Measured with `dbt buildall` then `dbt system size`, CardPuter, exec bytes; only the shell sources and `kb_iomatrix` changed (a syslogd or `dlog.c` change was not needed).

| Step | Where | Gave back |
| --- | --- | --- |
| `buf_cut()` replaces six `memmove` + length + NUL sequences of the line editor (backspace, Ctrl-D/K/U/W, Delete) | `shell_core.c`, every shell | 136 B |
| `put_str()` replaces five bounded copy loops of the `$` expansion | `shell_cmds.c` | 80 B |
| `echo` escapes through a name table and `strchr`, not a `switch` (jump tables are off) | `shell_cmds.c` | 68 B |
| `eat_kw()` for the `then`/`do`/`done`/`fi`/`else` steps of `ctrl_exec` | `shell_cmds.c` | 84 B |
| `shell_kw()` and `shell_word_kind()` compare by hand, no `strlen` + `strncmp`/`memcmp` | `shell_complete.h` | 44 B |
| `errcons_sink` is `stream_sink` outside `sh` (same body) | `shell_cmds.c` | 24 B |
| `is_term()` walks a table; the completion scan edits the dirent name in place and builds the path with one `snprintf` | `shell_cmds.c` | 32 B |
| `sync_held()` is the one Ctrl/Alt event path (two copies before) | `kb_iomatrix` | 32 B |

Tried and not kept (no gain or a loss under `-mlongcalls`): one `noinline` function per repeated refusal text (+20 B), `arith_level()` for the two precedence levels (0 B), `buf_put()` for the two insertions of the line editor (+4 B), a `past_closer()` helper (0 B).

Result, `dbt system size` (exec B): `usb_shell` 22636 to 22164, `kb_iomatrix` 2652 to 2620; S2a short 5932 B to 5428 B (equal to the base, so no margin); `cardputer-net` S3q headroom 2280 B (the net profile ships `telnetd`, whose shell shrank too); `cardputer-release` S3q headroom 7172 B, S3 5492 B; sysbin free 28 blocks (release), 27 (full), 86 (net), margin 26. `battery_daemon.c` is syntax-checked only (the CardPuter skips it).
