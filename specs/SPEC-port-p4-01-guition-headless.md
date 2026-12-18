Status: APPROVED (owner, 2026-12-18) — owner asked for a Guition start tonight; every open-question default taken
Blocking questions: none
Files scope: boards/guition-jc4880p443c/**, profiles/guition-jc4880p443c-*/**, boards/esp32p4-devkitm/board.yaml, boards/esp32c3-devkitc/board.yaml, arch/riscv32/**, kernel/duneos_loader/src/loader.c, kernel/duneos_loader/Kconfig, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/Kconfig, tools/duneos-bspgen.py, tools/dbt/**, tests/host/**, project/port-inventory.md, docs/adr/072-*.md, docs/adr/README.md, docs/dev/**, docs/user/**, ROADMAP.md, CHANGELOG.md, CLAUDE.md
Depends on: Phase 28.5 (merged; ADR 065; board run passed 2026-12-17, `ROADMAP.md:1832`). The ROADMAP gates Phase 28 on the whole Finished Xtensa product milestone, which is still open (`ROADMAP.md:2080`). The owner launched this slice directly; see Q1.
Inputs: the researched board.yaml draft and driver gap report in /tmp/claude-1000/s/911370605756/scratchpad/guition/ (research agent, web sources). The Builder starts from that draft and does not redo the web research. If the draft is missing when construction starts, the Builder stops and reports.
Delivered when: the headless board run AC13 passes on the Guition JC4880P443C at USB path 3-1. If AC7(b) finds any differing kernel section on an Xtensa board, the LEG-37 two-board run (CardPuter + T-Embed: three boots to the launcher, `ls`/`ps`/`cat`, `run test_crash` returns to the prompt, no canary, end-of-stack or watchdog report) also has to pass.

# SPEC — PORT-P4-01: Guition JC4880P443C (ESP32-P4), headless first slice

## Context

- **What Phase 28 asks for.** `ROADMAP.md:2078-2114`: an Espressif RISC-V chip under ESP-IDF should need only a `board.yaml`, with `arch/riscv32/` covering the C3, C6, H2 and P4. The P4 bench board is the Guition JC4880P443C (`ROADMAP.md:2111`). The owner has no `esp32p4-devkitm`.
- **What already exists for RISC-V on origin/main (`140cd52e`):**
  - **Loader.** `apply_riscv_reloc()` is in `kernel/duneos_loader/src/loader.c` (around `:942`): `R_RISCV_32`, `CALL`/`CALL_PLT`, `PCREL_HI20`/`LO12_I`/`LO12_S`, `HI20`/`LO12_I`/`LO12_S`. The machine check picks `EM_RISCV` under `CONFIG_IDF_TARGET_ARCH_RISCV` (`:316`) and logs `expected EM_RISCV (243)` (`:346`). On RISC-V, `load_sections()` puts every section, `.text` included, in one data pool. On a `CONFIG_SPIRAM` board that pool comes from PSRAM first (`:603-607`). There is no RISC-V instruction-cache sync on that path: `esp_cache_msync` only appears in the Xtensa PSRAM-exec path (`:260-267`). This path has never run on silicon.
  - **`arch/riscv32/`.** It holds only `reloc/loader_reloc_riscv.c`, a comment stub. There is no `arch.cmake` and no `hal/` (LEG-24, `ROADMAP.md:1073`).
  - **Xtensa-only arch code.** `arch/xtensa_esp32s3/arch.cmake` lists the ESP-IDF HAL files, some of them unconditionally (`hal_uart`, `hal_gpio`, `hal_time`, `hal_flash`, `hal_lwip_glue`, `hal_wifi`). It also requires the `xtensa` component.
  - **Crash interception.** It is Xtensa-only: `supervisor.c:65-67` and `:738-846`, under `CONFIG_IDF_TARGET_ARCH_XTENSA`. On RISC-V an app fault is not intercepted.
  - **dbt.**
    - `tools/dbt/constants.py:58,96-108` has `RISCV_CPUS` (with `esp32p4`) and `CFLAGS_RISCV` (`-mabi=ilp32 -mno-relax`).
    - It also has `RISCV_MARCH["esp32p4"] = "rv32imafc_zicsr_zifencei"`. The comment there says app code stays soft-float `ilp32` on the P4.
    - `tools/dbt/toolchain/esp_idf.py:6,75-78,150-176` handles `arch: riscv32`. RISC-V apps keep the plain `ld -r` link (RAM-GC-01).
  - **bspgen.**
    - `tools/duneos-bspgen.py:159-171` accepts `cpu: esp32p4` and `console: usb_jtag`.
    - Its PSRAM emission (`:1192-1218`) writes ESP32-S3 Kconfig names (`CONFIG_SPIRAM_MODE_OCT`/`_QUAD`).
    - The SD card is SPI only: `sd_card.interface: spi`, and `vfs.c:375-419` uses `sdspi`.
  - **Existing RISC-V boards.** `boards/esp32p4-devkitm/board.yaml` (no `arch:` key) and `boards/esp32c3-devkitc/board.yaml` are not on any bench. `profiles/esp32p4-devkitm-default` is empty.
  - **CI matrix.** `tools/dbt/ci_matrix.py` adds every `riscv32` board to the CI kernel matrix as soon as `arch/riscv32/arch.cmake` exists. `tools/dbt/tests/test_ci_matrix.py:37,253-264` lists the two boards as `excluded` today and already anticipates that switch.
  - **Shell.** `apps/system/jtag_shell` exists (console `/dev/usbserjtag`, capability `usb_serial_jtag`).
  - **Platform layer.** `platform/esp_idf/duneos_entry/platform.c` already provides the USB-Serial-JTAG console, the reset cause and the boot stack. ADR 065 states that a P4 needs only `idf_target.txt` to change on that side (`project/port-inventory.md`, "platform/" table).
- **The plan to follow.** `project/port-inventory.md` classifies every touchpoint for the P4 (`keep`/`port`/`extract`/`retarget`). Its "Phase 28 plan" puts the extractions (`duneos_arch_ops_t`, `duneos_arch_exception_t`) first. This slice deliberately takes a narrower path (Q2).
- **Bench facts already observed** (owner memory, 2026-12-16): the board enumerates on USB path 3-1 as the chip's native "USB JTAG/serial debug unit" `303a:1001`. The other USB-C showed nothing on the PC. The board was reported as having 16 MB flash. The PSRAM is 32 MB per the vendor listing. The exact unit is SKU `JC4880P443C_I_W_Y`. The board carries an ESP32-C6 companion chip.
- **Hardware facts not established in the repo:** SD slot wiring and power, the P4 silicon revision, the C6 control pins, the display and touch parts. Each of these is an open question below. This spec claims none of them.

## Scope

1. **Board definition.** `boards/guition-jc4880p443c/board.yaml`, `init.yaml` and `ram_budget.yaml`, plus a profile under `profiles/`.
   - Every hardware fact cites a source: vendor schematic or document, the Espressif ESP32-P4 datasheet/TRM, or a dated bench read-out such as an esptool or boot-log line.
   - Anything without a source is left undeclared with a `TODO-to-verify` comment.
2. **`arch/riscv32/arch.cmake`** with the triple guard pattern from CLAUDE.md, plus the RISC-V HAL sources needed for a headless boot (Q3).
3. **bspgen and dbt retargeting for the P4:**
   - PSRAM Kconfig;
   - chip revision (Q7);
   - the board's sdkconfig fragment;
   - RISC-V app builds (`build`, `buildall`, `system build/flash`) for this board.
4. **Kernel build and boot on the P4:**
   - klog, and `jtag_shell` on USB-Serial/JTAG;
   - flash LittleFS mounted at the root;
   - the SD card mounted at `/sd` (Q6).
5. **The loader runs RISC-V `.dap` files end to end** (`hello_world`, one `/bin` command) and refuses an Xtensa `.dap` with its existing message. This includes whatever RISC-V-only change the loader needs to execute loaded code correctly (Q4).
6. **`esp32p4-devkitm` and `esp32c3-devkitc`** enter the CI kernel matrix and build (Q8).
7. **Record-keeping:** RAM figures, the Xtensa non-regression proof, docs, ADR 072, ROADMAP, CHANGELOG, port inventory, and the CLAUDE.md lines describing `arch/riscv32/`.

## Acceptance criteria

- [ ] **AC1 — Board facts are cited.**
  - `boards/guition-jc4880p443c/board.yaml` declares `name: "guition-jc4880p443c"`, `arch: riscv32`, `sdk: esp-idf`, `cpu: esp32p4` and `console: usb_jtag`, plus `flash_size_mb` and `psram_size_mb`.
  - It declares no `display`, `touch`/`input`, `wifi`, `ble`, `audio` or `usb` OTG section, and no pin of the ESP32-C6 companion.
  - A new pytest, `tools/dbt/tests/test_board_facts_cited.py`, parses the file's text. It fails if any key whose value is a GPIO number, or `flash_size_mb`/`psram_size_mb`, lacks a `# source:` comment on the same or the preceding line.
  - The cited sources are the vendor schematic or document (name and revision), the Espressif datasheet/TRM (section), or `bench <date>: <command>` with the output quoted in the spec's roadmap record.
- [ ] **AC2 — bspgen output.**
  - The board generates through the `regenerated_root` fixture into `tmp_path` without error.
  - A pytest asserts the generated `sdkconfig.board`:
    - contains `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`, `CONFIG_SPIRAM=y` and `CONFIG_ESPTOOLPY_FLASHSIZE_<n>MB=y`, where `n` equals `flash_size_mb`;
    - contains no `CONFIG_DUNEOS_DRV_WIFI`, `_RAW80211`, `_I2S`, `_INPUT` or `_BACKLIGHT` set to `y`, and no ESP32-S3-only PSRAM key (`CONFIG_SPIRAM_MODE_OCT`, `CONFIG_SPIRAM_FETCH_INSTRUCTIONS`, `CONFIG_SPIRAM_RODATA`);
  - and that the generated `idf_target.txt` is `esp32p4`.
- [ ] **AC3 — Kernel build.**
  - With `.duneos_board` = `guition-jc4880p443c`, `python3 tools/dbt.py flash kernel --build-only` succeeds.
  - Its log has zero compiler warnings for sources under `kernel/`, `arch/`, `platform/` and `lib/`.
  - `build-guition-jc4880p443c/sdkconfig` contains every `CONFIG_*=` line of the generated `sdkconfig.board` with the same value. The existing `tools/dbt/sdkconfig_check.py` reports nothing dropped for this board.
- [ ] **AC4 — `arch/riscv32/arch.cmake` exists.**
  - It returns unless `CONFIG_IDF_TARGET_ARCH_RISCV`, `IDF_TARGET_ARCH STREQUAL "riscv"` or `DUNEOS_ARCH STREQUAL "riscv32"` holds (the three-signal guard of CLAUDE.md).
  - A pytest asserts all three tokens are present in the guard.
  - The Xtensa `arch.cmake` files are unchanged: `git diff <base> -- arch/xtensa_esp32s3 arch/xtensa_esp32` is empty.
- [ ] **AC5 — CI matrix.**
  - `tools/dbt/tests/test_ci_matrix.py` `EXPECTED` lists `esp32c3-devkitc`, `esp32p4-devkitm` and `guition-jc4880p443c` in `kernel_boards`, and `excluded` is empty.
  - The CI kernel-build job is green for all three on the PR.
- [ ] **AC6 — RISC-V apps build.**
  - With the board selected, `python3 tools/dbt.py buildall` succeeds.
  - For `hello_world.dap`, `jtag_shell.dap` and every `/bin` command in the profile, `readelf -h` reports `REL` and `Machine: RISC-V`, and the embedded manifest's `arch` is RISC-V.
  - `readelf -r` lists no relocation type outside the set `apply_riscv_reloc()` handles plus `NONE`/`RELAX`/`ALIGN`. This is enforced at build time (Q9) by a pytest over a synthetic object carrying a `R_RISCV_JAL`.
- [ ] **AC7 — Xtensa boards unaffected.** The PR description records each of the following, with the commands used, for `m5stack-cardputer`, `lilygo-t-embed-cc1101`, `esp32s3-devkitc` and `kincony-A16`, against the merge-base:
  - (a) Regenerated bspgen outputs (`board_config.h` minus its `Generated by` line, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`) are byte-identical. A pytest re-asserts this for the generated files.
  - (b) The final `build-<board>/sdkconfig` and the kernel's compiled source list (`compile_commands.json` file set) are identical. Every loadable section of the kernel ELF except `.flash.appdesc` has the same SHA-256. Any difference is listed by section and file, and triggers the LEG-37 run in *Delivered when*.
  - (c) The `.dap` files produced by `dbt buildall` for the CardPuter have the same SHA-256 as at the merge-base.
  - (d) `DUNEOS_ABI_VERSION` in `abi.h` is unchanged. The committed `dependencies.lock` resolves the same components and versions for `esp32s3` as at the merge-base.
- [ ] **AC8 — The SDK boundary holds (ADR 065).**
  - `python3 tools/dbt.py port-inventory --check` passes, and the inventory has rows for every new `arch/riscv32/` file.
  - `git diff <base> -- kernel/duneos_boot platform/` is empty.
  - No added line under `kernel/` names `esp32p4`, `ESP32P4` or `CONFIG_IDF_TARGET_ESP32P4` (`git diff <base> -- kernel/ | grep -iE '^\+.*esp32p4'` is empty).
  - `test_lwip_confinement.py`, `test_esp_vfs_allowlist.py` and `test_ram02_static_ram.py` pass.
- [ ] **AC9 — Float calling convention (Q5).**
  - The PR records the `-mabi` of the P4 kernel's compile commands (from `build-guition-jc4880p443c/compile_commands.json`).
  - If it is not `ilp32`, a pytest `tools/dbt/tests/test_riscv_float_abi.py` fails when any `duneos_api_t` member or `SYM(...)`/`SYM_P(...)` export prototype takes or returns `float` by value. It passes on the tree.
- [ ] **AC10 — Profile.**
  - `profiles/guition-jc4880p443c-default/profile.yaml` exists with:
    - `jtag_shell` in `init_flash` with `restart: always`;
    - `jtag_shell`, `hello_world` and at least `ls`, `cat`, `free`, `klog`, `ps`, `df`, `sd` and `reboot` in `apps_flash` or `apps_sd`.
  - `python3 tools/dbt.py system check` passes for it.
  - `python3 tools/dbt.py system size` prints no "not measured" line once AC12 is filled.
- [ ] **AC11 — Loader correctness on RISC-V without a board.** A host C test under `tests/host/` covers the RISC-V relocation arithmetic of `apply_riscv_reloc()`: every handled type, plus one refused type returning `-ENOTSUP`, against hand-computed encodings. It runs in `make -C tests/host test`.
- [ ] **AC12 — RAM figures recorded.**
  - `boards/guition-jc4880p443c/ram_budget.yaml` holds measured `psram`, `internal_free_at_kernel_ready`, `internal_largest_at_kernel_ready` and `captured_pool` values, each with `source` (build hash, command) and `date`. `exec_pool` and `arena` are `null` with an explicit reason.
  - The same figures, the boot-stack peak of each AC13 boot, and the data-pool placement of `hello_world` (PSRAM or internal, from the loader's debug line) are in the ROADMAP §6 record.
- [ ] **AC13 — Headless board run on USB path 3-1**, with no physical action. Flashing and reset go through the native USB-Serial/JTAG. The port is resolved through `/dev/serial/by-path/*-usb-0:1:*` or the equivalent path for USB 3-1, never by guessing a `ttyACM` number. The transcript is recorded in the ROADMAP §6 "Pending board runs" table:
  - **R1.** `python3 tools/dbt.py flash kernel` and `python3 tools/dbt.py system flash` (default profile) both succeed.
  - **R2 — boot log**, on the same port:
    - the chip revision line;
    - a PSRAM size line equal to `psram_size_mb`;
    - the DuneOS banner with version and ABI;
    - the VFS-ready line listing `/sd`;
    - no panic, canary, end-of-stack or watchdog report.
  - **R3 — shell.** A `jtag_shell` prompt answers on the same port.
    - `ls /` lists `bin` and `init.yaml`;
    - `klog` prints the ring;
    - `free` prints the figures that go into AC12.
  - **R4 — SD card.**
    - `ls /sd` lists the card;
    - writing, reading back and removing `/sd/p4test.txt` round-trips identical content;
    - `df` lists `/sd`.
  - **R5 — loading and unloading.** `hello_world` prints its greeting and the prompt returns. `ls /bin` succeeds. Ten alternations of `hello_world` and `ls /bin` all give the same correct output, which catches stale instruction-cache or reused-pool faults. `ps` then shows no leftover slot, and PSRAM and internal free after the tenth run are not lower than after the first.
  - **R6 — wrong architecture.** An Xtensa `hello_world.dap` copied to `/sd/apps/` is refused when run. klog shows `expected EM_RISCV (243)`, the prompt returns and the board does not reset.
  - **R7 — boots and resets.** Three boots, triggered by `reboot` and by the dbt/esptool reset, each reach the prompt. The boot-stack peak is recorded each time. After a `reboot` there is no `previous reset` watchdog/panic line.
- [ ] **AC14 — Docs in the same change.**
  - `docs/user/` lists the board as supported headless only (no display or touch).
  - `docs/dev/adding-an-architecture.md` and `docs/dev/adding-a-board.md` describe `arch/riscv32/` as it now is.
  - `docs/adr/072-*.md` records the RISC-V decisions of Q3/Q4/Q5.
  - ROADMAP Phase 28 bullets are ticked or annotated, and LEG-24 is closed.
  - `CHANGELOG.md` has an entry.
  - Every CLAUDE.md claim that `arch/riscv32/` has "no arch.cmake, no hal/" is corrected. `git grep -n "No arch.cmake, no hal/"` returns nothing.
  - `tools/dbt/tests/test_wiki_is_product_docs.py` passes.
- [ ] **AC15 — Gates.** `python3 tools/dbt.py test` passes after committing (index-reading tests), and the CI count floor is raised by the number of tests added.

## Out of scope

The next slices, in proposed order:

1. MIPI-DSI display (`/dev/fb0`; panel controller part number to be sourced);
2. touch (`/dev/input/event0`; controller to be sourced);
3. the grid launcher and UI apps on the P4;
4. app crash interception on RISC-V and the `duneos_arch_ops_t`/`duneos_arch_exception_t` extractions (Q2, Q11);
5. WiFi/BLE through the ESP32-C6 companion (esp_hosted or similar);
6. USB OTG HS (MTP, CDC shell);
7. a 4-bit SDMMC backend;
8. audio;
9. the ESP32-C6 reference board.

Also out of scope:

- Any change to `platform/esp_idf/**` or `kernel/duneos_boot/**`. If the build proves one is needed, the Builder stops and reports.
- Any change to the Xtensa arch directories and HAL files.
- Hand-editing bspgen-generated files.
- Changing `DUNEOS_ABI_VERSION`.
- Garbage-collecting RISC-V app links (RAM-GC-01 left them as they are).
- Any physical action on the board.
- Hardware claims about `esp32p4-devkitm` and `esp32c3-devkitc`: build only.

## Risks

- **Code execution from loaded memory on the P4.**
  - Code placed in the data pool (PSRAM first) may not be executable, because of PMP/PMA or IDRAM-split defaults.
  - It may run stale bytes without a data-cache write-back and instruction-cache invalidate after relocation.
  - Typical symptom: an instruction access fault, or the wrong app's code on the second load. R5 is designed to expose both.
  - Any relaxation of memory protection must be board-scoped (board.yaml to bspgen), never in `sdkconfig.defaults`.
- **Float ABI mismatch.** ESP-IDF may build the P4 kernel with a hard-float ABI while apps are `ilp32`. A `float` passed by value across the table would then be corrupted silently (AC9).
- **libgcc and PicoLibc multilib.** `purelibc`/`applibc` may pick a member compiled for a different `-march`/`-mabi` than the app. The `buildall` in AC6 plus R5 are the check.
- **Unsupported relocations.** `-ffunction-sections` objects under a plain `ld -r` may keep `R_RISCV_JAL`/`BRANCH`/`ADD32`/`SUB32` between sections. The loader refuses these at load time.
- **No crash containment on RISC-V.** An app fault panics and reboots the board (Q11). This is acceptable headless, but it must not be presented as Phase 20 parity.
- **Unconditional Xtensa-side HAL pulls.** `hal_wifi.c`/`lwip_start_idf.c` and `esp_wifi` on a chip with no radio could fail to link, or pull the blob. WiFi drivers must stay off.
- **PSRAM Kconfig names differ on the P4.** bspgen's S3-specific keys could be dropped silently (AC2/AC3).
- **Silicon revision.** ESP-IDF v6.0.1's P4 revision support may not match the unit (Q7). Boot would fail before any DuneOS line.
- **Boot stack (LEG-37).** RISC-V spills no register windows, but the boot path through `sdspi`/LittleFS is new on this chip. The end-of-stack watchpoint is armed; the peak is recorded.
- **`dependencies.lock` churn.** A P4 build rewrites the tracked lock (`docs/dev/contributing.md:60-66`). Committing it could change Xtensa resolution (AC7(d)).
- **CI cost and flakiness.** Three new kernel jobs. A C3-only build failure would block the PR (Q8).
- **Memory.** The PSRAM board has no app arena. The captured pool comes from PSRAM, which is not DMA-capable. Internal RAM is still consumed by the shell stack and DMA buffers. AC12 records the figures.

## Decided questions (owner took every default, 2026-12-18)

- **Q1 — Roadmap gate.** Phase 28 is gated on the Finished Xtensa product milestone, which is open (N3 board items, PWR-02/03, SETTINGS-03..08, 24.12, RELEASE-02). The owner asked for this slice now. Options: (a) proceed; (b) wait for the milestone.
  Default: (a). The request is the owner's most recent decision. The ROADMAP records that PORT-P4-01 opened before the milestone closed, and no Xtensa behaviour changes (AC7).
- **Q2 — The `duneos_arch_ops_t`/`duneos_arch_exception_t` extractions**, which the ROADMAP calls "blocking before adding a second arch" (`:2089-2096`). Options: (a) do them in this slice; (b) a separate prerequisite slice; (c) after this slice.
  Default: (c). The loader already has a working `#ifdef` RISC-V path. Extracting now changes Xtensa kernel bytes and needs a two-board LEG-37 run, which conflicts with the "Xtensa unaffected" constraint. The deviation from the roadmap order is written in ROADMAP Phase 28 and ADR 072.
- **Q3 — Where the RISC-V HAL sources live.** Options: (a) copy the ESP-IDF HAL files into `arch/riscv32/hal/`; (b) have `arch/riscv32/arch.cmake` reference the existing `arch/xtensa_esp32s3/hal/*.c` that use only portable ESP-IDF driver APIs, and put only P4-specific files in `arch/riscv32/hal/`; (c) move the shared files to a neutral directory.
  Default: (b). There is no duplication and no Xtensa file moves, so AC7 holds. The misnamed directory is recorded in ADR 072 as a later rename.
- **Q4 — Where loaded app code executes on the P4, and how it is made executable and coherent.** Options: (a) keep today's RISC-V placement (one pool, PSRAM first) and add the needed cache sync on the RISC-V path only; (b) put code in internal exec-capable RAM, which requires a board-scoped memory-protection setting.
  Default: (a), with the smallest RISC-V-only loader change that makes R5 pass. Any protection setting goes through a board.yaml key that bspgen emits for this board only. The choice and the measured placement go in ADR 072.
- **Q5 — App float ABI against the kernel's.** Options: (a) keep apps on soft-float `ilp32` (`constants.py:98-100`) and guard against `float` by value in the table (AC9); (b) build P4 apps with the kernel's ABI.
  Default: (a). It is the decision already in the tree and needs no ABI bump.
- **Q6 — SD card: interface, pins and power.** These are not established. The slot may be wired for 4-bit SDMMC, and it may be powered from an on-chip LDO channel. Options: (a) SPI mode through the existing `sdspi` backend on the slot's CLK/CMD/D0/D3 pins; (b) a new SDMMC backend.
  Default: (a), but only with every pin and the power enable cited from the vendor schematic or document. If no source can be found, `sd_card` stays undeclared, R4 is reported as not met, and the PO decides. Pins are never guessed. (b) is a later slice.
- **Q7 — P4 silicon revision and ESP-IDF v6.0.1 support.**
  Default: read the revision on the bench (esptool `chip_id` or the boot log, both read-only over USB 3-1), cite it in board.yaml, and have bspgen emit the matching revision option from a board.yaml key. If v6.0.1 supports none, stop and report.
- **Q8 — `esp32p4-devkitm` and `esp32c3-devkitc`**, which enter CI automatically. Options: (a) keep both, and they must build; (b) delete them; (c) exclude them.
  Default: (a). Add `arch: riscv32` where missing, change no pin, and make no hardware claim. A failure specific to one board is reported, not hidden.
- **Q9 — Build-time refusal of unsupported RISC-V relocations** (the LOADER-02 twin; `relocprune` is guarded on `EM_XTENSA` today).
  Default: extend the existing build-time check to RISC-V, with the loader's handled set as the allow-list (AC6). This keeps the rule that `dbt build` refuses what the loader refuses.
- **Q10 — Names.**
  Default: board `guition-jc4880p443c` (the ROADMAP's name), profile `guition-jc4880p443c-default`. The SKU `JC4880P443C_I_W_Y` goes in a comment.
- **Q11 — App fault on the P4.** There is no RISC-V exception handler.
  Default: accepted for this slice. A fault produces a panic print and a reboot. `test_crash` is not run on the P4. Docs state "no crash containment yet". This becomes slice 4 of *Out of scope*.
- **Q12 — Recovery pin and BOOT button.**
  Default: not declared until a cited source names the GPIO and its level. The safe-boot path stays unavailable on this board.
- **Q13 — `main_task_stack`.**
  Default: omit the key (ESP-IDF default) and record the R7 peaks. Declare a measured value only if a peak leaves less margin than the Xtensa boards' recorded margin (`ROADMAP.md:1832`: 4552 of 5632 B).
- **Q14 — ADR.**
  Default: write `docs/adr/072-riscv32-arch-layer.md` (Proposed), covering Q2, Q3, Q4, Q5 and Q11. It is accepted when AC13 passes.

## Bench note (orchestrator, 2026-12-18)

The board was not plugged in on 2026-12-18 at night (no device on USB 3-1). AC13 and the bench read-out of Q7 wait for the owner to plug it in. The board.yaml starts from a web-research draft whose every value carries its source.

## Amendment (planner, 2026-12-18): the board.yaml comes from the researched draft

- Scope item 1: `boards/guition-jc4880p443c/board.yaml` starts from the researched draft. Only keys whose source the draft cites are copied, each keeping its citation as a `# source:` comment. Every uncited pin or part stays undeclared with `# TODO-to-verify: <what>, <why unknown>`. Bench read-outs (esptool `flash_id`/`chip_id`, boot-log lines, read-only over USB 3-1) may be added as `bench <date>: <command>`.
- AC1 extra check: the PR lists each draft key as adopted, left undeclared as TODO, or corrected by a bench read-out (quoting both values). No key the draft marks uncited or inferred is adopted.
- AC14 extra item: the gap report's items this slice does not close are copied into ROADMAP Phase 28 as open items for the next slices.
- Q6 and Q12: "cited from the vendor schematic or document" reads "cited by the researched draft or a bench read-out". Defaults unchanged.
- Q15 — draft and bench disagree (e.g. PSRAM size). Default: the bench read-out wins; the conflict is recorded in the PR and in the ROADMAP §6 record.

## Amendment (orchestrator and builder, 2026-12-18): decisions taken while building

- **Name.** The vendor spells the model JC4880P443C (spec PDF and product page); "P433" was a press typo. Board `guition-jc4880p443c`, profile `guition-jc4880p443c-default`; every earlier mention is corrected.
- **SD (Q6, R4).** The slot is SDMMC slot 0, 4-bit (CLK 43, CMD 44, D0-D3 39-42), powered from the internal LDO channel 4. No SPI-over-sdspi attempt on guessed grounds: `has_sd: false` (`vfs.c` would not build otherwise), R4 is not met, and an SDMMC backend is the next slice. R6 needs a delivery path for the Xtensa `.dap` that is not the SD card.
- **Memory protection.** `CONFIG_ESP_SYSTEM_MEMPROT_FEATURE=n` is renamed by ESP-IDF to `CONFIG_ESP_SYSTEM_MEMPROT` (`sdkconfig.rename`), and the P4's `sdkconfig` shows it not set: no bspgen change, no raw `kconfig:` line.
- **Chip revision (Q7).** `chip_rev_min` is a typed bspgen key; the board leaves it unset (ESP-IDF's v3.1 minimum) until the unit's revision is read with esptool.
- **Files outside the listed scope the build needed:** `kernel/duneos_kernel/src/supervisor.c` (the Xtensa-only abort-details recovery guarded), `tools/dbt/builder.py`, `symcheck.py`, `relocprune.py` and `toolchain/esp_idf.py` (in `tools/dbt/**`), `kernel/duneos_loader/sources.cmake`, `tests/host/.gitignore`.
- **AC7(a).** The pytest re-asserts structure (no P4 key in an Xtensa output); the byte-identity proof is the recorded run against the merge-base, since a digest table in a test would redden every unrelated board edit.

## Board run record

Moved from `ROADMAP.md` §6 to keep that file under its size bound.

| Item | Board | Result |
| --- | --- | --- |
| PORT-P4-01 ([spec](specs/SPEC-port-p4-01-guition-headless.md), ADR 072) | Guition P4 | **Run 2026-12-18** (USB 3-1, headless, kernel `v0.5.0-565-gf279011e-dirty`). First boot loop-panicked (`Load access fault`, MTVAL 0, MEPC in PSRAM): GCC put small globals, `__duneos_api_ptr` included, in `.sdata`/`.sbss`, which the loader does not place, so they relocated to 0; fixed by `-msmall-data-limit=0` for RISC-V apps (`test_riscv_small_data.py`). R1 passed: `flash kernel` and `system flash` exit 0, `Hash of data verified`. R2 passed except `/sd`: `boot: chip revision: v1.3`, `esp_psram: Found 32MB PSRAM device`, `DuneOS 0.10.0 (ABI v10)` and `VFS ready (/ /data /tmp /dev)` (klog, the console shows only the IDF lines), no panic/canary/watchdog line in any capture. R3 passed: prompt, `ls /` lists `bin/` and `init.yaml`, `klog` prints the ring, `free` INTERNAL total 613359, free at kernel ready 547607 (613359 - IDF 48536 - kernel 17216), largest 385024, captured pool 32 KB in PSRAM, PSRAM 32768K; `ram_budget.yaml` filled. `dbt system size`: internal need 33257 of 539415 B, largest 20480 of 376832 B, the exec-pool row now reads `none on this cpu: code is in the data pool (PSRAM)` instead of `not measured` (`rambudget.exec_in_data_pool`, from the board's `cpu`, `test_rambudget.py`). R4 not met (no SD, SDMMC next slice). R5 passed: 11 `hello_world` and 10 `ls /bin` outputs byte-identical, code in the data pool in PSRAM (`exec: 'hello_world' 900 B at 0x48014080 (data-pool)`), `ps` shows `ps` and `jtag_shell` only, INTERNAL free 523923 after the first run and after the tenth (`free` has no PSRAM line). R6 passed through flash, not `/sd/apps` (no SD): a CardPuter `hello_world` as `/bin/xt_hello.dap` in a one-off sysbin gives `e_machine=94 — expected EM_RISCV (243)`, `cannot start (Not supported)`, prompt back, no reset; default sysbin restored. R7 passed: three `reboot` (`rst:0xc (SW_CPU_RESET)`) and three RTS resets (`rst:0x17 (CHIP_USB_UART_RESET)`) all reach the prompt with the banner, no `previous reset` line. Main-task stack peak 3740 of 4096 B at the ESP-IDF default (356 B free); 3740 of 5632 B after `main_task_stack: 5120` (1892 B free). |
