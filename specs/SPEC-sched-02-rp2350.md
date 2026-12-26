# SPEC — SCHED-02: the RP2350 port, and DuneOS's scheduler on its two real cores

Status: APPROVED for the work on the PC (owner, 2026-12-25: "commence le travail"); G1 and G2 stay the owner's; Q1 to Q3 confirmed by the owner (2026-12-25)
Blocking questions: none
Files scope: specs/SPEC-sched-02-rp2350.md, boards/waveshare-rp2350-touch-lcd-28/**, arch/arm_cortex_m/**, arch/rp2350/**, platform/pico_sdk/**, tools/dbt/**, tools/duneos-bspgen.py, third_party/tinyusb, third_party/DEPENDENCIES.yaml, .gitmodules, .gitignore, lib/sched/**, kernel/duneos_kernel/src/osal_dsched.c, kernel/duneos_kernel/include/duneos/backend/dsched/**, tests/host/sched/**, tests/host/Makefile, tests/qemu/m33/**, tests/board/rp2350/**, .github/workflows/ci.yml, docs/adr/**, docs/dev/**, docs/testing.md, project/sched-figures.md, project/port-inventory.md, project/roadmap/**, ROADMAP.md, CHANGELOG.md, NOTICE, LICENSES/**
Depends on: SCHED-01 (branch `factory/sched-01-s5`). Its third review must approve a commit before stage B4.
Delivered when: the verifier approves every criterion, the board runs of AC9, AC10 and AC18 to AC27 are recorded, and the owner has given the two go-aheads (G1, G2).

## Context

SCHED-01 proves the scheduler core on a PC. A PC cannot show a missing memory barrier, a real switch or a real latency. The owner chose the RP2350 of the Waveshare RP2350-Touch-LCD-2.8 as first chip, as a **bare image**: the scheduler, the OSAL and its test suite, with no DuneOS kernel, file system or app.

On 2026-12-25 the owner also asked for the real scaffolding of the port. The spec has two parts, for two builders at the same time:
- **Part A**: compiler, dbt plugin, board, folders, and a minimal image that boots and talks.
- **Part B**: the scheduler's port, the conformance suite and the measurements.

**What the bare image proves**
- The 61 OSAL conformance tests pass on two real Cortex-M33 cores.
- Deliberate faults are caught on the chip.
- The port keeps the contract of `dsched_port.h`.
- Switch time, latency, interrupt-off time, stacks and sizes are measured.

### Facts and their sources

Each fact has one source. A builder who needs another chip fact cites it the same way or asks.
- **[DS §]**: RP2350 datasheet, edition of 2026-11-19. The maker's package has the 2024-08-21 edition, which lacks the later errata.
- **[SCH]**: Waveshare schematic. **[BSP]**: headers of the maker's V2 demo. Both are in `_tmp/waveshare-rp2350/`.
- **[ARM]**: not in the datasheet. To be checked in the Armv8-M Architecture Reference Manual before the code relies on it.

**Board**

| Fact | Source |
|---|---|
| RP2350A, 16 MB W25Q128 flash, no PSRAM, 12 MHz crystal, USB-C on the chip's own USB | [SCH] |
| BOOT key pulls QSPI_SS low through 1 kΩ; RESET key pulls RUN low | [SCH] |
| UART0: TX GPIO0, RX GPIO1, on a 4-pin connector | [SCH] |
| Backlight: GPIO16 drives a transistor with a pull-down, so high = on | [SCH] |
| GPIO2, 3, 4 go to the audio converter. The amplifier has no control pin: it is always on | [SCH] |
| GPIO26 holds the battery supply on; no effect on USB power | [SCH] |
| LCD on SPI1: SCK 10, MOSI 11, MISO 12, CS 13, DC 14, RST 15. Touch CST3530 at 0x58 | [SCH], [BSP] |

**Chip**

| Fact | Source |
|---|---|
| 520 KB of SRAM. The top two 4 KB banks can serve one core each | §4.2 |
| System clock up to 150 MHz; USB needs 48 MHz | §8.6.3 |
| 52 interrupts, 4 priority bits, single-precision FPU per core | §3.7.2, §3.6.4 |
| 64-bit clock MTIME, shared. Each core has its own 64-bit MTIMECMP and its own interrupt (29), **active as long as time ≥ comparator** | §3.1.8, §3.2 |
| MTIME needs its tick generator set to 1 µs, and exists only in Secure state | §8.5, §3.1.1 |
| TIMER0 and TIMER1 alarms compare 32 bits only: 72 minutes at most | §12.8.3 |
| TIMER1 can count system clock cycles, readable by both cores | §12.8, SOURCE register |
| Doorbells: 8 flags each way, one interrupt per core (26). Repeated rings merge | §3.1.6 |
| Atomic instructions work between cores in SRAM only, with a 16-byte granule | §2.1.6 |
| Core register ACTLR has bit 29 EXTEXCLALL, 0 at reset. The pico-sdk sets it for its own locks | §3.7.5; pico-sdk `sync_spin_lock.c` |
| Erratum E2: writing registers above SIO offset 0x180, doorbells and MTIME included, releases some hardware spinlocks | §3.1.4, D.9.2 |
| Core 1 sleeps in the boot ROM until core 0 sends it a vector table, a stack and an entry | §5.3 |
| During a flash erase or write, any read of the flash window by either core is a bus error | §5.4.8.9 |
| No "boot stage 2" is needed: a 20-byte block in the first 4 KB is enough | §5.9.5 |
| The BOOT key is checked before the flash image is started | §5.2.2, Table 462 |
| A watchdog reset can enter code already in SRAM. SRAM is erased only on the way to the USB drive | §5.2.4, §5.2.2 |
| ROM `reboot()` can go to the USB drive. Pass a delay of 1, not 0 (E30) | §5.4.8.24, D.2.13 |
| Cycle counter DWT_CYCCNT on each core | §3.7.4.11 |

**To check in [ARM]**
- WFI wakes on an interrupt masked by PRIMASK.
- A pending PendSV is taken before the instruction after `CPSIE i; ISB`.
- The meaning of each EXC_RETURN bit.
- How lazy FPU saving and PSPLIM interact.
- A fault with interrupts masked becomes a HardFault.

## Scope

### 1. Layout: Arm now, RISC-V later

The chip has two processor sockets, each Arm or RISC-V, chosen by one bit in ARCHSEL that is read only at a processor reset [DS §3.9]. Nothing for RISC-V runs in this ticket, but the layout must not close the door.

| Common to both architectures: `arch/rp2350/hal/` | Per architecture: `arch/arm_cortex_m/`, later `arch/riscv32/` |
|---|---|
| Clocks, tick generators, resets, pins | Vector table or trap entry, start-up code |
| Clock and comparator (MTIME, MTIMECMP) | Context switch, first context of a task |
| Doorbells, core number, start of core 1 | Interrupt masking, "am I in an interrupt" |
| The scheduler lock, written with compiler atomics | Interrupt controller: NVIC, or Xh3irq [DS §3.8.6.1] |
| Flash, UART, USB, watchdog, ROM calls | Wait for interrupt, fault decoding, FPU, EXTEXCLALL |

- The common folder contains no assembler and no Arm-only header. AC7 checks this for part A's files and AC16 for part B's.
- One Arm and one RISC-V core means two images exchanging messages. How a board asks for that is a later choice for the owner.
- `board.yaml` uses existing keys only: `cpu: rp2350`, `arch: arm_cortex_m`, `sdk: pico-sdk`.

### 2. Tools, fetched and pinned

Owner's rule: only the Xtensa compiler comes from Espressif. **Recommendation: the xPack GCC packages for both architectures.**

| Tool | Version | Linux x64 archive | sha256 (Linux x64) |
|---|---|---|---|
| `arm-none-eabi-gcc` xPack | 15.2.1-1.1 | 307 MB | `da6a49ad4003944b823c6c93702a8787c922ab34bd7e918ec0eaf6933a9b1ff6` |
| `riscv-none-elf-gcc` xPack | 15.2.0-1 | 433 MB | `aaaa8060c914851a3e5ee1ba82cc3d6f80972f90638a05c6e823a37557a33758` |
| `qemu-arm` xPack (tests) | 9.2.4-1 | 37 MB | `203dc2c71e25fcf97b95181328e9b888cc8092ff404bffd4d267b9defabcb698` |
| pico-sdk (release asset, not the tag archive, whose checksum differs) | 2.3.1, tag commit `079c6f39` (the spec first said `98a542c1`, which the archive header does not carry) | 2.7 MB | `4cd9f1f36feb34b6853ca866b5e0d977e3d344a361b9b7c94ae383693303591a` |

Why xPack:
- One project and one GCC generation for both architectures, the same 15.2 as our ESP32 boards.
- Both compilers exist for Linux, macOS and Windows, with a sha256 published for each file.
- The Cortex-M33 hard-float and soft-float libraries are present (checked).
- Its libc does not get in the way: we build PicoLibc from `third_party/picolibc`, as ADR 063 decides for the first target without an SDK libc, and take only `libgcc` from the package.

Its weakness is a small team. The fallback is Arm's own GNU toolchain 15.2.rel1, same GCC, available on Arm's site. Building `riscv-gnu-toolchain` ourselves is slow. One LLVM for both would add a second compiler family to qualify.

**Hazard3 trap (checked).** With the datasheet's full `-march` string, GCC selects the `rv32ia` library: no multiply, no compressed code. Compile with the full string, but select `libgcc` with `rv32imac_zicsr_zifencei`.

**Fetch rules**
- dbt downloads into its own per-user folder, shared by all worktrees, and checks size and sha256 before unpacking.
- The pins live in one tracked file with a row per host system.
- Search order: `DUNEOS_PICO_SDK_ROOT`, then the marker file, then dbt's folder. The PATH is never searched: a compiler found only there is reported and refused.
- The RISC-V compiler is fetched only by the check that needs it.

**What is used of the pico-sdk** (BSD-3-Clause, class D of ADR 078)
- Register headers, and the clock, PLL, crystal and tick sources.
- Each file used is on a tracked list, compared with the link map.
- Not linked: its spinlocks, mutexes, critical sections, alarms, `multicore`, `stdio`, `runtime` and `crt0`.

**TinyUSB** (MIT) is a submodule at `86ad6e56`, the commit pico-sdk 2.3.1 pins. Its RP2350 driver expects a few pico-sdk functions (interrupt registration, `time_us_32`, block reset, `panic`). We supply our own small versions, because the SDK's interrupt code brings its spinlocks.

**Later, another ticket: ESP32-P4 and C6 apps with the same neutral compiler.** xPack has the matching libraries: `rv32imafc/ilp32f` for the P4, `rv32imac/ilp32` for the C6 (checked). The work would be:
- a compiler choice for apps separate from the kernel's in the ESP-IDF plugin;
- our own copy of the POSIX headers that now come from Espressif's toolchain (`pthread` types, `<dirent.h>`, `htonl`);
- a rebuild of the app libc and libdune, and a check of the imported `libgcc` functions;
- a run of the layout, relocation, float-ABI and size gates, then a board run.

ESP-IDF's own code, the kernel and the companion firmware included, keeps Espressif's compiler as long as ESP-IDF is used.

### 3. Part A — scaffolding

1. **Plugin** `tools/dbt/toolchain/pico_sdk.py`, with every member of `REQUIRED_MEMBERS`. What has no meaning yet (`flash_partition`, `run_qemu`) refuses with a clear message.
2. **bspgen** accepts `cpu: rp2350` and writes `board_config.h` only. It writes no `sdkconfig.board`, `partitions.csv` or `idf_target.txt` for this chip.
3. **Board folder** `boards/waveshare-rp2350-touch-lcd-28/`, a `# source:` on every pin.
   - Declared: UART0, SPI1, display with backlight pin, `pwr_enable_pin: 26`.
   - Written as comments for later: touch, IMU, clock chip, micro SD.
   - Audio is commented as "never driven".
4. **Folders** `arch/arm_cortex_m/`, `arch/rp2350/`, and `platform/pico_sdk/setup.cmake`.
5. **Minimal image**:
   - runs entirely from SRAM, on core 0, at 150 MHz;
   - blinks the backlight once per second;
   - prints the same text on USB serial and UART0;
   - prints chip stepping, ROM version, clock frequencies and reset cause;
   - accepts `log`, `bootsel` and `fault`.
6. **Output kept in RAM.** A print never waits. A PC that connects late still gets the whole log.
7. **Faults that speak.** After a fault or a hang on either core, the board resets itself through the watchdog into a small reporter kept in SRAM. It prints core, cause, registers and task name on the same USB cable, then accepts `bootsel`.
8. **UF2 file** written by a small tested Python function; picotool is not needed.
   - Default output: a flash image that copies itself to SRAM.
   - Second output: a RAM-only image.
9. **Existing verbs only.** `dbt flash kernel --build-only` builds. `dbt flash kernel` finds the `RP2350` drive or asks the running image to go there, copies the file, and waits for the serial port. `dbt reboot --download` sends the board to the drive. `dbt flash kernel --ram` loads the RAM-only file and writes no flash (Q1).

**What A delivers for B to start**

| | Delivered | Needed for |
|---|---|---|
| H1 | Compiler fetch and `find_compiler()`, as A's first commit | B's linking and QEMU |
| H2 | Linker script: SRAM code, one vector table and one interrupt stack per core, an area kept across resets | B3 |
| H3 | One header: `bare_main()` called on core 0 with clocks and tick running and interrupts off; a print callable from any core and context; a USB poll function; reboot to the drive; a hook giving the current task's name | B3 |
| H4 | The build includes B's source list when it exists, for `--conformance` | B3 |

A never uses PendSV, SVC, SysTick, the doorbells, MTIMECMP or core 1: they belong to B.

### 4. Part B — the scheduler's port

**What B does on the PC meanwhile**, before H1: write the Arm half, compiled with the `clang` already used for the figures, and the port-contract suite, run on the PC port. After H1: QEMU. After H2 to H4: the chip.

**Port rules**

| Subject | Required behaviour |
|---|---|
| Switch | PendSV at the lowest priority on both cores. Saves r4-r11, s16-s31 when used, EXC_RETURN and PSPLIM per task. No lazy FPU save is pending when `dsched_switch()` is called |
| First entry | Works whatever the interrupt state, as `dsched_port_switch_request()` demands with no current task |
| Masking | PRIMASK, with a compiler barrier. Unmasking is followed by ISB, so a pending switch happens inside `irq_restore` |
| Lock | Exclusives in SRAM, fair between cores, alone in its 16-byte granule. EXTEXCLALL set on each core before its first use. No SIO hardware spinlock anywhere, because of E2 |
| Directed interrupt | Doorbell, not the FIFO, which only the start of core 1 uses. The handler clears the flag before calling `dsched_on_ipi()` |
| Clock | MTIME at 1 µs, read high-low-high |
| Timer | One MTIMECMP per core, written in the datasheet's three steps. **The handler disarms it before calling `dsched_on_timer()`**: the interrupt stays active while the deadline is past, and the core does not call the port again when nothing is left to arm |
| Idle | WFI with interrupts masked; sleep clock gates left at their reset value, so MTIME keeps counting |
| Stack overflow | PSPLIM stops it at once and leads to the C14 handler. The guard words stay |
| Coprocessors | The double-precision and GPIO coprocessors stay off: their state is not saved |
| Second core | Started by the ROM protocol. It sets up its own vector table, priorities, FPU and EXTEXCLALL |

**OSAL backend.** A `osal_backend.h` for the target under `include/duneos/backend/dsched/`, and `osal_mem_*` safe on two cores. The suite file is compiled in place, unchanged.

### 5. Stages

| Stage | Where | Delivers |
|---|---|---|
| **A1** | PC | Pins, fetch, plugin, bspgen, board folder. AC1-AC5 |
| **A2** | PC | Minimal image and its checks. AC6-AC8 |
| **A3** | Board, after **G1** | First run, from RAM. AC9, AC10 |
| **B1** | PC | Port-contract suite on the PC port; Arm half compiled. AC11, AC12 |
| **B2** | QEMU | Contract and conformance suites on emulated M33 cores. AC13, AC14 |
| **B3** | PC | Chip half and full image built, RISC-V check. AC15-AC17 |
| **B4** | Board, RAM image | Contract suite, conformance suite, faults. AC18-AC21 |
| **B5** | Board, RAM image | Figures and soak. AC22-AC25 |
| **B6** | Board, after **G2** | Flash image, scheduling during flash writes. AC26, AC27 |

AC28 and AC29 close the ticket.

**What QEMU can and cannot prove.** `mps2-an521` and `mps3-an524` emulate **two** Cortex-M33 cores; `mps2-an505` has one. In QEMU's model, core 0 of the two-core machines has no FPU: FPU tests run on `an505`, two-core tests are built without FPU.
- **It proves:** the switch, PSPLIM, FPU frames, masked wake-up, core start and logic errors between two cores.
- **It does not prove:** memory order (a PC orders memory more strictly than the chip), EXTEXCLALL, doorbells, MTIME, the boot ROM, flash behaviour, or any time.

### 6. Recovery, shown to the owner before anything is loaded

1. The USB drive program is in the chip's ROM. The BOOT key is read before any flash image starts, so no flash content can disable it [DS §5.2.2].
2. **Gesture** (maker's wiki): hold BOOT, press and release RESET, release BOOT. A drive named `RP2350` appears.
3. The maker's demo can be put back: `C/firmware/lvgl/factory.uf2` in the V2 package.
4. A RAM image writes no flash: RESET alone brings the maker's demo back.
5. The one irreversible memory is the OTP, which can disable the drive. Our images never write it (AC8).

### 7. What the owner does

Everything is built and rehearsed first. **One session of about five minutes:**
1. Plug the board into the PC with a USB-C data cable. Say whether a battery is connected. Turn the volume knob down.
2. Do the recovery gesture; we see the drive. Press RESET; the maker's demo returns. Recovery is proven.
3. Do the gesture again and say yes (**G1**). We load the RAM image; the screen's light blinks.

After that no hands are planned: the image goes back to the drive by itself. **G2**, before the flash is written, is only a yes.

## Acceptance criteria

**Part A, on the PC**
- [ ] AC1 — `test_pico_sdk_plugin.py` passes: `check_plugin()` finds no problem; a wrong checksum is refused and leaves no unpacked folder; a compiler present only on the PATH is refused with a message naming the fetch command.
- [ ] AC2 — `test_bspgen_rp2350.py`, writing to a temporary folder, finds the pins of the board table in `board_config.h` and no `sdkconfig.board`, `partitions.csv` or `idf_target.txt`. An unknown cpu is still refused.
- [ ] AC3 — `test_board_facts_cited.py` covers the new board. `test_ci_matrix.py` shows the board mapped to `arch/arm_cortex_m` and built by a CI job that does not use ESP-IDF.
- [ ] AC4 — `third_party/DEPENDENCIES.yaml` has rows for pico-sdk and TinyUSB with licence and commit. `dbt deps --check` passes.
- [ ] AC5 — For every existing board, bspgen output is identical before and after, date line excepted. `dbt flash kernel --build-only` passes for `m5stack-cardputer` with no new warning.
- [ ] AC6 — With this board selected, `dbt flash kernel --build-only` produces the ELF, the flash UF2 and the RAM UF2. `test_uf2.py` decodes both. It checks 256-byte payloads, family `0xe48bff59`, addresses inside flash or SRAM only, and the 20-byte block of §5.9.5.1 (within the first 4 KB for the flash image).
- [ ] AC7 — A test on the tracked files finds no assembler and no Arm-only header in `arch/rp2350/`. The common files present compile with the pinned xPack `riscv-none-elf-gcc`, the datasheet's `-march` string and `-Werror`.
- [ ] AC8 — A link-map test finds only pico-sdk files on the tracked list, and none of the pico-sdk's spinlock, mutex, critical-section, alarm or multicore functions. A source test finds no OTP write call and no use of GPIO2, 3 or 4.

**Part A, on the board**
- [ ] AC9 — RAM image, log saved from USB serial:
  - stepping, ROM version, reset cause, 150 MHz ± 1 % measured against the crystal;
  - GPIO2 to 4 read back at their reset values;
  - the owner confirms the blink;
  - after RESET the maker's demo runs.
- [ ] AC10 — `fault` (bad address, illegal instruction, endless loop with interrupts off) gives a readable report on USB within 20 s each time. `bootsel` then reaches the drive without a key. Ten load-and-reboot cycles run with nobody touching the board.

**Part B, on the PC**
- [ ] AC11 — The port-contract suite passes on the PC port with 1 and 2 cores. It covers:
  - a switch requested while masked happens inside the outermost `irq_restore`;
  - several requests make one switch;
  - two directed interrupts may merge and none is lost;
  - a deadline already past fires at once, and `UINT64_MAX` disarms;
  - no interrupt storm after the last deadline;
  - an interrupt that arrives just before the idle wait still wakes the core;
  - the clock never goes back, on one core or between cores, and crosses 2^32 µs;
  - callee-saved registers survive 100,000 switches (FPU registers too where there is an FPU);
  - 1,000,000 locked increments per core lose none, and neither core waits forever.
- [ ] AC12 — The Arm half compiles with `-Werror`, hard-float and soft-float. The [ARM] statements it relies on are listed in the port's ADR with the manual's section.
- [ ] AC13 — `make -C tests/host sched-qemu-m33` runs the contract suite on `mps2-an505` (with FPU) and `mps2-an521` (two cores): 0 failed.
- [ ] AC14 — The unchanged conformance suite runs on `mps2-an521`: `cores=2`, 61 run, 0 failed, 0 skipped. CI runs AC13 and AC14.
- [ ] AC15 — `dbt flash kernel --build-only --conformance` builds the full image. It fits in SRAM with at least 128 KB left, and the build prints the map summary.
- [ ] AC16 — The check of AC7 covers B's common files. The five files of `lib/sched` also compile with the pinned RISC-V compiler, and a link test with the `rv32imac` libgcc leaves only per-architecture functions unresolved.
- [ ] AC17 — `test_dsched_pure.py` still passes. Any change to `lib/sched/*.c` is a separate commit that passes `sched-explore`, `sched-mutants` and `sched-fuzz`.

**Part B, on the board** (each log names the commit and the chip stepping)
- [ ] AC18 — The contract suite passes on both cores, 20 runs in a row.
- [ ] AC19 — The conformance suite prints `cores=2 run=61 failed=0 skipped=0`, 20 runs in a row. One run starts with the clock 10 s before 2^32 µs.
- [ ] AC20 — Deliberate faults, each in a build of its own, each reported `CAUGHT`:
  1. no directed interrupt sent
  2. FPU registers not saved
  3. PSPLIM not restored
  4. timer not disarmed in its handler
  5. delete that does not wait for the other core
  6. inheritance that does not notify the holder's core

  EXTEXCLALL off is a seventh, observed one: the result is recorded either way, and a fault the chip does not show is written as such.
- [ ] AC21 — A real stack overflow on each core reaches the C14 handler with the right task name, and the word below the stack is intact.
- [ ] AC22 — `project/sched-figures.md` has an RP2350 section with minimum, median, 99.9th percentile and maximum over at least 100,000 samples per time figure, USB active and USB quiet:

  | Figure | Compared with |
  |---|---|
  | Voluntary switch, with and without FPU | 200-350 cycles (design estimate); 315 for a yield in Zephyr's sample at 120 MHz |
  | Semaphore wake and switch | 509 cycles (same Zephyr sample) |
  | Interrupt to task, same core and other core | 12 µs kernel part computed in the design; the ESP32 rows of `project/latency-ledger.md` once measured |
  | Longest interrupt-off time and lock hold, per call | The estimates of `project/sched-figures.md`: about 1,700 cycles, 11.5 µs at 150 MHz |
  | Event group waking 1, 4, 8 and 32 waiters | 56,114 cycles estimated for 32, about 0.37 ms |
  | Wait for the lock, per core | One lock hold of the other core |
  | Stack used: idle, service, interrupt stack of each core | Sizes reserved |
  | Code and static RAM, core and port apart | 12,141 B of code and 408 B for the core |

- [ ] AC23 — The report states whether the longest interrupt-off time, event groups apart, stays under the 50 µs the design proposes. A miss is allowed but opens a ROADMAP row with the call and its figure.
- [ ] AC24 — Each measured time says how it was taken (DWT on one core, TIMER1 on system-clock cycles between cores) and what the instrument itself costs.
- [ ] AC25 — Soak: 24 hours with no reset, no failed check and no lost wake-up, running the SCHED-01 random-operation fuzz on both cores with timers and USB output. Seeds are printed. Free memory after the first minute equals free memory at the end.
- [ ] AC26 — The flash image survives a power cycle. Then, with the scheduler in SRAM, 100 sector erases and writes run from one core in the last 64 KB of flash while the other core runs a 1 ms periodic task. No fault occurs, and the task's lateness and the erase times are recorded. That area was read as blank before the first erase.
- [ ] AC27 — The maker's demo is put back at the end and runs.

**Both**
- [ ] AC28 — `python3 tools/dbt.py test` passes. `project/port-inventory.md` is up to date.
- [ ] AC29 — Documents in the same change:
  - a new ADR: layers, timer choice, lock, compilers;
  - ADR 050 (deviations) and ADR 086 (addendum);
  - `docs/dev/adding-an-architecture.md`, the board's page, `docs/testing.md`;
  - ROADMAP, `project/roadmap/platform.md`, CHANGELOG, NOTICE.

## Out of scope

- The DuneOS kernel, VFS, loader, apps, relocations, display, touch, SD, sensors, battery and PIO on this chip.
- Any RISC-V code that runs, any ARCHSEL change, any "one of each" profile.
- Sound. GPIO2, 3 and 4 are never driven.
- Any OTP write, secure boot, overclocking or core voltage change.
- Stopping a core whose tasks run from flash during a write: DuneOS port.
- Changing the compiler of the ESP32-P4, C6 or any ESP32 board.
- `duneos/osal.h`, `osal_conformance_suite.c`, `abi.h`, the FreeRTOS backends, bspgen-generated files.
- Replacing FreeRTOS on an ESP32. The 72-hour soak per board of the design belongs there.

## Risks

- **The core is still under review.** B1 to B3 do not depend on the verdict. B4 waits for an approved commit, so a board failure points at the port, not at a known fault of the core.
- **Event groups hold the lock for all waiters they wake.** This is deliberate and explained in `dsched_sync.c`, but SCHED-01's scope says the lock is released between two wakes. With 32 waiters the estimate is far over 50 µs, so it is measured apart.
- **USB disturbs the measurements.** Its interrupt runs on core 0; hence figures with USB active and quiet. TinyUSB is called from one task on core 0 only.
- **A RAM image is lost at each reset to the drive.** The reporter must therefore speak before going there; the drive erases the SRAM.
- **Watchdog and hangs.** It must watch both cores: a feed from one core would hide a hang of the other. Erratum E19 forbids leaving other blocks forced off at a reboot.
- **Unknown stepping.** The image prints it. The spec relies on no fix that A2 lacks.
- **CI time.** About 345 MB for Arm and QEMU, 433 MB more for the RISC-V check: cached by checksum, or the check runs in its own job.
- **Existing gates scan every board and every `arch/` folder** (`test_arch_provides_hal_sleep.py`, `test_arch_hal_single_list.py`, `test_ci_matrix.py`). Each must handle a board with no DuneOS kernel yet by a named rule, not by skipping it silently.
- **USB identity.** The bench image uses the pico-sdk's serial identity (2e8a:0009), not DuneOS's Espressif one. A public image will need its own.
- **Two builders, shared files.** A owns `tools/`, `boards/`, `platform/`, start-up, clocks, UART, USB and the linker script. B owns `arch/*/sched*`, the timer, doorbell, lock and core-start files, the backend, `lib/sched`, `tests/host/sched`, `tests/qemu` and `tests/board/rp2350`. ROADMAP, CHANGELOG, `ci.yml` and ADRs are edited last, by whoever merges second.

## Open questions

All three were answered by the owner on 2026-12-25.

- Q1 — How do we ask dbt for the image that runs from RAM and leaves the flash alone?
  **Decided (a): the option `--ram` on `dbt flash kernel`.** It loads the RAM-only UF2 and writes no flash. A board whose chip cannot do it refuses with a clear message. It adds an option, not a command. Both UF2 files are built on every build.
- Q2 — Where do the chip files shared by its Arm and RISC-V cores live?
  **Decided (a): `arch/rp2350/`, beside `arch/arm_cortex_m/`.** With (b), RISC-V code would later be built from a folder named "arm", the mistake already made once with the Guition and `xtensa_esp32s3`.
- Q3 — Is xPack accepted as the source of both neutral compilers?
  **Decided (a): yes, pinned by checksum, Arm's own package as the fallback.** Moving to the fallback later changes one row of the pin file.
