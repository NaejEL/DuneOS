# SPEC — BENCH-FIX-01: Settings menu redraw, no dead screen after a handoff, one network daemon at a time

Status: APPROVED (owner 2026-12-23: the two apps `recover` and `test_input`; the other defaults taken by the orchestrator)
Blocking questions: none
Files scope: apps/user/settings/**, apps/user/wifi/**, apps/user/wifiscan/**, apps/user/recover/**, apps/user/test_input/**, sdk/net/**, sdk/ui/ui_action_menu.c, sdk/ui/ui_action_menu_draw.c, sdk/ui/include/duneos/ui_action_menu.h, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/supervisor_policy.c, kernel/duneos_kernel/include/duneos/supervisor_policy.h, kernel/duneos_kernel/include/duneos/supervisor.h, kernel/duneos_loader/src/loader.c, kernel/duneos_loader/src/exec_pool.c, kernel/duneos_loader/include/duneos/exec_pool.h, kernel/duneos_loader/include/duneos/loader.h, tools/dbt/rambudget.py, tools/dbt/tests/**, tests/host/**, tests/board/bench-fix-01.yaml, boards/m5stack-cardputer/ram_budget.yaml, profiles/**, .github/workflows/ci.yml, docs/adr/031-navigation-stack-handoff.md, docs/adr/008-memory-fragmentation.md, docs/user/access-point.md, docs/dev/networking.md, docs/dev/dbt/system-images.md, CHANGELOG.md, ROADMAP.md, project/roadmap/board-runs-pending.md, specs/SPEC-bench-fix-01.md
Delivered when: the verifier approves AND the board run of AC16 and AC17 has passed on the CardPuter and the T-Embed, and the Guition JC4880P443C has booted the branch (the zoned exec placement of `loader.c` reaches every board, LEG-37), kernel and sysbin flashed from the branch, with results in `project/roadmap/board-runs-pending.md` (LEG-37). The owner's gestures (AC18) may follow in the grouped session. `train/2026-12-24` does not merge before this.
Verified: factory-run-20261224-031819

## Context

Owner bench session of 2026-12-23, build `bench/session`. Line numbers are `train/2026-12-24` at `97a5b0d6`.

**D1 — the menu highlight does not move.** `ui_action_menu_intent()` returns `UI_ACTION_MENU_MOVED` when the selection changes, and the caller must redraw. `menu_intent()` (`apps/user/settings/settings.c:1370-1409`) handles item ids and CANCEL and drops MOVED: no draw call runs. The selection changes, the screen does not.
- It is not the no-PSRAM drawing mode, a dirty rectangle or a failed allocation. It happens on every board, the T-Embed included.
- It affects every Settings menu of two entries or more: Network, and SD card (Eject / Format..., Remount / Format...).
- Other users, read one by one: `wifi`, `wifiscan`, `infrared`, `nfc`, `subghz`, `bala` and `i2cscope` redraw on MOVED. `edit` redraws after every intent. `files` and `launcher` do not use this menu.

**D2 — nothing is launched after a failed handoff.** `supervisor_task()` (`supervisor.c:1497-1518`) relaunches the parent when the watched child exits and ignores the result (`:1517`). It also ignores it when a child fails to load and the parent is relaunched (`:1509`). The watch is cleared first, so no later event retries. The launcher's `restart: always` does not help: it left through a handoff, so it has no running slot to restart. The watch is one level deep (ADR 031): after launcher → Settings → wifi, the kernel has forgotten the launcher.

**D3 — one radio, two daemons, a full exec pool.**
- `AP: turn on` starts `hostapd`. The wifi app starts `wifi_daemon`. Nothing stops either.
- `AP: turn off` sends `DISABLE`, which leaves `hostapd` resident.
- `dbt system size` does not see it. `AP_APPS` in `tools/dbt/rambudget.py` is `("ap_daemon", "ap_smoke")`, so a profile that ships `hostapd` gets no access-point stage. The exec row is a sum: fragmentation is invisible to it.

Exec sizes on the CardPuter (pool 65536 B, gate margin 4096 B):

| Item | Bytes | Source |
| --- | --- | --- |
| `usb_shell`, `launcher` | 23344, 20244 | recorded, SPEC-ram-05 AC9 |
| `kb_iomatrix` + `logd` | 4172 | derived: 66868 - 23344 - 20244 - 19108 |
| Settings | 26032 | the failure log |
| `hostapd` + `wifi_daemon` | 14192 | derived: 65536 - 27516 - 23828 free |
| `wifi_daemon` / `hostapd` | 6008 / 5876 | measured by AC1 (the 5948 and about 8244 first written here were a recorded M5 Core figure and a derivation, both wrong for the CardPuter build) |
| wifi app | 15708 at the branch point (inferred), 16372 on the branch | AC1 |

Two consequences, checked by AC1 (figures below):
1. **Does not hold.** Boot services + Settings + `hostapd` = 27544 + 26032 + 5876 = 59452 B against 61440 B allowed, 1988 B under. The 352 B shortfall came from the derived `hostapd` figure (8244 B against the measured 5876 B).
2. **Holds, and it is worse than first written.** The loader takes the best-fitting extent from its low end. A daemon started by a foreground app therefore lands right behind that app. When the app leaves, the free space is cut in two. With only `wifi_daemon` resident, launcher → wifi app → home leaves about 32072 B free with a largest extent of about 16364 B, under the launcher's 20244 B. Stopping the other daemon is necessary and not sufficient.

**What Linux does.** NetworkManager allows one active connection per WiFi device: starting a hotspot takes the station down, and the reverse. `ifup`/`ifdown`, `hostapd` and `wpa_supplicant` enforce nothing. The rule belongs to the program the person uses, not to the kernel or the daemons. This spec does the same: Settings and the WiFi apps enforce it, the shell stays free.

**D4 — `AP: turn on` with no network name.** `ap_toggle()` launches `hostapd` without looking for a configuration. `hostapd` stays up with the access point down and publishes `error=ENOENT` and `detail=hostapd: no configuration file`. `sm_ap_parse()` reads `error` and drops `detail`, and "Access point starting" stays on the status bar.

## Scope

1. **Menu.** Settings redraws its action menu when the selection moves. A test keeps every user of the menu honest.
2. **Handoff.** The **supervisor** owns the decision, because it is the only code still resident when a handoff fails. `init` and the launcher's restart policy are not involved. The rule is a pure function in `supervisor_policy.c`. When a foreground app cannot be brought back, in this order:
   1. the caller; on `-ENOMEM`, one more try after at most 500 ms, because the WiFi teardown frees memory late;
   2. the home app: the first app of this boot that handed off and that `init` had started with `restart: always`. Its path is remembered; no app name is written in the kernel;
   3. the fallback screen (Q1), which names the app that could not start, the reason and the way out;
   4. if even that cannot load: a retry of the home app each time another app exits and, after 10 s with no foreground app, a restart of the board with the reason in `klog` (Q2).

   The same rule serves a child that fails to load, a parent that fails to return, and a home app whose own restart fails to load.
3. **Placement.** A daemon started while a foreground app is resident must not cut the space that app leaves. The Builder chooses the means; the obligation is AC6.
4. **One network daemon at a time on a board without PSRAM.**
   - Starting the access point from Settings, or the station from the wifi app or wifiscan, first says what will stop, then stops it, waits until its slot is gone, then starts the other.
   - If it does not stop within 3 s, the app says so and starts nothing.
   - `AP: turn off` stops `hostapd` instead of leaving it resident.
   - A board whose `/board.info` reports PSRAM keeps both, as today.
   - The rule lives in one shared place that the three apps use.
5. **Access point.** `AP: turn on` with no saved name asks for the name, then the passphrase, then starts. While `hostapd` is not `ENABLED`, the panel shows its reason.
6. **Gate.** `dbt system size` gets the stage that would have caught this.

## Acceptance criteria

### Measure first
- [ ] AC1 — **Real figures.** This spec records, from `python3 tools/dbt.py system size` and `dbt info` on apps built from the branch point, the exec, data, heap and stack of `usb_shell`, `kb_iomatrix`, `logd`, `splash`, `networking`, `launcher`, `settings`, `wifi`, `wifi_daemon` and `hostapd`, and says whether consequences 1 and 2 of D3 hold.

### Menu
- [ ] AC2 — **The highlight moves.** A host test drives the Settings menu code that ships, on a recording display: open the Network menu with four entries, send NEXT, and the second row is filled with the theme's accent colour and the first is not. PREV moves it back. The same holds for the SD card menu. The test fails on `97a5b0d6`, with the output recorded here.
- [ ] AC3 — **No other user can regress.** A pytest finds every C file under `apps/` that calls `ui_action_menu_intent` and fails when one neither handles `UI_ACTION_MENU_MOVED` nor is listed with a reason (`edit`: it redraws after every intent). It has a `tmp_path` proof that a bad file is caught, and it fails on `97a5b0d6` naming `settings.c`.

### Handoff
- [ ] AC4 — **The decision, on the host.** `tests/host/test_svc_policy.c` (or a sibling) covers, with the launch result injected: caller returns; caller `-ENOMEM` then success; caller fails twice, then home; home fails, then the fallback screen; all fail, then retry on the next exit and restart after 10 s; child fails to load; the caller is the home app (it is not tried twice as "home"); no home app known (straight to the fallback screen); a stop by name still cancels the handoff (ADR 060). The rule is first extracted with today's behaviour and the new cases are shown failing, output recorded here; then it is fixed.
- [ ] AC5 — **No ignored result.** A pytest fails when a call that launches an app in the handoff or restart section of `supervisor_task()` discards its return value. It fails on `97a5b0d6`. Every failed step logs one `klog_e` naming the app, the error and the next step.

### Room on the CardPuter
- [ ] AC6 — **Placement replay.** Through the shipped `exec_pool.c` and the AC1 sizes, a host test replays these sequences, boot order included (`splash` and `networking` load and leave). Each relaunch finds an extent:
  - (a) launcher → Settings → access point on → launcher → Settings;
  - (b) launcher → wifi app, which starts `wifi_daemon` → launcher → Settings → launcher;
  - (c) sequence (a), then Open Wi-Fi: `hostapd` stops, `wifi_daemon` starts → Settings → launcher;
  - (d) sequence (b), then access point on: `wifi_daemon` stops, `hostapd` starts → launcher → wifi app → launcher.

  The bench sequence (both daemons resident, Settings asked back) is replayed with the old rule and reproduces the refusal.
- [ ] AC7 — **The gate.** On a board without PSRAM, `dbt system size` prints one stage per network daemon: the boot services (logd included), the daemon with its network mode's cost, and the largest of `launcher`, `settings`, `wifi` and the fallback screen. It checks the exec sum with the 4096 B margin, the exec placement of AC6, internal RAM + arena, and the largest blocks. `hostapd` counts as an access-point app. `python3 tools/dbt.py system size --profile cardputer-full` and `--profile cardputer-release` pass, with no new `known_shortfalls` entry and no margin lowered.
- [ ] AC8 — **The gate is real.** In `tools/dbt/tests/test_rambudget.py`: the AC1 sizes of `97a5b0d6` make the `hostapd` stage red; a daemon that fits by sum but not by placement is red; the replay in Python gives the same offsets as `exec_pool.c` on one recorded trace checked by both suites. PSRAM profiles keep their present result.
- [ ] AC9 — **Budgets.** Settings + `hostapd` + the boot services stay at or under 61440 B of exec. On the CardPuter, kernel `.dram0.data` + `.bss` grows by at most 256 B and `.iram0.text` by 0 B. The supervisor task's worst stack path does not grow by more than 128 B. Figures recorded here.

### One daemon at a time
- [ ] AC10 — **The rule, on the host.** With slot list, stop, launch and `/board.info` faked:
  - without PSRAM, starting one daemon while the other runs yields: message, stop, slot gone, start, in that order;
  - a stop that does not complete within 3 s starts nothing and returns an error the app shows;
  - with PSRAM nothing is stopped;
  - the other daemon not running: no message and no stop.
- [ ] AC11 — **Three users, one rule.** A pytest checks that `settings`, `wifi` and `wifiscan` start a network daemon only through the shared code.
- [ ] AC12 — **Off frees the room.** Without PSRAM, `AP: turn off` ends with no active `hostapd` slot, and the panel row reads `off` (`test_settings_model.c`).

### Access point
- [ ] AC13 — **Name first.** `test_settings_model.c`: `AP: turn on` with no name in `/data/hostapd/hostapd.conf` nor in `/etc/hostapd/hostapd.conf` leads to the name entry, then the passphrase, then the start. Cancelling either entry starts nothing and writes nothing. A configuration found in `/etc` counts as saved.
- [ ] AC14 — **The reason is shown.** `test_settings_model.c`: a state file with `state=DISABLED`, `error=ENOENT` and `detail=hostapd: no configuration file` puts the detail text on the panel; an error with an empty detail shows the error name; `ENABLED` clears it. If no state file says `ENABLED` 10 s after the start, the panel says `hostapd` did not start the access point. "Access point starting" never outlives either outcome. No passphrase appears in any message.

### Gates and boards
- [ ] AC15 — `python3 tools/dbt.py test` passes. `python3 tools/dbt.py flash kernel --build-only` and `buildall` pass with no new warning for the CardPuter, the T-Embed and the M5Stack Core. `system size` passes for every profile. `DUNEOS_ABI_VERSION` stays 21. Run here: the CardPuter profiles. The T-Embed and M5Stack Core profiles (`system size`, including the per-daemon stages of the no-PSRAM `m5stack-core-*` profiles, whose access-point largest-block figure reads `not measured yet` and does not gate) need a build for their own board, which this run cannot make without editing `.duneos_board`: they run on matching builds as part of the board run, before merge.
- [ ] AC16 — **Headless, CardPuter** (`tests/board/bench-fix-01.yaml`, `cardputer-full`, three passes, keys injected by the Q4 tool, access point open and named for the test, `/data` saved before the flash and restored):
  1. `shot arm`, one NEXT in the Network menu, `shot`: the capture holds an accent-coloured second row. On the old image the same steps capture nothing, because nothing is drawn.
  2. Sequences (b), (c) and (d) of AC6: `ps` shows the expected app after each step, never two network daemons, and `klog` has no `alloc failed`.
  3. The bench failure, forced from the shell: Settings → wifi app, then `run -b hostapd` beside `wifi_daemon`, then BACK. Within 5 s `ps` shows Settings, the launcher or the fallback screen, and `klog` names each step.
  4. Three boots, clean `klog`, boot-stack margin at least 844 B, `supervisor stack peak` recorded.
- [ ] AC17 — **Headless, T-Embed** (`t-embed-full`): step 1 through `/dev/fb0`; station and access point still run together after Settings starts the second; `smoke.yaml` three times.
- [ ] AC18 — **Owner, about two minutes, CardPuter:**
  1. Settings > Network > Enter, then down three times: the highlight follows.
  2. `AP: turn on` with no saved name: it asks for the name, then the passphrase, and the row turns `on`.
  3. `Open Wi-Fi`: it says the access point stops. Leave: Settings is back.
- [ ] AC19 — **Docs in the same change.** ADR 031 addendum: who decides after a failed handoff, and the order. ADR 008 addendum: placement of daemons. `docs/user/access-point.md` and `docs/dev/networking.md`: one at a time on boards without PSRAM, both from the shell at your own risk. `docs/dev/dbt/system-images.md`: the new stage. CHANGELOG, ROADMAP row and the CI pytest floor.

## Recorded figures (fix round 1)

**AC1.** `python3 tools/dbt.py system size --profile cardputer-full` reads each ELF's exec bytes and the manifest and relocation data give the rest (`read_app` in `tools/dbt/rambudget.py`). The apps below are unchanged by this branch, so their figures are the branch point's. `settings` and `wifi` changed: the branch-point `settings` is the 26032 B of the failure log, the branch is 27636 B; the branch-point `wifi` is not measurable here, the branch is 16372 B.

| App | exec | data | heap | stack |
| --- | --- | --- | --- | --- |
| `usb_shell` | 23372 | 11116 | 0 | 11264 |
| `kb_iomatrix` | 2804 | 772 | 0 | 5664 |
| `logd` | 1368 | 2536 | 0 | 4688 |
| `splash` | 5604 | 288 | 16384 | 6048 |
| `networking` | 6288 | 2916 | 0 | 6144 |
| `launcher` | 20244 | 7264 | 6144 | 5552 |
| `settings` (branch) | 27636 | 7588 | 12288 | 6496 |
| `wifi` (branch) | 16372 | 9272 | 8192 | 6656 |
| `wifi_daemon` | 6008 | 1124 | 0 | 10064 |
| `hostapd` | 5876 | 4264 | 0 | 8032 |
| `recover` (new) | 5428 | 2060 | 4096 | 5216 |

Consequence 1 does not hold (59452 B, 1988 B under the limit; with this branch's Settings, 61056 B with `hostapd` and 61188 B with `wifi_daemon`, both under 61440 B). Consequence 2 holds and has a second cause that the zones alone do not remove: `splash` and `networking` load at boot and leave, and with `splash` first the two holes they leave (5604 B and 5008 B once Settings is resident) are kept apart by `kb_iomatrix` and `logd`, so neither holds `hostapd` (5876 B) or `wifi_daemon` (6008 B). The CardPuter profiles now start `kb_iomatrix`, `usb_shell` and `logd` before `splash`; the holes join and the four sequences of AC6 find room with Settings at 27636 B. The gate replays the profile's own order (`profile_boot` in `tools/dbt/rambudget.py`).

**AC2, AC3, AC4, AC5 on `97a5b0d6`.**
- AC3: `offenders()` of `test_action_menu_redraw.py` run over the tree of `97a5b0d6` returns `['apps/user/settings/settings.c']`; over the index it returns `[]`.
- AC5: `discarded_launches()` of `test_supervisor_launch_result.py` over `supervisor.c` of `97a5b0d6` returns the lines `[350, 358]` of `supervisor_task()` (the child-failure relaunch and the watch relaunch); over the index, `[]`.
- AC4: `tests/host/test_svc_policy.c` of this branch does not build against `kernel/duneos_kernel/src/supervisor_policy.c` of `97a5b0d6` (`duneos_recover_t`, `duneos_recover_start`, `duneos_recover_after`, `duneos_recover_limbo_expired` and `duneos_recover_slot_is_foreground` are undeclared there): the rule did not exist, it was two ignored `duneos_supervisor_launch_policy()` calls.
- AC2: the menu code the test drives (`settings_menu.c`, `sm_menu_feed`) did not exist at `97a5b0d6`, where `menu_intent()` dropped `UI_ACTION_MENU_MOVED`; AC3 names that file. There is no base build of the test.

**AC9.** Exec: Settings + `hostapd` + boot services = 27636 + 5876 + 27544 = 61056 B, 384 B under 61440 B; with `wifi_daemon`, 61188 B. Kernel, from the new statics (`s_home_path` 128 B, `s_ladder_name` 64 B, `s_limbo` and `s_limbo_since_ms` 8 B): about 200 B of `.dram0.bss`, under the 256 B allowed; `supervisor.c` and `supervisor_policy.c` carry no `IRAM_ATTR`, so `.iram0.text` grows by 0 B. The supervisor stack gains the frame of `recover_foreground()` (a `duneos_recover_t` and a few locals) on the path to the loader, under 128 B; `recover_note()`'s 160 B buffer is on a shallower path. Read from the map of the kernel built on this branch (`build-m5stack-cardputer/duneos.map`, before the last review round): `.dram0.data` 21845 B, `.dram0.bss` 38040 B, `.iram0.text` 56423 B; the new statics are in it as `s_limbo` 1 B, `s_limbo_since_ms` 4 B, `s_ladder_name` 64 B and `s_home_path` 128 B, 197 B plus 3 B of padding, under the 256 B allowed. A base kernel build is not available here (a second build tree needs `.duneos_board`, which this run may not create), so the comparison of the totals with the branch point, and the supervisor stack peak, are confirmed by the board run (AC16 step 4 records `BootStackTotal` and `BootStackPeak` of `/proc/meminfo` and the `supervisor stack peak` klog line of each boot).

## Out of scope

- Everything in BENCH-FIX-02, and the T-Embed wheel's skipped detents (suspected hardware).
- Stopping daemons from the kernel when memory runs out.
- Refusing two network daemons started by hand from the shell, and `dnsmasq` beside `hostapd` on the CardPuter.
- The circuit breaker, a deeper navigation stack, the app arena and pool sizes, `known_shortfalls`.
- Files generated by bspgen, `sdkconfig*`, ABI structures and exported symbols.
- A choice of WPA3 in Settings (BENCH-FIX-02).

## Risks

- **Exec bytes.** Settings is already about 352 B over with `hostapd` and gains code here. It may have to shed some. The gate decides, not a waiver.
- **Placement changes what the board loads and where (LEG-37).** The rule must not split the pool the other way: a command started from the shell, then a daemon, is the case to replay.
- **`stop wifi_daemon` can be forced or miss its 1000 ms grace** after a scan or a disconnect (open ROADMAP follow-up). The 3 s bound of AC10 must cover it, and the radio must be released before `hostapd` starts.
- **Radio restart.** `duneos_wifi_init()` refuses below its free-RAM floor. Station down then access point up must pass it; the recorded free after a stop is 111380 B.
- **Supervisor stack.** Up to four loads can follow one exit. They run one after the other from the same frame, never nested.
- **Restart as a last resort** cuts a shell session or a transfer. It applies only after a failed handoff, never on a board with no home app.
- **Flash.** `cardputer-release` is close to its system image margin. The fallback screen must fit; `system size` tells.
- **Derived sizes.** If AC1 contradicts the table, AC6 and AC7 hold unchanged and the context is corrected.

## Open questions

- Q1 — What draws the message when neither the caller nor the launcher can load? (a) A new small app, `recover`, in flash on every image with a launcher: text only, no wallpaper or icons, at most 8192 B of exec and no contiguous block above 8192 B. A key stops the network daemons that `init` did not start, then opens the home app. (b) A message mode in `splash`, which is already in flash but has no input. (c) Drawing from the kernel: impossible on the CardPuter, whose panel is driven by the app.
  Default: (a). The way out is an action the person chooses, and the kernel stays free of display code. New app: owner's word wanted.
- Q2 — If even that screen cannot load? (a) Restart the board after 10 s, reason in `klog`. (b) Only retry when another app exits.
  Default: (a). It is the only answer that keeps "whatever fails", and the T-Embed has no reachable reset button.
- Q3 — How does Settings "say so" before stopping the other daemon? (a) A confirmation in the same action menu ("Stops the access point": OK / back) when the other one is in use, a status line when it is idle. (b) A status line only.
  Default: (a). Stopping an access point disconnects the people on it.
- Q4 — How are keys pressed without a person? (a) A test app, `apps/user/test_input`, through the existing `INPUT_INJECT_EVENT`, never in a release image. (b) No tool, and AC16 becomes owner gestures.
  Default: (a). It turns most bench checks headless. Test-only app: owner's word wanted.
- Q5 — Which boards may run both daemons? (a) Those whose `/board.info` reports PSRAM. (b) A live check of free exec and RAM.
  Default: (a). Predictable, and the same rule as the gate.
- Q6 — `cardputer-release` does not ship `hostapd`, but Settings offers the access point once the app is copied to the card. Gate it there too?
  Default: yes. A person following the documentation reaches that state.

## Orchestrator note (2026-12-23)
- Base: train/2026-12-24 at 97a5b0d6 (PR #305). This branch goes back into the train. `test_input` never enters a profile that is not a bench one.
- Order of work: AC1 first, then the menu (AC2, AC3), the handoff, one daemon at a time, the gate.
- The board runs AC16 to AC18 are the orchestrator's: never touch a serial port or a board.
- The only way to put a file back is `git show <rev>:<path> > <path>`. No other git command that rewrites the working tree, the index or a past commit, and no forced deletion: even a refused attempt ends the run. Repeat this in every brief to a Builder. Nothing under /tmp: TMPDIR=/home/naej/repos/DuneOS.harness-wt/_tmp. Never commit dependencies.lock or .duneos_board.
- Reading files under a `build` directory is refused by a rule of this machine: use `dbt info`, `dbt system size` and the link maps dbt prints instead.
