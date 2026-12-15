# SPEC — MTP-02: stable MTP object handles, faster SendObject, MTP device identity

Status: APPROVED
Blocking questions: none
Files scope: kernel/duneos_kernel/include/duneos/mtp.h, kernel/duneos_kernel/include/duneos/mtp_*.h, kernel/duneos_kernel/src/drivers/usb/mtp.c, kernel/duneos_kernel/src/drivers/usb/mtp_*.c, kernel/duneos_kernel/src/drivers/usb/drv_usb_mtp.c, kernel/duneos_kernel/src/drivers/usb/drv_usb_mtp_priv.h, kernel/duneos_kernel/src/drivers/usb/drv_usb.c, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/Kconfig, tests/host/test_mtp.c, tests/host/Makefile, docs/dev/usb-mtp.md, docs/user/usb-file-transfer.md, docs/adr/052-usb-file-transfer-is-mtp-not-msc.md, ROADMAP.md, CHANGELOG.md, specs/SPEC-mtp-02-stable-handles.md, .knowledge/files.jsonl, .knowledge/index.sqlite
Depends on: SD-BUSY-01 (the MTP responder and transport on `main` c7a27f7; its board run is still open)
Priority: 1
Delivered when: the orchestrator runs every check below on **both** the CardPuter (`m5stack-cardputer`, no PSRAM) and the T-Embed (`lilygo-t-embed-cc1101`), PC on USB, headless, card holding about 755 files or more (ICONS-02 icon cache, 11 themes), and writes each result into `docs/dev/usb-mtp.md` "Board run": (1) the CardPuter kernel builds (`echo m5stack-cardputer > .duneos_board`, bspgen, full clean, `python3 tools/dbt.py flash kernel --build-only`) with no new warning in the MTP files; (2) enumeration is still CDC + MTP, and `mtp-detect` prints no "no MTP vendor extension … PTP" warning and shows VendorExtensionID 6 and model "DuneOS Storage"; (3) `mtp-files` (full enumeration) then `mtp-getfile` on printed handles — `/board.info` (463 B) and at least 3 icon files from 3 different themes — all succeed, none answers 0x2009, SHA-256 matches a second read path; (4) gvfs: browse three icon directories under `share/icons/<theme>/<size>/`, then read `/board.info` and list `/apps`, no EIO; (5) record whether `gio mount mtp://DuneOS_DuneOS_Storage_000001/` opens (see Q7); (6) 20 MiB SendObject then GetObject, identical SHA-256 both ways, write throughput ≥ 150 KB/s on each board (baseline 61 KB/s), read throughput ≥ 90 % of 270 KB/s (T-Embed) / 201 KB/s (CardPuter), numbers recorded; (7) during the 20 MiB transfer the board writes a file under `/sd` and the launcher lists and launches an SD app, with no sdmmc error on the CDC console and no task-watchdog or liveness reboot; (8) the `usbd` task's stack high-water mark is recorded after steps 3–6 and the `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` watchpoint does not fire (LEG-37); (9) free internal heap recorded on the CardPuter with an MTP session open, before and during a transfer; (10) `reboot download` + reflash works without touching the board.
Verified: factory-run-20261215-161035

## Context

SD-BUSY-01 ([ADR 052](../docs/adr/052-usb-file-transfer-is-mtp-not-msc.md), `docs/dev/usb-mtp.md`) made MTP the default USB file transfer on both boards. The first board run, on 2026-12-15 on `main` c7a27f7, found three defects.

1. **Handles are not stable.** `kernel/duneos_kernel/src/drivers/usb/mtp.c` keeps a RAM table of `mtp_obj_t` (84 B each). `drv_usb_mtp.c` `calloc`s it with `MTP_TABLE_SLOTS` (64) entries in `mtp_drv_open`. When the table is full, `alloc_slot()` calls `evict()`, which drops every entry outside the listed directory's chain. A handle the host received moments before then answers `MTP_RC_INVALID_OBJECT_HANDLE` (0x2009). Measured failures:
   - libmtp `mtp-getfile` after a full enumeration, even for `/board.info`;
   - gvfs after browsing three icon directories gives EIO.

   A RAM table cannot scale: 755 × 84 B is about 63 KB, and the CardPuter has no PSRAM and about 50–80 KiB of free kernel heap. MTP requires handles to stay valid for the whole session.
2. **SendObject is slow: 61 KB/s.** `drv_usb_mtp.c` asks for `MTP_XFER_BUF` (512 B) per bulk OUT transfer, and `mtp_in_write()` makes one `pwrite` per transfer. The first transfer carries the 12-byte container header, so every later write starts at file offset `500 + 512·k`. That offset is never sector-aligned, so each write makes FatFS read, modify and write two sectors. This cause comes from reading the code; it has not been measured.
3. **Device identity.**
   - `op_device_info()` writes VendorExtensionID 0 with an empty description, so libmtp treats the device as PTP.
   - The DeviceInfo model is "DuneOS", while the USB product string (`drv_usb.c` `s_string_desc[2]`) is "DuneOS Storage".
   - gvfs fails on `mtp://DuneOS_DuneOS_Storage_000001/` but opens `mtp://[usb:003,013]/`.

Constraints that apply:

- **BRICK-01.** The SD liveness section is already one per SD command: `sd_transaction_guarded()` in `vfs.c` wraps every `sdspi_host_do_transaction` in `"sd/xfer"` with a 5 s budget, and `DUNEOS_SD_CMD_TIMEOUT_MS` is 2 s. A larger `write()` becomes larger multi-block commands, each still one section. Its worst case is about blocks × 250 ms (SD spec), which must stay under 5 s.
- **Where the index can live.**
  - `/tmp` is RAM-backed. `vfs_tmp.c` allocates heap chunks, in internal RAM on the CardPuter, with 16 files at most, so it costs the same RAM as a table.
  - `/data` is the LittleFS `userdata` partition. On the CardPuter it is about 5.4 MB (8 MB − 64 KB − 1.5 MB kernel − 1 MB sysbin). It is outside the exported store `/sd`. It is best-effort: `vfs.c` mounts it only if the partition exists.
- **Not an ABI change.** `mtp.h` is a kernel-internal header and is not referenced by `abi.h`, so no `DUNEOS_ABI_VERSION` bump.
- **Device detection does not use strings.** `tools/dbt/serial_ports.py` classifies the device by PID 0x4DAE, not by product string.

## Scope

1. **Handle index.** Replace the evicting RAM table with an object index whose per-object storage is not in RAM. By default it is a fixed-size record file under `/data` (Q1). Handle → (parent handle, name) is found in O(1) record reads.
   - Handles are allocated monotonically and are never reused or redirected within a session (Q2, Q3, Q4).
   - The index is reset at OpenSession, at CloseSession and on `mtp_reset`.
   - It falls back to a bounded, non-evicting store when `/data` is unavailable (Q5).
2. **Write coalescing.** Buffer SendObject payload into writes that are a multiple of 512 B and start at aligned file offsets. The buffer is sized against CardPuter RAM (Q6). Each write stays inside the existing per-SD-command liveness section. No new section wraps a whole write or a whole transfer.
3. **Identity.**
   - DeviceInfo advertises VendorExtensionID 6, version 100, and the description `microsoft.com: 1.0;`.
   - The DeviceInfo manufacturer, model and serial equal the USB manufacturer, product and serial strings (Q7).
4. Host tests in `tests/host/test_mtp.c`, and the docs, ADR, ROADMAP and CHANGELOG kept in sync.

## Acceptance criteria

- [ ] AC1 — **Pure index module.** The index code lives in `mtp.c` or in a new `kernel/duneos_kernel/src/drivers/usb/mtp_*.c` with its header under `kernel/duneos_kernel/include/duneos/`.
  - It includes no ESP-IDF, FreeRTOS or TinyUSB header.
  - It is compiled into `test_mtp` by `tests/host/Makefile` with the existing `-Werror` flags.
  - It is listed in `kernel/duneos_kernel/CMakeLists.txt` under `CONFIG_DUNEOS_DRV_USB_MTP`.
  - Verified by `make -C tests/host test_mtp` passing, plus `grep -E '#include *[<"](esp_|freertos|tusb|device/)'` returning nothing on those files.
- [ ] AC2 — **No eviction, no per-object RAM.**
  - `mtp.c` and the index module contain no `evict` function and no `malloc`/`calloc`/`realloc` call. Verified with `grep`.
  - `drv_usb_mtp.c` no longer allocates `MTP_TABLE_SLOTS × sizeof(mtp_obj_t)`.
  - The RAM state of the responder and the index is fixed-size, whatever the object count (struct members only, no array sized by object count above the fallback capacity of Q5).
- [ ] AC3 — **`test_handles_stable_after_full_enumeration`** passes.
  - Setup: an in-memory fake tree of at least 1200 objects, at least 3 nesting levels, and at most 200 children per directory, plus `/sd/board.info`.
  - Step 1: a recursive GetObjectHandles enumeration from the root.
  - Step 2: GetObjectInfo on **every** handle returned answers `MTP_RC_OK` with the expected name and parent handle, and GetObject on `board.info` returns its exact bytes.
  - Step 3: a second full enumeration returns the identical handle for every unchanged object.
- [ ] AC4 — **`test_board_delete_create_between_refreshes`** passes.
  1. After an enumeration, the fake filesystem deletes a file and a directory with children.
  2. GetObjectInfo and GetObject on their handles answer 0x2009, both before and after the parent is re-listed. The directory's children answer 0x2009 too.
  3. Files created on the board then appear at the next GetObjectHandles with handles never issued before in the session.
  4. A deleted name that reappears after a refresh has seen it absent gets a new handle (Q3).
- [ ] AC5 — **`test_handles_never_reused`** passes.
  - The session mixes board-side and host-side (SendObjectInfo/SendObject, DeleteObject) creates and deletes over at least 2000 handle allocations.
  - Every issued handle is unique. A given handle always resolves to the same (parent, name) or to 0x2009, never to another object.
  - A handle from a previous session never resolves to an object in a new one: after CloseSession + OpenSession, and after `mtp_reset` (Q2).
- [ ] AC6 — **`test_index_capacity_is_never_reused`** passes.
  - With the capacity set to a small test value, objects beyond capacity are not listed, and SendObjectInfo answers `MTP_RC_STORE_FULL`.
  - Every previously issued handle still answers `MTP_RC_OK` (Q4).
- [ ] AC7 — **`test_index_storage_unavailable_falls_back`** passes. When the index storage cannot be opened, the session still opens, and the bounded fallback keeps AC5's guarantees: no reuse, no eviction, over-capacity objects not listed (Q5).
- [ ] AC8 — **`test_index_reads_are_bounded`** passes.
  - GetObjectInfo of any handle costs at most `MTP_MAX_DEPTH + 1` index record reads.
  - One full enumeration of AC3's tree costs at most 32 × (object count) index record reads in total (Q8).
  - Counted through the injected index storage in the test.
- [ ] AC9 — **`test_send_object_writes_are_coalesced`** passes.
  - Setup: a 1 MiB SendObject fed as the transport feeds it, a first chunk of 500 B and then 512 B chunks.
  - Every filesystem write except the last has the configured buffer size and starts at a file offset that is a multiple of it.
  - The resulting file is byte-identical.
  - An aborted transfer (`mtp_in_end(m, false)`) leaves no file.
  - A write error in the middle answers a non-OK response.
- [ ] AC10 — **Write buffer.**
  - The coalescing buffer size is a Kconfig option in `kernel/duneos_kernel/Kconfig`. Its default is 8 KiB, its range is bounded at 8 KiB (Q6), and it is a multiple of 512.
  - Its help text states the worst-case per-command arithmetic against `DUNEOS_LIVENESS_SD_XFER_MS`.
  - No `duneos_liveness_guard_enter` is added to `mtp*.c` or `drv_usb_mtp.c` (`grep`).
- [ ] AC11 — **`test_device_info_advertises_mtp_extension`** passes. The DeviceInfo dataset carries:
  - StandardVersion 100, VendorExtensionID 6, VendorExtensionVersion 100, VendorExtensionDesc `microsoft.com: 1.0;`;
  - Manufacturer "DuneOS", Model "DuneOS Storage", SerialNumber "000001".

  `drv_usb.c`'s product, manufacturer and serial strings and the DeviceInfo strings come from one shared definition. Checked by reading both files.
- [ ] AC12 — **Existing tests still pass.** The existing `test_mtp` cases pass, with `test_small_table_never_overflows` and `test_close_session_and_reset_forget_handles` updated to the new semantics, not deleted. `make -C tests/host test` passes.
- [ ] AC13 — **Gates pass.** `python3 tools/dbt.py test` passes after the change is committed: tests read the git index, so always use new commits, never `--amend`. If a new host suite is added instead of extending `test_mtp` (Q10), the LEG-17 suite count in `ROADMAP.md` is updated and `tools/dbt/tests/test_gates_cover.py` passes.
- [ ] AC14 — **Kernel build.** `python3 tools/dbt.py flash kernel --build-only` passes for the board in `.duneos_board` (`lilygo-t-embed-cc1101`) with no new warning in `mtp*.c` or `drv_usb_mtp.c`. The CardPuter build is part of *Delivered when*.
- [ ] AC15 — **`docs/dev/usb-mtp.md` updated.**
  - "The handle table" is rewritten: index location, record layout, capacity, lifetime, fallback.
  - "The RAM it costs" uses new BSS and heap figures from `xtensa-esp32s3-elf-size` on the T-Embed build. Total MTP BSS + heap does not exceed the SD-BUSY-01 figure (2214 B BSS + 5376 B heap) by more than 4 KiB.
  - The write path and its liveness arithmetic are documented.
  - A "Board run 2026-12-15" section records the measured facts: 0x2009 after enumeration, gvfs EIO, 61 KB/s write, 270/201 KB/s read, PTP warning, the gvfs URL failure.
  - "Not yet verified" is updated: enumeration, round trip and no watchdog are verified; what this spec's board run must confirm stays listed.
- [ ] AC16 — **Other docs.** ADR 052 gains a dated addendum covering the handle index (location, no reuse), write coalescing and the vendor extension. `ROADMAP.md` gains an MTP-02 entry next to SD-BUSY-01 and a §6 "Pending board runs" row quoting *Delivered when*. `CHANGELOG.md` gains an entry. `docs/user/usb-file-transfer.md` is updated only if a user-visible name changes (Q7).

## Out of scope

- Rename/move, object properties (GetObjPropList, SetObjectPropValue), ObjectAdded/ObjectRemoved events, the MTP OS descriptor (string 0xEE).
- Read-path throughput beyond "no regression" (Q9).
- Changing GetObjectHandles semantics for parent 0 or 0xFFFFFFFF, and the 255-handle limit per dataset `HANDLES_MAX` (Q11).
- The MSC path (`drv_usb_msc_io.c`, `msc_guard.c`), the VFS SD transaction guard and liveness budgets in `vfs.c`/`liveness_guard.h`, and USB PID/VID.
- bspgen-generated files (`boards/*/sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`), `board.yaml` files, `abi.h` / `DUNEOS_ABI_VERSION`.
- Running on hardware: that is the orchestrator's job (LEG-37).

## Risks

- **Stack (LEG-37).** Index I/O puts LittleFS frames on the TinyUSB task (stack `DRV_USB_MTP_TASK_STACK` 8192), including the deep `lfs_bd_crc → esp_partition_read` chain that caused LEG-37. Host tests cannot see this, so *Delivered when* item 8 is mandatory.
- **Flash wear and latency.** Writing index records to LittleFS on every new object (about 755 at first enumeration) triggers erases with the flash cache disabled. That can slow enumeration and stall USB servicing. It is measured on the board (items 3 and 4).
- **RAM on the CardPuter.** An 8 KiB buffer plus any record cache, minus the 5376 B table removed, is a net increase of up to about 3–4 KiB in a 50–80 KiB budget. The buffer must be internal and DMA-capable. On the T-Embed, a PSRAM buffer would add a bounce copy per block.
- **Liveness.** An 8 KiB aligned write is one CMD25 of 16 blocks: 4 s at the SD-spec worst case, under the 5 s section budget. A larger buffer would risk a liveness reboot on a slow card. sdspi busy-polls without yielding on a task above IDLE1, which the task watchdog watches.
- **Host behaviour.** After the vendor extension is advertised, libmtp may try MTP-only operations. They are absent from OperationsSupported and should be skipped; the board run (items 2 and 3) confirms it.
- **`/data` is app-readable.** Apps with FS_READ/FS_WRITE can read or delete the index file. A deleted index must fail closed (0x2009 or a re-listing), never misresolve.
- **Fragile tests.** `test_small_table_never_overflows` and `test_close_session_and_reset_forget_handles` encode the old semantics. Rewriting them must not weaken the coverage of session reset or of SendObjectInfo when storage is full.

## Open questions

- Q1 — Where does the index live: `/data` (LittleFS flash), `/tmp` (RAM-backed heap chunks), or a hidden file on `/sd` filtered from listings?
  Default: a single file under `/data/.mtp/` (for example `/data/.mtp/index`). It is outside the exported store and costs no RAM. `/tmp` is excluded because it is internal RAM on the CardPuter (`vfs_tmp.c`). An `/sd` file is excluded because it would sit inside the store the PC sees.
  Answer: a single file under `/data/.mtp/` (for example `/data/.mtp/index`). It is outside the exported store and costs no RAM. `/tmp` is excluded because it is internal RAM on the CardPuter (`vfs_tmp.c`). An `/sd` file is excluded because it would sit inside the store the PC sees. (default applied automatically)
- Q2 — Does "rebuilt at OpenSession" mean a full SD scan at OpenSession, or a reset followed by lazy filling as directories are listed? And do handle numbers restart at 1 each session?
  Default: truncate at OpenSession, CloseSession and `mtp_reset`, then fill lazily on GetObjectHandles, so OpenSession stays fast. The handle counter keeps growing across sessions within one boot, so a stale handle from an earlier session can never name a new object.
  Answer: truncate at OpenSession, CloseSession and `mtp_reset`, then fill lazily on GetObjectHandles, so OpenSession stays fast. The handle counter keeps growing across sessions within one boot, so a stale handle from an earlier session can never name a new object. (default applied automatically)
- Q3 — Is a file deleted and then recreated by the board under the same name the same object?
  Default: identity is (parent handle, name). A handle is retired the first time the responder sees the name absent (listing or `stat` ENOENT). A name that reappears after that gets a new handle. If the delete and the recreate both happen between two refreshes, the object keeps its handle.
  Answer: identity is (parent handle, name). A handle is retired the first time the responder sees the name absent (listing or `stat` ENOENT). A name that reappears after that gets a new handle. If the delete and the recreate both happen between two refreshes, the object keeps its handle. (default applied automatically)
- Q4 — What is the index capacity, and what happens past it?
  Default: a Kconfig option with a default of 4096 objects (about 300 KB of records on `/data`). Past it, new objects are not listed, with one `klog_w` per session, and SendObjectInfo answers `MTP_RC_STORE_FULL`. Handles are never reused or evicted.
  Answer: a Kconfig option with a default of 4096 objects (about 300 KB of records on `/data`). Past it, new objects are not listed, with one `klog_w` per session, and SendObjectInfo answers `MTP_RC_STORE_FULL`. Handles are never reused or evicted. (default applied automatically)
- Q5 — What happens when `/data` is absent or fails to mount (an older partition table)?
  Default: fall back to a fixed in-RAM record store of 64 entries, behind the same index interface and with the same no-reuse, no-eviction rules (objects past capacity are not listed), plus one `klog_w`. MTP stays usable on small cards.
  Answer: fall back to a fixed in-RAM record store of 64 entries, behind the same index interface and with the same no-reuse, no-eviction rules (objects past capacity are not listed), plus one `klog_w`. MTP stays usable on small cards. (default applied automatically)
- Q6 — What write buffer size?
  Default: 8 KiB on both boards. That is 16 sectors, 4 s worst-case per command against the 5 s liveness budget. It is allocated when the interface is configured, from the RAM freed by removing the 64-slot table. The Kconfig range caps it at 8 KiB. The delivery threshold is ≥ 150 KB/s SendObject on each board.
  Answer: 8 KiB on both boards. That is 16 sectors, 4 s worst-case per command against the 5 s liveness budget. It is allocated when the interface is configured, from the RAM freed by removing the 64-slot table. The Kconfig range caps it at 8 KiB. The delivery threshold is ≥ 150 KB/s SendObject on each board. (default applied automatically)
- Q7 — How should the strings be aligned: change the DeviceInfo model to "DuneOS Storage", or change the USB product to "DuneOS"? And what if gvfs still cannot open `mtp://<name>/` afterwards?
  Default: keep the USB product "DuneOS Storage" (the user docs already use it) and change the DeviceInfo model to match. If the named URL still fails on the board, record it in `docs/dev/usb-mtp.md` as a known limitation with the `mtp://[usb:B,D]/` workaround. It does not block delivery.
  Answer: keep the USB product "DuneOS Storage" (the user docs already use it) and change the DeviceInfo model to match. If the named URL still fails on the board, record it in `docs/dev/usb-mtp.md` as a known limitation with the `mtp://[usb:B,D]/` workaround. It does not block delivery. (default applied automatically)
- Q8 — What bound on index reads per full enumeration (AC8)?
  Default: 32 × object count, which rules out an O(N²) name lookup without dictating a design.
  Answer: 32 × object count, which rules out an O(N²) name lookup without dictating a design. (default applied automatically)
- Q9 — Should GetObject reads be coalesced too?
  Default: no. Read throughput must only stay at ≥ 90 % of the 2026-12-15 figures.
  Answer: no. Read throughput must only stay at ≥ 90 % of the 2026-12-15 figures. (default applied automatically)
- Q10 — Extend `test_mtp` or add a new host suite for the index?
  Default: extend `test_mtp`, so the LEG-17 suite count (72) is unchanged. If a suite is added, update `ROADMAP.md` (AC13).
  Answer: extend `test_mtp`, so the LEG-17 suite count (72) is unchanged. If a suite is added, update `ROADMAP.md` (AC13). (default applied automatically)
- Q11 — GetObjectHandles with parent 0 ("all objects" in PTP) is currently treated as root, and a directory with more than 255 children overflows the 1 KB dataset. Change either?
  Default: no change, as both are outside the measured defects. State both limits in `docs/dev/usb-mtp.md`. If the board run shows libmtp needs either, raise it as a follow-up.
  Answer: no change, as both are outside the measured defects. State both limits in `docs/dev/usb-mtp.md`. If the board run shows libmtp needs either, raise it as a follow-up. (default applied automatically)
- Q12 — Build both boards in the cycle?
  Default: no. Switching boards needs `.duneos_board`, bspgen and a full clean, so the cycle builds the current board (`lilygo-t-embed-cc1101`) only. The CardPuter build is *Delivered when* item 1.
  Answer: no. Switching boards needs `.duneos_board`, bspgen and a full clean, so the cycle builds the current board (`lilygo-t-embed-cc1101`) only. The CardPuter build is *Delivered when* item 1. (default applied automatically)
