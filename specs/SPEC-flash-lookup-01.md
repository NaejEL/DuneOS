# SPEC — FLASH-LOOKUP-01: finding a file in flash costs a fraction of the reads

Status: APPROVED (orchestrator 2026-12-23, defaults kept; Q4: see the note at the end)
Blocking questions: none
Files scope: project/legacy-audit.md, docs/dev/**, docs/user/**, tests/host/.gitignore, tests/host/fixtures/**, kernel/duneos_kernel/include/duneos/vfs_lfs.h, kernel/duneos_kernel/src/vfs/vfs_lfs.c, kernel/duneos_kernel/src/vfs/lfs_stat_attr.c, kernel/duneos_kernel/src/vfs/lfs_stat_attr.h, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, apps/system/bin/ls/ls.c, apps/system/bin/ls/ls_fmt.c, apps/system/bin/ls/ls_fmt.h, apps/system/bin/find/find.c, apps/system/bin/rm/rm.c, apps/system/bin/cp/cp.c, apps/system/shell_core/shell_cmds.c, apps/user/files/files.c, apps/user/infrared/infrared.c, tests/host/Makefile, tests/host/test_flash_lookup.c, tests/host/test_vfs_lfs.c, tests/host/test_ls_fmt.c, tests/board/flash-lookup-01.yaml, tools/dbt/tests/test_lfs_fixture.py, tools/dbt/tests/test_readdir_no_stat.py, .github/workflows/ci.yml, docs/adr/062-native-vfs.md, CHANGELOG.md, ROADMAP.md, project/roadmap/board-runs-pending.md, project/port-inventory.md, specs/SPEC-flash-lookup-01.md, .knowledge/files.jsonl, .knowledge/graph.json, .knowledge/index.sqlite, .knowledge/manifest.json, .knowledge/symbols.jsonl
Depends on: FLASH-BOOT-01 (constant read count, counting test), LINUX-02 (the rewritten `ls`)
Delivered when: the verifier approves, CI is green, and the orchestrator has run AC8 to AC10 on the M5Stack Core, the CardPuter and the T-Embed. This is the boot path (LEG-37): no merge before the board run.
Verified: factory-run-20261223-121217

## Context

Kernel lines are from factory/flash-boot-01, app lines from factory/linux-02.

**Bench today, one `ls /bin > /dev/null`:** CardPuter 422 ms, M5Stack Core 892 ms (0 % spread over 8 boots), T-Embed 223 to 365 ms.

**Where the reads go**
- `fs_stat` walks the path twice: `lfs_stat`, then `lfs_getattr` for the modification time (`vfs_lfs.c`, `fs_stat`).
- Each walk scans the directory logs in 128-byte reads (`vfs_lfs.h:26`), although the cache they land in is already 512 B (`vfs_lfs.h:28`).
- `ls` calls `stat` on every entry, whatever the flags (`ls.c:64`). `readdir` already gives the type (`vfs_lfs.c:511`, `vfs_fat.c:428`, `vfs_tmp.c:373`, `vfs_dev.c:322`, `vfs_attrfs.c:315`).

**Flash reads, shipped code on the real `sysbin.bin` images (host, 2026-12-23)**

| | Core (51 files): `ls`, `stat` each | `ls`, `d_type` | `stat /bin/ls.dap` | manifest scan | CardPuter (28 files): `ls`, `stat` each | `ls`, `d_type` | `stat` | scan |
|---|---|---|---|---|---|---|---|---|
| today | **3234** | 680 | 51 | 2571 | **2451** | 592 | 69 | 1836 |
| read size 512 | 1922 | 218 | 33 | 1530 | 1684 | 323 | 50 | 1259 |
| one walk | 2570 | 680 | 38 | 2571 | 1974 | 592 | 52 | 1836 |
| both | 1248 | **218** | **20** | **1530** | 1235 | **323** | **34** | **1259** |

With all three changes, plain `ls /bin` drops from 3234 to 218 reads on the Core and from 2451 to 323 on the CardPuter. The resident RAM cost is 0 B. Larger reads move more bytes in some cases: the Core scan goes from 580 KB to 783 KB.

**Who calls `stat` on every entry**

| Place | Needs | Action |
|---|---|---|
| `ls.c:64` | size and date for `-l`; mode for `-F` on a regular file (FAT reports every file executable, `vfs_fat_map.c`) | type only otherwise |
| `find.c:46`, `rm.c:37`, `cp.c:64` (through `:28`), `shell_cmds.c:866` (Tab completion), `files.c:110`, `infrared.c:759` (names that are not `.ir`) | the type | use `d_type` |
| `du.c:48`, `logd.c:104`, `drv_usb_mtp.c:80` | size, or size and date | none; they gain from the kernel changes |
| `loader.c:2146` (`s_scan_dirs`), launcher scan (`lc_session.c:44,67`) | open every app to read its manifest, no `stat` | none; they gain from the read size |

The loader scan is not part of a normal boot: it runs only when `/init.yaml` is missing (`duneos_boot.c:220-223`). A normal boot pays for the mount, one `stat` per embedded blob (`vfs.c:251`), the service loads and the launcher scan.

**What the read size changes**
- **On flash: nothing.** In `third_party/littlefs/lfs.c` (v2.11.3), `read_size` is used only to align and size reads (`:91-116`, `:838-839`) and in sanity checks (`:4236-4273`). It is not in the superblock.
- **Checked on the host:** 1500 random writes, appends, deletes and renames give byte-identical flash with 128 and 512. This holds on a fresh volume, on the Core's `sysbin.bin`, and when each kernel continues on the other's image.
- **Buffers and stack:** same 512 B caches and same code, so the `lfs_bd_crc` chain (LEG-37) does not change.
- **One test must change.** `test_kernel_geometry_reads_what_flashimg_writes` requires flashimg's 256 to be a multiple of the kernel's read size. That rule protects nothing on flash.

**Why the M5Stack Core is twice as slow**
- It does 1.3 times the reads, because it holds 51 files against 28. Each read also costs about 0.28 ms against 0.17 ms (upper bounds: the time to launch `ls` is included).
- Its flash runs in DIO at **40 MHz**; the S3 boards run DIO at 80 MHz. No board file sets this. bspgen writes only the flash size (`duneos-bspgen.py:2335-2340`), so ESP-IDF's ESP32 default applies. All these boards run the CPU at 160 MHz.
- The module supports more. The bootloader header in this unit's factory firmware backup says DIO, **80 MHz**, 16 MB.
- The gain would be limited. The 745 KB read by `ls` takes about 74 ms at 40 MHz, so 80 MHz saves at most about 37 of the 892 ms, plus an unmeasured gain on code fetched from flash. See Q1.

## Scope

1. **Listing.** The seven "use `d_type`" places in the table call `stat` only when the type is unknown (`DT_UNKNOWN`) or when the output needs more than the type. `ls -p` uses the type. Printed output does not change.
2. **One walk per `stat`.** `fs_stat` finds the entry once and reads its type, size and modification time from it. Results and error codes do not change. The submodule is not patched.
3. **Read size 512.** Program size, cache, lookahead, block size and block cycles stay as they are. flashimg.py does not change.
4. **Docs.** An ADR 062 addendum (read size is not an on-flash property, one walk per `stat`), the `vfs_lfs.h` header comment, the changelog, and a pending board-run row.

**Builder rules**
- Never run `git reset`, `git restore`, `git checkout -- <path>`, `git stash` or `git commit --amend`.
- Never create or remove a worktree or a clone.
- Never commit or restore `dependencies.lock`.
- Run every cycle with `--no-ship`.
- Commit before running tests that read the git index.
- `docs/` is product documentation: no ticket IDs, phases or board runs. ADRs may carry them.
- No builds under `/tmp`. No serial port.

## Acceptance criteria

- [ ] AC1 — `make -C tests/host test` runs `test_flash_lookup`: the shipped `vfs_lfs.c`, `third_party/littlefs` and the shipped `ls` decision, over a RAM flash that counts reads. The image is the one `test_flash_boot.c` builds: 27 files of 600 B in `/bin`, plus `/board.info`. The test prints and enforces these ceilings:

  | | Parent | Expected | Ceiling |
  |---|---|---|---|
  | worst `stat("/bin/<file>")` | 111 | 42 | **50** |
  | plain `ls /bin` | 3636 | 393 | **450** |
  | scan: for each file, open, read 52 B at 0 and 200 B at 400, close | 2664 | 1224 | **1400** |

- [ ] AC2 — The verifier shows the ceilings can fail. Each change is undone alone in a scratch copy: read size back to 128, two walks, `ls` calling `stat` every time. Each one turns at least one AC1 ceiling red.
- [ ] AC3 — `stat` returns the same type, size, date and error code as before for: a file, an empty file, a directory, `/`, a file with no date attribute (-1), a missing file, a missing parent, a file used as a directory, and `file/` with a trailing slash. Covered in `test_vfs_lfs`.
- [ ] AC4 — Both ways on flash, in host tests:
  - The two committed fixtures (`data_esp_littlefs.lfsimg`, `sysbin_flashimg.lfsimg`) mount unformatted and read back identically at 512.
  - The same fixed sequence of at least 1000 writes, appends, deletes and renames, with a fixed clock, gives byte-identical flash at 128 and 512.
  - An image continued by one read size mounts and reads back identically with the other.
  - `test_lfs_fixture.py` no longer compares read sizes. It still pins the block size and the program size.
- [ ] AC5 — `test_ls_fmt` covers when `ls` needs `stat`: never for no flag, `-a`, `-1` or `-p` with a known type; always for `-l`; for `-F` only on a regular file; always for an unknown type. `tools/dbt/tests/test_readdir_no_stat.py` fails if one of the other six places calls `stat` on an entry without first testing `d_type`. A fixture built in `tmp_path` proves it catches that.
- [ ] AC6 — Stack, from the disassembly of the CardPuter and Core kernels, before and after:
  - `fs_stat` stays at or below 304 B.
  - The frames between `fs_stat` and `lfs_dir_find` total at most 112 B (today `lfs_stat` 32 + `lfs_stat_` 80).
  - `lfs_dir_find` 96, `lfs_dir_fetchmatch` 144, `lfs_bd_crc` 80, `lfs_bd_read` 48 and `dev_read` 32 do not grow.
- [ ] AC7 — `python3 tools/dbt.py flash kernel --build-only` passes for the three boards with no new warning. `.data` + `.bss` grow by **0 B**, and the per-mount and per-open-file structures do not grow. `python3 tools/dbt.py buildall` and `python3 tools/dbt.py test` pass. `dbt system size` passes for `cardputer-release`, `m5stack-core-default` and `t-embed-default` with no budget change. `DUNEOS_ABI_VERSION` and the submodule commit are unchanged.
- [ ] AC8 — **Board, orchestrator: time.** On each of the three boards, on the parent and on this branch with the same profile, run `tests/board/flash-lookup-01.yaml`: `ls /bin > /dev/null` ten times, then `ls -l /bin > /dev/null` once. Also time three reboots from reset to shell prompt. The `ls /bin` median is **at most half** of the parent's on every board. The reboot-to-prompt median is no more than 5 % slower. Record both tables in the spec.
- [ ] AC9 — **Board, orchestrator: existing partitions.** On the M5Stack Core, write a file to `/data` with the parent kernel. Flash only the new kernel, read the file back, and write a second one. Flash only the parent kernel again and read both. No format message appears in `klog` at any point. The other two boards receive the new kernel without reflashing the system image and must boot normally.
- [ ] AC10 — **Board, orchestrator: LEG-37.** Three boots per board with no stack or watchpoint report and no watchdog reset. The boot-stack margin is at least 844 B and no more than 64 B below the parent (FLASH-BOOT-01 measured 1096 B on the CardPuter and 1372 B on the Core). No flash dump through the ROM loader on the CardPuter or the T-Embed.

## Out of scope

- `third_party/littlefs`, flashimg.py, bspgen and its generated files, partition tables, the ABI.
- Any flash mode or frequency change (Q1), and any larger cache (Q2).
- `fstat`, `unlink` and `rmdir`, which also do extra lookups, and the shell checking a command's path before the loader opens it.
- An index or a name cache: both cost resident RAM.
- FAT lookups, except that the seven places also stop calling `stat` on the SD card.

## Risks

- **Private LittleFS functions.** One walk needs functions that `lfs.c` keeps static, so a submodule update can break the build. It breaks loudly, and AC3 covers the results (Q3).
- **More bytes per read.** A scan moves about 35 % more bytes on the Core. On its slow flash that is about 20 ms more transfer, against about 1000 fewer reads. AC8 settles it.
- **A wrong type from `readdir`.** `rm -r` and `cp -r` now trust `d_type`. The console passthrough (`vfs_esp.c:137`) may report no type, hence the `stat` fallback.
- **Image size.** `cardputer-release` is close to its flash block limit, and seven apps change (AC7).
- **Boot stack.** `stat` runs on `main_task` during boot (`vfs.c:238,251`). AC6 and AC10 cover it.

## Open questions

- Q1 — Should the M5Stack Core's flash go from 40 to 80 MHz, still DIO? (a) Not here. (b) A separate bench trial with its own before/after timing. (c) In this spec. QIO is not proposed: nothing shows that this module's wiring supports it.
  Default: (a), then (b) once AC8 is recorded. RAM cost is 0 B and the factory firmware ran at 80 MHz on this unit. It is still a bench risk, because a bad setting stops the board from booting until it is reflashed over its USB serial port. It would also blur this spec's timings.
- Q2 — Should read size and cache go to 1 KiB? FLASH-BOOT-01's host figures give 29 reads per `stat` and 941 for an `ls` that still calls `stat`, against 45 and 1454 at 512 B. The price is about 1 KiB per mounted volume (two: `/` and `/data`) plus 512 B per open file.
  Default: no. RAM on the CardPuter comes first.
- Q3 — How should `stat` do a single walk? (a) A small kernel source file that includes the unmodified `lfs.c` and adds one function. (b) Open the file to get its attribute with it, which costs a temporary 512 B buffer and does not work on directories. (c) Keep two walks: `stat /bin/ls.dap` then stays at 33 reads instead of 20 on the Core.
  Default: (a). It costs 0 B of RAM and leaves the submodule untouched.
- Q4 — What does the cycle start from? FLASH-BOOT-01 and LINUX-02 are separate branches. A trial merge conflicts only in `.knowledge/symbols.jsonl` and `project/roadmap/board-runs-pending.md`.
  Default: start from main once both are merged. The parent in AC1 and AC8 is that commit.

## Orchestrator note (2026-12-23)
- Q4: main does not hold its two dependencies yet. This branch starts from e1c8afcf (factory/linux-03's base), which contains FLASH-BOOT-01 and LINUX-02 with the rest of the unmerged chain. "The parent" in AC1, AC6 and AC8 is that commit. LINUX-03 is being built on the same base: keep the diffs in shared files small.
- `ls`, `find`, `rm`, `cp` and the shell follow LINUX-01 and LINUX-02's conventions (stderr, exit status through `duneos_exit`).
- Q1 (b), 80 MHz on the M5Stack Core, is left for the owner.
- Never create or remove a worktree or a clone. Board runs are the orchestrator's; at the time of writing only the M5Stack Core can be flashed.

## Board runs round 1 (orchestrator, 2026-12-23), M5Stack Core, `m5stack-core-default`
| | Parent e1c8afcf | This branch 2b7d4584 |
| --- | --- | --- |
| `ls /bin > /dev/null`, median, host-side per command | 1092 ms | **290 ms** (a bin that does nothing: 85 ms) |
| `ls -l /bin > /dev/null` | 1201 ms | 951 ms |
| port opened to first answer, ×3 | 0.91 0.91 0.91 s | 0.91 0.93 0.94 s |
- AC8 is met on this board: a quarter of the parent's time, the ceiling is half. The last row is a proxy for the boot time; whether that open reset the board was not checked.
- AC9 is met: a `/data` file written by the parent is read by the new kernel, both files are read by the parent flashed back, no format line in `klog`.
- `flash-lookup-01` 13/13, `m5core-01` 21/21, smoke 8/8 ×3.
- Open: the CardPuter and the T-Embed.

## Board runs round 2 (orchestrator, 2026-12-23), CardPuter, `cardputer-default`
| | Parent e1c8afcf | This branch f226f9c9 |
| --- | --- | --- |
| `ls /bin > /dev/null`, median over three boots, host-side per command | 674 ms (spread 0 %) | **122 ms** (spread 0 %; a bin that does nothing: 47 ms) |
| `ls -l /bin > /dev/null` | 702 ms | 452 ms |
| Boot stack peak, of 5632 B | 4472 B | 4504 B (margin 1128 B) |
- AC8 is met on this board for the listing. The reboot-to-prompt time was not measured: opening the port does not reset a TinyUSB board.
- AC10 is met on this board: margin 1128 B, 32 B below the parent, no stack, watchpoint or watchdog line over the reboots.
- `flash-lookup-01` 13/13 twice, smoke 8/8 ×3, three reboots.
- Open: the T-Embed.

## Board runs round 3 (orchestrator, 2026-12-23), T-Embed, `t-embed-full` plus test bins, 2 MiB sysbin
| | Parent e1c8afcf | This branch |
| --- | --- | --- |
| `ls /bin > /dev/null`, median over three boots, host-side per command | 450 ms (spread 0 %) | **74 ms** (spread 1 %) |
| `ls -l /bin > /dev/null`, one session | 448 ms | 200 ms |
| Boot stack peak, two boots, of 5632 B | 4584, 4600 B | 4536, 4520 B (margin at least 1096 B) |
- The first session after the flash read 157 ms and 483 ms per `ls`; the three later boots give the figures above.
- AC8 (listing) and AC10 are met on this board. Smoke 8/8 ×3, access point up and down 17/17 twice, no alert in the klog.
- The reboot-to-prompt time was measured on no TinyUSB board. All three boards of AC8 have their listing figures.
