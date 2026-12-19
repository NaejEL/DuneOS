Status: APPROVED (2026-12-19, orchestrator under the owner's autonomy mandate; Q1-Q11 defaults; real update stays behind the Owner gate)
Blocking questions: none
Files scope: firmware/**, boards/guition-jc4880p443c/**, profiles/guition-jc4880p443c-*/**, tools/duneos-bspgen.py, tools/dbt/**, kernel/duneos_kernel/include/duneos/companion.h, kernel/duneos_kernel/include/duneos/hal_companion.h, kernel/duneos_kernel/include/duneos/abi.h (permission bit and its comment only), kernel/duneos_kernel/src/drivers/companion/**, kernel/duneos_kernel/src/fs_perm.c, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, arch/xtensa_esp32s3/hal/hal_companion_hosted.c (new), arch/xtensa_esp32s3/hal/hal_wifi_hosted.c, arch/riscv32/**, platform/esp_idf/duneos_hosted/**, apps/system/bin/fwupd/**, boards/guition-jc4880p443c/init.yaml, tests/host/**, LICENSES/**, NOTICE, .gitignore, docs/adr/076-companion-firmware.md (or the next free number), docs/adr/README.md, docs/adr/047-*.md, docs/dev/**, docs/user/**, ROADMAP.md, CHANGELOG.md, CONTRIBUTING.md, project/port-inventory.md, specs/SPEC-port-p4-10-companion-firmware.md
Depends on: PORT-P4-05 (PR #246, branch factory/port-p4-05) merged. That PR brings the esp_hosted 2.11.7 host, `platform/esp_idf/duneos_hosted/idf_component.yml` and `hal_wifi_hosted.c`.
Delivered when:
- The build and host gates pass.
- Xtensa byte identity holds (AC15).
- The Guition board run R1 to R4 passes on USB 3-1. These steps are read-only and change nothing on the C6.
- The real update R6 to R8 runs only after an explicit owner OK, recorded in this spec under "Owner gate". If the OK has not come by merge time, R6 to R8 go to ROADMAP §6 "Pending board runs", and the PR carries none of them.

# SPEC — PORT-P4-10: companion firmware framework, with the Guition ESP32-C6 (esp_hosted slave) as its first backend

## Context

### Owner framing (2026-12-19)

DuneOS ships the firmware of companion and peripheral chips and offers their updates through one board-independent framework. The Guition JC4880P443C's ESP32-C6 is the first backend.

Two models for vendoring:
- **Apache-2.0 source** (esp_hosted): pinned and rebuilt.
- **Proprietary blob** (the Flipper Zero STM32WB BLE stack, SLA0048): shipped separately and never vendored. This matches the existing memory note on the Flipper port.

### What exists (PORT-P4-05 worktree `/home/naej/repos/DuneOS.harness-wt/port-p4-05`)

- **Host pin.** `platform/esp_idf/duneos_hosted/idf_component.yml` pins `espressif/esp_hosted ==2.11.7` and `espressif/esp_wifi_remote ==1.6.5`. The component manager sees them only on a board that declares `wifi.transport: esp_hosted_sdio`.
- **Board block.** `boards/guition-jc4880p443c/board.yaml:153-183` (worktree) declares:
  - `wifi: {transport: esp_hosted_sdio, companion: esp32c6, slot: 1, width: 4}`;
  - CLK 18, CMD 19, D0-D3 14-17;
  - `reset_pin: 54`, `reset_active_high: true`, `freq_khz: 40000`.
  - Every line is cited.
- **Boot version log.** `arch/xtensa_esp32s3/hal/hal_wifi_hosted.c:163-182` (worktree) logs `companion esp32c6: esp_hosted slave X.Y.Z, host component 2.11.7, STA MAC …` through `esp_hosted_get_coprocessor_fwversion()`. It warns when the slave is older than the host. No bench record of that line exists yet. PORT-P4-05 R2 is still pending.
- **Bench observation** (other units, ESP-IDF 5.5): the host logs `Version mismatch: Host [2.11.0] > Co-proc [2.3.0]` and capabilities 0xd. Scan, connect and DHCP work regardless (alexex1993 `board-hardware.md:441-449`).
  - Note: `Co-proc [2.3.0]` does **not** mean slave 2.3.0. `compare_fw_version()` masks the patch level before printing (`host/drivers/transport/transport_drv.c:604-608`, `&= 0xFFFFFF00`, then printed at `:615-616`).
  - The exact version arrives in the bootup event TLV (`transport_drv.c:711-778`; slave side `slave/main/sdio_slave_api.c:258`, `ESP_PRIV_FIRMWARE_VERSION`).
  - The installed slave is therefore "2.3.x". Guition's archive holds `JC-C6-slave_v2.3.2.bin`. The research note `scratchpad/guition/dl/08_wireless_c6_hosted.md:28-31` lists two factory C6 images:
    - `C6-JC4880P443-2.1.10.bin` (`network_adapter`, IDF v5.4.2);
    - `JC-C6-slave_v2.3.2.bin` (`network_adapter`, app version `f0a63f7-dirty`, IDF v5.5).
- **`dbt release` today** (`tools/dbt/release.py`) produces a merged flash image, an ESP Web Tools manifest (`:247`), a catalogue of apps with `sha256` (`:316-330`) and an SD zip (`:348`). It has no notion of non-host firmware.
- **Kernel/userspace rule.** ADR 009 (`docs/adr/009-*.md`) puts a driver in the kernel only on concurrent access, hard real time, shared-resource arbitration or lifecycle independence. Policy stays in userspace.
- **Permissions.** abi.h lists `DUNEOS_PERM_*` up to bit 12 (`abi.h:114-126`). Every `/dev` node needs a row in `fs_perm.c` `dev_node_perm()` (`:83-104`). Without one it is refused to every app (CLAUDE.md "Adding a new kernel driver" step 6; `test_devfs_rows.py`).
- **ABI rule.** abi.h:8-12 requires a `DUNEOS_ABI_VERSION` bump for a layout change of `duneos_symbol_t`, `duneos_app_manifest_t` or `duneos_api_t`, or for a calling-convention change of an exported symbol. v6 (`abi.h:33-35`) bumped for a new permission bit **together with** a new export.

### Facts established from esp_hosted 2.11.7 (`managed_components/espressif__esp_hosted`, commit `f8cb41c25a6dbcc34e2c6ce29c0916994c7b7059`, `idf_component.yml`)

**(1) Host-driven OTA over the transport, and the 2.3.x slave.**

- **The protocol.** It is RPC based and transport-agnostic (SDIO/SPI/UART): `examples/host_performs_slave_ota/README.md:8`.
  - IDs: `Req_OTABegin = 272`, `Req_OTAWrite = 273`, `Req_OTAEnd = 274` (`common/proto/esp_hosted_rpc.proto:97-99`), and `Req_OTAActivate = 266` (`:89`).
  - Host API: `esp_hosted_slave_ota_begin/write/end/activate` (`host/api/include/esp_hosted_ota.h:56-79`, `host/api/src/esp_hosted_ota_api.c:14-45`). Each write sleeps 10 ms (`:31`), and the example uses 1500 B chunks (`components/ota_littlefs/ota_littlefs.c:46-47`).
- **What 2.6.0 added** (CHANGELOG.md:371-390): the public `esp_hosted_ota_*` APIs and **activate**. Before 2.6.0 there was only the URL-based `esp_hosted_slave_ota()`, now deprecated (`esp_hosted_ota.h:48`).
- **Activate on older slaves.** Espressif's own 2.11.7 example calls activate only when the running slave is ≥ 2.6.0, and on an older slave runs begin/write/end alone, "activate API not required":
  - `examples/host_performs_slave_ota/main/main.c:26-28` and `:193-224`;
  - `README.md:62-72`;
  - CHANGELOG.md:146-148 (2.9.2).
  - This is the vendor's statement that a pre-2.6 slave accepts host-driven OTA begin/write/end over its transport. **The 2.3.x slave source is not in the tree.** These are therefore not established from local sources:
    - that the RPC IDs 272-274 are unchanged in 2.3.x;
    - what a 2.3.x `OTA_END` does. The inference is that it sets the boot partition and reboots on its own, because the 2.11.7 reboot timer is still named "OTA end timer callback" (`slave/main/slave_control.c:304-310`) and activate did not exist.
  - AC1 makes citing the v2.3.2 tag a precondition of the backend.
- **Fixes the 2.3.x slave lacks:**
  - 2.7.2 "stable workaround for ota writes to slave" (CHANGELOG.md:303-307);
  - 2.7.3 "RPC Response for OTA commands to return errors … correctly" (`:296-301`);
  - 2.9.0 back-to-back OTA failures fixed (`:167-170`).
  - **Consequence:** on the 2.3.x slave an OTA write error may come back as success. The first update must therefore be verified by the version the slave reports after reboot, not by RPC return codes.
- **Fallback path** if OTA over SDIO is impossible: the C6 UART ROM bootloader through JP1 with a USB-TTL adapter (see (2)).

**(2) Failure, rollback and recovery behaviour.**

- **Dual slots.** The slave writes into `esp_ota_get_next_update_partition(NULL)`. If there is none, begin fails cleanly (`slave_control.c:448-461`). It then calls `esp_ota_begin(…, OTA_SIZE_UNKNOWN)` (`:457`), which erases the whole passive slot. That is a flash write, but the running image is untouched.
- **Validation.** `esp_ota_end()` validates the image and refuses a corrupt one with `ESP_ERR_OTA_VALIDATE_FAILED` (`:532-541`).
- **Switch to the new image.** On ≥ 2.6, activate calls `esp_ota_set_boot_partition()` and reboots after 2 s (`:575-616`).
- **Power loss mid-update.** otadata is only touched at activate (or at the pre-2.6 end), so a power loss during begin/write leaves the old image booting. This is standard ESP-IDF OTA. otadata itself is two sectors with sequence number and CRC.
- **No automatic rollback.**
  - Neither `slave/sdkconfig.defaults` nor `sdkconfig.defaults.esp32c6` sets `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`, and nothing under `slave/` calls `esp_ota_mark_app_valid_cancel_rollback`.
  - Rollback is decided by the **bootloader** on the C6, and OTA does not replace the bootloader. The bootloader is Guition's (IDF 5.5 per the research note), and nothing says it was built with rollback.
  - **Consequence:** an image that validates and boots but never answers on SDIO stays active. The P4 cannot switch it back, because the switch itself is an RPC to the dead slave.
- **Recovery** is physical, through the C6 UART ROM bootloader.
  - Vendor schematic sheet 3 (`scratchpad/vendor/3_ESP32-P4.png`, module `JC-ESP32P4-M3`):
    - module pads 16 `C6_U0RXD`, 17 `C6_U0TXD`, 18 `C6_IO9`;
    - `C6_IO9` is the C6 boot strap, low for download, with R80 5.1 kΩ pull-up;
    - `C6_CHIP_PU` (module pad 74) has R81 10 kΩ pull-up and C64 1 µF. The P4 also drives it through GPIO54.
  - These nets reach header **JP1**, but the JP1 sheet is not among the vendor PNGs in hand (sheets 1, 2, 3 and 7 only). The two transcriptions **disagree on pin numbers**:
    - `C6_U0RXD`/`U0TXD`/`IO9`/`CHIP_PU` on JP1 20/22/24/26: alexex1993 `board-hardware.md:130-139`;
    - the same nets on JP1 18/20/22/24: seobaeksol `02_pinmap_and_connectors.md:94-97` and `guition/dl/08_wireless_c6_hosted.md:39-44`.
  - **Unknown until checked with a meter on the owner's unit.** The seobaeksol notes themselves flag the C6 flashing path as unconfirmed (`90_validation_and_known_issues.md:44`).

**(3) C6 flash size and partition table.**

- **Unknown for this board.** The module source says "ESP32-P4NRW32 + 16 MB flash + ESP32-C6" (alexex1993 `board-hardware.md:24`), which is the P4's flash. The C6 flash size is stated nowhere.
- **Upstream defaults:**
  - `CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y` and `CONFIG_PARTITION_TABLE_TWO_OTA=y` (`slave/sdkconfig.defaults:5-7`);
  - for the C6: `partitions.esp32c6.csv:1-7`, which is nvs 16K @0x9000, otadata 8K @0xd000, phy_init 4K @0xf000, ota_0 1920K @0x10000, ota_1 1920K @0x1f0000 (`sdkconfig.defaults.esp32c6:30-31`).
- **Guition's own table is unknown.** If its image is a single-app build, begin fails at `slave_control.c:449-454`, cleanly and without damage.
- **OTA cannot change the partition table or the bootloader.** The new image must fit the existing passive slot. That slot can only be learned over JP1 (`esptool read-flash 0x8000 0xc00`) or by inspecting Guition's merged factory image.

**Licence.**
- `LICENSE` is Apache-2.0. Every `slave/main` source carries `SPDX-License-Identifier: Apache-2.0`, except one file under `Unlicense OR CC0-1.0`.
- The slave also pulls registry components (`slave/main/idf_component.yml:1-27`: iperf, iperf-cmd, wifi-cmd, ping-cmd, mqtt), each with its own licence. Their IDF ≥ 6.0 branches (`:7-17`) show that the 2.11.7 slave targets ESP-IDF v6.
- The image also links ESP-IDF itself (Apache-2.0) and the C6 Wi-Fi/BT/PHY binary libraries, which ship under Espressif's own licence terms.

## Scope

The first delivery slice is the **framework plus the esp_hosted backend**. Later slices are listed at the end of *Out of scope*.

### 1. Board declaration

A new `companions:` list in `board.yaml`. Each entry carries:
- `id` (unique, `[a-z0-9_]+`), `chip`, `role` (`radio`, …);
- `transport`, which references the block carrying the link. For the C6 that is `wifi` (`esp_hosted_sdio`);
- `update` (backend name);
- `image` (catalogue id);
- `version` (pinned).

The Guition declares one entry, `c6`. bspgen and boardgen emit:
- the companion facts into `board_config.h` and `<duneos/board.h>` (`DUNEOS_HAS_COMPANIONS`, count, and per entry id/chip/backend/pinned version);
- a `CONFIG_DUNEOS_DRV_COMPANION=y` symbol.

Refusals:
- A transport that implies a companion (`wifi.transport: esp_hosted_*`) without a matching `companions:` entry is refused.
- An entry whose `update`/`image` the catalogue does not know is refused.
- An entry whose `version` differs from the catalogue's pinned image version is refused.

### 2. Firmware catalogue and recipes (repo)

- **`firmware/catalogue.yaml`** (hand-edited). Per image:
  - `id`, `chip`, `role`, `backend`, `version`;
  - `source`, either `{kind: build, recipe: firmware/<id>/}` or `{kind: blob, fetch: <instructions>}`;
  - `licence` (SPDX) and `notice` path;
  - `host_components` (for the C6: `espressif/esp_hosted: 2.11.7`);
  - `sha256` and `size` of the canonical image;
  - `min_running_version` (the oldest running firmware the backend can update);
  - `recovery`, one of `none` / `physical` / `automatic`, with a one-line description.
- **`firmware/esp_hosted_slave_c6/`**: the build recipe. It holds:
  - the pinned source reference: the same registry package and version as the host, `espressif/esp_hosted==2.11.7`, whose checksums the component manager verifies (Q1);
  - the sdkconfig fragment: target esp32c6, SDIO transport, capabilities equal to the shipped 0xd, `CONFIG_APP_REPRODUCIBLE_BUILD=y`;
  - the slave's own committed `dependencies.lock`;
  - a README that cites this spec's facts.
- **`dbt companion build <id>`** builds the image with the ESP-IDF the repo pins (Q3). Outputs go under a gitignored `build/firmware/<id>/<version>/`. The command prints the sha256 and fails if it differs from the catalogue's.

### 3. Kernel: transport and facts only (ADR 009)

- **Seam.** `hal_companion.h` declares get-info, update begin(size), write(chunk), end, activate, abort and reset. Every call returns `int` 0/-errno (ADR 001).
- **esp_hosted implementation.** `hal_companion_hosted.c`, next to `hal_wifi_hosted.c`, implements it over `esp_hosted_slave_ota_*`. Activate is skipped on a running slave < 2.6.0, following `main.c:193-224`.
- **Driver.** `drivers/companion/drv_companion.c` self-registers (`DUNEOS_DRIVER_REGISTER`) and exposes `/dev/companion<N>`, one per declared entry, with these semantics:
  - `ioctl(COMPANION_GET_INFO)` returns id, chip, role, backend, running version (exact patch when readable, else "unreadable"), pinned version, update state and recovery class.
  - `ioctl(COMPANION_UPDATE_BEGIN)`, then `write()` chunks, then `ioctl(COMPANION_UPDATE_END)`, `ioctl(COMPANION_UPDATE_ACTIVATE)`, and `ioctl(COMPANION_UPDATE_ABORT)`.
  - One updating opener at a time; a second gets `-EBUSY`.
  - Each RPC runs inside its own `liveness_guard` section with a named budget (BRICK-01). A hung companion yields `-ETIMEDOUT`, never a blocked task.
- **Boot log.** The existing boot log line is extended with the pinned version and one verdict word: `match`, `update-available`, `newer-than-pinned` or `unreadable`.
- **Permission.** A new bit `DUNEOS_PERM_FIRMWARE` (bit 13) gates the node. It gets a `dev_node_perm()` row, an ADR 047 table row and a `test_dev_nodes` row. The row and the driver compile only when `CONFIG_DUNEOS_DRV_COMPANION` is set (Q4).

### 4. Userspace: policy

`apps/system/bin/fwupd` (one bin) provides:

**`fwupd list`.** One line per companion: id, chip, running, pinned, catalogue image present/absent/hash-bad, recovery class, verdict.

**`fwupd check`.** A one-shot that publishes the same data as `/tmp/companions` for other readers. It is started once from the Guition `init.yaml` with `restart: never`.

**`fwupd apply <id> [--dry-run] [--yes] [--force --reason "<text>"]`.**

1. Resolve the image:
   - the catalogue `/lib/firmware/catalogue.json` and image `/lib/firmware/<id>-<version>.bin` on flash first;
   - then `/sd/lib/firmware/…`.
2. Verify before anything is sent:
   - sha256 equals the catalogue entry;
   - image header chip id equals the declared chip (`esp_image_header_t.chip_id`, ESP32-C6 = 0x0D);
   - the `esp_app_desc_t` version string equals the catalogue version;
   - size ≤ the slot size the catalogue records (Q7).
3. Refuse, each with its own message and a distinct non-zero exit:
   - wrong chip;
   - hash mismatch;
   - image version ≠ pinned;
   - running version > pinned (a downgrade) without `--force --reason`;
   - running version == pinned ("nothing to do");
   - running version < `min_running_version`;
   - `recovery: none` without `--force --reason`;
   - battery below the threshold or unreadable on a board that declares a battery (Q8);
   - no confirmation: an interactive `yes` typed on the console, or `--yes` from the PC flow, which itself only follows an interactive confirmation on the PC.
4. Every forced apply writes its reason, with time, ids and versions, to `/sd/var/log/fwupd.log` when an SD card is present, and always to klog.
5. Stop `wifi_daemon` for the duration (Q9).
6. Stream the image, re-hashing what is sent and aborting before END on a mismatch.
7. END, then ACTIVATE where supported.
8. Reboot the board (the host restarts, like `main.c:218-223`).
9. On the next boot, `fwupd check` compares the running version with the target and logs `fwupd: c6 updated 2.3.x -> 2.11.7` or `fwupd: c6 update NOT effective (running …)`.

`--dry-run` performs steps 1 to 3 and the info read, sends no OTA RPC at all (not even BEGIN, because BEGIN erases the passive slot), and prints the plan.

### 5. Staging and release

- **SD.** `dbt system deploy` copies the catalogue and the images of the profile's board companions to `/sd/lib/firmware/`.
- **Flash.** On a board whose sysbin has room, `dbt system build/flash` stages them in the flash image under `/lib/firmware/` (Q5). For the Guition this is the over-USB path from the PC: it has 16 MB flash, and no MTP because USB OTG is undeclared.
- **Release.** `dbt release` adds per board:
  - the companion images;
  - a `companions` array in the release catalogue (id, version, sha256, licence, host component versions);
  - the images in the SD zip.
- **Web flasher.** The web flasher manifest gains nothing executable. The images are carried as assets, and the web flasher never flashes a companion.

### 6. PC flow

- **`dbt companion list --usb <path>`** runs `fwupd list` through `dbt shell run` and prints it.
- **`dbt companion update <id> --usb <path> [--dry-run] [--force --reason …]`** runs these steps:
  1. Checks that the board holds the catalogue image with the right hash, through `fwupd list`. If not, it says which command stages it and stops.
  2. Prints the plan and the backend's recovery class.
  3. Requires an interactive confirmation on the PC: the user types the companion id. There is no `--yes` bypass on the PC side.
  4. Runs `fwupd apply <id> --yes`.
  5. Waits for the reboot and the prompt (`dbt shell wait`).
  6. Runs `fwupd list` and exits non-zero unless running == target.

### 7. Version drift guard

`tools/dbt/tests/test_companion_pins.py` reads the git index and fails when any of these drift:
- the catalogue `host_components` versus the `==` pins in `platform/esp_idf/duneos_hosted/idf_component.yml`;
- the catalogue `version` versus any `companions:` `version` in a tracked `board.yaml`;
- the recipe's pinned source version versus the host pin.

### 8. Licence and docs

- **Licence.** `LICENSES/Apache-2.0.txt` and a `NOTICE` section for the esp_hosted slave image (Espressif copyright, source URL, tag/commit, and a statement that the image links ESP-IDF and Espressif's binary radio libraries). `dbt release` copies the notice next to every image.
- **ADR.** A new ADR, "Companion firmware", records:
  - the model (declaration, catalogue, kernel transport / userspace policy);
  - the source-vs-blob vendoring rule;
  - the per-backend recovery classes and the forced-apply rule;
  - the interfaces of the next backends.
- **Product docs.** `docs/dev/` (adding a backend) and `docs/user/` (updating a companion; the C6 JP1 recovery). Per `test_wiki_is_product_docs.py`, these carry no ticket IDs.
- **Tracking.** ROADMAP, CHANGELOG, and a port-inventory row for every new file.

## Acceptance criteria

### Sources and design

- [ ] **AC1 — The 2.3.x slave behaviour is cited before the backend is written.**
  - The spec's roadmap record (or `firmware/esp_hosted_slave_c6/README.md`) quotes, with `file:line` at esp-hosted-mcu tag `v2.3.2` (or the 2.3.x tag matching the bench version read in R2):
    - the RPC IDs of OTA begin/write/end;
    - whether `Req_OTAActivate` exists;
    - what the `OTA_END` handler does after `esp_ota_end()`: whether it sets the boot partition and whether it reboots.
  - `hal_companion_hosted.c` implements exactly what the quote says.
  - If the IDs differ from 272-274, the Builder stops and reports instead of writing a compatibility shim.
- [ ] **AC2 — Board declaration.**
  - `boards/guition-jc4880p443c/board.yaml` has a `companions:` list with one entry: `id: c6`, `chip: esp32c6`, `role: radio`, `transport: wifi`, `update: esp_hosted_ota`, `image: esp_hosted_slave_c6_sdio`, `version: 2.11.7`.
  - Each line has a `# source:` comment, and `test_board_facts_cited.py` passes.
  - New `tools/dbt/tests/test_bspgen_companions.py` regenerates the Guition into `tmp_path` and asserts `CONFIG_DUNEOS_DRV_COMPANION=y` in `sdkconfig.board`, plus `DUNEOS_HAS_COMPANIONS 1` and the id, chip, backend and pinned-version macros in `board_config.h` and `board.h`.
  - Regenerating `m5stack-cardputer` and `lilygo-t-embed-cc1101` emits none of them.
- [ ] **AC3 — Declaration refusals.** The same test asserts that bspgen exits non-zero and names the key for each of these:
  - `wifi.transport: esp_hosted_sdio` without a companion entry;
  - an unknown `update` backend;
  - an `image` absent from `firmware/catalogue.yaml`;
  - a `version` differing from the catalogue;
  - a duplicate `id`;
  - a `transport` naming a block the board does not declare.
  - `test_bspgen_unknown_keys.py` passes.
- [ ] **AC4 — Catalogue schema.**
  - `firmware/catalogue.yaml` exists with the C6 entry, carrying every field listed in Scope §2, `licence: Apache-2.0` and `recovery: physical`.
  - It also carries two interface-only entries, marked `status: planned` and with no image:
    - `stm32wb_ble_stack` (`backend: st_fus`, `source.kind: blob`, `licence: LicenseRef-ST-SLA0048`, `recovery: automatic`);
    - `esp_uart_rom` (`backend: esp_rom_uart`, `recovery: automatic`).
  - New `tools/dbt/tests/test_firmware_catalogue.py` validates the schema and fails when:
    - a `kind: build` entry has no recipe directory;
    - a `kind: blob` entry has a non-empty image path inside the repo (a blob is never vendored);
    - `sha256` is not 64 hex characters on a non-planned entry;
    - `recovery` is outside the three values.
- [ ] **AC5 — Host/slave drift.**
  - `tools/dbt/tests/test_companion_pins.py` exists and passes on the tree.
  - It has three negative cases, each building a modified copy in `tmp_path` and failing on it:
    - (a) the host pin changes to `==2.11.8` while the catalogue stays at 2.11.7;
    - (b) a board's `companions[].version` changes;
    - (c) the recipe's source version changes.
  - The test reads tracked content from the git index, per the CLAUDE.md lesson.

### Build

- [ ] **AC6 — Reproducible C6 image.**
  - `python3 tools/dbt.py companion build esp_hosted_slave_c6_sdio` succeeds from a clean `build/firmware/`.
  - It prints `sha256 <hex>` equal to the catalogue's.
  - A second clean build prints the same hash.
  - The image header byte `chip_id` is 0x0D.
  - The embedded `esp_app_desc_t.version` is `2.11.7`.
  - The PR records both hashes, the ESP-IDF version used and the image size.
  - The size must be ≤ 1920 KiB, the upstream C6 slot (`partitions.esp32c6.csv:6-7`). The on-device slot is checked in R3.
- [ ] **AC7 — Kernel and apps build.**
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `guition-jc4880p443c`, `m5stack-cardputer` and `lilygo-t-embed-cc1101`.
  - `python3 tools/dbt.py buildall` passes. `fwupd` builds for the Guition.
  - `dbt build`'s symbol and permission check accepts `fwupd` with the permissions it declares: FIRMWARE, FS_READ, and FS_WRITE for the log. If it reads `/tmp/battery`, nothing else is needed.

### Kernel

- [ ] **AC8 — Host C test of the companion driver**, in `make -C tests/host test`, with a fake `hal_companion`:
  - (a) GET_INFO reports pinned and running versions and the verdict for running < / == / > pinned, and for an unreadable version;
  - (b) a second updating open returns `-EBUSY`;
  - (c) write before BEGIN, END before any write, and ACTIVATE before a successful END each return `-EINVAL` and send nothing;
  - (d) a fake that never answers makes each call return `-ETIMEDOUT` within its named liveness budget, with no abort;
  - (e) ACTIVATE is not forwarded when the running version is < 2.6.0, and is forwarded when it is ≥ 2.6.0;
  - (f) ABORT after a partial write leaves the state idle and never sends END.
- [ ] **AC9 — Permission.**
  - `DUNEOS_PERM_FIRMWARE` is defined in `abi.h` with a comment line.
  - `dev_node_perm()` maps `companion<N>` to it under `CONFIG_DUNEOS_DRV_COMPANION`.
  - `tests/host/test_fs_perm.c` `test_dev_nodes` covers it, and `test_devfs_rows.py` passes.
  - A host test proves that an app without the bit gets `EACCES` on open.
  - The manifest permission token `FIRMWARE` is accepted by dbt's manifest parser and by `symcheck`.

### Userspace

- [ ] **AC10 — `fwupd` policy host test.** New host C tests cover the decision logic, separated from I/O. Each refusal of Scope §4 step 3 yields its own exit code and message:
  - wrong chip id;
  - sha256 mismatch;
  - app-desc version ≠ pinned;
  - image larger than the recorded slot;
  - downgrade without force;
  - equal version;
  - running < `min_running_version`;
  - `recovery: none` without force;
  - battery below the threshold or unreadable on a battery board;
  - no confirmation.

  Further cases:
  - `--force` without `--reason` is refused.
  - `--force --reason` lifts only the downgrade and `recovery: none` refusals, never chip, hash or size.
  - `--dry-run` issues zero calls to BEGIN/WRITE/END/ACTIVATE on the fake (call counter asserted 0).
- [ ] **AC11 — Hash during streaming.** A host test feeds an image that changes between verification and streaming. `fwupd` sends ABORT, never END, and exits non-zero.

### Staging, release, PC flow

- [ ] **AC12 — Staging.**
  - New pytest `tools/dbt/tests/test_companion_staging.py` builds a fake image fixture (with its board record, per the CLAUDE.md lesson) and checks:
    - (a) `system deploy` to a temporary SD directory writes `lib/firmware/catalogue.json` and `lib/firmware/esp_hosted_slave_c6_sdio-2.11.7.bin` for a Guition profile, and nothing for a CardPuter profile;
    - (b) the Guition sysbin staging includes them, and `dbt system size` still passes for the Guition profile;
    - (c) a staged image whose hash differs from the catalogue is refused by the staging step.
  - The test enters through `dbt.cli.main()`, never `tools/dbt.py`.
- [ ] **AC13 — Release.**
  - The release unit tests (existing file or a new one) assert that for a Guition profile `dbt release` packages:
    - the image;
    - its `NOTICE`;
    - a `companions` entry with id, version, sha256, licence and `host_components`.
  - The CardPuter and T-Embed release outputs (manifest JSON, SD zip listing, `SHA256SUMS`) are unchanged against a fixture taken before the change.
- [ ] **AC14 — PC flow.**
  - `dbt companion list` and `dbt companion update` exist (`--help` lists them).
  - A pytest with a fake shell transport proves that:
    - `update` without the typed id confirmation sends nothing to the board;
    - `--dry-run` sends only `fwupd apply c6 --dry-run`;
    - a post-reboot `fwupd list` showing running ≠ target makes the command exit non-zero.

### Non-regression and docs

- [ ] **AC15 — Xtensa byte identity.**
  - For `m5stack-cardputer` and `lilygo-t-embed-cc1101`, the kernel ELF's loadable sections are byte-identical between the merge base and the PR head. The comparison uses `objcopy -O binary` per section, or `cmp` of `.bin` with the same version string forced. The PR records the command and its output.
  - The `.dap` of every app in both boards' default profiles is byte-identical as well.
  - The sysbin images are identical apart from nothing.
  - Any difference triggers the LEG-37 two-board run: CardPuter and T-Embed, three boots to the launcher, `ls`/`ps`/`cat`, `run test_crash` back to the prompt, no canary, end-of-stack or watchdog report.
- [ ] **AC16 — Gates.** `python3 tools/dbt.py test` passes (pytest `tools/dbt/tests` and the host C suite), including `test_wiki_is_product_docs.py`, `test_esp_vfs_allowlist.py`, `test_ram02_static_ram.py` and `test_enomem_logged.py`.
- [ ] **AC17 — Docs.**
  - New ADR file `docs/adr/076-companion-firmware.md` (or the next free number; 073-075 are taken in open branches), indexed in `docs/adr/README.md`. It contains the sections Decision, Backends (esp_hosted OTA, ST FUS, ESP UART ROM) and Recovery classes.
  - `docs/user/` has a page with:
    - `fwupd list/apply`;
    - `dbt companion`;
    - the Guition C6 recovery procedure. That procedure states the JP1 pins as measured in R1, or "unverified: two sources disagree" if R1 has not run.
  - `docs/dev/` has a "Adding a companion backend" page.
  - `LICENSES/Apache-2.0.txt` and the `NOTICE` section exist.
  - ROADMAP, CHANGELOG and port-inventory rows are present (`dbt port-inventory --check` passes).

### Board run (Guition, USB 3-1)

Read-only steps first. No step plays sound (owner constraint): no buzzer, speaker or audio test, and no `/dev/dsp` use.

- [ ] **AC18 — R1, owner session, physical, nothing written.** The owner, with a 3.3 V USB-TTL adapter:
  - identifies `C6_U0RXD`, `C6_U0TXD`, `C6_IO9`, `C6_CHIP_PU` and GND on JP1 by continuity to module pads 16/17/18/74. The silkscreen alone is not enough, because the sources disagree;
  - holds `C6_IO9` low and pulses `C6_CHIP_PU`. While doing so the P4 must keep GPIO54 released: boot the P4 into a profile without `wifi_daemon`, or hold the P4 in download mode;
  - runs `esptool --chip esp32c6 chip-id`, `flash-id`, `read-flash 0x8000 0xc00 c6-pt.bin` and `read-flash 0 <flash size> c6-full-backup.bin`.

  Recorded in the spec: the JP1 pin numbers, the C6 silicon revision, the flash size, the decoded partition table (slot names and sizes), the backup's sha256, and where the backup is kept (outside the repo).

  **Without a verified backup, the real update (R6) does not run.**
- [ ] **AC19 — R2, headless.**
  - After `dbt flash kernel` and `dbt system flash` with the Guition profile, the boot klog contains `companion esp32c6: esp_hosted slave 2.3.<p>, host component 2.11.7, pinned 2.11.7: update-available` (or `unreadable`, recorded verbatim).
  - `fwupd list` prints the c6 line with catalogue image present and hash OK.
  - No panic, assert, canary, end-of-stack or watchdog report occurs.
- [ ] **AC20 — R3, headless, dry-run.**
  - `python3 tools/dbt.py companion update c6 --usb 3-1 --dry-run` exits 0 and prints the plan.
  - The klog shows no OTA RPC.
  - `fwupd apply c6` with a deliberately corrupted copy of the image on the SD prints the hash refusal.
  - The image size is ≤ the passive slot size read in R1; if not, the Builder stops and reports.
- [ ] **AC21 — R4, refusal paths on the device.** All of these are refused with their messages and send no RPC:
  - `fwupd apply c6` with no confirmation;
  - an image built for another chip (the CardPuter's ESP32-S3 slave build, or any S3 app image renamed);
  - `--force` without `--reason`.

## Owner gate (real update)

R6 to R8 run only when the owner writes here `OK to update the Guition C6: <date>, backup sha256 <hex> verified`.

- **R6.** `python3 tools/dbt.py companion update c6 --usb 3-1` with the typed confirmation. The transfer time and every klog line of the update are recorded.
- **R7.** After the automatic reboot:
  - the klog shows `esp_hosted slave 2.11.7 … match` and no `Version mismatch` warning;
  - `iw scan` returns access points;
  - `iw status` and DHCP work as in PORT-P4-05;
  - the C6 STA MAC is unchanged;
  - three cold boots each show the same.
- **R8.** Recovery drill, only if R7 fails:
  1. Try `fwupd apply` of the previous image, if the new slave answers.
  2. Otherwise, restore over JP1 with `esptool write-flash 0 c6-full-backup.bin`.
  3. Then R2 again.

## Out of scope

- **Hand-editing bspgen-generated files** (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`).
- **Committing `dependencies.lock`** of the kernel builds (PORT-P4-05 AC5 rule). The C6 recipe's own lock under `firmware/` is in scope.
- **Changing esp_hosted host versions**, `esp_wifi_remote`, `drv_wifi.c`, `wifi_netif.c`, `hal_wifi.h`, `symbols.c`, `api.c` and libdune exports.
- **Changing the C6 bootloader, the partition table or NVS** (OTA cannot, and JP1 writes are recovery only). Erasing the C6's stored WiFi credentials is also excluded.
- **BLE over the C6.**
- **Any companion write from the web flasher.**
- **Any Xtensa behaviour change.**
- **Later slices**, listed here and not implemented:
  - **S2 — settings row.** A row in the settings app reading `/tmp/companions` and offering apply. It is compiled only when `DUNEOS_HAS_COMPANIONS`, so Xtensa `.dap` files stay identical. It waits for Guition touch input, without which it cannot be verified on device.
  - **S3 — serial file push.** A `dbt` push of the image over the shell to a board with no flash room and no MTP.
  - **S4 — ST FUS backend.** For the Flipper Zero STM32WB BLE stack. The blob is fetched by the user after accepting SLA0048, never committed, and its hash is pinned in the catalogue. The FUS gives an automatic recovery class: the FUS survives a failed stack install.
  - **S5 — ESP UART ROM backend.** For ESP32 coprocessors wired with EN/IO0 control. The ROM bootloader cannot be bricked, so the recovery class is automatic.
  - **S6 — slave rollback.** Build the C6 slave with rollback and `mark_app_valid` after the first host RPC. This needs a bootloader update over JP1, so it is a physical, owner-only step.
  - **S7 — other companions** as boards gain them.

## Risks

- **The 2.3.x slave may differ from the 2.11.7 reading** (RPC IDs, END semantics) and lacks the 2.7.x OTA fixes. Its error codes may report success on a failed write. Mitigations:
  - AC1 makes the source citation a precondition;
  - R7 verifies by the reported version, never by RPC returns.
- **The new image may validate and boot but not answer.** Possible causes:
  - an IDF v6 app under Guition's IDF 5.5 bootloader;
  - the C6 chip revision outside the image's min/max revision;
  - SDIO configuration differing from Guition's build.

  There is no automatic rollback (Context (2)), so the only way back is JP1. R1's backup and pin check are mandatory before R6.
- **JP1 pin numbers disagree between sources.** A wrong wire could drive the P4's GPIO28/32 or the I2C bus instead of the C6. R1 requires a continuity check.
- **GPIO54 is driven by the P4 while the C6 is in download mode.** The P4 can pull `C6_CHIP_PU` and fight the adapter. R1 requires a P4 state that releases it.
- **Image larger than Guition's slot** (unknown table). Begin or write would fail cleanly, and size is checked in R3.
- **The slave's registry dependencies** (iperf, wifi-cmd, mqtt) change the image if unlocked. A committed lock plus `CONFIG_APP_REPRODUCIBLE_BUILD` and AC6's double build address it. Bit-for-bit reproducibility across machines is not guaranteed by ESP-IDF; see Q1.
- **RAM.**
  - Kernel: one driver, small static state, and transfers in chunks of at most 1500 B. No buffer may be sized from file content (MEM-01).
  - `fwupd` is a short-lived bin. Its RAM is recorded by `dbt system size`.
- **Flash.** About 1-1.5 MB of sysbin on the Guition (16 MB flash) and 0 on Xtensa (AC15). The Guition `system size` gate must still pass.
- **ABI.** A new permission bit only. abi.h:8-12 does not require a bump for a bit without a new export (Q4).
- **Licence.** The distributed image links Espressif binary radio libraries. The NOTICE must say so, and the release must carry it.
- **BRICK-01 lessons.** Every wait on the companion is bounded and guarded per operation, never per whole update. A forced apply on a `recovery: none` backend is recorded.
- **Stored credentials on the C6** (PORT-P4-05 trap 3) survive the OTA in its NVS. This is expected, and documented in the user page.

## Open questions

- Q1 — How the C6 slave is vendored:
  - (a) Build from the same pinned registry package as the host (`espressif/esp_hosted==2.11.7`, checksum-verified by the component manager), with a recipe and expected hash in `firmware/`.
  - (b) A `third_party/esp-hosted-mcu` submodule at commit `f8cb41c2…`.
  - (c) A pinned prebuilt binary (Guition's, or ESPHome's `esp-hosted-firmware` manifest, cited at agillis `jc4880p443.yaml:56-62`) with its hash.

  Default: (a), with the released binary as the hash authority. Host and slave then come from one package with one pin, so drift is impossible by construction and AC5 checks it. It keeps the third_party/ rule (pure C only, CLAUDE.md "Third-party library strategy") intact, needs no `--recursive` clone, and keeps Apache source rebuildable. The released image's sha256 is the catalogue value. If two machines produce different hashes, the release build is authoritative and `companion build` warns instead of failing. This differs from the BLE blob, which follows (c)-like handling without vendoring.
- Q2 — Target slave version:
  - (a) Equal to the host, 2.11.7.
  - (b) The newest slave compatible with host 2.11.7.

  Default: (a). The transport check compares major.minor (`transport_drv.c:604-608`), and one pin is the simplest invariant.
- Q3 — ESP-IDF used to build the slave:
  - (a) The repo's pinned v6.0.1.
  - (b) v5.5.x, matching Guition's factory C6 image.

  Default: (a). dbt manages one IDF, and the 2.11.7 slave already targets IDF ≥ 6.0 (`slave/main/idf_component.yml:7-17`). The bootloader-compatibility risk is covered by R1's backup. If R7 fails on boot, (b) becomes the follow-up.
- Q4 — Permission and ABI:
  - (a) A new bit `DUNEOS_PERM_FIRMWARE`, no ABI bump.
  - (b) A new bit with a bump to 11 / 0.11.0.
  - (c) Reuse an existing bit.

  Default: (a). abi.h:8-12 lists layout and calling-convention changes only, and v6 bumped for its new export, not its bit. A bump would change the version string on every Xtensa kernel and break AC15. The `fs_perm.c` row compiles only under `CONFIG_DUNEOS_DRV_COMPANION`.
- Q5 — Where the image is staged on the Guition:
  - (a) The flash sysbin `/lib/firmware/` plus the SD.
  - (b) The SD only.

  Default: (a) for boards whose sysbin has room, (b) elsewhere. The Guition has no MTP (USB OTG undeclared), so `dbt system flash` is its only over-USB path. The flash-minimal rule (ASSETS-01) is about display assets, and this image is the board's own radio firmware.
- Q6 — Device paths:
  - (a) `/lib/firmware/` and `/sd/lib/firmware/`.
  - (b) `/share/firmware/`.

  Default: (a), the conventional Linux location.
- Q7 — The slot size `fwupd` checks against: the catalogue's slot size per board.
  - Default: the catalogue records `max_size` = 1920 KiB (upstream `partitions.esp32c6.csv:6-7`). R1 replaces it with the measured Guition slot size through a board-scoped override in `companions[].max_size` in `board.yaml`, cited to the R1 read-out.
- Q8 — Battery policy on a board with no declared battery (the Guition: IP5306 left undeclared):
  - (a) Proceed, and the confirmation text says "keep the board on USB power".
  - (b) Refuse.

  Default: (a) for an undeclared battery. On a board that declares one, refuse below 30 % or when `/tmp/battery` is unreadable.
- Q9 — WiFi during the update:
  - (a) `fwupd` stops `wifi_daemon` before BEGIN; the reboot restarts it.
  - (b) Leave it running.

  Default: (a). It removes concurrent RPC traffic during the C6's flash writes, and the board reboots anyway.
- Q10 — Exact running version when `esp_hosted_get_coprocessor_fwversion()` (RPC 350, `esp_hosted_rpc.proto:193`) is not answered by a 2.3.x slave:
  - (a) Report `unreadable` and allow an apply that is confirmed but not forced.
  - (b) Take the version from the bootup TLV (`transport_drv.c:763-769`) through a host-component hook.

  Default: (a). The `Version mismatch` line already proves < 2.11, and it avoids patching the managed component. R2 records which case the board shows.
- Q11 — Boot-time check service:
  - (a) A one-shot `fwupd check` in the Guition `init.yaml`.
  - (b) A resident daemon.

  Default: (a). No resident RAM is needed for a fact that changes only at update time.

