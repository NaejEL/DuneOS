# SPEC — FLASH-BOOT-01: an ordinary boot, and a board at rest, write nothing to flash

Status: APPROVED (orchestrator 2026-12-23, defaults kept, cut to `/board.info`: see the ruling at the end)
Blocking questions: none
Files scope: kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/src/board_info.h, kernel/duneos_kernel/src/board_info.c, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, tests/host/**, tools/dbt/tests/**, tests/board/flash-boot-01.yaml, .github/workflows/ci.yml, docs/adr/045-manifest-requires.md, docs/dev/**, CHANGELOG.md, ROADMAP.md, project/roadmap/board-runs-pending.md, specs/SPEC-flash-boot-01.md, .knowledge/**
Depends on: none
Delivered when: the verifier approves, CI is green, and the orchestrator has run AC8 to AC10 on the CardPuter, the T-Embed and the M5Stack Core. This is the boot path (LEG-37): no merge before the board run.
Verified: factory-run-20261223-095150

## Context

Read on origin/main 7cdc9082.

**The bench finding (2026-12-23, T-Embed) reproduces on a PC.** The shipped `vfs_lfs.c` and the pinned `third_party/littlefs` ran over a RAM flash that counts operations, on a `flashimg`-style image with 27 files in `/bin`:

| | reads per `stat("/bin/ls.dap")` | reads for the `ls /bin` directory walk |
|---|---|---|
| `/board.info` rewritten every boot | 53 to 95, sawtooth | 1862 to 3017 |
| `/board.info` not rewritten | 61, constant | 2082, constant |

- Each rewrite makes 2 to 3 programs. Every 5th or 6th boot the root log compacts, which costs 2 more erases. Over 1000 boots: 2168 programs, 333 erases.
- The suspicion is therefore confirmed on the host. The board has not confirmed it yet (AC9).
- **"Write only if the content changed" is not enough on its own.** The `heap:` line (`board_info.h:109`) is measured at each boot (`vfs.c:1233-1237`), so the text can differ every time. The launcher reads it for `min_heap` (ADR 045); no in-tree manifest sets `min_heap`.

**Flash writers on an ordinary boot and at rest**

| Writer | Where | When | Needed? |
|---|---|---|---|
| `/board.info` | `vfs.c:1149`, called at `:1237` | every boot | **no, unless a fact changed** |
| `dlog` info lines, to `/log/<app>.log` when there is no SD card | `sdk/log/dlog.c:36,72`; `wifi_daemon.c:202,244,254,260,270,299,478,484,512`; `kb_iomatrix.c:306`; `battery_pub.c:42`; `telnet_shell.c:55`; `battery_daemon.c:52,67` | every boot, scan, connection and clock sync | **no**. Once the file passes 512 B, each line costs about one erase (200 lines: 1266 programs, 204 erases) |
| `connect to '…' failed` | `wifi_daemon.c:262`, retried from `:363` | about once a minute, for as long as a known network refuses the board | **no**. `:355-357` already silences the "no known network" case |
| `scan failed`, `sntp failed` | `wifi_daemon.c:187,301` | repeats while the fault lasts | first one only |
| Other `dlog` warnings and errors | same files | on a fault | yes |
| Blobs into `/bin` | `vfs.c:235-254` | only when a file is missing | yes |
| Format of `/` or `/data` | `vfs.c:171` | only when unreadable | yes |
| `mkdir /log`, `logd` rotation | `logd.c:121-141,172` | an existing directory writes nothing (measured: 0); rotation only past the size cap | yes |
| NVS | `hal_wifi.c:89-92` | first WiFi start, or a full or outdated store | yes |
| RF calibration in NVS | ESP-IDF `phy_init.c:956` | only when missing or invalid | yes |
| WiFi credentials in NVS | `hal_wifi.c:105` | never: storage is set to RAM. What the closed blob writes before that call is unknown; AC8 checks it | — |
| `/fwupd.pending` | `fwupd.c:264,497` | around a companion update only | yes |
| `/data/.mtp/index` | `drv_usb_mtp.c:175` | each session a PC opens, not a boot | Q3 |
| otadata | no such partition (`tools/duneos-bspgen.py:2242-2272`) | never | — |

`/tmp` files (battery, WiFi state, boot stack mark, `.exec_args`, launcher selection) are in RAM. Preferences are written only when the user saves.

**Why one `stat()` costs about 54 reads: a separate spec, FLASH-LOOKUP-01**
- `fs_stat` walks the path twice: `lfs_stat`, then `lfs_getattr` for the modification time (`vfs_lfs.c:402-411`).
- Each walk scans the whole root log, then the `/bin` log. It then searches backwards in 128-byte reads (`vfs_lfs.h:26`).
- `ls` calls `stat` on every entry even without `-l` (`ls.c:74`), although every backend's `readdir` already fills `d_type`.

| Change (host figures, constant root) | Reads per `stat` | Plain `ls /bin` | RAM |
|---|---|---|---|
| today | 61 | 2082 | — |
| `ls` uses `d_type`; `stat` only for `-l` or an unknown type | 61 | 479 | 0 |
| read size 128 to 512 | 45 | 1454 | 0 |
| both | 45 | 265 | 0 |
| read size and cache at 1024 | 29 | 941 | about 1 KiB per mount, plus 512 B per open file |

- Recommended there: the first two changes. The 1 KiB cache would be an open question.
- It is separate because the read size changes every app load and the geometry pinned by ADR 062 and `test_lfs_fixture.py`. Its timing must also be measured on its own.

## Scope

1. **`/board.info`.** At boot the kernel reads the file and compares it with the text it would write. It writes only when the file is missing or unreadable, when any line other than `heap:` differs, or when `heap:` differs by 4096 B or more. The same rule applies to `/sd/board.info`. The decision sits in host-compilable code that `vfs.c` calls.
2. **Info lines.** In the five services listed, info lines go to the SD card only (the existing `DLOGI_SD`). Warnings and errors keep the `/log` fallback.
3. **Repeated WiFi warnings.** With no card, `connect failed`, `scan failed` and `sntp failed` write a bounded number of lines however long the fault lasts. The decision is a pure function in `wifi_policy.c`.
4. **Docs.** Addenda to ADR 045 (when the file is written, `heap:` accurate to 4 KiB) and ADR 038 (what a board without a card logs). Also `docs/dev/kernel-userspace-boundary.md`, the changelog, and a pending board-run row.

**Builder rules**
- Never run `git reset`, `git restore`, `git checkout -- <path>`, `git stash`, `git worktree add` or `remove`, or `git commit --amend`.
- Never commit or restore `dependencies.lock`.
- Run every cycle with `--no-ship`.
- Commit before running tests that read the git index.
- `docs/` is product documentation: no ticket IDs, phases or board runs. ADRs may carry them.
- No builds under `/tmp`. No serial port.

## Acceptance criteria

- [ ] AC1 — `make -C tests/host test` runs `test_flash_boot`: the shipped `vfs_lfs.c`, `third_party/littlefs` and the shipped `/board.info` decision, over a flash layer counting reads, programs and erases, on an image with at least 26 files in `/bin`. Over ten boots (mount, `/board.info` step, unmount) with `heap:` varying by up to 2 KiB, the first may write; boots 2 to 10 total **0 programs and 0 erases**.
- [ ] AC2 — The same test shows the check can fail: with an unconditional rewrite, boots 2 to 10 count at least 9 programs.
- [ ] AC3 — The same test prints reads per `stat("/bin/<file>")` for each boot. The count is **identical** on boots 2 to 10; with the unconditional rewrite it is not. No absolute value is asserted.
- [ ] AC4 — One rewrite, then none on the next boot, for each case: file missing, file truncated, one changed fact (version), `heap:` moved by 4096 B. A 4095 B move writes nothing. After every rewrite the file equals the `board_info_format()` output byte for byte. Covered with a display (768 B buffer) and without (128 B).
- [ ] AC5 — `test_wifi_policy` covers 1000 consecutive failures of each of the three kinds with no card: the number of lines allowed is bounded and stated in the test. A success re-arms it.
- [ ] AC6 — `tools/dbt/tests/test_flash_boot_writes.py` fails if one of the five services uses a bare `DLOGI(`, or if a new writable `open` appears in `vfs.c`. A fixture built in `tmp_path` proves it catches each case.
- [ ] AC7 — `python3 tools/dbt.py flash kernel --build-only` passes for the three boards with no new warning. In the disassembly, the `write_board_info` frame grows by at most 64 B over main and no single new callee frame exceeds 64 B. Static RAM (`.data` + `.bss`) grows by 0 B. `python3 tools/dbt.py test` passes; `DUNEOS_ABI_VERSION` is unchanged.
- [ ] AC8 — **Board, orchestrator: no writes.** On each board, boot twice to settle and dump the `sysbin` and `nvs` partitions with `esptool read-flash` (`reboot download` first on the TinyUSB boards). Then do three normal boots of at least 60 s, dump again, and compare: byte-identical. On the M5Stack Core, compare `userdata` too. Record whether each board had a card; at least one must have none.
- [ ] AC9 — **Board, orchestrator: timing.** Run `tests/board/flash-boot-01.yaml` (`ls /bin > /dev/null`, five times) on eight consecutive boots, on main and on this branch. On the branch, the per-boot medians stay within 10 % of each other on every board. On the instrumented T-Embed kernel the read count is the same on all eight boots. Record both tables in the spec.
- [ ] AC10 — **Board, orchestrator: LEG-37.** Three boots per board with no stack or watchpoint report and no watchdog reset. The boot-stack margin from `free` is at least 844 B and no more than 64 B below main.

## Out of scope

- Lookup cost: `vfs_lfs.c`, the LittleFS geometry, `ls` (FLASH-LOOKUP-01).
- `third_party/littlefs`, bspgen-generated files, partition tables, the ABI.
- Writes a user asks for, `logd` caps, companion updates, the MTP index.
- SD card wear in general. `/sd/board.info` benefits only because it shares the code.

## Risks

- **Stale `heap:`.** It can be up to 4 KiB off. A board booted alternately with and without a card may rewrite each time if the difference exceeds that.
- **No guaranteed speed-up.** The read count stops changing but stays where the root log last stopped, anywhere in the 53 to 95 range. A freshly flashed image sits near 61. The real gain comes from FLASH-LOOKUP-01.
- **Boot stack.** The compare adds an open and reads on `main_task`, before the deepest point of the boot (AC7, AC10).
- **Fewer traces without a card.** The daemon's "connected" and "scan done" lines are no longer stored. `/tmp/state/wifi` still shows the state.
- **AC8 false alarm.** A PC opening an MTP session writes `/data`, so `userdata` is compared only on the M5Stack Core.

## Open questions

- Q1 — How should the per-boot `heap:` line be handled? (a) 4 KiB tolerance. (b) Ignore it when comparing, so it can be arbitrarily old. (c) Serve `/board.info` from the kernel as a generated file: always exact and never written, but it needs a new small backend and some RAM for open files, and `/sd/board.info` still needs the compare.
  Default: (a). It costs no RAM, uses one code path for both files, and keeps `min_heap` meaningful.
- Q2 — Without a card, should info lines be dropped or kept somewhere? (a) Dropped, as the launcher already does. (b) Sent to the kernel log ring, which would push out kernel lines in its 7680 B.
  Default: (a).
- Q3 — The MTP index is written to `/data` each time a PC opens a session. Leave it, or move it to RAM on boards with PSRAM?
  Default: leave it. It exists to save RAM and is not a boot write. A PSRAM variant would be its own spec.
- Q4 — Is FLASH-LOOKUP-01 written now or after this one lands?
  Default: write it now and build it after, so its timings start from a stable read count.

## Orchestrator ruling (2026-12-23)
- This cycle does Scope 1 and its docs only: AC1 to AC4, AC6 for the writable `open` in `vfs.c`, AC7 to AC10. Scope 2 and 3 (service logs) and AC5 move to LINUX-03, which rewrites those services. The owner's rule there is absolute: no log line is ever written to flash, warnings and errors included.
- AC8 (partitions byte-identical) is therefore run on boards that hold a card, or with the logging services stopped, and the record says which.
- Q1 (a), Q3 and Q4 as proposed. Lookup cost: FLASH-LOOKUP-01, later.
- Board runs are the orchestrator's.

## Board runs round 1 (orchestrator, 2026-12-23), tree e23993bc
| | M5Stack Core | CardPuter | T-Embed |
| --- | --- | --- | --- |
| smoke ×3, `flash-boot-01` | 8/8 each, 9/9 | 8/8 each, 9/9 | open |
| `ls /bin`, median per boot over 8 boots (host-side, ten per line) | 891-892 ms | 422-424 ms | open |
| boot-stack margin | 1372 B | 1096 B | open |
| AC8, whole flash before and after normal boots | **0 of 4087 blocks changed** (nvs, sysbin, userdata: 16740352 B) | not obtained | not to be tried |
- **Control on main 7cdc9082, same board, same procedure: 2 blocks changed, 0x190000 and 0x191000, the root directory pair of `sysbin`.** The comparison sees the rewrite, and this branch removes it.
- The M5 Core comparison spans the boot that leaves the loader plus three `reboot`s with 60 s of rest each. Its card state was not recorded.
- CardPuter: the read through the ROM loader stopped midway and left the chip in download mode until a power cycle. AC8 must not be run that way on a TinyUSB board without somebody at the bench. The M5 Core run, the same code path on all boards, stands for it unless the owner wants the two others done.
