# SPEC — PORT-P4-02: SD card on the Guition JC4880P443C over SDMMC slot 0, 4-bit

Status: APPROVED (owner delegated defaults, 2026-12-18; Q15 answered by the owner)
Blocking questions: none
Files scope: boards/guition-jc4880p443c/**, profiles/guition-jc4880p443c-default/**, tools/duneos-bspgen.py, tools/dbt/**, kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/src/vfs/**, kernel/duneos_kernel/include/duneos/vfs.h, kernel/duneos_kernel/include/duneos/liveness_guard.h, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/Kconfig, arch/riscv32/arch.cmake, tests/host/**, project/port-inventory.md, docs/adr/055-*.md, docs/adr/072-*.md, docs/adr/README.md, docs/dev/**, docs/user/**, ROADMAP.md, CHANGELOG.md, specs/SPEC-port-p4-02-sdmmc.md
Depends on: PORT-P4-01 (`factory/port-p4-01`, not merged yet). This slice is stacked on it (Q2).
Delivered when: board run AC11 passes on the Guition JC4880P443C at USB path 3-1. It needs exactly one physical action from the owner: inserting or removing the card (Q10). If AC7 finds any differing loadable kernel section on an Xtensa board, the LEG-37 two-board run must also pass: CardPuter + T-Embed, three boots to the launcher, `ls`/`ps`/`cat`, `sd info`, `ls /sd`, with no canary, end-of-stack or watchdog report.

## Context

- **Where PORT-P4-01 left it** (`factory/port-p4-01`, worktree `/home/naej/repos/DuneOS.harness-wt/port-p4-01`):
  - `boards/guition-jc4880p443c/board.yaml:48-53` declares `has_sd: false` with a `TODO-to-verify` comment about the SDMMC slot. `:90` lists `sd_card` as undeclared.
  - The board run of 2026-12-18 (`ROADMAP.md:2008`) passed R1-R3 and R5-R7. **R4 (SD) was not met.** **R6** (Xtensa `.dap` refused) ran from a one-off sysbin `/bin/xt_hello.dap`, not from `/sd/apps`.
  - ADR 072 stays **Proposed "until R4 passes in the SDMMC slice"** (`docs/adr/072-riscv32-arch-layer.md:5`).
- **Board facts, checked against the sources** (research in `/tmp/claude-1000/s/911370605756/scratchpad/guition/`):
  - **Pins.** CLK 43, CMD 44, D0-D3 39-42 agree in UMP `board_p4_pins.h:60-80`, SBS `09_board_constants.md:64-69` and `04_audio_storage_rs485.md:55-68`, and UMR/TMS. They are exactly the P4 slot-0 IO_MUX pins in ESP-IDF v6.0.1 `components/esp_hal_sd/esp32p4/include/soc/sdmmc_pins.h:9-14`. **Confirmed.**
  - **Power: confirmed, with one caveat.** SCH-1 (`dl/01-audio-es8311_sd-card_wifi-antenna.png`) shows `ESP_LDO_VO4` → R4 (0R) → the source of the AO3401 P-MOSFET Q1 → `TF_VCC` (card VDD).
    - Q1's gate is pulled to GND by R13 (10k). The GPIO45 path (R10) and R7 are both "NC", so Q1 is always on and card power follows LDO VO4. GPIO45 does not switch it.
    - UMP `BOARD_P4_SD_LDO_CHAN 4` / `BOARD_P4_SD_LDO_MV 3300` and SBS `JC4880_SD_LDO_CHAN 4` agree.
    - Pull-ups go to TF_VCC: R2 (10k) on DATA2/DATA3/CMD/CLK, and R11/R12 (5.1k) on DATA0/DATA1. There is no card-detect or write-protect line.
    - **Caveat:** ESP-IDF's helper `sd_pwr_ctrl_new_on_chip_ldo()` (`components/sdmmc/sd_pwr_ctrl/sd_pwr_ctrl_by_on_chip_ldo.c:40-46`) acquires the channel at 3300 mV, marked *adjustable*. It is meant for the SDMMC **IO** voltage (`SOC_SDMMC_IO_POWER_EXTERNAL`). Whether VO4 also feeds the P4's VDD_IO_5 domain (GPIO39-48) on this module cannot be read: the module/P4 sheet is not in the mirror. See Risks and Q6.
- **The existing SD path is SPI only and kernel-side:**
  - `kernel/duneos_kernel/src/vfs.c` includes `driver/sdspi_host.h` (`:16`). `sd_card_bring_up()` (`:375-419`) builds the one `sdmmc_host_t` from `SDSPI_HOST_DEFAULT()` and sets `host.do_transaction = sd_transaction_guarded` (`:379`).
  - `sd_transaction_guarded()` (`:311-334`) wraps `sdspi_host_do_transaction` in three things: the SD command-stream lock (`duneos_vfs_sd_bus_lock`), the host-owns-medium probe (USB-04, SD-BUSY-01), and the `"sd/xfer"` liveness section (BRICK-01, `liveness_guard.h:22-34`).
  - `sd_spi_bus_ensure()` (`:553-573`) references `DUNEOS_SD_MOSI_PIN`, the pin bspgen emits only for SPI (`tools/duneos-bspgen.py:658-692`).
  - Mount, eject, remount and format (`sd_admin.c`, `/dev/sdctl`, ADR 055) and FatFS (`vfs/vfs_fat.c`, ADR 062 §5) consume an `sdmmc_card_t` and do not care which host produced it.
  - `project/port-inventory.md:70` classifies `vfs.c` as interface `none`, action `keep`. There is no `hal_sd.h`: the `hal_*.h` set is adc/encoder/eth/flash/gpio/i2c/i2s/ir/logic/lwip/phy/pwm/spi/time/uart/wifi.
- **bspgen:** `sd_card` documents only `interface: spi`, `spi_id`, `cd_pin` (`duneos-bspgen.py:51-54`). `interface` is never validated: `interface: sdmmc` today would emit `DUNEOS_HAS_SD 1` with no pin defines, and the kernel would not build. `board_facts.has_sd()` defaults to true (`tools/dbt/board_facts.py:144-146`).
- **Other boards:**
  - Two RISC-V boards keep SPI SD and must keep building in the CI matrix: `esp32p4-devkitm` (a P4) and `esp32c3-devkitc`. So SDMMC must be chosen **per board**, not per architecture.
  - The Xtensa boards with SD are CardPuter, T-Embed and esp32s3-devkitc (all SPI). kincony-A16 and the two QEMU boards have `has_sd: false`.
- **ESP-IDF v6.0.1 on the P4:**
  - `SOC_SDMMC_HOST_SUPPORTED`, `SOC_SDMMC_PSRAM_DMA_CAPABLE`, `SOC_SDMMC_UHS_I_SUPPORTED` and `SOC_GP_LDO_SUPPORTED` are all set (`build-guition-jc4880p443c/sdkconfig:162,178,612-616`).
  - The SDMMC host API is under `esp_driver_sdmmc/legacy/`. `SDMMC_HOST_DEFAULT()` uses `deinit_p = sdmmc_host_deinit_slot`, which removes one slot and deletes the controller only when no slot is left. `sdmmc_host_deinit()` tears down both slots (`legacy/src/sdmmc_host.c:150-180`).
  - `esp_driver_sdmmc` exists on every target and compiles no source where the host is absent, so the C3 still configures.
- **MTP on the P4: not available in this slice.**
  - The `espressif__esp_tinyusb` managed component resolves for the P4: the build's sdkconfig carries `CONFIG_TINYUSB_*`.
  - But the board declares no `usb:` section, so `CONFIG_DUNEOS_DRV_USB_MTP`/`_MSC`/`_CDC` are unset (`build-guition-jc4880p443c/sdkconfig:3831-3835`). The TinyUSB REQUIRES is gated on those symbols (`kernel/duneos_kernel/CMakeLists.txt:76-78`).
  - The board's device-capable USB-C for MTP is the HS OTG port (SCH-3), which is the "USB OTG HS" slice. The FS port is the USB-Serial/JTAG console.
- **Shell tools available for the checks:**
  - `apps/system/bin` has `cp`, `rm`, `mkdir`, `wc`, `df` and `sd` (`sd info | eject | remount | check`, `apps/system/bin/sd/sd_cli.c:9`).
  - The shell supports `>` redirection (`apps/system/shell_core/shell_cmds.c:1258`).
  - `run <bare name>` searches `/bin`, `/sd/bin`, then `/sd/apps` (`kernel/duneos_loader/src/loader.c:1995-1998`).
- **No new host C test is required.** What is new is ESP-IDF-bound: host init, the LDO, `sdmmc_card_init`. The pure SD logic (`sd_admin.c`, `vfs_fat_map.c`, the liveness state machine) is already host-tested and must stay green. The new verification is pytest (bspgen, structural source checks) plus the board run.

## Scope

1. **Board facts.** Declare the SDMMC slot, its pins and its LDO power in `boards/guition-jc4880p443c/board.yaml`, each with a citation. Remove `has_sd: false`.
2. **bspgen schema:** `sd_card.interface: sdmmc` with slot, width, pins, card detect, LDO channel and voltage, and bus frequency (Q3-Q5). Validation, emission into `board_config.h`, and a `docs/dev/adding-a-board.md` row.
3. **Kernel SDMMC bring-up, selected per board by the generated configuration.**
   - It powers the slot through the on-chip LDO and brings the card up 4-bit.
   - It feeds the existing mount, eject, remount, format, `/dev/sdctl`, `df` and loader-scan paths unchanged.
   - Every SD command keeps the bus lock and the `"sd/xfer"` liveness section.
   - The SPI path stays as it is (Q1).
4. **RISC-V build glue:** `arch/riscv32/arch.cmake` requires the SDMMC component. The Xtensa arch files are untouched.
5. **Profile:** add the tools the board checks need. `apps_sd` stays empty (Q14).
6. **Board run:** mount, read/write, eject/remount, loading a RISC-V app from `/sd/apps`, refusing an Xtensa `.dap` from `/sd/apps`, boot with and without a card, and RAM and boot-stack figures.
7. **Record-keeping:** ADR 055 and ADR 072 addenda (Q12), port inventory, ROADMAP (Phase 28 bullet, §6 record, an open item for `hal_sd.h` — Q13), CHANGELOG, wiki.

## Acceptance criteria

- [ ] **AC1 — Board facts.** `boards/guition-jc4880p443c/board.yaml` changes as follows:
  - It no longer contains `has_sd`.
  - It declares `sd_card:` with `interface: sdmmc`, `slot: 0`, `width: 4`, `clk_pin: 43`, `cmd_pin: 44`, `d0_pin: 39`, `d1_pin: 40`, `d2_pin: 41`, `d3_pin: 42`, `cd_pin: -1`, `ldo_chan: 4` and `ldo_mv: 3300`.
  - Each pin, `ldo_chan` and `ldo_mv` carries a `# source:` comment on the same or the preceding line, citing SCH-1, UMP, SBS and/or IDF `sdmmc_pins.h`.
  - The `TODO-to-verify` SD comment and the `sd_card` line of the "Left undeclared" list are gone.
  - `pytest tools/dbt/tests/test_board_facts_cited.py` passes.
- [ ] **AC2 — bspgen emits an SDMMC card.** A new `tools/dbt/tests/test_bspgen_sdmmc.py` regenerates the board into `tmp_path` (`regenerated_root` fixture) and asserts what the generated `board_config.h` contains:
  - `DUNEOS_HAS_SD 1`, `DUNEOS_SD_SDMMC 1`, `DUNEOS_SD_SDMMC_SLOT 0` and `DUNEOS_SD_BUS_WIDTH 4`;
  - `DUNEOS_SD_CLK_PIN 43`, `DUNEOS_SD_CMD_PIN 44` and `DUNEOS_SD_D0_PIN`..`DUNEOS_SD_D3_PIN` = 39..42;
  - `DUNEOS_SD_CD_PIN -1`, `DUNEOS_SD_LDO_CHAN 4` and `DUNEOS_SD_FREQ_KHZ 20000`;
  - and **no** `DUNEOS_SD_MOSI_PIN`, `DUNEOS_SD_MISO_PIN`, `DUNEOS_SD_CS_PIN`, `DUNEOS_SD_SPI_HOST` or `DUNEOS_SD_BUS_SHARED`.

  The generated `<duneos/board.h>` (`tools/dbt/boardgen.py:427-431`) has `DUNEOS_HAS_SD 1`.
- [ ] **AC3 — bspgen refuses what cannot work.** Parametrised cases in the same test file. Each one exits non-zero with a message naming the offending key:
  - an `interface` other than `spi` or `sdmmc`;
  - `interface: sdmmc` together with `spi_id`;
  - `interface: sdmmc` on a `cpu` other than `esp32p4` (Q4);
  - `width` other than 1 or 4;
  - a missing pin for the declared width;
  - two SD pins with the same GPIO;
  - `ldo_chan` on a cpu without on-chip LDO, or outside 1..4;
  - `ldo_mv` other than 3300;
  - `freq_khz` other than 20000 or 40000;
  - `has_sd: false` together with an `sd_card` section.

  A `sd_card` with no `interface` key still means `spi`. `test_bspgen_unknown_keys.py` passes.
- [ ] **AC4 — Every other board's generated output is unchanged.**
  - A pytest regenerates every board under `boards/` except `guition-jc4880p443c` and asserts that no output contains `DUNEOS_SD_SDMMC`, `DUNEOS_SD_LDO_CHAN` or `DUNEOS_SD_BUS_WIDTH`.
  - The PR records that `board_config.h` (minus its `Generated by` line), `sdkconfig.board`, `partitions.csv` and `idf_target.txt` are byte-identical to the base (Q2) for all of them, `esp32p4-devkitm` and `esp32c3-devkitc` included.
- [ ] **AC5 — Kernel builds.**
  - With `.duneos_board` = `guition-jc4880p443c`, `python3 tools/dbt.py flash kernel --build-only` succeeds with zero compiler warnings for sources under `kernel/`, `arch/`, `platform/` and `lib/`. Deprecation warnings from the legacy `driver/sdmmc_host.h` count.
  - `tools/dbt/sdkconfig_check.py` reports nothing dropped.
  - The CI kernel-build job is green for `guition-jc4880p443c`, `esp32p4-devkitm` (SPI SD on a P4) and `esp32c3-devkitc`.
- [ ] **AC6 — SD invariants hold on both hosts.** A new pytest reads `kernel/` from the git index with comments stripped (LEG-38) and asserts:
  - **(a)** `sdmmc_host_do_transaction(` and `sdspi_host_do_transaction(` are each called exactly once. Each call sits in a function that calls `duneos_liveness_guard_enter("sd/xfer"` before it and `duneos_liveness_guard_leave` after it.
  - **(b)** No source calls the host-wide `sdmmc_host_deinit(` (Q6).
  - **(c)** No source calls `sd_pwr_ctrl_del_on_chip_ldo(` or `esp_ldo_release_channel(` (Q6).
  - **(d)** No line under `kernel/` names `esp32p4`, `ESP32P4` or `CONFIG_IDF_TARGET_` in the SD code. Equivalently, `git diff <base> -- kernel/ | grep -iE '^\+.*(esp32p4|CONFIG_IDF_TARGET_)'` is empty.

  `tools/dbt/tests/test_sd_admin_source.py` passes unmodified: exactly two `spi_bus_free` calls, none in eject, remount or format.
- [ ] **AC7 — Xtensa boards unaffected (LEG-37).** The PR records the following, with the commands used, for `m5stack-cardputer`, `lilygo-t-embed-cc1101`, `esp32s3-devkitc` and `kincony-A16` against the base (Q2):
  - **(a)** The kernel's compiled source list (`compile_commands.json` file set) is identical.
  - **(b)** The final `build-<board>/sdkconfig` is identical, except for `# CONFIG_<symbol> is not set` lines for Kconfig symbols this slice introduces.
  - **(c)** Every loadable section of the kernel ELF except `.flash.appdesc` has the same SHA-256. Any difference is listed by section and triggers the LEG-37 run in *Delivered when*.
  - **(d)** The `.dap` files from `dbt buildall` for the CardPuter have the same SHA-256.
  - **(e)** `git diff <base> -- arch/xtensa_esp32s3 arch/xtensa_esp32` is empty, and `DUNEOS_ABI_VERSION` in `abi.h` is unchanged.
- [ ] **AC8 — Port inventory.**
  - `python3 tools/dbt.py port-inventory --check` passes.
  - Every new or changed file under `kernel/` and `arch/` that touches ESP-IDF has a row.
  - The `vfs.c` row (or the new file's row) says the SD host is SPI or SDMMC per board, and that the LDO power is board-declared.
- [ ] **AC9 — Profile.**
  - `profiles/guition-jc4880p443c-default/profile.yaml` adds `cp`, `mkdir`, `rm` and `wc` to `apps_flash`, keeps `apps_sd: []`, and its description no longer says "no SD".
  - `python3 tools/dbt.py system check` and `python3 tools/dbt.py system size` pass for it (the latter after AC10).
- [ ] **AC10 — RAM and stack figures recorded.**
  - **`ram_budget.yaml`.** `boards/guition-jc4880p443c/ram_budget.yaml` gets `internal_free_at_kernel_ready` and `internal_largest_at_kernel_ready` re-measured **with a card mounted**. Each carries `source` (kernel build hash, profile, the klog or `free` line) and `date`.
  - **ROADMAP §6 record:**
    - the same two values **without a card**;
    - the deltas against the PORT-P4-01 figures (547607 / 385024 B);
    - PSRAM free after the mount;
    - the `launch mem` line of `jtag_shell`.
  - **Boot stack (LEG-37).** The boot-stack peaks of the three AC11 R8 boots go into `WORST_PEAK["guition-jc4880p443c"]` in `tools/dbt/tests/test_main_task_stack_floor.py`, because the SD mount now runs on the boot stack. That test passes. If the free margin falls under 844 B, `main_task_stack` is raised in `board.yaml` and the new peaks are recorded.
- [ ] **AC11 — Board run on USB path 3-1.** The port is resolved through `/dev/serial/by-path/*-usb-0:1:*` (or the equivalent for 3-1), never a guessed `ttyACM` number. Flashing and reset go through the native USB-Serial/JTAG. The transcript goes into the ROADMAP §6 "Pending board runs" table. The card is FAT32 (Q10).
  - **Status 2026-12-18 (head 71f3ea86):** R1-R6, R8, R9 passed; R4 passes after the slot is rebuilt per card. R7 at 032249e5: the pull passed; the re-insert needed an eject before `sd remount` and `ls /sd` exited 0 on a dead card, both fixed afterwards. T-Embed (3-4, head 908a63c5 kernel + t-embed-full sysbin): the same `ls` checks (exit 1 on a missing path), three reboots clean, supervisor stack peak 3668/3668/3748 of 7168 B; restored to origin/main images. CardPuter (3-2, head 723ac727 kernel + cardputer-full sysbin): `ls` on `/`, `/bin`, `/sd` and a missing path (exit 1), three reboots clean, boot stack peak 3708 of 7168 B; the board was restored to origin/main images. **Pending:** the Guition board re-run of those two and the card-out boot on the final head.
  - **R1.** `python3 tools/dbt.py flash kernel` and `python3 tools/dbt.py system flash` succeed.
  - **R2 — boot with a card.**
    - klog shows `SD mounted at /sd` with the card name and size, the bus width (`4`) and the clock in kHz (Q11).
    - The VFS-ready line lists `/sd`.
    - No panic, canary, end-of-stack or watchdog report.
  - **R3 — read and write.**
    - `ls /sd` lists the card.
    - `echo duneos-p4 > /sd/p4test.txt`, then `cat /sd/p4test.txt` prints `duneos-p4`.
    - `cp /bin/jtag_shell.dap /sd/p4big.dap`, then `wc -c` gives the same count for both files.
    - `rm` of both files succeeds and `ls /sd` no longer lists them.
  - **R4 — administration.**
    - `df` lists `/sd` with a non-zero total, and `sd info` reports the card as mounted.
    - `sd eject`: `ls /sd` then fails and `df` no longer lists `/sd`.
    - `sd remount`: `ls /sd` works again, and a file written before the eject reads back identical.
    - `sd format` (owner-approved on the bench card, Q15): it succeeds, `ls /sd` lists an empty card, `df` shows the full card free, and R3's write/read check passes again afterwards.
  - No reset during any of it.
  - **R5 — RISC-V app from `/sd/apps`.**
    - `mkdir /sd/apps`, then `cp /bin/hello_world.dap /sd/apps/hello_sd.dap`.
    - `run hello_sd`, three times: each prints the greeting and the prompt returns.
    - klog shows the image was read from `/sd/apps/hello_sd.dap`.
  - **R6 — Xtensa `.dap` from `/sd/apps`** (Q9).
    - A CardPuter `hello_world.dap` is put at `/sd/apps/xt_hello.dap`, and the default sysbin is back in flash.
    - `run xt_hello` is refused: klog shows `expected EM_RISCV (243)`, the prompt returns and the board does not reset.
  - **R7 — no-card boot** (Q10; the one physical action).
    - With the slot empty, the boot reaches the prompt and klog shows one SD mount-failure line.
    - The VFS-ready line does not list `/sd`, and `sd remount` returns an error with no reset.
    - The time from the first boot line to the prompt is recorded next to the with-card figure.
  - **R8 — boots.** Three boots with a card (two by `reboot`, one by the dbt/esptool reset) each reach the prompt with `/sd` mounted. The boot-stack peak is recorded for each. After a `reboot` there is no `previous reset` watchdog or panic line.
  - **R9 — regression of PORT-P4-01 R5.** Ten alternations of `hello_world` (from `/bin`) and `ls /sd` give identical output, and `ps` shows no leftover slot afterwards.
- [ ] **AC12 — Docs in the same change.**
  - `docs/dev/adding-a-board.md`: its `sd_card` row documents `interface: sdmmc` and its keys, and which cpus accept them.
  - `docs/dev/sd-card-admin.md`: states that the host is SPI or SDMMC per board, and that an eject never releases the SDMMC host or the LDO.
  - `docs/user/what-is-duneos.md`: no longer lists the SD card among the parts not driven on the Guition.
  - ADR 055 and ADR 072 carry the addenda of Q12. ADR 072's status follows its own condition once R2-R6 pass.
  - ROADMAP:
    - the SDMMC item of the Phase 28 "Next slices" bullet is ticked;
    - the §6 record is filled;
    - an open item records the `hal_sd.h` extraction (Q13).
  - `CHANGELOG.md` has an entry.
  - `tools/dbt/tests/test_wiki_is_product_docs.py` passes.
- [ ] **AC13 — Gates.**
  - After committing (the tests read the git index), `python3 tools/dbt.py test` passes, including `make -C tests/host test` with `test_sd_admin`, `test_liveness`, `test_msc_guard`, `test_vfs_fat_map` and `test_sd_cli` unchanged and green.
  - The CI test-count floor is raised by the number of tests added.

## Out of scope

- UHS-I, 1.8 V signalling and 8-bit width (Q7).
- MTP, MSC or a CDC shell on the P4: that is the USB OTG HS slice (Q8).
- The ESP32-C6 over SDIO slot 1, display, touch, audio, battery, camera, and RISC-V crash containment.
- A `hal_sd.h` HAL interface and moving the SPI bring-up out of `vfs.c` (Q1, Q13).
- Any change to `arch/xtensa_esp32s3/**`, `arch/xtensa_esp32/**`, `platform/**`, `kernel/duneos_boot/**`, `kernel/duneos_loader/**`, `abi.h`, `symbols.c` or `api.c`.
- Changing pins or SD interface on any other board, including `esp32p4-devkitm`.
- Hand-editing bspgen-generated files.
- Hot-insert detection (the board has no CD line).

## Risks

- **VO4 may also power the GPIO39-48 IO domain.** If so, releasing or lowering it would cut the SD pins and GPIO48 (the future I2S DIN). An adjustable LDO handle lowered to 1.8 V by the driver would brown out the card, because VO4 is the card's VDD through Q1. Mitigation: no UHS, the LDO is never released (Q6, AC6(c)), and `ldo_mv` is fixed at 3300.
- **Wrong LDO channel.** On P4 modules, channels 1/2 usually feed the flash and PSRAM. A board.yaml typo in `ldo_chan` could take them over. bspgen only bounds the range. Citations (AC1) and review are the guard.
- **Xtensa byte drift.** Reorganising `vfs.c` (moving the SPI bring-up, changing inlining) changes Xtensa sections and forces the LEG-37 two-board run. AC7(c) detects it. Keeping the SPI code in place and adding the SDMMC path only behind the board's define avoids it.
- **Boot stack (LEG-37) on the P4.** The SD mount and the FatFS mount are new on this board's boot path. The current margin is 1892 B (`board.yaml:37-42`). AC10 re-measures, and the end-of-stack watchpoint is armed.
- **No-card boot time and the watchdog.** Without a CD line, `sdmmc_card_init` probes an empty slot. Each command is its own `sd/xfer` section (5 s budget) with a 2 s command timeout. A host-level wait outside a command, or a probe loop that spins, could trip the task watchdog. R7 is the check.
- **DMA and cache on the P4.** FatFS buffers may sit in PSRAM. The SDMMC driver bounces unaligned buffers through internal DMA memory per transfer. That is transient internal-RAM use the R2/AC10 figures must include, and a failure path (`ENOMEM`) that has to be logged (MEM-01).
- **Legacy API.** ESP-IDF v6 ships the SDMMC host under `legacy/` alongside the new `sd_host` driver. Deprecation warnings would fail AC5, and a later IDF bump may remove it.
- **Shared SDMMC controller.** The C6 slice will use slot 1 of the same controller. A host-wide deinit on eject would kill WiFi later. AC6(b) pins slot-level release now.
- **The two RISC-V devkits.** `esp32p4-devkitm` must keep compiling the SPI path on a P4, and the C3 has no SDMMC host. A guard keyed on the architecture or chip instead of the board's define breaks one of them (AC5).
- **Card compatibility.** The native FAT layer and the bench card's format and size (SDXC/exFAT) are not verified on this board. Q10 picks a FAT32 card.
- **RAM.** The SDMMC host adds an ISR, an event queue and DMA descriptors in internal RAM. The figures go into AC10. The board has ample internal RAM (547607 B free at kernel ready), so this is a record, not a constraint.

## Open questions

- Q1 — Where the SDMMC bring-up lives, given the DHI `hal_*.h` boundary. Options:
  - (a) kernel-side, beside today's SPI bring-up: the shared mount, guard, admin and ledger code is kept, the SPI code stays where it is, and the SDMMC host and LDO code is compiled only for a board whose generated configuration declares SDMMC;
  - (b) a new `hal_sd.h` with SPI and SDMMC implementations in the shared HAL directory;
  - (c) under `arch/riscv32/hal/`.

  Default: (a). The SD bring-up is already direct ESP-IDF use in `vfs.c`, classified `none`/`keep` (`port-inventory.md:70`), and `sdmmc_card_t` is already the seam both hosts and FatFS share. (b) moves Xtensa code and forces a LEG-37 two-board run for no gain on an ESP-IDF chip. (c) contradicts ADR 072's rule that `arch/riscv32/hal/` holds only ISA-specific code: SDMMC is a peripheral of the S3 and ESP32 too, and the C3 lacks it. (b) is recorded as a ROADMAP item for Phase 29 (Q13).
- Q2 — Base branch. Options: (a) stack on `factory/port-p4-01` and rebase after it merges; (b) wait for PORT-P4-01 to merge.
  Default: (a). AC4/AC7 compare against the `factory/port-p4-01` tip, or against its merge commit on `main` if it has merged by then.
- Q3 — bspgen key shape. Options: (a) flat keys under `sd_card` as in the researched draft (`slot`, `width`, `clk_pin`, `cmd_pin`, `d0_pin`..`d3_pin`, `cd_pin`, `ldo_chan`, `ldo_mv`, optional `freq_khz`); (b) a nested `power: {ldo_chan, ldo_mv}`.
  Default: (a). It matches the draft and today's flat `sd_card` keys. A missing `interface` still means `spi`, so no existing board.yaml changes. The SDMMC defines exist only for an SDMMC card, so SPI outputs stay byte-identical (AC4).
- Q4 — Which cpus accept `interface: sdmmc`. Options: (a) `esp32p4` only; (b) every chip with an SDMMC host (esp32, esp32s3, esp32p4).
  Default: (a). It is the only combination built and run here. Widening is a one-line change with its own board.
- Q5 — Bus clock. Options: (a) 20 MHz default-speed, with optional `freq_khz: 40000` for high-speed; (b) 40 MHz from the start, as the community BSP does.
  Default: (a). The Guition declares no `freq_khz`. The bring-up favours a card that answers over throughput, and the negotiated clock is in the R2 line (Q11). Raising it after a bench measurement is a follow-up.
- Q6 — Lifetime of the SDMMC host and the LDO channel. Options:
  - (a) acquired at the first bring-up, never released: eject, remount and format release only the slot (`deinit_p`), never the controller or the LDO;
  - (b) power the card off on eject.

  Default: (a). It mirrors ADR 055's "never `spi_bus_free`". It keeps the possibly-shared VDD_IO_5 domain up and leaves slot 1 free for the C6. AC6(b)(c) pin it.
- Q7 — UHS-I / 1.8 V. Default: never in this slice. The card VDD is VO4 itself, so a 1.8 V switch would brown the card out.
- Q8 — MTP on the P4. Default: none in this slice. The board has no `usb:` section and no DuneOS USB device driver enabled, and the MTP-capable connector is the HS OTG port (its own slice). Card contents come from the shell (`cp` from flash) or from a PC.
- Q9 — How the Xtensa `.dap` reaches `/sd/apps` for R6 without MTP. Options:
  - (a) flash a one-off sysbin carrying `/bin/xt_hello.dap` (as PORT-P4-01 did), `cp` it to `/sd/apps/xt_hello.dap`, then flash the default sysbin back;
  - (b) the owner writes the file to the card on a PC.

  Default: (a). It needs no physical action. (b) only if (a) fails.
- Q10 — The bench card and the no-card boot. Default:
  - The owner provides one FAT32 microSD card of 32 GB or less.
  - The run is ordered so that only one physical action is needed: if the slot is empty at the start, R7 runs first and the owner inserts the card; otherwise the card checks run first and the owner removes it for R7.
  - The physical step ends the turn (owner rule).
- Q11 — The mount klog line. Default: on the SDMMC path only, it also names the bus width and the negotiated clock, so R2 can prove 4-bit. The SPI line is left byte-identical, to keep AC7(c).
- Q12 — ADR. Options: (a) addenda to ADR 055 (per-board SD host; eject never releases the SDMMC controller or the LDO) and ADR 072 (the SD path on the P4, and the R4/R6 board-run result that accepts it); (b) a new ADR.
  Default: (a). The decision extends those two records and opens no new design axis.
- Q13 — `hal_sd.h`. Default: not in this slice. A ROADMAP open item records that a non-ESP-IDF port (Phase 29) needs the SD host behind a HAL interface, SPI and SDMMC both.
- Q14 — `apps_sd` in the default profile. Default: stays empty and everything ships in flash. With no MTP, `dbt system deploy` cannot reach the card without a PC, and the board checks copy from flash.
- Q15 — `sd format` on the board. Answered by the owner (2026-12-18): the card in the Guition is a scratch card that may be formatted and used freely. R4 runs `sd format` (see R4) after the R3 checks.


## Board run record

Moved from `ROADMAP.md` §6 to keep that file under its size bound.

| Item | Board | Result |
| --- | --- | --- |
| PORT-P4-02 ([spec](specs/SPEC-port-p4-02-sdmmc.md), ADR 055 and 072 addenda) | Guition P4 | **Run 2026-12-18 at 6ae97c11** (USB 3-1): R1-R3, R5, R6, R8, R9 passed; mount line `SD mounted at /sd — SDC 1.9 GB, 4-bit, 20000 kHz`. R4 first failed on `sd remount` after `sd eject` (`send_scr` 0xffffffff, then idle-state timeouts; an in-place reset of width and clock did not help, and set before the first transaction it asserted in `sd_host_calc_freq`, a boot loop). Fixed at 71f3ea86 by rebuilding the slot (`sdmmc_host_deinit_slot` + init) before every bring-up after the first: re-run with the card passes (write, eject, `ls /sd` fails, remount twice, file reads back, `sd format --yes`, `sd check` ok, no `send_scr` error). Boot with no card: reaches the prompt, one info line (silenced probe errors) verified before the last two changes, not re-run on 71f3ea86. **Pending:** R7 hot pull while mounted (shell stays alive, `/sd` gives EIO) and the re-insert plus `sd remount`, the owner being away, and the card-out boot on the final head. AC10 with a card: internal free at kernel ready 543959 B (-3648 against 547607; the kernel mark went 17216 to 20512), largest 385024 B (unchanged), boot time 1.40 s, boot-stack peaks 3708/3708/3708, worst seen 3724 of 5632; `free` has no PSRAM row, so PSRAM free after the mount is an open item. |
