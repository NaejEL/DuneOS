# SPEC — SD-ESP32-01: writes to the SD card on the M5Stack Core are lost without an error

Status: DELIVERED
Blocking questions: none
Files scope: apps/system/shell_core/**, apps/system/bin/cp/**, apps/system/bin/touch/**, apps/system/bin/sd/**, kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/src/vfs/vfs_fat.c, kernel/duneos_kernel/src/vfs/vfs_fat_map.c, kernel/duneos_kernel/src/vfs/vfs_fat_map.h, kernel/duneos_kernel/src/drivers/storage/drv_sdctl.c, kernel/duneos_kernel/include/duneos/sd_ioctl.h, tests/host/**, tests/board/sd-write-01.yaml, profiles/m5stack-core-default/profile.yaml, specs/SPEC-sd-esp32-01.md, specs/sd-esp32-01-*, specs/sd-write-01-*, project/legacy-audit.md, profiles/m5stack-core-led/profile.yaml, docs/dev/sd-card-admin.md, docs/user/sd-card.md, ROADMAP.md
Delivered when: the verifier approves, and `tests/board/sd-write-01.yaml` has passed on the M5Stack Core (`--port /dev/ttyUSB0`), on the T-Embed (usb 3-4) and on the Guition JC4880P443C, with the three logs kept under `specs/` (or another tracked path the spec's Findings section names), and the Findings section names the root cause class (AC1). The owner forbids merging untested work into `main`, so the board runs are required before merge. No waiver.
Verified: factory-run-20261222-174352

## Context

Analysis done read-only on `/home/naej/repos/DuneOS.harness-wt/bala-03` (branch `factory/bala-03`, HEAD `2ebb5977`). The rgkb index is **stale**: 4 files added and 1 modified since the last indexing, none of them on the SD path. It was not reindexed. No rgkb note covers the SD path.

**Board.** `boards/m5stack-core/board.yaml` has `cpu: esp32`, no PSRAM, `console: uart` (UART0 through the CP2104, which is also the shell). It has one SPI bus, `id: 3` (MOSI 23, MISO 19, SCK 18), shared by the ILI9342C (CS 14) and the SD slot (`sd_card: interface: spi, spi_id: 3`, CS 4, `cd_pin: -1`). The locally generated `board_config.h` is gitignored and may be stale. It has `DUNEOS_SD_SPI_HOST 2` (SPI3), `DUNEOS_SD_FREQ_KHZ 20000`, `DUNEOS_SD_BUS_SHARED 1`, sibling CS `{ 14 }`, and the only spidev node is on CS 14, so bspgen does not hand CS 4 to `/dev/spidev`. The plain ESP32 has no `arch/xtensa_esp32/hal/hal_spi.c`, so it builds the S3 HAL (`arch/xtensa_esp32s3/hal/hal_spi.c:22-27`: a tenant of a bus shared with the SD polls).

**SD bring-up and transactions** (`kernel/duneos_kernel/src/vfs.c`):
- `:492-512`: the sdspi host is built from `SDSPI_HOST_DEFAULT()` with `do_transaction = sd_transaction_guarded` and `command_timeout_ms = DUNEOS_SD_CMD_TIMEOUT_MS`.
- `:333-371` `sd_transaction_guarded`: every SD command goes through the bus lock and a liveness section. It also answers the `MMC_SEND_STATUS` that follows a successful read itself (`:335-339`, `s_after_read_ok`). Read carefully, this shortcut does not touch the write path: the write command clears `s_after_read_ok` (`:365-367`), so ESP-IDF's post-write CMD13 reaches the card. The verification is still owed (AC6).
- `:743-761`: `spi_bus_initialize(..., SDSPI_DEFAULT_DMA)`, `max_transfer_sz 4096`.

**ESP-IDF write path** (v6.0.1, `components/sdmmc/sdmmc_cmd.c:551-636`): `sdmmc_write_sectors_dma` checks the data-response token (sdspi). In SPI mode it then sends CMD13 and fails the write on any non-zero R2 (`:621-634`), which includes `SD_SPI_R2_WP_VIOLATION`. Every failure here is reported with `ESP_LOGE`. On a `console: uart` board, `ESP_LOG` goes to UART0, not to klog: the only `esp_log_set_vprintf` redirect is `kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc.c:210`, and `klog_capture_rom_output()` (`kernel/duneos_boot/duneos_boot.c:166`) captures `esp_rom_printf` only. So "no klog line" in the evidence does not prove that no driver error was printed. It may have gone to the serial console unseen.

**FAT backend** (`kernel/duneos_kernel/src/vfs/vfs_fat.c`):
- `CONFIG_FATFS_PER_FILE_CACHE=y` (`build-m5stack-core/sdkconfig:1911`) means `FF_FS_TINY=0` (`fatfs/src/ffconf.h:275`). Each open file has its own sector buffer, so a small write such as `echo zz` only fills the `FIL` buffer. The first disk write of that file, and of its new directory entry, happens in `f_close`.
- `fat_write` (`:276-292`), `fat_close` (`:250-263`), `fat_fsync` (`:334-339`) and `fat_mkdir` (`:382-390`) all return the mapped `FRESULT` (`vfs_fat_map.c` `duneos_fat_errno`, `FR_DISK_ERR → -EIO`).
- `close()` returns the backend's code: `vfs/vfs_fdtable.c:41-45` `close_target`, `vfs/vfs_posix.c:147-150` `__wrap__close_r`, and `api.c:144-155` `api_close`, which keeps `errno`.

**Swallowed error, found in portable code** (`apps/system/shell_core/`):
- `shell_cmds.c:213-227` `cmd_echo` always returns 0.
- `shell_cmds.c:182-191` `sh_emitln` records a failed `write()` in `s_sink_failed`.
- After the stage, a redirect whose writes succeeded is closed with an **unchecked** `close(out_fd)` (`shell_cmds.c:2044-2046` and `:2186-2188`).
- The failure path's `redir_ops_t.close_fd` returns `void` (`shell_redir_policy.h:46-52`, `shell_cmds.c:1773` `redir_close_fd`).

Combined with the FAT buffering above, an `echo zz > /sd/x` whose only disk write fails at `f_close` exits 0, and the file never exists. That is the observed symptom. Other in-tree writers also drop `close()` errors: `apps/system/bin/cp/cp.c:40` `close(in); close(out);` and `apps/system/bin/touch/touch.c:31`.

**Permission layer excluded.** A refused open prints `shell: cannot open redirection target` and sets status 1 (`shell_cmds.c:2028`, `:2168`), and a refusal logs one `klog_w` (ADR 046/047). The evidence shows neither, so the open succeeded.

**What the shell defect does not explain.** The bala recorder (`apps/user/bala/bala_rec.c:146-150`) does `mkdir("/sd/bala")`, then checks `is_dir`, and only fails on the later `open` with `ENOENT`. `f_mkdir` writes the new directory cluster and syncs the volume before it returns `FR_OK`. If `mkdir` truly returned 0, then at least one write was acknowledged by the driver and still did not persist on the card. Explanations consistent with the code:
- (a) a card that acknowledges writes without programming them (an old or worn SDSC card; SU02G is a 2 GB SDSC, byte-addressed, while the S3 boards' cards are probably SDHC);
- (b) a fault specific to the plain-ESP32 SPI/DMA path on the shared bus;
- (c) a `mkdir` that actually failed with an error the evidence did not show.

The code alone cannot decide between these three. The board steps of AC6 to AC8 decide.

**No app sync primitive.** `fsync` is not in the export table or the API table (`symbols.c`, `api.c`, libdune: no match). For an app, "sync" today means `close()`. Unmounting (`sd eject`, `drv_sdctl.c`) flushes the volume and drops FatFS's cached sectors, so a read after `sd remount` comes from the card.

**S3 boards write to SD through the same shell path.** `tests/board/app-data-01.yaml:45-57` does `mkdir`, `echo override > /sd/share/test_share/greeting.txt` and `rm`.

**Bench port mismatch.** The task says "the Guition (3-2)". The bench reference in memory has the CardPuter at 3-2 and the Guition at 3-1 (native USB-JTAG). See Q1.

## Scope

1. Establish the root cause with evidence and record it in a Findings section of this spec. Classify it as one of:
   - **A**: the write never reaches the card (driver or bus error);
   - **B**: it reaches the card but the directory entry or FAT is not synced;
   - **C**: the error is raised but swallowed;
   - **D**: the card acknowledges writes and does not keep them.
   More than one class may hold; C is already established in the shell for close errors.
2. Make every error on the write path reach the caller: shell redirection (`>` and `>>`, both run paths), `cp`, `touch`. A failed `close()` makes the command exit non-zero with a diagnostic.
3. Fix whatever the diagnosis puts below the shell, in the kernel's SD/FAT path. This is in scope only if the cause is in DuneOS code.
4. A non-destructive way to name a bad card: report the card's write-protect state (CSD `TMP_WRITE_PROTECT` / `PERM_WRITE_PROTECT`) and the R2 card status after the last write error through `sd info`, plus the remount read-back of AC6.
5. A headless board script, `tests/board/sd-write-01.yaml`, run on three boards.
6. Doc updates: `docs/dev/sd-card-admin.md` and `docs/user/sd-card.md` for any new `sd info` output and the write-error behaviour; `ROADMAP.md`.

## Acceptance criteria

- [ ] AC1 — `specs/SPEC-sd-esp32-01.md` has a `## Findings` section. It names the class or classes (A/B/C/D), quotes the serial and klog lines that support the conclusion (from the AC6 logs, including raw UART0 output on the M5), and cites the file:line of each defect fixed. If the conclusion is "D, bad card", it names the evidence that rules out A and B. Verified by reading the section against the kept logs.
- [ ] AC2 — Host test: in `tests/host/test_shell_redir_policy.c` (or a new `tests/host/test_shell_redir_close.c` added to the `tests/host/Makefile` test list), a stage whose writes all succeed and whose `close` fails with `EIO` ends with status ≠ 0 and emits a diagnostic naming the target path. A stage whose `close` succeeds keeps status 0. `make -C tests/host test` passes. The test fails on the current `main` code path, or a mutation note in the PR shows it would.
- [ ] AC3 — Host test: `tests/host/test_vfs_dispatch.c` (or `test_vfs_fdtable.c`) has a case where a backend's `close` returns `-EIO`. `duneos_vfs_close` returns `-EIO`, and the fd is freed (a second close returns `-EBADF`). `make -C tests/host test` passes.
- [ ] AC4 — `cp` and `touch` exit non-zero and print one `duneos_bin_err` line when `close()` on the written file fails. Each is verified by a host test under `tests/host/` that runs the bin's write/close sequence against a stub `close` returning `-1`/`EIO` (pattern of `tests/host/shell_stubs.c`).
- [ ] AC5 — If the root cause is in portable kernel code (FAT backend, `vfs_fat_map.c`, the transaction guard's logic), a host test under `tests/host/` reproduces it: for example, a fake disk whose write returns an error, or a write acknowledged but not stored, must surface as `-EIO` from the affected call. The test fails before the fix and passes after. If the Findings conclude the cause is not in portable kernel code, the Findings say so, and this criterion is satisfied by that statement.
- [ ] AC6 — `tests/board/sd-write-01.yaml` exists and only uses the step kinds `tools/dbt/shell.py:429-436` accepts (`wait_prompt`, `run`, `reboot`, `klog`, `sleep`, `repeat`). In order, it:
  1. runs `sd info` (expects `mounted`);
  2. `mkdir /sd/duneos-test` (status 0, or the directory already exists);
  3. writes a file with known content, e.g. `echo sdw01-<marker> > /sd/duneos-test/w.txt`, status 0;
  4. `cat`s it back (expects the content);
  5. `sd eject` then `sd remount` (both status 0);
  6. `cat`s it again (expects the content; this proves the data is on the card, not in FatFS's cache);
  7. `reboot`, then `wait_prompt`;
  8. `cat`s it a third time (expects the content);
  9. `rm /sd/duneos-test/w.txt` and `rm -r /sd/duneos-test` (status 0);
  10. checks `test -e /sd/duneos-test` fails;
  11. runs a `klog this_boot: true` step with `alerts: none`.

  It never runs `ls` or any listing of `/sd` or of any directory other than `/sd/duneos-test`. It never runs `gpio`, never opens `/dev/dsp`, and never starts `bala`. `python3 -m pytest tools/dbt/tests` still passes (script schema checks, if any).
- [ ] AC7 — On the M5Stack Core: `python3 tools/dbt.py shell script tests/board/sd-write-01.yaml --port /dev/ttyUSB0 --log <path>` exits 0, with the image built from the delivery branch. The raw UART0 output from reset to the end is kept, because `ESP_LOG` does not reach klog on this board. If the card turns out to be bad (class D), AC7 is instead satisfied by:
  1. the same script failing at a named step on the original card, with a diagnostic and a non-zero status (never exit 0 with a lost write);
  2. `sd info` naming the card as the cause (AC8);
  3. the same script passing on the M5 with a second card supplied by the owner.
- [ ] AC8 — `sd info` prints the card's write-protect state from the CSD (temporary and permanent bits). After an SD write error since mount, it also prints the last R2 card status, decoded, or "none". `tests/host/test_sd_cli.c` (or the `sd` bin's host test) covers the new output lines. `sdctl_info_t` keeps its size, and the new fields fit `reserved0` or a layout the Findings justify (see Q3). If the layout changes, `DUNEOS_ABI_VERSION` is bumped in `abi.h`.
- [ ] AC9 — Non-regression: the same script, unchanged, exits 0 on the T-Embed (`--usb 3-4`) and on the Guition JC4880P443C (port per Q1). Both logs are kept.
- [ ] AC10 — On each of the three boards, the AC6 log shows `sd info` after the run with `open 0` (no leaked handle).
- [ ] AC11 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `m5stack-core`, `lilygo-t-embed-cc1101`, `m5stack-cardputer` and `guition-jc4880p443c`. `python3 tools/dbt.py buildall` passes. `python3 tools/dbt.py test` passes.
- [ ] AC12 — `docs/user/sd-card.md` states that a command whose write to the SD fails exits non-zero, and describes the new `sd info` lines. `docs/dev/sd-card-admin.md` describes the new info fields. `tools/dbt/tests/test_wiki_is_product_docs.py` passes (no ticket IDs in the wiki).

## Out of scope

- bspgen-generated files (`boards/*/board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`). Never hand-edited. A board-level fix goes through `board.yaml` and `tools/duneos-bspgen.py`, and only after Q2 is answered.
- New dbt commands, and new step kinds in `tools/dbt/shell.py`.
- Exporting `fsync` or `sync` to apps, a raw-sector ioctl on `/dev/sdctl`, or a new `sync` bin, unless the owner picks that option (Q4, Q5).
- Replacing sdspi with SDMMC on the M5, changing SPI host, frequency or bus sharing, unless the owner chooses it (Q2).
- `dependencies.lock` (do not touch). The bala app, its motors, and anything on GPIO 25 or `/dev/dsp`.
- Other writers beyond the shell, `cp` and `touch` (`edit`, `logd`, `bala_rec`, `libdune_prefs`), unless the diagnosis shows they are on the failing path (Q6).
- Git operations forbidden to builders: `git reset`, `git restore`, `git checkout -- <path>`, `git stash`, `git worktree remove`.

## Risks

- **Personal data on the card.** The owner's SD holds personal files. A script or diagnostic that lists, formats or raw-writes the card can destroy or expose them. Only `/sd/duneos-test` is touched; no `sd format`, no `ls /sd`.
- **Wrong conclusion from a silent card.** If the card acknowledges writes and drops them (class D), every DuneOS gate stays green, and the M5 path cannot be cleared without a second card. AC7's alternative path requires one.
- **Invisible driver errors on `console: uart` boards.** ESP-IDF's `ESP_LOGE` goes to UART0 only. The board run must capture raw serial, or a real driver error will be misread as silence. Routing `ESP_LOG` into klog on UART boards would be a structural change (Q7).
- **Shell behaviour change.** A `>` that used to exit 0 on a failed close now exits 1. Scripts and init chains that relied on it may stop early. This is wanted, but it can surface latent close errors on `/tmp`, where `tmpfs` close is expected to be 0.
- **ABI.** `sdctl_info_t` is shared with apps through `ioctl`. Reusing `reserved0` keeps the layout. Anything larger is an ABI change and needs a `DUNEOS_ABI_VERSION` bump plus the doc sync rule.
- **`sd eject` refuses while a file is open** (`EBUSY`). On the T-Embed or Guition, a daemon holding an `/sd` file (e.g. `logd`) would fail step 5 for a reason unrelated to this bug. The script must say so in its failure, and the profile used must be noted in the log.
- **RAM.** The M5 has no PSRAM. Any added buffer in the FAT/SD path counts against the boot set (`dbt system size`, `boards/m5stack-core/ram_budget.yaml`).
- **LEG-37.** A change that alters what a board links or how deep it recurses must run on that board before `main`, and the M5 `main_task_stack` is 5120 B. The Delivered-when line already requires the three board runs.
- **A guard compiled out.** If a check lands behind a `#if CONFIG_*` (CLAUDE.md lesson on `CAPTURED_MIN_STACK`), `objdump` the M5 build to confirm it is present.
- **CP2104 auto-reset.** Each open of the M5's port resets the board (`tests/board/m5core-01.yaml:3-4`), so the script's `wait_prompt` must come first.

## Open questions

- Q1 — The task places the Guition at usb `3-2`. The bench reference has the CardPuter at 3-2 and the Guition at 3-1 (native USB-JTAG). Which board and port is the third run? Options: (a) the Guition, at whatever port it enumerates (3-1 by the reference); (b) the CardPuter at 3-2; (c) both.
  Default: (a), the Guition by board identity (the task names "the Guition SD"). The port is read from the board at run time and recorded in the log. The CardPuter is not required.
- Q2 — If the diagnosis puts the cause in the plain-ESP32 shared-bus SPI path (class A or B, card cleared), the fix may need a structural change: a dedicated SD bus, another SPI host, a lower SD clock in `board.yaml`, or SDMMC on another slot. Options: (a) a board-level parameter change through `board.yaml` and bspgen only; (b) a change to the shared-bus model in `vfs.c` / `hal_spi.c`; (c) stop and ask.
  Default: (a) if a board parameter fixes it with the AC7 run as proof. Otherwise (c): the Builder records the findings and stops without changing the bus architecture.
- Q3 — How does `sd info` carry the write-protect bits and the last R2 status? Options: (a) bits in `sdctl_info_t.reserved0` and nothing else (no ABI bump); (b) a new `SDCTL_GET_CARD_STATUS` ioctl with its own struct; (c) grow `sdctl_info_t` (ABI bump).
  Default: (a). The write-protect bits and a "last write error" flag fit one byte, and the decoded R2 value goes to klog at the moment of the error rather than into the struct.
- Q4 — The task says the script "syncs". No `fsync` reaches apps, and there is no `sync` bin. Options: (a) sync = the shell's `close()` plus `sd eject` / `sd remount`, which flushes the volume and drops the cache; (b) export `fsync` (ABI addition) and add a `sync` bin.
  Default: (a). It proves the data is on the card without any ABI or structural change.
- Q5 — "Read-back of raw sectors the test wrote" needs raw sector access, which DuneOS does not expose. Options: (a) the file-level read-back after remount and reboot (AC6) plus the CSD and R2 report (AC8); (b) a raw-sector read ioctl on `/dev/sdctl` limited to the clusters of `/sd/duneos-test/w.txt`.
  Default: (a). (b) is a new kernel interface and needs the owner's approval. SD cards have no standard error counters; CMD13's R2 bits and the CSD write-protect bits are the closest the card offers.
- Q6 — Should writers other than the shell, `cp` and `touch` (`edit`, `logd`, `sdk/log/dlog.c`, `libdune_prefs.c`, `bala_rec`) also be audited for dropped `close()` errors in this delivery?
  Default: no. They are listed in the Findings as follow-ups, unless the diagnosis shows one of them is on the failing path.
- Q7 — Should a failing SD transaction leave a klog line on every board, given that `ESP_LOG` does not reach klog on `console: uart` boards? Options: (a) one `klog_w` in the FAT backend or the transaction guard per failing disk operation (rate-limited to the first per mount); (b) route `ESP_LOG` into klog on UART boards (structural); (c) nothing.
  Default: (a). It is cheap, local to the SD path, and fixes the "no klog line" blind spot that slowed this diagnosis.
- Q8 — If the card is bad (class D), who supplies the second card for AC7, and may it be empty?
  Default: the owner supplies a FAT32 card holding no personal files. The script stays limited to `/sd/duneos-test` anyway.
## Decisions (orchestrator, 2026-12-22)

- Q1: (a) the Guition, which is now at USB 3-2 (it took the CardPuter's place); the port is read at run time and logged.
- Q2: (a) a board-level parameter through `board.yaml`/bspgen only; anything touching the shared-bus model stops and asks the owner.
- Q3 (a), Q4 (a), Q5 (a), Q6 (no), Q7 (a), Q8 (owner supplies a blank FAT32 card if class D).
- Board runs: the Builder runs `sd-write-01.yaml` on the M5 only (`--port /dev/ttyUSB0`; flash with `python3 tools/dbt.py flash kernel --port /dev/ttyUSB0` and the `m5stack-core-default` sysbin). The raw UART0 capture is kept. The T-Embed and Guition runs (AC9) are the orchestrator's, after the other cycle using them is done; the Builder never opens /dev/ttyACM*.
- Round 2 (orchestrator): `profiles/m5stack-core-default/profile.yaml` joins the scope so `mkdir` and `rm` ship on the M5 (the script needs them; the T-Embed and Guition profiles already carry both), checked by `dbt system size`/`check`. AC11's other boards are built by switching with `python3 tools/dbt.py system use <profile>` and switching back to `m5stack-core-default` at the end.
- Builders never run `git reset`/`restore`/`checkout -- <path>`/`stash`/`worktree remove`; `dependencies.lock` changes during builds: leave it, never commit or restore it.

## Findings

Run on the M5Stack Core (`/dev/ttyUSB0`, card `SU02G`, 1.8 GiB SDSC, FAT32, 4096 B clusters), image built from this branch (`m5stack-core-default` sysbin, kernel from this tree). Logs, all tracked:

- `specs/sd-esp32-01-m5core.log`: transcript of `tests/board/sd-write-01.yaml` from the delivered code (7 passed, 9 failed, see "Script status" below); `specs/sd-write-01-klog.txt` is the klog it saved.
- `specs/sd-esp32-01-m5core-uart0.log`: raw UART0 capture from reset, then `sd info` and `klog` (taken with a throwaway pyserial reader, `ESP_LOG` goes to UART0 on this board).

### Class

**C and D**, A and B ruled out on this card by the evidence below. Class C is a code defect in DuneOS, fixed here; class D is a property of the owner's card.

- **C (error swallowed), fixed.** `echo x > /sd/...` closed its target with an unchecked `close()` (`apps/system/shell_core/shell_cmds.c`, both run paths, formerly lines 2044-2046 and 2186-2188), `redir_ops_t.close_fd` returned `void` (`shell_redir_policy.h:46-52`), and `cp` (`apps/system/bin/cp/cp.c:40`), `touch` (`apps/system/bin/touch/touch.c:31`) dropped `close()` too. FAT keeps one sector buffer per open file (`CONFIG_FATFS_PER_FILE_CACHE`), so a small write reaches the disk only inside `f_close`, whose `FR_DISK_ERR` is mapped to `-EIO` and handed back by `fat_close`, `close_target` (`vfs_fdtable.c:41-45`) and `api_close`, then thrown away by the three writers. Now: `redir_close_checked()` (`shell_redir_policy.h`) makes the stage fail with status 1 and `shell: <path>: write failed on close (error N)`, the pipeline stops, and `cp`/`touch` print one `duneos_bin_err` line and `duneos_exit(1)`. `duneos_vfs_close` already returned the backend's error and freed the fd (AC3 pins it).
- **D (card), observed.** On every mount the first write the kernel issues (CMD24 at block address `0x3ea200`, inside the FAT area) is followed by a CMD13 whose R2 status is `0x2000` = `SD_SPI_R2_WP_VIOLATION` ("tried to write a write-protected block"). `sd info` reports `protect: none set (write protect groups are enabled)`: the CSD has `PERM_WRITE_PROTECT` and `TMP_WRITE_PROTECT` clear and `WP_GRP_ENABLE` set. `WP_GRP_ENABLE` is normal on SDSC cards and is not evidence of a protected group; the evidence is the R2 status. The card is the cause of the refused write; DuneOS before this change hid it.
- **C, below the shell (vfs.c), fixed in round 2.** ESP-IDF's `sdmmc_write_sectors_dma` (`sdmmc_cmd.c:579`) sends a first CMD13 after the write and keeps its status only to log a failed write, then sends a second one (`:622`) and fails the write only on that second status (`:632-636`). On this card the refusal (`0x2000`) is on the first status and the second is clean, so FatFS got `ESP_OK` for a lost write and a small `echo x > /sd/...` exited 0 with its data lost (the M5 UART0 capture of round 1 shows no `card status indicates an error` line, which is how this was found: the first status was bad and the second clean). `sd_note_transaction` (`vfs.c`, with `sdctl_wstat_*` in `sd_ioctl.h`) now ORs the first status into the second CMD13's response in SPI mode, so ESP-IDF returns `ESP_ERR_INVALID_RESPONSE`, FatFS `FR_DISK_ERR`, and the caller `-EIO` (the SDMMC branch is not judged this way: its CMD13 answer is the native R1 status). The pairing logic is host-tested (`test_csd_and_status_decoding` in `tests/host/test_sd_cli.c`).
- **A ruled out on the data path**: the command transactions succeed (`err 0x0`), the card itself names the refusal in its R2 status; no timeout, CRC or bus error appears in klog or UART0. **B ruled out**: the write is refused, there is no accepted-but-unsynced state to flush.

Quoted evidence (`specs/sd-esp32-01-m5core-uart0.log`, line 129, after `klog`):

```
[W][duneos/vfs] SD write failed: cmd 13 err 0x0, card status 0x2000 (write-protect-violation), write arg 0x3ea200
```

and `sd info` right after boot, before any command of the script ran:

```
protect:  none set (write protect groups are enabled)
writes:   failed since mount (card status in klog)
open:     0
```

With the round-2 fix the same UART0 capture now also holds ESP-IDF's own line, once per refused write (`E (813) sdmmc_cmd: sdmmc_write_sectors_dma: card status indicates an error after write operation: r2=0x2000`, then `diskio_sdmmc: sdmmc_write_blocks failed (0x108)`); in round 1 it was absent because the second status was clean. The kernel's klog line is kept (Q7(a)): on a `console: uart` board a failing SD write left no klog line before.

### Script status

Round 2 run, `m5stack-core-default` image (now carrying `mkdir` and `rm`), original card (class D), kernel and sysbin rebuilt and reflashed from this tree: `python3 tools/dbt.py shell script tests/board/sd-write-01.yaml --port /dev/ttyUSB0 --log specs/sd-esp32-01-m5core.log` ends `7 passed, 9 failed`. It fails at named steps and never exits 0 with a lost write: step 3 (`mkdir: /sd/duneos-test: I/O error`), step 4 (`echo ... > /sd/duneos-test/w.txt`, `expected status 0, got 1`, `shell: cannot open redirection target`), steps 5, 8, 11 (no content), steps 12-13, step 15 (`writes: failed since mount`) and step 16 (klog alert `SD write failed ... write-protect-violation`). `sd info` names the card (`SU02G`) and says `writes: failed since mount`. This is the AC7 alternative path, parts 1 and 2; part 3 (a second blank card) is the owner's.

Notes: `mkdir` and `rm` exit 0 after printing an error (`apps/system/bin/mkdir/mkdir.c`, `rm`: outside this spec's scope), so the script also forbids their `mkdir:` / `rm:` error prefix with `expect_not`. `rm` after a failed write prints `I/O error` too.

### Not done / follow-ups

- Pre-existing flake, outside scope: `test_imu_capability.py` races on a minute stamp.
- Pre-existing flake, outside scope: `test_bala_run.c:189` timing.
- AC7 part 3, AC9, AC10 on the other boards: the T-Embed and Guition runs belong to the orchestrator. AC11 round 2: the kernel builds for `m5stack-core`, `lilygo-t-embed-cc1101`, `m5stack-cardputer` and `guition-jc4880p443c` pass with no compiler warning (the only message is a pre-existing CMake author warning).
- Other writers that drop `close()` (Q6, not audited): `edit`, `logd`, `sdk/log/dlog.c`, `libdune_prefs.c`, `bala_rec`. Also the shell's background-job redirect (`job_fd`, `shell_cmds.c` `close(job_fd)` near `job_register`) still closes unchecked: a job has no status to carry the error to, so it is out of scope here and a follow-up. `mkdir` and `rm` do not set a non-zero exit status on error.
- The SDMMC (Guition) branch reads the CSD write-protect bits from ESP-IDF's raw R2 words with the masks `0x2000`, `0x1000`, `0x80000000` (`SD_CSD_PERM_WRITE_PROTECT`, `SD_CSD_TMP_WRITE_PROTECT`, `SD_CSD_WP_GRP_ENABLE`, `sd_protocol_defs.h:343,351-352`); it is untested on a board. No CMD13 judgement is applied on SDMMC (only a failing write command sets the flag), so a write acknowledged by the Guition's card with a bad status is not caught by this change.
- Q3 deviation: `sdctl_info_t.reserved0` became `health` (same offset, same 56 bytes, no `DUNEOS_ABI_VERSION` bump). The decoded R2 stays out of the struct (Q3 default): `sd info` says whether a write failed since mount and the decoded status is in klog.
- Stack (LEG-37): `sd_note_transaction`, `sd_log_write_failure` and `redir_close_checked` are `noinline` so their 96 B and 256 B buffers stay out of the frames of every SD command and of the recursive `run_pipeline`. The M5 booted, ran the script and rebooted on the new image.

## Board runs 2026-12-22 (orchestrator, 6fa07e04)

- Guition JC4880P443C (3-2), kernel + `guition-jc4880p443c-default` sysbin from this branch: `sd-write-01.yaml` 16/16, final `sd info` `protect: none`, `writes: no error since mount`, `open: 0`; no `SD write failed` in klog. Note: `sd remount` printed `E SD_HOST: sd_host_del_sdmmc_controller(353): host controller with slot registered` before `SD card mounted` (exit 0) — follow-up, not a failure.
- T-Embed (3-4), kernel only from this branch (sysbin from main, older): write, read-back after reboot and cleanup pass, no `SD write failed` in klog on a healthy card through the SPI path (the new post-write status check does not trip). BLOCKED for AC9/AC10: `sd eject` refused (`open: 1` before the test, held by logd from the installed profile), and the old `sd` bin has no `protect:`/`writes:` lines. Needs this branch's sysbin, flashed only after MAIN-FIX-01's CardPuter flash runs pass, and a script or profile answer for the open handle (stop logd around eject, or skip eject/remount with a stated reason when `open` > 0 before the test).
- M5 Core: class D card; waits for a blank FAT32 card from the owner.

## Next round (orchestrator, 2026-12-22)

- Merge origin/main into this branch first (MAIN-FIX-01 and RAM-04 landed there); resolve conflicts, keep both sides.
- `tests/board/sd-write-01.yaml` must pass on a board whose profile keeps a file open on /sd (logd on the T-Embed: `open: 1` before the test, so `sd eject` is refused with `busy`). Stop the holder around the eject/remount steps (for example `kill logd` before and `run -b logd` after, if that is how the profile starts it), or skip eject/remount with a stated reason when `open` > 0 before the test — pick the one that still proves the data is on the card; say which in the script header.
- The owner supplied a second card for the M5 (59.6 GiB, now FAT32 `DUNEOS`, a write survives eject/remount on main's kernel). AC7's alternative path applies: the board runs are the orchestrator's (M5 `/dev/ttyUSB0`, T-Embed 3-4 with this branch's sysbin, Guition 3-2), after the cycle.

### Script status (2026-12-22 round)

`tests/board/sd-write-01.yaml` now runs `stop logd` before `sd eject` (status 0, `failed` refused; "not found" passes where logd does not run). logd is not restarted by the script: the reboot step that follows brings it back the way the profile starts it (`restart: always`), and the eject/remount proof stays on every board. The earlier `open: 1` BLOCKED finding on the T-Embed is answered by this; the board run is the orchestrator's.

## Board runs (orchestrator, 2026-12-22, on c5b8231c)

Each board flashed from the branch (kernel + default profile sysbin), then `tests/board/sd-write-01.yaml` and `tests/board/smoke.yaml`:
- M5Stack Core (CP2104, new 59.6 GiB card): sd-write-01 21/21, smoke 8/8.
- T-Embed (usb 3-4): sd-write-01 21/21 (logd released within the 2 s wait), smoke 8/8.
- Guition: sd-write-01 21/21, smoke 8/8.
Logs: `_tmp/br/sd01-*.log` on the bench machine.
