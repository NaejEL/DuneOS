# SPEC — PORT-P4-08: ESP32-P4 apps use the hard-float ABI ilp32f

Status: APPROVED (owner delegated defaults, 2026-12-18; Q8 decided by the orchestrator under the owner's "correct design" rule)
Blocking questions: none
Files scope: tools/dbt/constants.py, tools/dbt/toolchain/esp_idf.py, tools/dbt/builder.py, tools/dbt/relocprune.py, tools/dbt/stackusage.py, tools/dbt/applibc.py, tools/dbt/purelibc.py, tools/dbt/libc_pure.yaml, tools/dbt/posix_probe.json, tools/dbt/tests/**, arch/riscv32/reloc/**, kernel/duneos_loader/src/loader.c, tests/host/**, apps/user/test_float/**, profiles/guition-jc4880p443c-default/profile.yaml, docs/adr/072-riscv32-arch-layer.md, docs/adr/README.md, docs/dev/**, project/port-inventory.md, ROADMAP.md, CHANGELOG.md
Delivered when: the Guition JC4880P443C board run (AC16, USB 3-1, jtag_shell) passes. If AC13 finds any differing byte in an Xtensa kernel loadable section or an Xtensa `.dap`, the LEG-37 two-board run must also pass: CardPuter and T-Embed each boot three times to the launcher, `ls`/`ps`/`cat` work, `run test_crash` returns to the prompt, and no canary, end-of-stack or watchdog report appears.

## Context

**Today: decision 4 of ADR 072, "Apps stay soft-float".**
- `docs/adr/072-riscv32-arch-layer.md:16` records the decision.
- `tools/dbt/constants.py:99` has `CFLAGS_RISCV = ["-mabi=ilp32", ...]` for every RISC-V cpu, and `RISCV_MARCH["esp32p4"] = "rv32imafc_zicsr_zifencei"` at `:104-111`. They are combined at `tools/dbt/toolchain/esp_idf.py:155-157`.
- The P4 kernel is built by ESP-IDF with `-mabi=ilp32f`. Measured: `build-guition-jc4880p443c/*.elf` and `build-esp32p4-devkitm/*.elf` have `Flags: 0x3, RVC, single-float ABI`, and `build-esp32c3-devkitc/*.elf` has `0x1, RVC, soft-float ABI`. The IDF clang toolchain file `tools/cmake/toolchain-clang-esp32p4.cmake:14` spells the same `-mabi=ilp32f`.
- `tools/dbt/tests/test_riscv_float_abi.py` forbids `float` by value in exported prototypes and in `api.h`.
- The mismatch therefore exists only on the P4. On the C3 the kernel and apps are both ilp32.
- The comment at `constants.py:101-103` justifies the choice with "its calling convention is not what the loader's relocations were written for". That is not the case: the float ABI adds no relocation type. Float loads and stores use the I-type and S-type encodings already handled by `arch/riscv32/reloc/loader_reloc_riscv.c:74-92`.

**Measured on the toolchain dbt resolves.**
- That toolchain is esp-15.2.0_20251204, the only version IDF 6.0.1's `tools.json` pins. esp-14.2.0_20241119 is also installed.
- Neither has an `rv32imafc/ilp32` multilib. 15.2 has `rv32imafc_zicsr_zifencei_zaamo_zalrsc/ilp32f`, and 14.2 has `rv32imafc_zicsr_zifencei/ilp32f`.
- With the current P4 app flags, `-print-multi-directory` gives `rv32imac_zicsr_zifencei_zaamo_zalrsc/ilp32`. `purelibc.archives_for` (`tools/dbt/purelibc.py:170-185`, `-print-libgcc-file-name`) therefore links a libgcc with no F extension. With `-mabi=ilp32f` the same query gives `.../ilp32f/libgcc.a`.
- libc is not the toolchain's. `tools/dbt/applibc.py` builds the vendored PicoLibc with the app's `-m` flags. `-mabi` is one of them, and the cache key includes it (`applibc.py:76-84`, `:153-158`).
- The P4 app libc's `sinf.c.obj` carries `Flags: 0x1, soft-float ABI`. It uses F instructions but computes its polynomial in double through libgcc calls (`__muldf3` ×19, `__adddf3` ×6, `__truncdfsf2` ×3, `__extendsfdf2`). The P4 has no D extension, so that part is software under either ABI. The likely cause: PicoLibc's CMake writes `#define __OBSOLETE_MATH_FLOAT ON` (`third_party/picolibc/CMakeLists.txt:259`, `picolibc.h.in:164`), so `#if __OBSOLETE_MATH_FLOAT` evaluates to 0 and the newer double-based code is compiled.
- **libm is not linkable by any app today.** No `math.h` name is in `tools/dbt/libc_pure.yaml`, and `docs/dev/posix-conformance.md` lists `sinf`, `sqrtf` and the rest as `absent`.
- **Apps that pull libgcc members are skipped on RISC-V today.** libgcc's members on both ABIs carry `R_RISCV_BRANCH`, `JAL`, `RVC_BRANCH` and `RVC_JUMP` in `.text`. Measured on `muldf3.o`: 46 BRANCH, 22 RVC_BRANCH, 34 RVC_JUMP under ilp32f. The loader does not apply these four types, and `tools/dbt/builder.py:335-342` and `:530-535` skip any app that carries them. A float test app that calls `sinf` would therefore be skipped under either ABI.

**FPU context on the P4 under ESP-IDF 6.0.1 is lazy.**
- `components/riscv/vectors.S:291-310`: the first FPU instruction of a task raises an illegal-instruction exception, handled by `rtos_save_fpu_coproc`. On revisions below v3, `flw`/`fsw`/`c.flw`/`c.fsw` and the fcsr CSRs are detected by opcode. bspgen emits `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y` for the Guition (`duneos-bspgen.py:1224`; present in its build sdkconfig).
- `FreeRTOS-Kernel/portable/riscv/port.c:759-768` (called from `portasm.S:99`) pins the task to the core it is running on.
- `port.c:787-830` carves the FPU save area at the bottom of the task's stack and raises the TCB's stack start. The area is 32 registers plus fcsr, 132 B (`riscv/rvruntime-frames.h:105-148`).
- `port.c:870+` (`vPortCoprocUsedInISR`): using the FPU from an ISR aborts. `FREERTOS_FPU_IN_ISR` exists only for ESP32 and S3 (`components/freertos/Kconfig:450-452`).
- All of this applies equally to app tasks and pthreads. It already happens today, because ilp32 P4 apps emit `fmadd.s`. Under ilp32f, FP registers are simply used at more places: arguments, returns, and callee-saved `fs0-fs11`.

**setjmp/longjmp.**
- The kernel's `setjmp` is the P4 ROM's: `esp32p4.rom.libc.ld:34-35` → `__call_setjmp` → `0x4fc1a778` in `esp32p4_rev0_rom.elf`, whose flags are `single-float ABI`. It stores `fs0-fs11` at offsets 56 to 144.
- The app libc's `setjmp` (`newlib/libc/machine/riscv/setjmp.S:41-53`) saves them whenever `__riscv_float_abi_soft` is not defined.
- `_JBLEN` (`newlib/libc/include/machine/setjmp.h:425-433`) is 14 longs plus 12 doubles (152 B) whatever the float ABI, so `jmp_buf` does not change size.
- The captured run's checkpoint is the kernel's `jmp_buf` (`captured_state.h:28`, `loader.c`).

**Load-time checks.**
- `lib/elf/elf_parse.c:7-48` checks magic, class, data, type, machine and section headers. It never reads `e_flags`.
- The manifest `arch` is `"riscv32"` for every RISC-V cpu (`loader.c:1650-1662`, `builder.py:197`).
- `lib/elf` is also compiled into two Xtensa apps (`apps/user/launcher/duneos.yaml`, `apps/system/iconcache/duneos.yaml`). Any change to `elf_parse.c` changes Xtensa `.dap` bytes.

**Stack sizing.** `tools/dbt/stackusage.py:107-125` computes worst case + 3072 + 20 %. The FPU save area is not counted explicitly.

**Why.** The planned camera/codec slice reports that Espressif's prebuilt `libtinyh264.a` and `libopenh264.a` are ilp32f. GNU ld refuses to mix soft-float and single-float objects. This was not re-checked here: no copy of either library is on this machine.

Nothing has shipped for the P4 yet (PORT-P4-01, `ROADMAP.md:2051`).

## Scope

1. On a RISC-V cpu whose `RISCV_MARCH` base ISA has F and not D (today only `esp32p4`), apps are compiled with `-mabi=ilp32f`. Every other RISC-V cpu keeps `-mabi=ilp32`, and Xtensa flags do not change. libdune, the SDK libraries, the app libc and the libgcc selection all follow from those flags.
2. `dbt build` refuses a RISC-V `.dap` whose `e_flags` float-ABI bits differ from the ABI expected for the board's cpu.
3. On RISC-V, the loader refuses an image whose `EF_RISCV_FLOAT_ABI` bits (and `EF_RISCV_RVE` bit) differ from the kernel's own, with one `klog_e` line. On Xtensa the compiled code is unchanged.
4. The RISC-V relocator applies `R_RISCV_BRANCH` (16), `R_RISCV_JAL` (17), `R_RISCV_RVC_BRANCH` (44) and `R_RISCV_RVC_JUMP` (45), and refuses a target out of range. dbt accepts those types and stops skipping apps for them (Q2).
5. The `math.h` functions become linkable into apps through the pure-libc policy (Q1). The conformance page is regenerated.
6. On a RISC-V cpu with F, the stack recommendation counts the FPU save area (Q7).
7. The float-by-value ban is replaced by the load-time ABI equality check. The test, the ADR 072 decision 4 amendment and the docs say so (Q4).
8. A test app `apps/user/test_float/` is added to the Guition default profile (Q9).
9. The Guition board run.

## Acceptance criteria

- [ ] AC1 — **P4 flags.** The esp_idf plugin's `cflags()` gives exactly one `-mabi=`. It is `-mabi=ilp32f` for a board with `cpu: esp32p4` and `-mabi=ilp32` for `esp32c2/c3/c5/c6/h2`. The ABI is derived from `RISCV_MARCH`: `ilp32f` if and only if the base ISA letters contain `f` and not `d`. A march with `d` is refused with an error, since no cpu has one. Verified by `tools/dbt/tests/test_riscv_float_abi.py`, rewritten.
- [ ] AC2 — **Xtensa flags unchanged.** For every Xtensa board under `boards/`, `cflags()` returns the same list as at the parent commit, and `CFLAGS_XTENSA` is not modified. Verified by a pytest in the same file that compares with `CFLAGS_COMMON + CFLAGS_XTENSA`.
- [ ] AC3 — **App libc keyed by ABI.** `applibc.machine_flags()` of the P4 flags contains `-mabi=ilp32f`, and `applibc.cache_key()` differs between the ilp32 and ilp32f flag sets. Verified by `tools/dbt/tests/test_applibc.py`.
- [ ] AC4 — **libgcc multilib.** Where `riscv32-esp-elf-gcc` exists, `purelibc.archives_for()` with the P4 flags returns a libgcc path ending in `/ilp32f/libgcc.a`, and with the C3 flags one ending in `/ilp32/libgcc.a`. The test skips when the toolchain is absent, following the pattern of `test_riscv_small_data.py`.
- [ ] AC5 — **Build-time ABI gate.** `dbt build` reports FAILED (not SKIPPED) for a RISC-V ELF whose `EF_RISCV_FLOAT_ABI` (`e_flags & 0x6`) is not the expected value: single (0x2) for `esp32p4`, soft (0x0) for the others. Verified by a pytest on synthetic ELF headers. Also verified on `python3 tools/dbt.py buildall` with `.duneos_board` = `guition-jc4880p443c`: `readelf -h` of every produced `.dap` prints `single-float ABI`.
- [ ] AC6 — **Load-time ABI check.** On RISC-V the loader refuses an image whose float-ABI or RVE bits differ from the kernel's with `-ENOTSUP`. It logs one `klog_e` containing `float ABI` and both values, named `soft`/`single`/`double`. A matching image loads as before. Verified by a host test under `tests/host/` (run by `make -C tests/host test`) covering: single on a single kernel accepted; soft on single, single on soft and double on single refused; RVE refused. Also verified by AC16 R8. The check does not live in `lib/elf/elf_parse.c` (AC13).
- [ ] AC7 — **Branch relocations.**
  - `riscv_reloc_supported()` accepts types 16, 17, 44 and 45, and `riscv_reloc_width()` gives 2 bytes for 44 and 45.
  - `riscv_reloc_apply()` patches the B-, J-, CB- and CJ-type immediates, and returns `-ERANGE` for an offset outside ±4 KiB, ±1 MiB, ±256 B and ±2 KiB respectively, or for an odd offset.
  - Verified by `tests/host/test_reloc_riscv.c`, with one in-range and one out-of-range case per type, and instruction words compared with the encodings the assembler produces.
  - `RISCV_ACCEPTED_RELOCS` in `tools/dbt/relocprune.py` includes the four types (the existing test that derives it from `riscv_reloc_supported` passes).
  - `RISCV_BRANCH_RELOCS` and the skip path at `builder.py:530-535` are gone: `grep -n "branch relocations" tools/dbt/builder.py` returns nothing.
  - A Guition `buildall` skips no app for a relocation reason.
- [ ] AC8 — **libm linkable.**
  - `tools/dbt/libc_pure.yaml` lists the `math.h` functions of Q1.
  - A Guition `buildall` links `test_float` with `sinf`, `cosf`, `sqrtf`, `expf`, `logf`, `powf`, `atan2f`, `floorf` and `fmaf` taken from the app libc, and the LOADER-01 import check passes.
  - `python3 tools/dbt.py posix --check` exits 0 after `dbt posix`, and `docs/dev/posix-conformance.md` no longer lists those names `absent`.
  - `tools/dbt/tests/test_purelibc.py` covers one math name.
- [ ] AC9 — **Stack sizing counts the FPU area.** On a RISC-V cpu whose march has F, `stackusage.recommend()` (or its caller in `builder.py`) adds 132 B (the `RvFPUSaveArea` size) before rounding. Xtensa and soft-float RISC-V results are unchanged. Verified by a pytest. For each app of the `guition-jc4880p443c-default` profile, the computed stack printed by `dbt build` is recorded at ilp32 (parent commit) and ilp32f in the ROADMAP row.
- [ ] AC10 — **The float test app.**
  - `apps/user/test_float/duneos.yaml` and its sources exist and build for the Guition. They take subcommands `libm`, `calls`, `threads`, `exit` and `captured`, print one `ok`/`FAIL` line per check, and end with `test_float: <n> checks, 0 failed` and exit status 0 on success.
  - `calls` covers:
    - more than 8 float arguments (stack spill) and float returns, across translation units, with `noinline`;
    - a struct of two floats by value;
    - mixed int/float arguments, a float through a function pointer, and a `double` through a variadic;
    - a float kept live across an exported kernel call (`write`, `usleep`), bit-identical afterwards.
  - `threads` runs 3 pthreads plus the main task, each on a deterministic float series with `sched_yield`. Results must be bit-identical to a reference computed first by a single task, over 5 rounds.
  - `exit` calls `duneos_exit(7)` from a function holding float locals.
  - `captured` loads its own `.dap` through `duneos_loader_run_captured`, as `qemu_captured` does. The captured copy writes every `fs` register, then calls `duneos_exit`. The host checks that its float locals are unchanged after the call.
- [ ] AC11 — **The old ban retired, the new rule stated.** `test_riscv_float_abi.py` no longer scans prototypes for `float`. It holds AC1 plus a check that every RISC-V cpu in `RISCV_MARCH` maps to the ABI ESP-IDF builds its kernel with (`ilp32f` for `esp32p4`, `ilp32` for the others, as a table in the test).
- [ ] AC12 — **Kernel builds.** `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `guition-jc4880p443c`, `esp32p4-devkitm`, `m5stack-cardputer` and `lilygo-t-embed-cc1101`.
- [ ] AC13 — **Xtensa byte identity (LEG-37).** Build at the parent commit and at the branch, for `m5stack-cardputer` and `lilygo-t-embed-cc1101`, using the method of PORT-P4-01 AC7(b):
  - every loadable section of the kernel ELF except `.flash.appdesc` has the same SHA-256;
  - every `.dap` produced by `buildall` is byte-identical, except `test_float`, which is new.
  - Any difference is listed by section or file and triggers the LEG-37 run in *Delivered when*.
- [ ] AC14 — **Docs.**
  - Decision 4 of `docs/adr/072-riscv32-arch-layer.md` and the ADR title become "P4 apps are hard-float (ilp32f)", with a dated amendment line giving the evidence above. The row in `docs/adr/README.md` is updated to match.
  - `docs/dev/adding-an-architecture.md:161-163` states the rule "app float ABI = kernel float ABI, checked at build and load".
  - `project/port-inventory.md:157` no longer says soft-float, and `python3 tools/dbt.py port-inventory --check` exits 0.
  - `constants.py:95-103` comments are corrected.
  - `ROADMAP.md` has a PORT-P4-08 row and a §6 "Pending board runs" row, and `CHANGELOG.md` has an entry.
  - `tools/dbt/tests/test_wiki_is_product_docs.py` passes.
- [ ] AC15 — **Gates.** `python3 tools/dbt.py test` exits 0, and `make -C tests/host test` passes.
- [x] AC16 — **Board run, Guition JC4880P443C, USB 3-1, jtag_shell**, from a kernel and sysbin built at the branch with `test_float` in the default profile:
  - R1: `dbt flash kernel` and `dbt system flash` exit 0. The boot reaches the prompt with the `DuneOS ... (ABI v...)` banner, and the boot capture has no panic.
  - R2: `test_float libm` ends `0 failed`. Checks:
    - exact results: `powf(2,10)==1024`, `sqrtf(4)==2`, `floorf(-1.5f)==-2`, `strtof("3.25")==3.25f`;
    - within 2 ulp of the C99 reference values: `sinf(0.5f)`, `cosf(0.5f)`, `expf(1)`, `logf(10)`, `atan2f(1,1)`, `fmaf`.
  - R3: `test_float calls` ends `0 failed`.
  - R4: `test_float threads` ends `0 failed`. `ps` during the run shows the threads. Read and record the stack high-water marks.
  - R5: `test_float exit` returns to the prompt with `$?` = 7. `test_float captured` ends `0 failed` and the prompt is back.
  - R6: 10 runs of `hello_world` give byte-identical output. INTERNAL `free` after the 1st and the 10th run is within 1 KiB.
  - R7: `klog` after R1-R6 contains none of: `Guru Meditation`, `Stack overflow while saving coprocessor context`, `Coprocessor used in ISR` / `vPortCoprocUsedInISR`, stack canary, end-of-stack watchpoint, `alloc failed`, `float ABI`, `relocation type`.
  - R8: a soft-float `.dap` built for `esp32c3-devkitc` is put in a one-off sysbin as `/bin/c3_hello.dap`. Running it prints the `float ABI` refusal and `cannot start (Not supported)`, the prompt comes back, and there is no reset. The default sysbin is restored afterwards.
  - R9: three `reboot`s reach the prompt with no `previous reset` line.
  - Result 2026-12-18, all nine passed: R1 prompt, no panic; R2 10 checks 0 failed, `sinf` x1000 475-490 us (1508-1514 us on some runs); R3 7 checks 0 failed; R4 21 checks 0 failed, `jtag_shell` stack 4176/20480; R5 `$?` = 7, captured 2 checks 0 failed; R6 ten identical outputs, INTERNAL free unchanged; R7 klog clean; R8 `float ABI mismatch: image 'soft', kernel 'single'` then `cannot start (Not supported)`, default sysbin restored; R9 three reboots clean.
  - Found by R3: the loader laid sections out on 4 bytes, so a `.rodata.cst8` double constant whose first word ended at 0x7fc had its second `lw` cross the `lui` window and read the wrong word. RISC-V sections now honour `sh_addralign` (up to 16) and the data pool is 16-aligned; Xtensa placement is unchanged.

## Out of scope

- Every Xtensa flag, the Xtensa kernel, and every Xtensa `.dap` other than the new `test_float` (AC13).
- `lib/elf/` (compiled into the Xtensa launcher and iconcache).
- The C2/C3/C5/C6/H2 ABI (they stay `ilp32`).
- The P4's `xesppie` (PIE), hardware loop and DSP coprocessors. No D extension.
- Floats in ISRs.
- Adding any `float`-taking export to `symbols.c` or `duneos_api_t`: allowed after this spec, but not done by it.
- Patching the PicoLibc submodule (Q8 is solved through the app-libc build configuration).
- The camera/codec slice and linking `libtinyh264.a`/`libopenh264.a`.
- A P4 record in `tools/dbt/libc_layout.json`.
- bspgen-generated files.
- `DUNEOS_ABI_VERSION` (Q6).

## Risks

- **Lazy FPU pinning.** The first FPU instruction pins a task or pthread to its current core (`port.c:759-768`). On the dual-core P4, app tasks created with `OSAL_CORE_ANY` that use floats lose migration. This is already true under ilp32, but ilp32f makes FP register use more frequent.
- **Raised stack start.** The FPU save area takes 132 B from the bottom of the stack and raises the TCB's stack start (`port.c:810-818`). This shifts what `xTaskGetStackStart()` returns to the captured-run guard (`loader.c:2133-2160`) and the high-water marks. A task with less than 132 B left panics with "Stack overflow while saving coprocessor context" when another task takes the FPU from it.
- **Revision below v3.** FPU loads and stores are detected by opcode only because `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y`. A board.yaml without `chip_rev_min` would turn the first `fsw` in a prologue into a panic.
- **C3 apps newly built without a board run.** Applying branch relocations makes C3 apps that were skipped build, and there is no C3 on the bench (memory `reference_bench_boards`). Only the host tests cover them.
- **Out-of-range branches.** A branch across sections that are placed far apart would be refused with `-ERANGE`. That is correct, but it may surface on apps that were skipped until now.
- **Xtensa bytes.** A common-code change in `loader.c`, outside the RISC-V guard, changes Xtensa kernel bytes and triggers the LEG-37 two-board run. A change in `lib/elf` changes Xtensa launcher and iconcache bytes.
- **Libraries without a P4 layout record.** Apps rebuilt against the new app libc and libgcc are covered on the P4 only by the board run. `libc_layout.json` records Xtensa only, although the float ABI does not change struct layout.
- **Performance.** `sinf` and similar stay slow on the P4 because their internals are soft double (Q8). Results are correct.
- **RAM.** Each FPU-using task gets one 132 B save area. On a PSRAM board this is negligible. `test_float threads` holds 4 stacks at once.

## Open questions

- Q1 — How much of `math.h` enters `libc_pure.yaml`? (a) only the functions `test_float` uses; (b) the whole single-precision `*f` family; (c) every `math.h` function the app libc defines whose closure is TLS-free, float and double, for every architecture (the policy is arch-independent).
  Default: (c). It is the correct POSIX_C_LANG_MATH coverage. No existing app references these names, so no Xtensa `.dap` changes (AC13). `dbt posix` regenerates the page.
- Q2 — Do the four branch relocations belong in this spec? (a) yes; (b) a separate spec first.
  Default: (a). Without them the libm checks of AC16 cannot build, because every app that pulls libgcc is skipped on RISC-V under either ABI. The change is RISC-V-only and host-tested.
- Q3 — A `.dap` whose float ABI differs from the kernel's: (a) refused at load and at build; (b) accepted while no float crosses the table.
  Default: (a). One app ABI per kernel makes the guarantee structural, which is what lets AC11 lift the prototype ban. Nothing P4 has shipped.
- Q4 — The float-by-value ban: (a) lifted, replaced by the ABI equality check; (b) kept as a policy.
  Default: (a). After this change, kernel and apps share the float ABI on every RISC-V cpu (C3 was never mismatched), and AC5/AC6 enforce it.
- Q5 — Should the manifest `arch` tag carry the ABI (`riscv32-ilp32f`)?
  Default: no. `e_flags` is the authoritative field already in every image. A second copy could disagree with it.
- Q6 — Bump `DUNEOS_ABI_VERSION`?
  Default: no. No exported symbol, struct or `jmp_buf` size changes (`_JBLEN` is the same for both ABIs), and the load-time check guards the mismatch.
- Q7 — Count the FPU save area explicitly in the stack recommendation, or rely on the 3072 B reserve?
  Default: count it explicitly (132 B) on RISC-V cpus with F. The reserve exists for the hidden depth of kernel calls, not for this area.
- Q8 — PicoLibc's float math uses its double-based code (the likely cause is `__OBSOLETE_MATH_FLOAT ON` read as 0), so it is soft double on the P4.
  Decision: fix it in this spec, without editing the submodule. Confirm the cause from the generated `picolibc.h`; if confirmed, make the app-libc build (`tools/dbt/applibc.py`, its CMake options or a define it passes) select the float-only implementation on a cpu with F and no D, keyed into the applibc cache. Add an AC: on the P4 the app libc's `sinf.c.obj` (and the other `*f` functions of Q1) references no `__muldf3`/`__adddf3`/`__extendsfdf2`/`__truncdfsf2`, and R2's accuracy bounds still hold; record `sinf` time per call (1000 calls) before and after in the ROADMAP row. Xtensa app libc bytes for already-linked members must not change (AC13); if the switch would change them, apply it to the P4 only and say so. If the cause is something else, report it with evidence and apply the equivalent fix.
- Q9 — Where does `test_float` run on a board with no SD?
  Default: in `profiles/guition-jc4880p443c-default` `apps_flash`, the way `hello_world` sits there for the same reason. R8's C3 `.dap` goes in a one-off sysbin, as in PORT-P4-01 R6.
- Q10 — The toolchain version. The brief measured esp-14.2.0. dbt resolves esp-15.2.0, the version IDF 6.0.1 pins, and both are installed.
  Default: no pin change. The multilib is chosen by `-print-libgcc-file-name` with the app flags, which works on both. AC4 runs on whichever dbt resolves.
