Status: DELIVERED
Blocking questions: none
Files scope: apps/user/wifiscan/**, apps/system/wifi_daemon/**, kernel/duneos_kernel/include/duneos/wifi.h, kernel/duneos_kernel/src/drivers/net/drv_wifi.c, kernel/duneos_kernel/src/symbols.c, tools/dbt/capabilities.py, tools/dbt/tests/test_wifi_capability.py, tests/host/Makefile, tests/host/.gitignore, tests/host/test_wifiscan_model.c, profiles/cardputer-contest/profile.yaml, profiles/t-embed-gfx/profile.yaml, ROADMAP.md, specs/SPEC-wifiscan-01-wifi-analyser-app.md, .github/workflows/ci.yml
Depends on: SPEC-ctrl-01-daemon-control-plane-adr, SPEC-req-01-manifest-requires, SPEC-input-02-wifi-intents
Priority: 2

# SPEC — WIFISCAN-01: read-only WiFi scanner and 2.4 GHz channel analyser (`wifiscan`)
## Context
- ROADMAP §6ter "App families" (`ROADMAP.md:1479`) has a row "WiFi tools (scan, channel analyser)" for `m5stack-cardputer` and `lilygo-t-embed-cc1101`, with board capability `wifi` and prerequisite REQ-01. No app exists for it yet. The scope line at `ROADMAP.md:1338-1339` rules out transmit functions aimed at third parties. The only §6ter app so far is `subghz_scan` (`ROADMAP.md:1488-1499`): receive-only, spawned, intents-only, a host-tested pure core, and a capability token.
- **Control plane (ADR 044).** `wifi_daemon` owns the STA link. Its header says other apps never call `duneos_wifi_*` themselves (`apps/system/wifi_daemon/wifi_daemon.c:1-26`). Commands are NUL-terminated verbs of at most 64 bytes sent over `duneos_send`, with no reply. Results go to `/tmp/state/<name>` behind a freshness marker (ADR 044 (a)/(b)). Delivery is fire-and-forget (ADR 044 (e)). `handle_cmd` (`wifi_daemon.c:279`) knows `SCAN`, `JOIN`, `DISCONNECT`, `RECONNECT` and `STATUS`. `SCAN` (`do_scan_cmd`, `:118`) writes `/tmp/state/wifi_scan` = `{u8 seq; u8 count; duneos_wifi_ap_t[≤16]}`. The daemon is single-threaded, so a scan never overlaps a connect, but `connect_to` (`:144`) can block for up to 30 s.
- **The existing scan cannot meet the need.** `duneos_wifi_ap_t` (`kernel/duneos_kernel/include/duneos/wifi.h:42-47`) has no BSSID. `duneos_wifi_scan` (`drv_wifi.c:260-332`) drops hidden SSIDs and keeps one record per SSID (`:303-317`), so two APs with the same SSID collapse into one. It also stores the raw ESP-IDF `wifi_auth_mode_t` value. It caps the transient buffer at 32 records (`:288`) and is exported only through the legacy symbol table with `DUNEOS_PERM_NET` (`symbols.c:363`). Its consumers are `wifi_daemon`, the `wifi` app (`apps/user/wifi/wifi.c:193` `read_scan`) and `iw` (`apps/system/bin/iw/iw.c:64-76`). Those three read the `wifi_scan` blob layout, so changing that struct or that blob breaks them.
- **ABI precedent.** SVC-01 added `duneos_supervisor_stop_by_name` to the legacy table only and left `api.h`, `api.c`, libdune and `DUNEOS_ABI_VERSION` unchanged (`specs/SPEC-svc-01-stop-start.md` AC2). `abi.h:8-13` requires a bump only for a breaking change. `DUNEOS_ABI_VERSION` is 3 (`abi.h:23`).
- **RAM (ADR 030).** WiFi plus lwIP costs about 70 KiB on the CardPuter. The profiles do not auto-start `wifi_daemon`, because bringing it up costs 40-50 KiB of DRAM (`profiles/cardputer-contest/profile.yaml:54-57`, `profiles/t-embed-gfx/profile.yaml:41-47`). The `wifi` app starts it on demand (`wifi.c:121` `ensure_daemon`) and leaves it running when it exits. tmpfs keeps file data on the kernel heap and allows at most 16 files (`vfs_tmp.c:25`). The daemon's stack is 8192 B (`apps/system/wifi_daemon/duneos.yaml:6`).
- **Input.** Apps dispatch on intents (`kernel/duneos_kernel/include/duneos/input_ioctl.h:102-114`: PREV/NEXT/ALT_*/VALIDATE/BACK/TEXT/ERASE/MENU) through `sdk/input/libinput.c` + `libinput_fd.c`. An action that a keyboard reaches with a letter is reached through `INPUT_INTENT_MENU` and `sdk/ui/ui_action_menu.c` on a board without one (`sdk/input/include/duneos/input.h:27-40`). The `wifi` app is the reference. `ui_list_intent` is at `sdk/ui/include/duneos/ui.h:160`.
- **Capabilities.** `tools/dbt/capabilities.py` `CAPABILITY_MAP` has no `wifi` token. The four boards with `wifi: true` are `m5stack-cardputer`, `lilygo-t-embed-cc1101`, `esp32s3-devkitc` and `kincony-A16`. `requires.py:123` checks only tokens that have a `board_key`.
- **Host-test precedent.** `apps/user/settings/settings_model.c` is tested by `tests/host/test_settings_model.c` (`tests/host/Makefile:149-154`). CI already runs `make -C tests/host test` (`.github/workflows/ci.yml:23`).
- rgkb index: fresh. No rgkb note covers WiFi.

## Scope
1. **Kernel: an additive full scan.** Add a new exported function and a new record type in `wifi.h`. Each record carries SSID, BSSID, RSSI, primary channel and an auth mode in a DuneOS-owned enum. The function returns one record per BSSID, hidden SSIDs included, sorted by RSSI descending, with at most 32 records. The caller chooses an active or a passive scan. `duneos_wifi_ap_t` and `duneos_wifi_scan` do not change.
2. **Daemon: a new verb.** `wifi_daemon` gains a verb (default `SURVEY [PASSIVE]`) that runs the full scan and publishes `/tmp/state/wifi_survey` = `{u8 seq; u8 count; record[count]}`. `SCAN`, its blob and the other verbs do not change.
3. **App: `apps/user/wifiscan`.** The app is spawned and read-only. It needs no NET permission, because it drives the daemon by verb only. It has four views:
   - **AP list.** Each row shows SSID (`<hidden>` when empty), BSSID, RSSI, channel and auth. The list can be sorted by RSSI, SSID or channel.
   - **Channel view.** For channels 1-13 it shows the AP count and the strongest RSSI.
   - **Detail view.** It shows one AP with its SSID and BSSID in full.
   - **Auto-refresh.** It can be toggled. A lost verb is re-sent after a timeout.
   Everything is reachable by intents alone. On the CardPuter, keyboard letters are optional shortcuts.
4. **Pure model.** `apps/user/wifiscan/wifiscan_model.{c,h}` holds blob parsing, the freshness check, the sort comparators, the channel aggregation, BSSID formatting and the auth labels. It is host-tested.
5. **Tooling.** A `wifi` capability token is added and tested in pytest.
6. **Profiles and roadmap.** `wifiscan` joins two profiles, and ROADMAP §6ter gets a WIFISCAN-01 entry.

## Acceptance criteria
- [ ] AC1 — `wifi.h` declares a new record type and a new function next to the existing ones. `duneos_wifi_ap_t` (`:42-47`) and the `duneos_wifi_scan` prototype are byte-identical to `main`. The record has `ssid[33]`, `bssid[6]`, `rssi`, `channel` and an auth field typed by a DuneOS enum declared in the same header, which has an `OTHER`/unknown value. The header comment states: no SSID dedup, hidden SSIDs included, RSSI descending, active or passive, returns a count or -errno. Verified with `git diff main -- kernel/duneos_kernel/include/duneos/wifi.h`: lines are only added.
- [ ] AC2 — `symbols.c` exports the new function with `SYM_P(..., DUNEOS_PERM_NET)` inside the existing `#ifdef CONFIG_DUNEOS_DRV_WIFI` block. `git diff main -- kernel/duneos_kernel/include/duneos/api.h kernel/duneos_kernel/src/api.c kernel/duneos_kernel/include/duneos/abi.h libdune/` is empty, so `DUNEOS_ABI_VERSION` stays 3.
- [ ] AC3 — In `drv_wifi.c`, the new function returns `-EINVAL` for a NULL buffer or `max <= 0`. It never allocates more than 32 `wifi_ap_record_t` at once, frees what it allocates on every path, and maps every ESP-IDF auth value it does not name to the enum's unknown value. Verified by reading the function. With the CardPuter board selected, `dbt flash kernel --build-only` (`idf.py build`) passes with no new warning. The CI kernel matrix and `python -m pytest tools/dbt/tests -q`, including `test_magic_literals.py`, are green.
- [ ] AC4 — `wifi_daemon.c` handles the new verb. It writes `/tmp/state/wifi_survey` as `{u8 seq; u8 count; record[count]}`, increments `seq` on every publish, and logs and drops a scan error without writing. Its header comment (`:1-26`) lists the verb and the file. `SCAN`, `JOIN`, `DISCONNECT`, `RECONNECT`, `STATUS` and `/tmp/state/wifi_scan` behave as on `main`; the `do_scan_cmd` and `handle_cmd` diffs only add a branch. `apps/user/wifi/` and `apps/system/bin/iw/` are unchanged (`git diff main --stat`).
- [ ] AC5 — `apps/user/wifiscan/duneos.yaml` declares:
  - `name: wifiscan`
  - `heap_size` > 0 (spawned)
  - `permissions: 805` (GPIO|SPI|FS_READ|INPUT|FB). It does not have NET (16), NET_RAW (1024) or FS_WRITE (64).
  - `capabilities: [display, wifi]`
  - `requires: {wifi: true}`
  - `sources` including `$SDK/input/libinput.c` and `libinput_fd.c`
- [ ] AC6 — Nothing under `apps/user/wifiscan/` refers to transmit, connection management or raw input. `grep -rnE 'raw80211|esp_wifi|duneos_wifi_(init|sta_|scan)|"(JOIN|DISCONNECT|RECONNECT)|KEY_[A-Z]' apps/user/wifiscan/` returns nothing. The only `duneos_send` payloads are the new verb (and `STATUS` if needed). No buffer passed to `read()` is file-scope `static` in a way that breaks the captured-mode rule (the app is spawned, see AC5).
- [ ] AC7 — `tests/host/test_wifiscan_model.c` exists. It is in `TESTS` in `tests/host/Makefile`, its binary is in `tests/host/.gitignore`, it compiles the shipped `apps/user/wifiscan/wifiscan_model.c`, and `make -C tests/host test` passes. It asserts:
  - (a) blob parsing rejects a blob shorter than 2 bytes, rejects a body shorter than `count` records, and clamps `count` above the cap to the cap;
  - (b) freshness: seq 255→0 counts as new and an equal seq counts as stale;
  - (c) sorting by RSSI descending, by SSID (case-insensitive, hidden last) and by channel ascending, with RSSI as the tie-break;
  - (d) channel aggregation: three APs on channel 6 at −40/−70/−80 plus one on channel 14 give channel 6 = count 3, max −40; channel 14 counts in neither 1 nor 13; empty channels have count 0;
  - (e) BSSID `{0xAA,0xBB,0xCC,0x01,0x02,0x03}` formats as `aa:bb:cc:01:02:03`;
  - (f) every enum auth value has a non-empty label, and the unknown value has one too;
  - (g) an empty SSID is labelled `<hidden>`.
  The model includes no `esp_*`, `freertos/*` or `driver/*` header: `grep -nE '#include [<"](esp_|freertos/|driver/)' apps/user/wifiscan/wifiscan_model.*` is empty.
- [ ] AC8 — `CAPABILITY_MAP["wifi"]` exists with `board_key: ["wifi"]` and no sources. `tools/dbt/tests/test_wifi_capability.py` passes under `python -m pytest tools/dbt/tests -q`. It builds its board dicts in the test, or reads tracked `board.yaml` from the git index (LEG-38), and asserts four things:
  - a board with `wifi: true` resolves the `wifi` capability;
  - a board without it gets `CapabilityMissing`;
  - `requires.unmet({"requires": {"wifi": True}}, …)` is empty for the first board and names `wifi` for the second;
  - `validate_requires` prints no unknown-key warning for `wifi`.
- [ ] AC9 — With `.duneos_board` set to `m5stack-cardputer`, then to `lilygo-t-embed-cc1101`, `python tools/dbt.py buildall` exits 0 and builds `wifiscan`, `wifi_daemon`, `wifi` and `iw`. No other app changes status compared with `main`.
- [ ] AC10 — `wifiscan` is listed in `profiles/cardputer-contest/profile.yaml` `apps_sd` and in `profiles/t-embed-gfx/profile.yaml` `apps_flash`, which already ships `wifi_daemon`. No `init_*` list changes. `python tools/dbt.py system check` passes for both profiles.
- [ ] AC11 — `ROADMAP.md` §6ter gets a WIFISCAN-01 entry after "First app" with: what it is, the new daemon verb and the new kernel call, its prerequisites, its verification, and the status "code-complete, hardware run open (AC12-AC15)". The "WiFi tools" row of the App families table points to it.
- [ ] AC12 — (Hardware, CardPuter, post-merge, LEG-37.) Launch `wifiscan` from the launcher with `wifi_daemon` not running. The daemon gets started and a list appears within 10 s. Two APs that share an SSID show as two rows with different BSSIDs. The keyboard (arrows, Enter, Esc) and the menu reach every view, the sort, the auto-refresh toggle and the active/passive toggle. BACK leaves to the launcher. `free` after exit shows no kernel-heap loss beyond the daemon's own footprint.
- [ ] AC13 — (Hardware, T-Embed, post-merge.) The same run is done with the rotary and the two buttons only. Every view and toggle is reachable through VALIDATE, BACK and MENU.
- [ ] AC14 — (Hardware, CardPuter `cardputer-net` with `wifiscan` side-loaded, post-merge.) Associate `wifi_daemon` and start a continuous `ping` to the gateway from the telnet session. Run `wifiscan` with auto-refresh on for 2 minutes. `iw status` shows the same SSID before and after, `klog` shows no `link lost` line from `wifi_daemon`, and the telnet session is still alive.
- [ ] AC15 — (Hardware, post-merge.) After 10 `SURVEY` cycles, `ps` shows `wifi_daemon` stack use at least 1024 B below its reservation. Record the figure in the PR or on the ROADMAP status line.

## Out of scope
- Any transmit function: deauth, beacon or probe spam, frame injection, `/dev/raw80211`, `DUNEOS_PERM_NET_RAW`, promiscuous or monitor mode. Channel "occupancy" here means visible APs, not airtime.
- 5 GHz, channel 14 in the channel view, and the overlap modelling of adjacent channels.
- Joining or forgetting networks from `wifiscan`. That stays the `wifi` app's job.
- Saving or exporting scans to `/sd` or `/data`.
- Changes to `duneos_wifi_ap_t`, `duneos_wifi_scan`, the `SCAN` verb, `/tmp/state/wifi_scan`, `apps/user/wifi/` and `iw`.
- Bumping `DUNEOS_ABI_VERSION` and editing `api.h`, `api.c` or libdune.
- bspgen-generated files (`boards/*/sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`) and `board.yaml`.
- ADR 044's follow-up debt (`duneos_send` returning -1, `/tmp/net_status`, the `known.yaml` lock).

## Risks
- **LEG-37.** The change touches `drv_wifi.c`, which every WiFi board links. The kernel path is not exercised by QEMU or the host suite, so only AC12-AC15 on hardware prove it. `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` will name a stack overflow if there is one.
- **RAM (ADR 030).** Starting `wifi_daemon` costs 40-50 KiB on the CardPuter, which has no PSRAM. Launching `wifiscan` from the contest profile can fail with `-ENOMEM` (`duneos_wifi_init` pre-flight) or starve the launcher handoff. The app must report a failed start or scan instead of hanging.
  - The new blob holds up to 32 records of about 44 B, so about 1.4 KiB. It stays on the kernel heap and takes one of tmpfs's 16 inodes.
  - The kernel's transient buffer is 32 × `sizeof(wifi_ap_record_t)`, as it is for `SCAN`.
- **Daemon stack.** 8192 B with record arrays on the stack (AC15).
- **Scans while associated.** These go off-channel. Repeated auto-refresh can delay traffic or, on some APs, trigger a beacon-loss disconnect (AC14). A passive scan takes about 13 × 360 ms, close to 5 s.
- **Fire-and-forget delivery.** A verb sent while `connect_to` blocks (up to 30 s) waits in the mailbox. A full mailbox (8 deep) drops it. The app needs a timeout and a resend, and must not flood the mailbox.
- **Auth mapping drift.** The DuneOS enum is mapped from `wifi_auth_mode_t`, which changes between ESP-IDF releases. The magic-literal gate (`test_magic_literals.py`) may flag numeric literals added to `kernel/`.
- **Flash space.** `t-embed-gfx` stages `wifiscan` in sysbin; `dbt system check` (AC10) must still fit.
- **CLAUDE.md wording.** CLAUDE.md says "any exported-symbol ... change bumps" the ABI, while `abi.h` and the SVC-01 precedent say "breaking change" only. A reviewer may read this differently (see Q2).

## Open questions
- Q1 — How does the app coexist with `wifi_daemon`? (a) A new daemon verb with a new state file. (b) The app calls the kernel scan directly with NET permission. (c) Reuse `SCAN`.
  Default: (a). ADR 044 says daemons are driven by verbs and publish to `/tmp/state`, and the daemon header bans direct `duneos_wifi_*` use. The daemon's single thread serializes scans with connects, so there is no `-EBUSY` race and no link drop from a competing caller. (c) cannot provide BSSIDs or per-BSSID rows.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — The BSSID needs a kernel change. Does it bump the ABI? (a) Additive symbol in the legacy table, no bump. (b) Extend `duneos_wifi_ap_t` and bump.
  Default: (a). It follows the SVC-01 precedent and `abi.h:8-13` ("breaking change"), and leaves `wifi`, `iw` and the `SCAN` blob intact.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — How is the auth mode encoded in the new record? (a) A DuneOS enum mapped in the kernel. (b) The raw ESP-IDF value, as `duneos_wifi_ap_t` does.
  Default: (a). Userspace and the host test then stay independent of ESP-IDF (ADR 015, the magic-literal rule).
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — What metric does the channel view show? (a) AP count and strongest RSSI per primary channel 1-13. (b) Also spread each AP over ±2 adjacent channels.
  Default: (a). It is exactly what the need lists; overlap is out of scope.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — How does auto-refresh behave? Default: on at launch, toggleable. A new verb is sent 10 s after each result. A verb with no new seq is re-sent after 15 s, and no more than one verb is outstanding.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — How is active or passive chosen? Default: active at launch, toggled from the action menu (a letter shortcut on the keyboard), with the current mode shown on screen.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q7 — Should a `wifi` capability token be added? Default: yes, a marker token with `board_key: ["wifi"]` and no sources. The app declares both `capabilities: [display, wifi]` and `requires: {wifi: true}`, as `subghz_scan` does (REQ-01 Q3), so boards without WiFi build-skip it.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q8 — Which profiles does `wifiscan` join? Default: `cardputer-contest` `apps_sd` (next to `wifi`) and `t-embed-gfx` `apps_flash` (next to `wifi`/`wifi_daemon`). `cardputer-net` has no graphical home and stays as it is.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q9 — What is the daemon's lifecycle? Default: like the `wifi` app. Start `wifi_daemon` on demand if no slot runs it, never stop it on exit, never send JOIN, DISCONNECT or RECONNECT.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q10 — What are the app name and the record cap? Default: `wifiscan` and 32 records, the cap the kernel already applies (`drv_wifi.c:288`).
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q11 — How are hidden SSIDs and duplicate SSIDs handled? Default: hidden SSIDs are listed as `<hidden>`, and each BSSID is its own row with no SSID dedup.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q12 — What does the detail view contain? Default: full SSID, full BSSID, RSSI, channel and auth label, with RSSI updated on each refresh. If the AP is missing from the latest result, the view says so instead of closing. Secondary channel and PHY flags are out of scope.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
