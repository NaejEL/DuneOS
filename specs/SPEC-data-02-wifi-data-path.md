Status: DELIVERED
Blocking questions: none
Files scope: apps/system/wifi_daemon/wifi_daemon.c, apps/user/wifi/wifi.c, apps/system/bin/iw/iw.c, sdk/net/known_yaml.c, sdk/net/include/duneos/known_yaml.h, tests/host/test_known_yaml.c, tests/host/known_yaml_cases.h, tests/host/Makefile, ROADMAP.md, specs/SPEC-data-02-wifi-data-path.md, specs/SPEC-data-02-wifi-data-path.md
Depends on: DATA-01
Priority: 2

# SPEC — DATA-02: wifi, wifi_daemon and iw locate known.yaml through duneos_data_path()
## Context
- DATA-01 (unmerged, branch `factory/data-01-app-data-path`) adds `duneos_data_path(app_name, file, out, outsz)` in `libdune/src/libdune_data.c:24-62`. It is declared at `kernel/duneos_kernel/include/duneos/libdune.h:184-210`. It returns `-ENODEV` and creates nothing when `/data` is not mounted (`libdune_data.c:36-40`, from `duneos_fs_info` at `vfs.c:83`). It returns `-ENOTDIR` when `/data/<app>` is not a directory, and it creates `/data/<app>/` itself.
- `ROADMAP.md:1233-1236` declares DATA-02. It is verified when "neither file spells `/data/` any more, and a saved network survives a reboot".
- Three programs build the same store path by hand. All of them link `$SDK/net/known_yaml.c` (their `duneos.yaml`):
  - `wifi_daemon.c:41-42` defines `/data/wifi/known.yaml` and the seed `/etc/wifi/known.yaml`. `load_known()` at `:74-87` reads `/data`, falls back to the seed (`:78-81`), then merges the legacy file. The daemon only reads; `cmd_join` re-reads on a miss (`:253-262`).
  - `apps/user/wifi/wifi.c:37-38` defines the same two paths. `load_known` (`:124-130`) reads `/data` and falls back to the seed. `save_known` (`:139-157`) runs `mkdir("/data/wifi")` and, if `open` fails, writes the **seed** `/etc/wifi/known.yaml` instead (`:144-148`). `set_known`/`remove_known` (`:159-181`) ignore the return value of `save_known`.
  - `apps/system/bin/iw/iw.c:34-35`: `update_known` (`:153-202`) runs `mkdir("/data/wifi")` (`:155`), reads `/data` or the seed (`:166-167`), and falls back to writing the seed (`:188-195`). `cmd_join` prints `cannot update <path>: <strerror>` and exits 1 (`:207-215`). iw runs captured in the shell's task and already puts 2 KiB on the shell stack (`:159-163`).
- When `/data` is missing, `mkdir("/data/wifi")` and `open` hit the sysbin LittleFS mounted at the root (`vfs.c:31`), so writes land in sysbin at `/data/wifi/known.yaml` and the next `dbt system flash` erases them. The seed fallback almost never runs. bspgen gives every board a `userdata` partition (`duneos-bspgen.py:819-836`), so `/data` is only absent on an old partition table or after a failed mount (`vfs.c:164-191`, `:408`).
- ADR 044 (c) (`docs/adr/044-daemon-control-plane.md:45-50`): persistent config lives in `/data/<name>/`, seeded from `/etc/<name>/`, and clients may write the file the daemon re-reads. `044:25` cites the line numbers `wifi.c:139-157` and `iw.c:188-194`.
- `tests/host/test_known_yaml.c` already compiles the shipped `sdk/net/known_yaml.c` (LEG-18, `ROADMAP.md:974`).
- The unmerged SETTINGS-01 spec reads `/data/wifi/known.yaml` directly (`specs/SPEC-settings-01-settings-app.md:12,37`, untracked on main).

## Scope
- The three programs get the store location from `duneos_data_path("wifi", "known.yaml", …)`. The location decision lives in one place shared by all three (in `sdk/net/`, see Q2), so the three cannot drift apart.
- Behaviour is unchanged when `/data` is mounted: the same file `/data/wifi/known.yaml`, the same seed fallback on read, the same legacy merge.
- New behaviour when `/data` is missing (the helper fails):
  - Reads use the `/etc/wifi/known.yaml` seed only.
  - Writes are **refused**, with the helper's errno. Nothing is written to sysbin: not at `/data/wifi/…` and not at `/etc/wifi/…`. The caller reports the error.
- Host tests cover the pure location decision.
- Update the comments that state the old paths or behaviour: `wifi_daemon.c:13-14`, `wifi.c:8`, `:144-146`, `iw.c:165`, `:189-191`.
- Update ROADMAP DATA-02 with code pointers. Record the SETTINGS-01 follow-up there.

## Acceptance criteria
- [ ] AC1 — `git grep -n '"/data' -- apps/system/wifi_daemon apps/user/wifi apps/system/bin/iw` prints nothing, and neither does `git grep -n 'mkdir("/etc' -- apps/user/wifi apps/system/bin/iw`.
- [ ] AC2 — Every one of the three programs gets the store path through code that calls `duneos_data_path` with app name `"wifi"` and file `"known.yaml"`. Verify that `git grep -n duneos_data_path -- sdk/net apps/system/wifi_daemon apps/user/wifi apps/system/bin/iw` finds exactly one call site that builds this path.
- [ ] AC3 — The `/data`-mounted case is host-tested. `make -C tests/host test_known_yaml && tests/host/test_known_yaml` exits 0 and contains a case where the helper (or its stub) succeeds. That case asserts the read order is `/data/wifi/known.yaml` then `/etc/wifi/known.yaml`, and the write target is `/data/wifi/known.yaml`.
- [ ] AC4 — The `/data`-missing case is host-tested in the same suite. With `duneos_fs_info` (or the helper's result) at `-ENODEV`, it asserts that reads resolve to `/etc/wifi/known.yaml` only, that a write request returns `-ENODEV`, and that `mkdir` is never called.
- [ ] AC5 — A third host case: when the helper returns another error (`-ENOTDIR`, `-EIO`), writes return that error unchanged and reads fall back to the seed.
- [ ] AC6 — iw with `/data` missing: `iw join <ssid> <psk>` prints `iw: cannot update … : <strerror(ENODEV)>` and exits 1 without sending `JOIN`. Today's `cmd_join` (`iw.c:207-215`) already does this when `update_known` returns a negative errno; the spec requires that path to receive `-ENODEV` and that no file is created (host case AC4).
- [ ] AC7 — wifi app: a failed save is no longer ignored. `set_known`/`remove_known` pass the error up, and the app shows it in its status bar (text containing the errno string). Whether to still send `JOIN` follows Q3. Verified by reading `wifi.c` at the call sites now at `:404`, `:438-443` and `:455`.
- [ ] AC8 — Host build: `make -C tests/host` (`all`) passes with `-Wall -Wextra -Werror`. If a new suite is added, it is in `TESTS` and the suite count in `ROADMAP.md`'s LEG-17 row is updated.
- [ ] AC9 — App builds: `python tools/dbt.py build` succeeds in `apps/system/wifi_daemon`, `apps/user/wifi` and `apps/system/bin/iw`, with no new warning. `python tools/dbt.py buildall` passes.
- [ ] AC10 — iw stack (LEG-37): the extra stack the new path code adds in captured mode is reported in the PR. Use the `.ci`/`-fstack-usage` output under `apps/system/bin/iw/build/` and compare the deepest frame of `update_known`/`cmd_join` before and after. It must not exceed the old frame by more than the path buffer.
- [ ] AC11 — ROADMAP DATA-02 (`ROADMAP.md:1233-1236`) lists the code pointers and the host suite, and stays `[ ]`. Under DATA-02 or SETTINGS-01 there is a note that SETTINGS-01 must read the store through the same location code instead of the literal `/data/wifi/known.yaml`.
- [ ] AC12 — Hardware, **deferred** (LEG-37): on the CardPuter, join a network from the `wifi` app, reboot, and `wifi_daemon` reconnects to it without a new password. Then `iw join <ssid> <psk>` adds an entry that survives a reboot. Report it as not-run until done. Do not tick DATA-02 before it passes.

## Out of scope
- `libdune/src/libdune_data.c` and its contract (DATA-01). DATA-02 is built on the DATA-01 branch, or after it merges.
- The SETTINGS-01 branch and `specs/SPEC-settings-01-settings-app.md`.
- The `known.yaml` format, the parser, the legacy `/etc/wifi_daemon/config.yaml` merge, and the missing write lock between `wifi` and `iw` (ADR 044 follow-up debt).
- ADR 044 and the line numbers it cites (see Q4). Kernel, `abi.h`, bspgen and every generated board file.
- Migrating stray sysbin `/data/wifi/known.yaml` files left by old partition tables.

## Risks
- **Regression on old partition tables**: networks saved before at sysbin `/data/wifi/known.yaml` are no longer read, and new networks cannot be saved. A join still works only if the SSID is in the `/etc` seed. No current board is affected, because bspgen always emits `userdata`.
- **iw is captured** and runs on the shell's stack, which already carries the 2 KiB `fbuf`. The helper adds a path buffer and the `duneos_fs_info`/`mkdir`/`stat` frames. This is the LEG-37 pattern, hence AC10 and AC12. wifi_daemon (stack 9936) and wifi (spawned, `heap_size: 8192`) have more room.
- `duneos_data_path` calls `mkdir` every time. The daemon calls it on each re-read (`cmd_join` miss), which costs a cheap `EEXIST` on LittleFS.
- If the shared location code calls `duneos_data_path`, `test_known_yaml` has to stub `duneos_fs_info`/`mkdir`/`stat`, and those stubs must not break the suite's real temp-file I/O (LEG-38: build what you assert against, never read a gitignored artefact).
- A wrong claim left in a comment (`/data` with seed fallback on write): grep the three files for "fall back" and fix every hit.

## Open questions
- Q1 — What should happen on writes when `/data` is missing? (a) Refuse with the errno. (b) Write to the `/etc/wifi/known.yaml` seed on sysbin, as `wifi.c:144-148` and `iw.c:190-194` intend (lost on reflash, overwrites the provisioned seed). (c) Keep today's sysbin `/data/wifi/…`.
  Default: (a). It matches DATA-01's refusal and ADR 044 (c), it never leaves state on a partition that reflash erases, and no bspgen-generated table lacks `/data`.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Where does the shared location decision live? (a) A function in `sdk/net/known_yaml.c` that calls `duneos_data_path`, with the host test stubbing the helper's dependencies. (b) A pure function there that takes the helper's return code and the built path as input, with each program calling `duneos_data_path` itself. (c) Inline in each program, no host test.
  Default: (b). It is pure, so `test_known_yaml` needs no new stubs, and the decision is still written once. (c) fails AC2-AC5.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Should the wifi app still send `JOIN` when the save fails? (a) Yes, because the daemon may know the SSID from the seed. (b) No.
  Default: (a), with the status bar error. This changes the least and the daemon already logs "not in known.yaml".
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — ADR 044 cites `wifi.c:139-157` and `iw.c:188-194`, and those lines will move. (a) Leave the accepted ADR as a dated record. (b) Update the citations.
  Default: (a). ADRs are point-in-time records, and the code pointers live in ROADMAP DATA-02.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — The store directory is `"wifi"`, but ADR 044 (c) says `/data/<name>/` where the daemon's name is `wifi_daemon`. (a) Keep `/data/wifi/`. (b) Move to `/data/wifi_daemon/`.
  Default: (a). The need requires identical behaviour, existing devices already hold `/data/wifi/known.yaml`, and SETTINGS-01 reads it there.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
```

Relevant absolute paths:
- /home/naej/repos/DuneOS.harness-wt/data-01-app-data-path/libdune/src/libdune_data.c
- /home/naej/repos/DuneOS.harness-wt/data-01-app-data-path/kernel/duneos_kernel/include/duneos/libdune.h
- /home/naej/repos/DuneOS.harness-wt/data-01-app-data-path/apps/system/wifi_daemon/wifi_daemon.c
- /home/naej/repos/DuneOS.harness-wt/data-01-app-data-path/apps/user/wifi/wifi.c
- /home/naej/repos/DuneOS.harness-wt/data-01-app-data-path/apps/system/bin/iw/iw.c
- /home/naej/repos/DuneOS.harness-wt/data-01-app-data-path/sdk/net/known_yaml.c
- /home/naej/repos/DuneOS.harness-wt/data-01-app-data-path/tests/host/test_known_yaml.c
- /home/naej/repos/DuneOS.harness-wt/data-01-app-data-path/tests/host/Makefile
- /home/naej/repos/DuneOS.harness-wt/data-01-app-data-path/ROADMAP.md
- /home/naej/repos/DuneOS.harness-wt/data-01-app-data-path/docs/adr/044-daemon-control-plane.md
