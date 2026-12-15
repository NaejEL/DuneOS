Status: APPROVED
Blocking questions: none
Files scope: kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/settime*.c, kernel/duneos_kernel/include/duneos/settime.h, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/src/fs_perm.c, tests/host/test_fs_perm.c, tests/host/test_settime.c, tests/host/test_sntp.c, tests/host/test_tz.c, tests/host/test_settings_model.c, tests/host/Makefile, tests/host/.gitignore, tests/host/stubs/**, tools/dbt/capability_map.py, tools/dbt/tests/test_audio_capability.py, tools/dbt/tests/test_release_online.py, tools/dbt/tests/test_symcheck.py, tools/dbt/tests/test_time_sntp.py, sdk/net/sntp.c, sdk/net/include/duneos/sntp.h, apps/system/wifi_daemon/**, sdk/ui/ui_statusbar.c, sdk/ui/ui_tz.c, sdk/ui/include/duneos/ui.h, sdk/ui/include/duneos/ui_tz.h, apps/user/settings/**, apps/user/launcher/duneos.yaml, apps/user/wifi/duneos.yaml, apps/user/wifiscan/duneos.yaml, docs/adr/053-*.md, docs/adr/README.md, docs/adr/013-network-architecture.md, docs/adr/027-ambient-system-state.md, docs/dev/abi.md, docs/dev/sdk/app-manifest.md, docs/dev/sdk/ui-toolkit.md, docs/dev/kernel-userspace-boundary.md, docs/dev/the-sdk.md, docs/dev/posix-conformance.md, tools/dbt/posix_probe.json, docs/dev/port-inventory.md, docs/backlog.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md, specs/SPEC-settings-06-time-sntp.md
Depends on: DATA-01 and LOADER-01 (both merged). SETTINGS-02 for Part B only (not merged, see Context).
Priority: 4
Delivered when: on both the CardPuter and the T-Embed, with `wifi_daemon` running and a known network in range, three things hold. (1) Within 60 s of association, klog shows one `sntp` success line, and the status bar clock appears and matches real UTC to ±1 min (local time if Part B shipped). (2) Without WiFi, no clock is drawn, as today. (3) A 10-minute run with one disconnect and reconnect shows no watchdog reboot, no stack-overflow or end-of-stack watchpoint report, and no `ENOMEM` (LEG-37: the export table and what `wifi_daemon` links both change). If Part B shipped, the run also checks that choosing `Europe/Paris` in Settings → Time changes the bar to UTC+1/+2 and survives a reboot.
Verified: factory-run-20261215-033206

# SPEC — SETTINGS-06: wall-clock time, SNTP, timezone

## Context

Priority: milestone "Finished Xtensa product" (SETTINGS-02..08), 4th in the PO order 02 → 03 → 04 → 06 (`ROADMAP.md:970`).

Findings from the tree at `7ace861` (index fresh):

- **SETTINGS-02 is not in this tree.** `git grep duneos_pref_` finds nothing, there is no `specs/SPEC-settings-02*`, and `ROADMAP.md:1015` is still `[ ]`. DATA-01 is present: `duneos_data_path()` / `duneos_data_path_lookup()` live in `libdune/src/libdune_data.c` and are declared at `libdune.h:204-235`. The prefs API (`duneos_pref_get`/`duneos_pref_set`, `/data/settings/prefs`) does not exist yet.
- **Settings exists** (SETTINGS-01, `[~]`, board runs open): `apps/user/settings/`. Its Time panel shows only `UTC  YYYY-MM-DD HH:MM` or `not set` (`settings.c:312-318`, `settings_model.c:92-120`, `SM_EPOCH_SET 1700000000`). The manifest is `permissions: 805` with no FS_WRITE ("Settings never writes anywhere", `duneos.yaml:6-7`). The pure half is host-tested by `test_settings_model`.
- **Time exports today:** `clock_gettime`, `gettimeofday`, `usleep`, `sleep` and `nanosleep` (`symbols.c:274-278`), plus the typed sub-table `duneos_time_api_t` (`api.h:132-138`) that libdune dispatches to (`libdune/src/libdune_time.c`). There is no `settimeofday`, `time`, `gmtime`, `localtime` or `tzset` (`docs/dev/posix-conformance.md:131,198,399`). `settimeofday` is not in `tools/dbt/posix_profile.yaml`.
- **ABI.** `DUNEOS_ABI_VERSION 5` and `DUNEOS_VERSION_STRING "0.5.0"` are in `abi.h:37-38`. The v5 bump was for purely additive exports (`abi.h:29-31`), so CLAUDE.md requires a bump here. Several gates are tied to the version:
  - `test_release_version.py` requires the version minor to equal the ABI, and `CHANGELOG.md` to carry a `## [<version>]` heading.
  - `test_release_online.py:148-151` reads the notes of the *current* version and expects "web flasher" in them.
  - `test_audio_capability.py:69` pins `DUNEOS_ABI_VERSION 5`.
  - The owner's Phase 27 N4 plan also targets ABI 6.
- **Permissions:** bits 0-11 are used (`abi.h:66-77`). symcheck reads the bits from `abi.h` (`symcheck.py:27,64`). `capability_map.PERM_NAMES` / `PERM_TO_CONFIG` must match `abi.h` (`test_perm_bits_match_abi.py`). `fs_perm.c:145-158` holds the kernel's name table.
- **SNTP:** neither the kernel nor any app does SNTP (`docs/backlog.md:34`). ADR 013:145 assumed lwIP's SNTP would be "activated by wifi_daemon". An app cannot call ESP-IDF directly. `wifi_daemon` (permissions 112 = NET|FS_READ|FS_WRITE, stack 8192) has UDP primitives available (`socket`, `sendto`, `recvfrom`, `setsockopt` and `getaddrinfo`, all NET, `symbols.c:382-400`). Its loop is `duneos_recv` with a 5 s timeout and a 30 s housekeeping pass (`wifi_daemon.c:52-54,371-402`), and it goes up in `connect_to()` (`:186-205`).
- **Status bar:** `sdk/ui/ui_statusbar.c:72-83` draws HH:MM in **UTC** when `CLOCK_REALTIME >= 1700000000`, and has a "tz offset from config can come later" note. It is linked by launcher, wifi, wifiscan and settings, all of which hold FS_READ.

## Goal

- Apps holding a new permission can set the wall clock.
- `wifi_daemon` sets it by SNTP once connected, so the existing status-bar clock and Settings → Time come alive.
- When SETTINGS-02 is available, a timezone preference picked in Settings → Time makes the status bar show local time.

## Scope

**Part A, always shipped:**

1. **Export.** Add the permission bit `DUNEOS_PERM_TIME (1u << 12)` and the export `SYM_P("settimeofday", <kernel wrapper>, DUNEOS_PERM_TIME)`.
   - The wrapper validates the pointer and range before touching the clock.
   - `duneos_api_t` is not changed: apps resolve the name through the symbol table, as they do for sockets.
   - ABI 5 → 6, version 0.5.0 → 0.6.0.
2. **SNTP client as SDK code** (`sdk/net/sntp.c`, `<duneos/sntp.h>`). It contains:
   - a pure SNTPv4 (RFC 4330) request builder and response parser;
   - a pure "is a sync due" decision;
   - a thin I/O routine (resolve, one UDP exchange with a bounded timeout, close).
3. **`wifi_daemon`** syncs after each transition to connected, retries after a failure, and resyncs periodically while connected. A successful sync calls `settimeofday`.
4. **Records:** ADR 053 records the decisions (userspace SNTP rather than lwIP's, the TIME bit), and ADR 013:145 gets a pointer to it.

**Part B, only if SETTINGS-02 is on the Builder's base.** The test is that `git grep -n "duneos_pref_get" -- kernel/duneos_kernel/include libdune` finds a declaration.

5. **Timezone module.** A pure module (`sdk/ui/ui_tz.c`, `<duneos/ui_tz.h>`) holds a curated table of named zones, each with a POSIX TZ rule (`std offset [dst [offset],Mm.w.d[/time],Mm.w.d[/time]]`), and computes a zone's UTC offset at a given epoch.
6. **Status bar.** `ui_statusbar` reads the pref key `tz` (a zone name; absent or unknown means UTC) and draws local HH:MM.
7. **Settings → Time** shows local time, zone and UTC. VALIDATE opens a zone list, and the choice is saved with `duneos_pref_set`. Settings gains FS_WRITE.

If SETTINGS-02 is absent, Part B is not built. It becomes the documented follow-up in AC16.

## Acceptance criteria

- [ ] AC1 — `abi.h` meets all of the following:
  - it defines `#define DUNEOS_PERM_TIME (1u << 12)`;
  - `DUNEOS_ABI_VERSION` is `6` and `DUNEOS_VERSION_STRING` is `"0.6.0"`;
  - the header history gains a `v6:` paragraph that names `settimeofday` and `DUNEOS_PERM_TIME` and says it is additive.

  Verify with `grep -n "DUNEOS_PERM_TIME\|DUNEOS_ABI_VERSION\|DUNEOS_VERSION_STRING\|v6:" kernel/duneos_kernel/include/duneos/abi.h`.
- [ ] AC2 — `symbols.c` has exactly one `settimeofday` row, of the form `SYM_P("settimeofday", …, DUNEOS_PERM_TIME)`, outside any `#ifdef`. `duneos_api_t` / `duneos_time_api_t` are unchanged (`git diff main -- kernel/duneos_kernel/include/duneos/api.h` is empty).
  - Verified by `tools/dbt/tests/test_time_sntp.py`: `symcheck.exported_perms(<indexed symbols.c>)["settimeofday"] == "DUNEOS_PERM_TIME"`.
  - The same file checks that symcheck reports `("settimeofday", "DUNEOS_PERM_TIME")` as a missing permission for an app with `permissions: 112`, and reports nothing for `112 | 4096`.
- [ ] AC3 — The kernel's `settimeofday` checks are host-tested by `tests/host/test_settime.c`, listed in `TESTS` in `tests/host/Makefile` and in `tests/host/.gitignore`. The test drives the same validation unit the kernel compiles, with the clock setter stubbed. It covers:
  - a valid `{1767225600, 0}` reaches the setter and returns 0;
  - `tv_usec` of `-1` or `1000000` → `-1`/`EINVAL`, setter not called;
  - `tv == NULL` → `-1`/`EINVAL`, setter not called;
  - a pointer the stubbed user-pointer check rejects → `-1`/`EFAULT`, setter not called;
  - a non-NULL `tz` argument is ignored.
- [ ] AC4 — The new bit is wired everywhere the existing bits are:
  - `duneos_perm_names(DUNEOS_PERM_TIME, …)` yields `"TIME"`, asserted in `tests/host/test_fs_perm.c`;
  - `capability_map.PERM_NAMES[1 << 12] == "DUNEOS_PERM_TIME"` and `PERM_TO_CONFIG[1 << 12] == []`;
  - `tools/dbt/tests/test_perm_bits_match_abi.py` and `test_pure_logic.py` pass;
  - `test_audio_capability.py` pins ABI `6` with a comment naming SETTINGS-06.
- [ ] AC5 — `sdk/net/include/duneos/sntp.h` declares the pure functions and `sdk/net/sntp.c` defines them. `tests/host/test_sntp.c` (in `TESTS` and `.gitignore`) checks the following.
  - **Request:** 48 bytes; first byte `0x23` (LI 0, VN 4, mode 3); the caller's transmit timestamp at bytes 40-47; every other byte zero.
  - **Valid response:** a server reply (mode 4, stratum 1-15, LI ≠ 3, originate timestamp equal to the request's transmit timestamp, transmit timestamp ≠ 0) parses to the right Unix seconds and microseconds. Vector: NTP seconds `0xED0D3F80` with fraction `0x80000000` gives Unix `3977068416 − 2208988800 = 1768079616` s and 500000 µs.
  - **Rejected responses:** shorter than 48 bytes; mode ≠ 4; stratum 0 (kiss-o'-death) or > 15; LI = 3; originate mismatch; transmit timestamp 0; a result below `1700000000`.
  - **Era 1:** NTP seconds with the top bit clear (e.g. `0x00000010`) map to `2085978496 + 16`.
  - **Due decision:** not connected → not due; just connected and never synced → due; failed attempt less than 30 s ago → not due, 30 s or more → due; last success less than 3600 s ago → not due, 3600 s or more → due.
- [ ] AC6 — `apps/system/wifi_daemon/duneos.yaml` lists `$SDK/net/sntp.c`, declares `permissions: 4208` (NET|FS_READ|FS_WRITE|TIME, with the comment updated) and `required_abi_version: 6`. `python3 tools/dbt.py buildall` builds it with symcheck passing.
- [ ] AC7 — `wifi_daemon.c` only goes through the AC5 functions:
  - it consults the due decision after each transition to connected and on each housekeeping pass while connected;
  - each exchange waits at most 3 s (`SO_RCVTIMEO`) and closes its socket on every path;
  - on success it calls `settimeofday` once and writes one `dlog` line containing `sntp` and the server name;
  - on failure it writes one `dlog` line containing `sntp` and the errno, and makes no `settimeofday` call;
  - the server name is defined in one place.

  Verify with `git grep -n "settimeofday\|SO_RCVTIMEO" -- apps/system/wifi_daemon`. The behaviour is checked in the board run.
- [ ] AC8 — Part A leaves the drawing unchanged. Without SETTINGS-02, `ui_statusbar.c` still draws UTC under the same `1700000000` threshold, and Settings' Time panel still shows the `UTC` row. `test_settings_model` passes unchanged.
- [ ] AC9 — Docs are updated in the same change:
  - `docs/adr/053-*.md` (status Accepted; records userspace SNTP vs lwIP SNTP, the TIME bit, and why `duneos_api_t` is untouched), indexed in `docs/adr/README.md`;
  - `docs/adr/013-network-architecture.md:145` points to 053;
  - `docs/adr/027` line 81 drops "arrives with the WiFi work" in favour of SETTINGS-06;
  - `docs/dev/abi.md` has a v6 entry and shows the new values;
  - `docs/dev/sdk/app-manifest.md` has a bit-12 `TIME` row in the permission table and "currently **6**" (`:46`, `:267`);
  - `docs/dev/kernel-userspace-boundary.md` lists the permission;
  - `docs/dev/the-sdk.md` documents `<duneos/sntp.h>`;
  - `docs/backlog.md:34` is deleted (promoted item);
  - `ROADMAP.md` §4sexies SETTINGS-06 is `[~]`, with board runs open;
  - `CLAUDE.md`'s ADR count reads 54 / "000 to 053" everywhere it appears. Verify with `git grep -n "53\*\* ADRs\|holds \*\*53\*\*"`, which returns nothing.
- [ ] AC10 — `CHANGELOG.md` keeps an empty `## [Unreleased]` above a `## [0.6.0]` section (Q5). That section holds the previous Unreleased items plus a SETTINGS-06 entry naming `settimeofday`, `DUNEOS_PERM_TIME`, SNTP in `wifi_daemon` and ABI 6. `test_release_online.py`'s "0.5.0 section mentions the web flasher" test reads the literal `"0.5.0"` instead of the current version. `test_release_version.py` passes.
- [ ] AC11 — The gates pass, in this order:
  1. after commit: `python3 tools/dbt.py test` exits 0;
  2. `python3 tools/dbt.py flash kernel --build-only` passes with no new warning;
  3. `python3 tools/dbt.py buildall` passes;
  4. `python3 tools/dbt.py posix --check` and `python3 tools/dbt.py port-inventory --check` exit 0 (regenerate and commit the page if stale).

Part B, only when the AC-B condition in Scope holds:

- [ ] AC12 — `tests/host/test_tz.c` (in `TESTS` and `.gitignore`) checks the `ui_tz` offsets. Dates are UTC:
  - `UTC` → 0 at any epoch; `Asia/Kolkata` → +19800;
  - `Europe/Paris`:
    - 2026-01-15 12:00 → +3600;
    - 2026-07-15 12:00 → +7200;
    - 2026-03-29 00:59:59 → +3600 and 01:00:00 → +7200;
    - 2026-10-25 00:59:59 → +7200 and 01:00:00 → +3600;
  - `America/New_York`: 2026-03-08 06:59:59 → −18000 and 07:00:00 → −14400; 2026-11-01 06:00:00 → −18000;
  - `Australia/Sydney` 2026-01-15 → +39600 and 2026-07-15 → +36000;
  - an unknown name resolves to UTC.

  Every table entry parses, and the table is sorted or uniquely named (no duplicate names).
- [ ] AC13 — `ui_statusbar_top` draws local HH:MM for the `tz` pref, and UTC when the pref is absent, unreadable or unknown. It reads the pref at most once per displayed minute. `ui.h` documents this. The apps linking `ui_statusbar.c` list `$SDK/ui/ui_tz.c` in `sources`, and `buildall` passes.
- [ ] AC14 — Settings → Time shows the rows `local`, `zone` and `UTC`. VALIDATE (or MENU) opens a scrollable zone list with the current zone selected, and a choice calls `duneos_pref_set("tz", <name>)`, then redraws the panel and the bar. The manifest declares FS_WRITE (`permissions: 869`) and its comment is updated. The pure parts (row formatting, list window) are covered in `test_settings_model.c`.
- [ ] AC15 — `docs/dev/sdk/ui-toolkit.md` documents the timezone behaviour of the bar, and ROADMAP SETTINGS-06 states that Part B shipped.

If SETTINGS-02 is absent:

- [ ] AC16 — No `ui_tz` file and no `tz` pref code is added. ROADMAP SETTINGS-06 carries an open sub-item: "timezone pref read by `ui_statusbar` + Settings → Time picker — needs SETTINGS-02". ADR 053 states the same.

## Out of scope

- bspgen-generated files, `board.yaml`, Kconfig, and `duneos_api_t` layout.
- lwIP/ESP-IDF SNTP (`esp_netif_sntp`) in the kernel.
- An RTC chip, keeping time across power-off, and manual time entry.
- `time`/`gmtime`/`localtime`/`tzset`/`clock_settime` exports (POSIX-02/03).
- The prefs API itself (SETTINGS-02).
- An ambient "time synced" file.
- Making Ethernet boards sync.
- Tagging v0.6.0, which the maintainer does.

## Risks

- **ABI collision:** Phase 27 N4 also planned ABI 6. Whichever merges first takes 6.
- **Version coupling:** the version bump forces a `## [0.6.0]` CHANGELOG section mid-cycle, and the tests that read "the current version" move with it (AC10).
- **Daemon latency:** a blocking DNS lookup or `recvfrom` delays `wifi_daemon` commands by up to the timeout. That is acceptable, because a blocked task is not watched by the task watchdog, but it must stay bounded (AC7).
- **RAM:** one transient UDP socket and one DNS query on a no-PSRAM board with ~50-80 KiB of kernel heap. Check for `ENOMEM` in the board run.
- **Exposure:** any app holding TIME can move the clock backwards. Only `wifi_daemon` declares it.
- **LEG-37:** the kernel export table and what `wifi_daemon` links both change, so a board run is required before claiming done.
- **Part B:** a per-minute pref read on the T-Embed's shared SPI is not a concern (`/data` is internal flash). Settings' `.text` headroom against `wifi.dap` (SETTINGS-01 AC8) will be exceeded. That ceiling was a one-time measurement, not a gate.

## Open questions

- Q1 — Where does SNTP run? (a) a userspace client in `sdk/net` used by `wifi_daemon`; (b) a kernel wrapper around `esp_netif_sntp`, started by `wifi_daemon`.
  Default: (a). It is host-testable, works on any netif, adds no kernel IDF touchpoint, and is what the requested `settimeofday` export is for. ADR 053 records the departure from ADR 013:145.
  Answer: (a). It is host-testable, works on any netif, adds no kernel IDF touchpoint, and is what the requested `settimeofday` export is for. ADR 053 records the departure from ADR 013:145. (default applied automatically)
- Q2 — What gates `settimeofday`? (a) a new `DUNEOS_PERM_TIME` bit; (b) NET; (c) nothing.
  Default: (a). Setting the clock is privileged, and NET would hand it to every network app.
  Answer: (a). Setting the clock is privileged, and NET would hand it to every network app. (default applied automatically)
- Q3 — Which SNTP server, and is it configurable?
  Default: `pool.ntp.org`, a single constant. No config key until someone asks for one.
  Answer: `pool.ntp.org`, a single constant. No config key until someone asks for one. (default applied automatically)
- Q4 — What are the sync cadence and retry interval?
  Default: sync on each connect, retry at the 30 s housekeeping pass after a failure, resync every 3600 s (lwIP's default).
  Answer: sync on each connect, retry at the 30 s housekeeping pass after a failure, resync every 3600 s (lwIP's default). (default applied automatically)
- Q5 — How do we satisfy the release tests after the version bump?
  Default: follow `docs/dev/release.md` step 2. Rename the current Unreleased section to an undated `## [0.6.0]`, open an empty `## [Unreleased]` above it, and pin the 0.5.0 notes test to the literal `0.5.0`.
  Answer: follow `docs/dev/release.md` step 2. Rename the current Unreleased section to an undated `## [0.6.0]`, open an empty `## [Unreleased]` above it, and pin the 0.5.0 notes test to the literal `0.5.0`. (default applied automatically)
- Q6 — What should `settimeofday(NULL, …)` and a non-NULL `tz` do?
  Default: NULL `tv` → `EINVAL`; `tz` ignored, as ESP-IDF does.
  Answer: NULL `tv` → `EINVAL`; `tz` ignored, as ESP-IDF does. (default applied automatically)
- Q7 — Which clock offset is applied?
  Default: the transmit timestamp plus half the measured `CLOCK_MONOTONIC` round trip. Minute precision only needs that.
  Answer: the transmit timestamp plus half the measured `CLOCK_MONOTONIC` round trip. Minute precision only needs that. (default applied automatically)
- Q8 — Part B: what goes in the zone table, and how is the pref stored?
  Default: about 25 curated zones (UTC plus the main European, American, Asian and Oceanian ones), each with a POSIX `M`-rule string. The pref is key `tz` holding the zone name.
  Answer: about 25 curated zones (UTC plus the main European, American, Asian and Oceanian ones), each with a POSIX `M`-rule string. The pref is key `tz` holding the zone name. (default applied automatically)
- Q9 — Part B: when does the status bar re-read the pref?
  Default: at most once per displayed minute. Settings forces an immediate redraw after a change.
  Answer: at most once per displayed minute. Settings forces an immediate redraw after a change. (default applied automatically)
- Q10 — Does `wifi_daemon` declare `required_abi_version: 6`?
  Default: yes. An older kernel then refuses it by version, which is clearer than the LOADER-01 missing-symbol refusal.
  Answer: yes. An older kernel then refuses it by version, which is clearer than the LOADER-01 missing-symbol refusal. (default applied automatically)
