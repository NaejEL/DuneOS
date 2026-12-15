# SPEC — DEPLOY-01: dbt writes the SD card over MTP, MSC or a mounted directory

Status: APPROVED
Blocking questions: none
Files scope: tools/dbt/cli.py, tools/dbt/deploy.py, tools/dbt/system.py, tools/dbt/flashimg.py, tools/dbt/release.py, tools/dbt/sdtarget.py, tools/dbt/mtp_libmtp.py, tools/dbt/tests/test_sd_target.py, tools/dbt/tests/test_sd_target_cli.py, tools/dbt/tests/test_mtp_libmtp_import.py, tools/dbt/tests/test_assets_sd.py, tools/dbt/tests/test_release_sd_tree.py, tools/dbt/tests/test_manifest_requires.py, .github/workflows/ci.yml, docs/user/deploying.md, docs/user/usb-file-transfer.md, docs/user/flashing.md, docs/dev/dbt/overview.md, docs/dev/dbt/system-images.md, docs/dev/build-and-flash.md, docs/dev/usb-mtp.md, docs/adr/052-usb-file-transfer-is-mtp-not-msc.md, mkdocs.yml, ROADMAP.md, CHANGELOG.md, CLAUDE.md, specs/SPEC-deploy-01-mtp-msc.md
Depends on: SD-BUSY-01 (MTP is the default transport), MTP-02 (stable handles and VendorExtensionID 6, so libmtp treats the board as an MTP device rather than plain PTP)
Priority: 1
Delivered when: the orchestrator or owner runs these on the board and records the results in `docs/dev/usb-mtp.md` under a "Board run (DEPLOY-01)" heading: (1) on both the CardPuter and the T-Embed, connected to the PC in MTP mode with no target argument, `python3 tools/dbt.py system deploy` sends the whole profile SD tree, the summary shows 0 failed, the exit code is 0, and the time is recorded; (2) a second identical run reports 0 sent and every file skipped; (3) after one staged file changes (for example one app rebuilt), a run reports exactly the changed files as sent; (4) the board reboots and the launcher lists and launches the deployed SD apps; (5) if a `usb.msc` build is cheap to flash, `dbt system deploy` with no argument finds the MSC drive and writes to it.
Verified: factory-run-20261215-184543

## Context

**What happens today (2026-12-15).** `dbt system deploy <gvfs MTP mount path>` stops at the first file with `ERROR: cannot write apps/drview.dap ...: Operation not supported`.
- gvfs-mtp only accepts a whole-file push (`gio copy`).
- `cp` fails too.
- dbt's copy (`shutil.copy2`, which needs open-for-write and set-attributes) cannot work, because the responder offers no rename and no SetObjectPropValue (`docs/dev/usb-mtp.md`, "What the host cannot do").

The responder supports these operations: GetDeviceInfo, Open/CloseSession, GetStorageIDs/Info, GetNumObjects, GetObjectHandles, GetObjectInfo, GetObject, GetPartialObject, DeleteObject, SendObjectInfo and SendObject (`kernel/duneos_kernel/src/drivers/usb/mtp.c:16-20`). It has one storage, `MTP_STORAGE_ID 0x00010001` (`kernel/duneos_kernel/include/duneos/mtp.h:28`).

Known limits of the responder:
- names are at most 63 UTF-8 bytes;
- a directory with more than 255 children is refused;
- the USB serial is the fixed string `"000001"` on every board (`mtp_identity.h:8`, `drv_usb.c:95`), so the serial cannot tell two boards apart.

Both boards declare USB `vid: 0x303A`, `pid: 0x4DAE` (`boards/*/board.yaml`). `tools/dbt/serial_ports.py:23-29` already names `ESPRESSIF_VID` and the 0x4DAE class.

**A libmtp push works.** The orchestrator's prototype sent the 674 files of the CardPuter SD tree in 94 s with 0 failures. It loads `libmtp.so.9` through ctypes and needs no pip dependency. The essentials:

```python
class Entry(Structure):   # LIBMTP_device_entry_t
    _fields_ = [("vendor", c_char_p), ("vendor_id", c_uint16), ("product", c_char_p),
                ("product_id", c_uint16), ("device_flags", c_uint32)]
class Raw(Structure):     # LIBMTP_raw_device_t
    _fields_ = [("device_entry", Entry), ("bus_location", c_uint32), ("devnum", c_uint8)]
class F(Structure): pass  # LIBMTP_file_t
F._fields_ = [("item_id", c_uint32), ("parent_id", c_uint32), ("storage_id", c_uint32),
              ("filename", c_char_p), ("filesize", c_uint64), ("modificationdate", c_long),
              ("filetype", c_int), ("next", POINTER(F))]
```

The call sequence:
1. `LIBMTP_Init()`.
2. `LIBMTP_Detect_Raw_Devices(byref(POINTER(Raw)), byref(c_int))`. It returns 0 on success and a non-zero code (LIBMTP_ERROR_NO_DEVICE_ATTACHED) when nothing is found. The array is allocated by libmtp and must be freed.
3. Select the device by `devnum` and `bus_location`.
4. `LIBMTP_Open_Raw_Device_Uncached(byref(raw))` with `restype = c_void_p`.
5. List one folder with `LIBMTP_Get_Files_And_Folders(dev, 0x00010001, parent)` (`restype = POINTER(F)`). Use `parent = 0xFFFFFFFF` for the root. Walk the list with `.next` and free it with `LIBMTP_destroy_file_t`.
6. Create a folder with `LIBMTP_Create_Folder(dev, name, parent, 0x00010001)` (`restype = c_uint32`, returns the new handle). The root is parent `0` here, not `0xFFFFFFFF`.
7. Send a file with `LIBMTP_Send_File_From_File(dev, path, byref(F), None, None)`. Fill `parent_id` (0 for the root), `storage_id = 0x00010001`, `filename`, `filesize` and `filetype = 44` (LIBMTP_FILETYPE_UNKNOWN). It returns 0 on success.
8. On error, `LIBMTP_Dump_Errorstack` / `LIBMTP_Clear_Errorstack`.
9. Delete with `LIBMTP_Delete_Object(dev, item_id)`. The serial comes from `LIBMTP_Get_Serialnumber(dev)`.
10. Finish with `LIBMTP_Release_Device(dev)`.

The prototype caches each folder's listing and invalidates the cache after a create.

**Code that writes the SD card today**, all by direct filesystem writes to a `Path`:
- `deploy.deploy_single(app_dir, sd_path, is_bin, board=None)` and `deploy._deploy_data(...)`: `mkdir` + `shutil.copy2`.
- `cli.cmd_deploy` (positional `path`). Its `--elf` branch has its own `copy2`.
- `cli.cmd_buildall` (optional positional `path`; no path means build only).
- `cli.cmd_flash_sd` (`dbt flash sd <path>`).
- `cli.cmd_system_deploy` (positional `sd_path`). It stages the tree in a temporary directory through `flashimg.stage_sd_tree` (icons via `icons.render_cache`, `etc/`, wallpapers), copies it with `system.copy_tree_to_card(stage, sd_path)`, then always writes `init.yaml` with `Path.write_text`.

`dbt release` (`release.package_release`) only writes `sd.zip` into its output directory on the PC. It never writes a card.

`.duneos_sd` is read only by the TUI (`tui.py:46-49`), which runs `dbt flash sd <path>`.

Existing tests call these entry points with a directory path:
- `test_assets_sd.py:116` and `test_release_sd_tree.py:163-193`. The second one patches `shutil.copy2` and expects a `SystemExit` string naming the file, with no traceback.
- `test_manifest_requires.py:122,184-211` (`deploy_single(app_dir, sd, False)`, `cli.cmd_deploy`).

## Scope

1. **The target layer** (new `tools/dbt/sdtarget.py`). It is one interface for "the SD root", with two implementations:
   - a directory target (a mounted card, an MSC drive, or any directory);
   - an MTP target over an injectable backend.

   Resolving which target to use is a pure function over injected inputs (MTP device records, the mount table, MSC sysfs records, the content of `.duneos_sd`), following the pattern of `serial_ports.resolve_port`.
2. **The libmtp backend** (new `tools/dbt/mtp_libmtp.py`). It uses ctypes as described in Context and loads the library lazily. Importing it never fails when libmtp is missing.
3. **Command line.** `deploy`, `flash sd`, `buildall` and `system deploy` accept:
   - the existing positional path, unchanged;
   - `--to <path>`, the same thing as the positional path;
   - `--mtp [selector]`, where the selector is `bus:devnum` or a serial.

   With no target, `deploy`, `flash sd` and `system deploy` auto-detect one. `buildall` with no target keeps building only.
4. **MTP semantics.**
   - Missing folders are created.
   - Replacing a file means deleting the existing object, then sending the new one.
   - A file is skipped when it has not changed, using a deploy manifest on the card.
   - Every command reports sent, skipped and failed counts, and exits non-zero on any failure.
5. **Every SD writer goes through the target:** `deploy_single`, `_deploy_data`, the `--elf` copy, `copy_tree_to_card`, and the `init.yaml` write of `cmd_system_deploy`. The icon cache and the `etc/` art reach the card through `cmd_system_deploy`'s staged tree, so they are covered.
6. **Tests** with a fake MTP backend, the CI count floor, and documentation.

## Acceptance criteria

- [ ] AC1 — **The module imports without libmtp.** `tools/dbt/mtp_libmtp.py` and `tools/dbt/sdtarget.py` import with no error when libmtp cannot be loaded (`ctypes.util.find_library` patched to return `None` and `ctypes.CDLL` raising `OSError`). `--mtp` then exits non-zero with a message that contains `libmtp` and an install hint. Verified by `tools/dbt/tests/test_mtp_libmtp_import.py`.
- [ ] AC2 — **The ctypes layouts match libmtp.** The `LIBMTP_raw_device_t`, `LIBMTP_device_entry_t` and `LIBMTP_file_t` structure definitions have the field names and types quoted in Context. Verified by a test in `test_mtp_libmtp_import.py` that compares `_fields_`.
- [ ] AC3 — **Folders are created.** With a fake backend holding an empty storage, pushing a staged tree that contains `apps/a.dap` and `share/icons/dune/56/x.dr` creates the folders `apps`, `share`, `share/icons`, `share/icons/dune` and `share/icons/dune/56`, each exactly once, parents before children, then sends both files. Verified by `test_sd_target.py`, which asserts on the fake's operation log.
- [ ] AC4 — **A file is replaced by delete then send.** When the fake already holds `apps/a.dap` with different content, the operation log shows `delete(<handle of apps/a.dap>)` immediately before `send(apps/a.dap)`. No rename or property-set operation exists in the backend interface. Verified by `test_sd_target.py`.
- [ ] AC5 — **An unchanged file is skipped.** A second push of the same tree to the fake sends nothing except the deploy manifest and `init.yaml` (see Q4), and reports every other file as skipped. After one staged file changes, exactly that file is sent. A file whose manifest entry matches but whose object is missing on the card, or has a different size, is sent again. Verified by `test_sd_target.py`.
- [ ] AC6 — **The deploy manifest lives on the card.** After a push, the card root holds `.dbt-deploy.json` with one entry `{size, sha256}` per file that was sent or skipped. A file that failed has no entry. A missing or unparseable manifest is treated as empty, so everything is sent. `--force` ignores the manifest. The manifest is never part of the staged tree, so `sd.zip` does not contain it (`test_release_sd_tree.py` asserts `.dbt-deploy.json` is absent from the zip). Verified by `test_sd_target.py` and `test_release_sd_tree.py`.
- [ ] AC7 — **Failures are counted and reported.**
  - When the fake fails to send one file, the push continues with the rest.
  - It prints a summary line with sent, skipped and failed counts, and names the failed file.
  - The command (`cli.main([... "system", "deploy", "--mtp"])` with the fake injected) exits non-zero.
  - When the fake reports that the device is gone, the push stops at once with one `ERROR:` line naming the current file, and no traceback.

  Verified by `test_sd_target_cli.py`.
- [ ] AC8 — **Target resolution for MTP.** The pure resolution function, given injected records:
  - (a) one DuneOS MTP device (303a:4dae), no argument → selects it;
  - (b) two such devices → refuses and lists each as `bus:devnum` with its serial;
  - (c) `--mtp 3:17` → selects the device at bus 3, devnum 17;
  - (d) `--mtp 000001` when two devices carry that serial → refuses as ambiguous;
  - (e) a non-DuneOS MTP device (a phone) is never selected.

  Verified by `test_sd_target.py`.
- [ ] AC9 — **Target resolution for directories.**
  - A positional path or `--to` always wins and is never probed.
  - With no argument, the order is: one DuneOS MTP device → one mounted DuneOS MSC volume → a mounted volume whose root holds `.dbt-deploy.json` → `.duneos_sd` when it names an existing directory → otherwise refuse, with a message that lists what was looked for.
  - The MSC volume is detected (Linux) from sysfs records whose USB ancestor has `idVendor 303a` / `idProduct 4dae`, joined with mount-table lines.
  - The chosen target is printed before anything is written.
  - Positional path, `--to` and `--mtp` are mutually exclusive (argparse error).

  Verified by `test_sd_target.py` with injected sysfs, mounts and file records. No real `/proc` or `/sys` is read.
- [ ] AC10 — **Every SD-writing command accepts the new flags.** `dbt deploy`, `dbt deploy --elf`, `dbt flash sd`, `dbt buildall` and `dbt system deploy` accept `--to` and `--mtp`. Run through `dbt.cli.main()` with `--mtp` and the fake backend, each writes its files into the fake. `dbt system deploy` writes `init.yaml` through the target. `dbt buildall` with no target still deploys nothing. Verified by `test_sd_target_cli.py`.
- [ ] AC11 — **Directory targets behave as before.**
  - `deploy_single(app_dir, <Path>, is_bin)` still accepts a directory `Path`.
  - The positional forms `dbt deploy <path>`, `dbt flash sd <path>`, `dbt buildall <path>` and `dbt system deploy <path>` still work.
  - `test_assets_sd.py`, `test_release_sd_tree.py` and `test_manifest_requires.py` pass. The only edits allowed in them are the new zip assertion of AC6 and the expected `.dbt-deploy.json`.
  - A directory target that disappears mid-push still exits with a string naming the file and no traceback (`test_deploy_to_a_card_that_vanishes_names_the_file_without_a_traceback`).
- [ ] AC12 — **A device held by another program gives a clear error.** When the backend cannot open the device (the fake raises its "busy" error), the message tells the user that another program (gvfs or a file manager) may hold the device, and suggests unmounting it (`gio mount -u ...`). Exit is non-zero. Verified by `test_sd_target_cli.py`.
- [ ] AC13 — **No new dependency.**
  - No new package in any `pip install` line or constraints file (`test_repo_dependencies.py` passes).
  - No test opens a gitignored path (root `conftest.py`).
  - No test runs `tools/dbt.py` as a subprocess.
- [ ] AC14 — **The gates pass.** `python3 tools/dbt.py test` passes. The CI pytest count floor in `.github/workflows/ci.yml` is raised by the number of new always-running tests, with a comment line in the style of the existing ones.
- [ ] AC15 — **Documentation.**
  - `docs/user/deploying.md` exists, is listed in `mkdocs.yml`, and covers MTP, MSC and a card reader, auto-detection, `--mtp <bus:devnum>`, skip and `--force`, the gvfs hint, and Windows support (Q1).
  - `docs/dev/dbt/overview.md` and `docs/dev/dbt/system-images.md` document the new flags.
  - `docs/dev/usb-mtp.md` names `dbt` as a libmtp client.
  - ADR 052 has an addendum recording the PC-side decisions: libmtp through ctypes, replace by delete then send, the manifest on the card.
  - `ROADMAP.md` has a DEPLOY-01 entry and a §6 "Pending board runs" row.
  - `CHANGELOG.md` `[Unreleased]` has an entry saying "ABI unchanged".
  - The `tools/dbt/` line in `CLAUDE.md` lists the new modules.

## Out of scope

- Kernel, HAL, the responder (`mtp.c`, `drv_usb_mtp.c`), and the ABI (`DUNEOS_ABI_VERSION` is unchanged). In particular, the board serial is not made unique.
- bspgen and its generated files, `board.yaml`, and profiles.
- Deleting card files that the stage no longer contains (there is no mirror or prune mode).
- `dbt release` output, apart from AC6's assertion: it still writes `sd.zip` on the PC and does not push to a board (Q5).
- An MTP picker in the TUI. The TUI keeps running `flash sd <path>` from `.duneos_sd`.
- A WPD backend for Windows (Q1).

## Risks

- **A deleted file can be lost.** Replace is not atomic: if the send fails after the delete, the file is gone from the card. The failure is reported and the run exits non-zero, and the next run resends the file because its manifest entry is missing. This matters most for `init.yaml` and the shells' `.dap`; flash keeps the boot-critical apps (ASSETS-01).
- **gvfs and libmtp compete for the device.** On GNOME, gvfs-mtp can claim the device on plug-in, and libmtp then fails to open it (AC12). Only the board run shows how often this happens.
- **Responder limits.** A folder with more than 255 children is refused with General_Error; icon size folders grow with the number of apps. Names over 63 bytes are refused at SendObjectInfo. A send failure must print the libmtp error stack.
- **Speed.** About 7 files per second (674 files in 94 s), and the first enumeration of a large card is slow (`docs/dev/usb-mtp.md` "Not yet verified" §2). The skip on redeploy is what keeps it usable.
- **A stale manifest.** If a file is changed on the device after deploy (for example by `iconcache`, an app, or a user over MTP) but keeps its size, the manifest still matches and the file is skipped. The size check and `--force` reduce this but do not remove it.
- **The wrong target.** Auto-detection could write to an unintended volume. Mitigation: the target is printed first, an ambiguous case is refused, and a generic removable volume is never chosen unless it carries `.dbt-deploy.json`.
- **Memory leaks.** ctypes ownership leaks if the builder forgets to free the raw device array, `LIBMTP_destroy_file_t` and the serial string. This is harmless for a short CLI run, but should be handled.

## Open questions

- Q1 — **Windows has no libmtp.** Options: (a) declare `--mtp` unsupported on Windows, with a message pointing to a card reader or the `usb.msc` build; (b) implement a WPD backend through `comtypes` (a new dependency); (c) do WPD through raw ctypes COM.
  Default: (a). The `--to`/positional path and MSC drive letters keep working, and the message and the user doc say so. A WPD backend becomes a follow-up item in `ROADMAP.md`.
  Answer: (a). The `--to`/positional path and MSC drive letters keep working, and the message and the user doc say so. A WPD backend becomes a follow-up item in `ROADMAP.md`. (default applied automatically)
- Q2 — **Where to keep the skip cache.** Options: (a) on the card (`/.dbt-deploy.json`); (b) on the PC, keyed by device. (b) cannot tell boards apart because every board has serial `000001`.
  Default: (a), with the size check of AC5 guarding against a stale entry.
  Answer: (a), with the size check of AC5 guarding against a stale entry. (default applied automatically)
- Q3 — **Auto-detection order** when several kinds of target are present (for example a board in MTP plus a valid `.duneos_sd`).
  Default: the AC9 order, with the board first. The chosen target is always printed, and only ambiguity within the same kind is refused.
  Answer: the AC9 order, with the board first. The chosen target is always printed, and only ambiguity within the same kind is refused. (default applied automatically)
- Q4 — **Skipping `init.yaml`.** Should `init.yaml` be skipped like any other file when it is unchanged?
  Default: no, it is always rewritten. This keeps the existing invariant in `cmd_system_deploy` that a previous profile's `init.yaml` never survives a deploy.
  Answer: no, it is always rewritten. This keeps the existing invariant in `cmd_system_deploy` that a previous profile's `init.yaml` never survives a deploy. (default applied automatically)
- Q5 — **Should `dbt release` gain a "push this release's SD tree to a board" action?**
  Default: no. The release still writes only `sd.zip`. Because the transport is shared, a later `system deploy --from-zip` costs little.
  Answer: no. The release still writes only `sd.zip`. Because the transport is shared, a later `system deploy --from-zip` costs little. (default applied automatically)
- Q6 — **New ADR or addendum.** Should the PC-side transport get its own ADR (057) or an addendum to ADR 052?
  Default: an addendum to ADR 052, the file-transfer decision it extends. This leaves the ADR counts in `CLAUDE.md` unchanged.
  Answer: an addendum to ADR 052, the file-transfer decision it extends. This leaves the ADR counts in `CLAUDE.md` unchanged. (default applied automatically)
- Q7 — **How a card reader is detected.**
  Default: only by the `.dbt-deploy.json` marker at a mounted volume's root (`/proc/mounts` on Linux, `/Volumes/*` on macOS, drive letters on Windows). A card never deployed by dbt needs `--to` or `.duneos_sd`. No volume-label convention exists today: Settings' format sets no label.
  Answer: only by the `.dbt-deploy.json` marker at a mounted volume's root (`/proc/mounts` on Linux, `/Volumes/*` on macOS, drive letters on Windows). A card never deployed by dbt needs `--to` or `.duneos_sd`. No volume-label convention exists today: Settings' format sets no label. (default applied automatically)
- Q8 — **No libmtp during auto-detection.**
  Default: skip the MTP kind with one informational line, then go on to the directory kinds.
  Answer: skip the MTP kind with one informational line, then go on to the directory kinds. (default applied automatically)

## Builder notes

- Tests that read tracked content read the git index: commit (new commits only, never amend), then run the gates.
- Tests never read gitignored artefacts and never run `tools/dbt.py` as a subprocess. Enter through `dbt.cli.main()` with `PYTHONPATH=tools`.
- CI has no libmtp. Every MTP test uses a fake backend injected through the interface in `sdtarget.py`.
- The prototype files under `/tmp` are not available to you. Context quotes everything they established.
