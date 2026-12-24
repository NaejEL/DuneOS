# SPEC — IDF-611-01: DuneOS moves from ESP-IDF v6.0.1 to v6.1.1

Status: APPROVED
Blocking questions: none
Files scope: specs/SPEC-idf-611-01.md, sdkconfig.defaults, dependencies.lock, third_party/DEPENDENCIES.yaml, platform/esp_idf/**, arch/xtensa_esp32s3/hal/hal_heap_map.c, arch/xtensa_esp32s3/hal/hal_wifi_hosted.c, arch/riscv32/arch.cmake, arch/riscv32/hal/hal_dsi_display.c, kernel/duneos_kernel/src/klog.c, kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/idf_component.yml, kernel/duneos_kernel/include/duneos/socket.h, kernel/duneos_kernel/include/duneos/meminfo.h, kernel/duneos_loader/src/loader.c, tools/duneos-bspgen.py, tools/dbt/toolchain/**, tools/dbt/companion.py, tools/dbt/firmware.py, tools/dbt/kernel.py, tools/dbt/qemu.py, tools/dbt/constants.py, tools/dbt/libc_layout.json, tools/dbt/tests/**, firmware/esp_hosted_slave_c6/recipe.yaml, firmware/esp_hosted_slave_c6/README.md, tests/host/**, tests/board/idf-611-*.yaml, boards/*/ram_budget.yaml, boards/*/board.yaml, .github/workflows/ci.yml, .github/workflows/release.yml, .devcontainer/Dockerfile, .claude/agents/factory-*.md, docs/adr/008-*.md, docs/adr/016-*.md, docs/adr/039-*.md, docs/adr/060-*.md, docs/adr/062-*.md, docs/adr/072-*.md, docs/adr/076-*.md, docs/adr/078-*.md, docs/index.md, docs/dev/**, docs/user/flashing.md, docs/qemu-test-bench.md, docs/backlog.md, project/idf-6.1.1-trial.md, project/net-ram-ledger.md, project/wifi-blob-inventory.md, project/port-inventory.md, project/roadmap/**, README.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md, NOTICE, .knowledge/**, tests/board/**, project/**
Depends on: `train/2026-12-24` merged, with its board runs recorded (they are the 6.0.1 baseline). HAL-LL-01 comes after this spec.
Delivered when: the verifier approves AC1 to AC18 AND, before merge, the orchestrator's headless campaign AC19 to AC25 passes on the CardPuter, T-Embed, M5Stack Core and Guition (LEG-37). The building cycle touches no board and never calls esptool.

Not in scope: apps/**, sdk/**, libdune/**, `DUNEOS_ABI_VERSION`, every bspgen-generated file, the catalogue image in `firmware/catalogue.yaml`.

## Context

The owner decided on 2026-12-24 to upgrade before the drivers move to the LL headers. v6.1.1 is commit 051e4c4e; v6.0.1 is 8c19b156. The trial (`project/idf-6.1.1-trial.md`) built everything except the ESP32-P4 and ran nothing. Paths below are under `components/` of v6.1.1 unless they are DuneOS files.

### 1. What DuneOS relies on, ranked by "compiles but behaves differently"

| # | DuneOS | What changed | What to do |
| --- | --- | --- | --- |
| 1 | Console output on the M5Stack Core, Guition and QEMU. Their ESP-IDF log goes through libc's stdout. | `esp_stdio/stdio_vfs.c` calls the console driver directly instead of opening the device first, and `esp_libc/src/picolibc/picolibc_init.c` opens three streams. stdin, stdout and stderr become fds 0, 1 and 2 (fd 0 was the device, 1 stdin, 2 stdout and stderr). `captured_stdout.c` puts `/dev/shellpipe` on fd 1 at the first command. Kernel errors would then vanish from the console, or land inside a command's output. The CardPuter and T-Embed send logs to USB, so only their early boot is concerned. | Edit: the console log must not use fds 0 to 2 (AC6). ADR 016 states the old layout. |
| 2 | Guition display, `hal_dsi_display.c` | `on_refresh_done` is now an alias of `on_frame_buf_complete`, called when the frame's DMA ends. The VSYNC interrupt is enabled only for the new `on_vsync` (`esp_lcd/dsi/esp_lcd_panel_dpi.c`). It builds with a deprecation warning, and the page flip waits on a different event. | Edit: use `on_vsync` (AC7) |
| 3 | Guition SD card and WiFi on one controller, `__wrap_sdmmc_host_init` in `hal_wifi_hosted.c` | `sdmmc_host_init()` may now be called twice, and the driver forgets a deleted controller (`esp_driver_sdmmc/legacy/src/sdmmc_host.c`). DuneOS's wrap remembers "created" for ever. After an eject with WiFi off, the next mount would find no controller. | Edit: remove the wrap or make it follow the driver (AC8) |
| 4 | Guition WiFi: managed `esp_wifi_remote` 1.6.5 | ESP-IDF now contains the same code (`esp_wifi/remote/`, version 1.3.2) and compiles it for the P4: `esp_wifi_init()` and the rest, the weak stubs, and the `SLAVE_IDF_TARGET_*`, `WIFI_RMT_*` and `ESP_WIFI_REMOTE_*` options bspgen emits. Expect duplicate symbols, or silently the wrong copy. | Settle first (AC9, Q3) |
| 5 | `MemMinFree` on the CardPuter (`osal_freertos.c:653`) | A region added after start now counts 0 in the lowest-free figure (`heap/heap_caps_init.c`). `hal_heap_map.c` adds its 32 KB there, so the figure drops by up to 32 KB with no RAM lost. | Document; do not compare it across versions (Q5) |
| 6 | FAT on SD | `CONFIG_FATFS_ALLOC_PREFER_ALIGNED_WORK_BUFFERS` defaults to `y` on all three chips: name buffers prefer DMA-capable internal RAM, which costs internal RAM on PSRAM boards. FatFs goes from 0.15 to 0.16. | **Corrected in review, 2026-12-24:** on a PSRAM board it is the other way round. 6.1's `ff_memalloc()` honours `CONFIG_FATFS_ALLOC_PREFER_EXTRAM` only when this option is on, so `n` moves the buffers from PSRAM to internal RAM. `y` with PSRAM, `n` without (Q6); AC22 |
| 7 | `hal_heap_map.c` (RAM-05) | The version guard refuses 6.1.1. Re-read for this spec: `memory_layout.c` for the S3 and ESP32 is identical, an added region is still first in the list, and the `soc.h` constants are the same. One change: the "stack is in internal RAM" assertion before a flash write now exists only with `CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM` (`spi_flash/cache_utils.c`), so boards without PSRAM lose that safety net. | Edit the guard, its text and `test_ram05_heap_map.py` |
| 8 | Interrupt watchdog | The default timeout goes from 300 to 800 ms when PSRAM is on (T-Embed, Guition). | Accept, record (Q7) |
| 9 | Flash writes | New lock order in `spi_flash_os_func_app.c`. DuneOS maps no flash itself. | AC22 only |
| 10 | IRAM placement (RAM-02, RAM-04) | Changed linker fragments in `spi_flash`, `esp_hw_support`, `esp_pm` and `esp_psram`; new ones for systimer and regi2c. The octal PSRAM driver file is now in IRAM (T-Embed). The code addresses are all relinked. | Redo ADR 008's audit (AC10) |
| 11 | WiFi adapter version in `DEPENDENCIES.yaml` | 0x8 becomes 0x9. On the S3 and ESP32 two members are renamed and none is added. | Edit the manifest; `dbt deps --check` refuses until then |
| 12 | `idf.py flash` | It now writes only the regions that differ from the last flashed build ("fast reflash"). A shared build directory and several boards make that unsafe. | Edit: always a full flash (AC4) |
| 13 | `bus_lock`, SD host, I2C, RMT, PCNT, I2S, UART | Internal rewrites behind unchanged public calls. The largest is `i2s_common.c`. | Campaign |

**Read and unchanged, or needing no edit:**
- The four VFS and lwIP `--wrap` points still exist. ESP-IDF still registers the same 3 or 4 console devices, so `CONFIG_VFS_MAX_COUNT=4` holds.
- `TCP_SNDLOWAT=0` is still honoured. `ieee80211_raw_frame_sanity_check` is still in the blob for `-zmuldefs`. TinyUSB is pinned, so its two wraps are untouched.
- `esp_vfs_lwip_sockets_register`, `wifi_blob_trace.c`'s NVS and event functions, `panic_internal.h`, `task_wdt.c`, `esp_clk.h` and the RTC registers used by `drv_usb.c` are the same.
- `hal_exec_ram.c` uses `_iram_end`, which still exists; only its value moves.
- Every `CONFIG_*` DuneOS sets still exists. `ESP_SYSTEM_MEMPROT_FEATURE` still works as an alias. The new name `ESP_SYSTEM_MEMPROT` exists in both versions, so the trial's remark that renaming would break 6.0.1 was wrong.
- FreeRTOS's `tasks.c`, `queue.c`, `timers.c`, `event_groups.c`, `stream_buffer.c` and `list.c` are byte-identical. GCC (15.2.0) and PicoLibc (1.8.10) are the same.

### 2. Gains and losses

**Fixes in code DuneOS runs:**
- **SPI bus lock:** a device waits until another device's interrupt transfer has really finished (`esp_hw_support/spi_bus_lock.c`). The display and SD card share this bus on the T-Embed.
- **SD over SPI:** a bad response length no longer underflows a size (`sdspi_host.c`). **All SD:** waiting for a busy card no longer floods the bus with status commands (`sdmmc_common.c`).
- **SDMMC (Guition):** races between two slots are closed, and stray interrupts are handled.
- **Access point:** the DHCP server checks option lengths and packet size, and answers DHCPINFORM (`dhcpserver.c`). **lwIP:** a TCP segment-length underflow is fixed (`tcp_in.c`); semaphores and mailboxes are single blocks, which fragments the heap less.
- **esp_timer** start, stop and alarm races; **I2C** bus recovery and a missed task switch; **RMT** stale "done" events; **ADC** timeout reported as an error; **UART** `select` list bug; **NVS** cleanup after a failed write.
- **USB on the S3:** the PHY keeps its clock source on in low-power modes.
- **WiFi task stack:** its size is now a field of `wifi_init_config_t`, a RAM lever that did not exist. The default rule is the same as before.
- **P4:** DSI underrun reporting covers the whole frame, and clipped draws are correct.
- Longer support, and the base HAL-LL-01 wants.

**What gets worse:**
- About 33 KB more flash per kernel.
- One more static stdio buffer, and larger blob tables (section 3).
- `CONFIG_FREERTOS_SMP` is offered on the plain ESP32 only. ADR 078's trial on the S3 boards is no longer possible.
- The lost stack assertion (row 7), and a longer interrupt watchdog on PSRAM boards.

**Not found:** any release note or changelog. The tree has three short 6.1 migration pages (Bluetooth, peripherals, tools). What Espressif fixed inside the WiFi, PHY and coexistence blobs is unknown.

### 3. RAM

Read from the libraries and sources; no image was measured:
- **All boards:** `stderr` gets its own 128 B buffer and stream object, about 0.2 KB.
- **WiFi blob static data:** +502 B on the S3. On the ESP32 +502 to +1354 B, depending on whether an unused WiFi-Aware table is linked.
- **IRAM:** small moves in both directions. On the S3 IRAM is heap. On the M5Stack Core it is the exec pool (74320 B, of which 48080 B are kept for the largest app).
- **CardPuter exec pool:** its size is fixed and the apps do not change, so it should not move. It has no slack, so AC16 checks that.

### 4. The companion ESP32-C6

- **The link does not depend on ESP-IDF's version.** The host side is `esp_hosted` 2.11.7, which stays pinned. The last record (2026-12-19) shows the C6 running 2.3.2, which this host already talks to. A 6.1.1 host is therefore expected to work without reflashing. Rows 3 and 4 are the risk, and both are on the P4 side.
- **To watch:** the host's WiFi settings gain feature bits and three fields the C6 firmware does not know. AC21 is the proof.
- **The companion image stays built with 6.0.1.** Its lock file and catalogue hash record that. Today `dbt companion build` takes the repository's ESP-IDF, so after the upgrade it would produce another image.

### 5. Work in progress on 6.0.1

| Work | What still holds | What changes |
| --- | --- | --- |
| **PORT-P4-11** | `usb_phy.c` still never selects PHY 0, still sets the drive strength of GPIO26/27, and still takes the high-speed PHY unless full speed is asked. `esp_restart()` on the P4 still resets only the CPUs. The console slot count is the same. | Line references. Its "S3 kernels unchanged" check needs a 6.1.1 base. Its mode B console inherits row 1. USB-Serial-JTAG writes now set `EIO` when unplugged. |
| **OSAL-05B** | The FreeRTOS core is byte-identical, so its contract and delete rules hold. | The `FREERTOS_SMP` trial item becomes "plain ESP32 only". |
| **WIFI-BLOB 03 to 05** | The table has the same member count on the S3 and ESP32. | AC11 must assert 0x9. Members `_wifi_apb80m_*` become `_wifi_pm_sleep_lock_*`. `esp_phy_modem_init/deinit` take an argument. The stack size field must be filled. The S3 calibration version changes. Stage 01's RAM baseline is re-recorded. |
| **HAL-LL-01** | Its inventory. | Its guard and LEDC work target 6.1.1 from the start. |

## Scope

1. **Version and tooling.** dbt accepts 6.1.x only. It finds and activates a normal Espressif install. QEMU, CI, release and the dev container move to 6.1.1.
2. **Adaptations.** Rows 1 to 4, 6, 7, 11 and 12, and the audit of row 10.
3. **Companion.** Its build is tied to its own ESP-IDF version.
4. **RAM.** Static and measured comparison per board, with the rule of AC16.
5. **Records.** Manifest, lock, ledgers, ADR addenda, documentation.
6. **Board campaign and rollback**, by the orchestrator.

## Acceptance criteria

### Tooling
- [ ] AC1 — **Version gate.** dbt accepts 6.1.x and refuses 6.0.x and 6.2.x. The message names v6.1.1 and the version found. Pytests cover the three cases with trees built in `tmp_path`. `version()` returns `v6.1.x`.
- [ ] AC2 — **Activation.** With no `export.sh` sourced, `dbt flash kernel --build-only` works for (a) a git clone plus `install.sh`, with tools in `~/.espressif` or in `IDF_TOOLS_PATH`, and (b) the installer layout with an `activate_idf_*.sh` script. dbt never uses the activation script of another version; today it falls back to the newest script it finds. Pytests cover each layout and the refusal. Nothing outside the repository is written.
- [ ] AC3 — **Old build directories.** Over a `build-<board>/` configured with 6.0.1, the build either works or stops with one message naming the directory to remove.
- [ ] AC4 — **Full flash.** The command dbt builds for `idf.py flash` includes `--all`. A pytest checks the arguments.
- [ ] AC5 — **CI and QEMU.**
  - Every `container:` in `ci.yml` and `release.yml`, the dev container and `test_release_workflow.py` name `v6.1.1`.
  - `QEMU_TOOL_VERSION` equals the version in the tree's `tools.json` (`esp_develop_9.2.2_20260417`), and `docs/qemu-test-bench.md` says the same.
  - `python3 tools/dbt.py test --qemu` passes for both QEMU boards.
  - The release image and web-flasher manifest tests pass unchanged. `dbt release` completes for each release profile.

### Adaptations
- [ ] AC6 — **Console log.** After any number of shell commands, a kernel error reaches the board's console and never a command's output.
  - A host test models the 6.1.1 order (fds 0, 1, 2 opened on `/dev/console`), then the first bind, then a log line written by another task and by the child's own task. It fails against the unmodified behaviour.
  - `test_captured_stdout`, `test_vfs_fdtable` and the other fd tests pass.
  - ADR 016 and 062, and the comments in `duneos-bspgen.py` and `test_bspgen_uart.py`, describe the new layout.
- [ ] AC7 — **DSI.** `hal_dsi_display.c` registers `on_vsync` and names neither `on_refresh_done` nor `on_frame_buf_complete`. The Guition kernel builds with no deprecation warning.
- [ ] AC8 — **SDMMC controller.** No DuneOS flag can say "created" after the driver deleted the controller. The PR shows the two sequences, SD first and WiFi first, each followed by an eject and a mount.
- [ ] AC9 — **One `esp_wifi_remote`.** The Guition's link map has exactly one definition of `esp_wifi_init`, `esp_wifi_remote_init` and `esp_wifi_internal_tx`, and the PR names the archive of each. The strong implementation comes from `esp_hosted`, not from a weak stub. `esp_hosted` stays at 2.11.7. The resolved `WIFI_RMT_*` buffer values equal those bspgen asks for.
- [ ] AC10 — **IRAM audit.** ADR 008 has a 6.1.1 addendum. It lists every linked handler registered with `ESP_INTR_FLAG_IRAM` and shows that none reaches the heap, the ring-buffer ISR functions, the I2C or GDMA handlers, or libc locks. `test_ram02_static_ram.py` and `test_ram04_iram.py` pass.
- [ ] AC11 — **Heap map.** The guard in `hal_heap_map.c` requires 6.1.1 and its text names the files to re-read. `test_ram05_heap_map.py` checks the new version. ADR 008 records the lost stack assertion.
- [ ] AC12 — **Kconfig.** The PR has one table per kernel board of every line that differs between the 6.0.1 and 6.1.1 `sdkconfig`, new symbols included, each marked "no effect", "accepted" or "set by DuneOS". `CONFIG_FATFS_ALLOC_PREFER_ALIGNED_WORK_BUFFERS` is `n` in `sdkconfig.defaults` and `y` from bspgen on every board with PSRAM, so that `ff_memalloc()` places its buffers as on 6.0.1 on each (corrected in review, 2026-12-24); the four bench boards show it in a disassembly. `sdkconfig.defaults` sets `CONFIG_ESP_WIFI_ENABLE_WPA3_OWE_SOFTAP=n`. bspgen emits `CONFIG_ESP_SYSTEM_MEMPROT=n`, and every S3 board resolves it to "not set".
- [ ] AC13 — **Pins.**
  - `DEPENDENCIES.yaml` records the esp-idf, lwIP, mbedTLS (4.1.1), FreeRTOS, WiFi, PHY, coexistence and wpa_supplicant commits of v6.1.1, and adapter 0x9. `dbt deps --check` exits 0.
  - `dependencies.lock` differs only by its `idf` version, and by AC9's choice if it changes a component. It keeps the target it has today.
  - The PR lists the PHY component versions resolved for the plain ESP32, which that lock does not cover.
- [ ] AC14 — **Companion.** `recipe.yaml` names its ESP-IDF version, 6.0.1. `dbt companion build` refuses another version before fetching anything, and says which is needed. Pytests cover the match and the refusal. `catalogue.yaml` and the firmware's `dependencies.lock` are unchanged.

### Builds and RAM
- [ ] AC15 — **Builds.** `dbt flash kernel --build-only` passes with no new compiler warning for every board in `boards/`, the P4, C3 and plain ESP32 included. `dbt buildall`, `dbt test` and `dbt libc-layout --check` pass. The ABI stays 21. Every `.dap` has the same SHA-256 as on the base commit, or the difference is explained.
- [ ] AC16 — **Static RAM.** `project/net-ram-ledger.md` has a before/after table for the four bench boards: DRAM, IRAM, flash image, partition fill, and the Core's exec pool computed from `_iram_end`. Before is the base commit on 6.0.1, after is this branch.
  - Every difference of 64 B or more is attributed to an archive or object.
  - **Rule:** no unexplained loss. A loss above 1 KB of internal RAM on the CardPuter or the M5Stack Core goes to the owner before merge.
  - `dbt system size` passes for every profile and `dbt ram-ledger static --check` passes. A budget value is changed only with its cause in the ledger.
  - The CardPuter's exec pool use by the boot set does not grow. The Core still holds its 48080 B extent.
- [ ] AC17 — **Recovery list.** If AC16 or AC20 shows a loss, the ledger prices, in this order: options that came with 6.1 and that DuneOS does not use; the separate `stderr` buffer; the WiFi task stack, only with a measured high-water mark; blob tables that are linked but unused.
- [ ] AC18 — **Documentation.**
  - Every present-tense statement of the ESP-IDF version says 6.1.1: README, CLAUDE.md, NOTICE, docs, workflow comments, agent files. Dated records and measurements keep "6.0.1". The PR lists the remaining hits of `git grep "6\.0"` with the reason for each.
  - ADR 039, 072, 076 and 078 have an addendum where a fact changed, the `FREERTOS_SMP` one included. `ROADMAP.md`, `CHANGELOG.md` and the port inventory follow.
  - `docs/` pages carry no ticket ID (`test_wiki_is_product_docs.py`). The CI test floor is raised by the tests added.

### Board campaign (orchestrator, headless, transcripts recorded)

Before any flash, build and keep the 6.0.1 kernel and system image of the base commit for each board. Order: **M5Stack Core, Guition, CardPuter, T-Embed**. A failure stops the next board.

- [ ] AC19 — **Boot, all boards.** Three boots each. `tests/board/smoke.yaml` passes. Boot-stack margin is at least 844 B. `klog` shows no alert and no reset record. The new peaks are in `test_main_task_stack_floor.py`.
- [ ] AC20 — **Measured RAM, all boards.** Medians of three boots, 6.0.1 against 6.1.1 with the same profile and script: `MemFree`, `MemLargest` and the exec pool figures at idle, and the two memory figures with the station connected and with the access point up. AC16's rule applies; differences up to 256 B are noise. `MemMinFree` is not compared.
- [ ] AC21 — **WiFi.**
  - Core, CardPuter and T-Embed: scan, ten disconnect/reconnect cycles, `ping` with at least 4 of 5 replies, access point started and stopped five times with a peer leasing an address, and the CardPuter to T-Embed throughput within 10 % of the recorded figures.
  - Guition: `klog` reports the same C6 version before and after, never updated. Scan, connect, `ping`, and an SD copy during the traffic pass.
  - No WiFi file is printed.
- [ ] AC22 — **Storage.** Mount, 5 MiB write and read back with matching SHA-256, eject and mount again, `ram05_flash_load` on the CardPuter, `/data` intact. The Guition does it with WiFi never started, then with WiFi up. No card is formatted unless the owner names a test card.
- [ ] AC23 — **USB.** CardPuter: the console and MTP enumerate, a 5 MiB file copies both ways with matching SHA-256, and `dbt reboot --download` followed by a kernel flash works. T-Embed: the same after its first boot.
- [ ] AC24 — **Display and other devices.** Display apps start and exit cleanly on each screen. The Guition's flip never times out and its frame rate is 60 ± 1 Hz. The backlight goes off and on through sysfs. Battery and I2C reads match. LED and IR scripts pass. After ten shell commands on the Core and Guition, a provoked kernel error appears on the console and not in a redirected command output. No sound: audio tests use the build that holds the amplifier off.
- [ ] AC25 — **Soak.** 12 hours per board with WiFi connected, periodic flash and SD writes and shell commands. No reset, and `MemFree` drifts by at most 1 KB after the first hour.
- **Condition for the T-Embed:** flashed only after the CardPuter passed AC19 to AC23 and its soak, after the `esp32s3-qemu-psram` boot, and after `dbt reboot --download` was proven on the T-Embed itself, still on 6.0.1, in the same session.

**Going back to 6.0.1.** From a worktree of the base commit, `dbt flash kernel` with the saved build, then `dbt system flash` only if AC15 found a different `.dap`.
- The partition table, LittleFS and NVS formats are the same in both versions, so `/data` and the SD card are untouched.
- The S3's radio calibration version differs (711 against 712). Each change of version makes the first WiFi start recalibrate fully and store the result again. The ESP32's calibration version is the same.
- AC23 proves the path once on the CardPuter: 6.1.1, back to 6.0.1, forward again.

## Out of scope

- LL headers, new drivers, chip sleep. DuneOS enters no light or deep sleep today, so the campaign covers only the screen.
- Raising TinyUSB, esp_tinyusb or esp_hosted. Flashing the C6.
- One lock file per target (`docs/backlog.md`).
- Tuning the WiFi task stack, unless AC17 calls for it.
- Moving the companion firmware to 6.1.

## Risks

- **Stranding the T-Embed.** It cannot be reset without opening it. The CardPuter runs the same USB code, but it has no PSRAM, a smaller flash and a different SPI layout. A failure in the octal PSRAM start would show on the T-Embed first; the QEMU PSRAM board covers it only partly.
- **The CardPuter can also need a hand** if USB does not come up. Its first flash is done when someone can reach the bench.
- **Guition WiFi may need a component decision** (Q3). It is the first thing to try, because it can stop the cycle.
- **RAM.** The known growth is close to the 1 KB limit on the Core. The associated WiFi state of the CardPuter and Core is where it would hurt.
- **An ISR reaching code moved to flash.** RAM-02 and RAM-04 audited 6.0.1 line by line. The audit is redone, and flash writes under load are the runtime check.
- **Rare faults.** Changes in the blobs and flash locking may show only after hours. The soak is a screen, not proof.
- **Merge conflicts** with every branch still on 6.0.1. Its dbt refuses a 6.1 tree and this one refuses 6.0, so each worktree needs its own `.duneos_idf`.
- **The CI image** is assumed to exist under the usual tag name.

## Open questions

- Q1 — Accept 6.1.x only, or 6.0 and 6.1 together?
  Default: 6.1.x only. The DSI callback, the adapter version and the heap guard differ, so supporting both means conditionals nobody tests. The exact patch is held by the heap guard and `dbt deps --check`.
- Q2 — Which goes first, this or the branches in progress?
  Default: the train, then this, then PORT-P4-11 and OSAL-05B rebased on it. If one of them is already in its board campaign, it finishes and merges first.
- Q3 — Which `esp_wifi_remote` does the Guition use on 6.1.1? (a) the managed 1.6.5, if it steps aside or replaces ESP-IDF's copy cleanly; (b) ESP-IDF's own copy, dropping the managed one; (c) another managed version.
  Default: (a) if AC9 holds as is, else (b), else (c) with the smallest version step. `esp_hosted` stays at 2.11.7 in all cases. If none works, stop and ask the owner.
- Q4 — Does the upgrade merge if the RAM loss is explained but above 1 KB on the CardPuter or Core?
  Default: no, the owner decides with AC17's priced list.
- Q5 — Correct `MemMinFree` on the CardPuter, or document it?
  Default: document it. ESP-IDF gives no public way to restore the old meaning, and DuneOS's decisions use free and largest-block figures.
- Q6 — Turn off FATFS's preference for DMA-capable buffers on every board?
  Default: yes, it keeps today's behaviour. The Guition can turn it on later with a measured SD gain.
  Corrected in review, 2026-12-24: only a board without PSRAM keeps today's behaviour with the option off. A board with PSRAM keeps it with the option on, which bspgen sets.
- Q7 — Keep the interrupt watchdog at 300 ms on PSRAM boards?
  Default: accept Espressif's 800 ms. A stuck CPU still ends in a reboot, and a false trigger on a slow PSRAM access would be worse.
- Q8 — How long is the soak, and may boards run in parallel?
  Default: 12 hours, the first three boards in parallel, then the T-Embed alone.
- Q9 — What if a 6.1.2 is released during the work?
  Default: stay on 6.1.1. A later patch is its own small change, using this spec's gates.

## Orchestrator notes

- Owner decision of 2026-12-24: v6.1.1 now, then no 6.2 before 6.2.1. About 34 KB more flash is accepted; RAM is not (AC16's rule stands, Q4 goes to the owner). All other questions keep their defaults.
- Base: `train/2026-12-24` at its present head, before its merge; the orchestrator merges later train commits in. A kernel fix around forced stops (`supervisor.c`) is being specified in parallel: do not touch that path.
- v6.1.1 is at `/home/naej/esp/esp-idf-v6.1.1` (tools in `~/.espressif-6.1.1`), v6.0.1 at `/home/naej/.espressif/v6.0.1/esp-idf`. Point only this worktree at 6.1.1, through its own `.duneos_idf`; change nothing global, install nothing in the other tree. Build the 6.0.1 baseline of AC16 from the base commit in a build directory of its own inside this worktree or under `$TMPDIR`.
- Start with AC9 (Guition, two copies of `esp_wifi_remote`): it can stop the cycle. If reading `managed_components/` is refused by the guard, work from the link map, the component registry's published sources and the build's messages; do not work around the refusal.
- **Shared build queue.** Several cycles work on this PC (8 threads, 15 GB). Kernel builds, `dbt test`, `buildall`, `system build` and full host-suite runs wait by themselves for one of two slots, then run on 4 threads at low priority; type them as usual (`python3 tools/dbt.py test`). Waiting several minutes is normal, so use a long timeout or the background, one heavy job at a time per cycle, and none for a check a single test file can answer.
- `TMPDIR` is set to a folder on the disk; never write to `/tmp`, no worktree or build there.
- **No board**: never flash, never open a serial or MTP port, never call esptool. Board criteria become rows of `project/roadmap/board-runs-pending.md`, run later by the orchestrator; the Verifier judges the rest, and that the board scripts exist.
- Tests read the git index: commit, then run the gates. Restore a file with `git show <rev>:<path> > <path>`; `git checkout -- <path>`, `git restore`, `git reset` and `git stash` stop the cycle. Leave no background test run behind.
- `docs/` is product documentation in English: no ticket ID, phase or board run in it. The repository is public: no SSID, password or real MAC address anywhere.
