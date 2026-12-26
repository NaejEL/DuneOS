# SPEC: PSRAM-EXEC-01, running app code from PSRAM on the T-Embed (study)

Status: APPROVED
Blocking questions: none
Files scope: kernel/duneos_loader/Kconfig, kernel/duneos_loader/CMakeLists.txt, kernel/duneos_loader/src/loader.c, kernel/duneos_loader/src/exec_psram.c, kernel/duneos_loader/include/duneos/exec_psram.h, kernel/duneos_kernel/include/duneos/supervisor.h, kernel/duneos_kernel/src/supervisor.c, CMakeLists.txt, sdkconfig.psram-exec, tools/dbt/cli.py, tools/dbt/kernel.py, tools/dbt/toolchain/esp_idf.py, tools/dbt/sdkconfig_check.py, tools/dbt/tests/test_psram_exec_kconfig.py, tools/dbt/tests/test_flash_kernel_psram_exec.py, tests/host/test_exec_psram.c, tests/host/Makefile, apps/system/execbench/**, apps/user/launcher/launcher.c, profiles/t-embed-gfx/profile.yaml, docs/dev/psram-app-exec.md, docs/dev/kernel-internals.md, docs/dev/build-and-flash.md, mkdocs.yml, docs/adr/057-app-code-in-psram.md, docs/adr/README.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md, specs/SPEC-psram-exec-01-study.md, .gitignore
Depends on: none (MEM-01, PR #174, is open and touches loader.c; this spec builds on `main`'s current exec pool and keeps its loader change out of the allocator code so whichever merges second rebases cleanly)
Priority: 1
Delivered when: the orchestrator has run the T-Embed board runs in the *Board run* section (A = internal IRAM, B = PSRAM exec), recorded the measured numbers in *Board run results*, and filled in the *Recommendation* section of this spec and of `docs/dev/psram-app-exec.md`.

## Context

- **Where app code lives today.** `load_sections()` (`kernel/duneos_loader/src/loader.c:397-510`) sizes `.text*`/`.literal*` (`SEC_TEXT`, `lib/elf/elf_parse.c:298-299`) into `exec_total`. It then carves them out of one internal block, `s_exec_pool`, which `duneos_loader_init()` allocates with `osal_mem_aligned_alloc(16, CONFIG_DUNEOS_EXEC_POOL_KB*1024, OSAL_MEM_EXEC)` (`loader.c:1216-1243`, `kernel/duneos_loader/Kconfig:3-13`, default 64 KiB).
  - On the S3 the relocations are written through the linear DRAM alias, `iram_word_dram_alias()` (`loader.c:147-154`, `:499-504`).
  - `load_commit_exec()` then issues `isync` (`loader.c:1538-1551`).
  - MEM-01 (PR #174, open) replaces the bump allocator with an extent allocator in `exec_pool.c`. This spec does not depend on it; the prototype must branch *around* the exec pool allocation (PSRAM path vs pool path) without editing the pool allocator itself.
- **Data, heap and stack are already in PSRAM on PSRAM boards.** The data pool uses `OSAL_MEM_EXTERNAL` (`loader.c:514-517`).
- **The T-Embed runs the kernel from flash, not PSRAM.** `boards/lilygo-t-embed-cc1101/board.yaml:15` sets `psram_kernel_exec: flash`, so bspgen emits `CONFIG_SPIRAM_FETCH_INSTRUCTIONS=n` and `CONFIG_SPIRAM_RODATA=n` (`tools/duneos-bspgen.py:1174-1183`; ROADMAP §4bis, PSRAM-01: app load 4.0 s with them on, 1.16 s with them off).
  - Consequence: `SPI_FLASH_CACHE_NO_DISABLE` is false on this board (`esp-idf/components/spi_flash/spi_flash_os_func_app.c:32`).
  - Every SPI1 flash operation therefore suspends the external-memory cache (`spi_flash/cache_utils.c:181-191`, `:340-347` `esp_cache_suspend_ext_mem_cache()`).
  - During that window the other CPU spins in `spi_flash_op_block_func` and non-IRAM interrupts are off (`cache_utils.c:161`, `:182`).
  - Code fetched from PSRAM is unavailable during those windows. So is data in PSRAM, which apps already use.
- **What writes flash in DuneOS:**
  - LittleFS through `esp_littlefs`: the `userdata` partition at `/data` (`kernel/duneos_kernel/src/vfs.c:42-43`, `:196-197`), used by system preferences (ADR 054) and the MTP index (MTP-02).
  - The `sysbin` root, written by tools such as `dbt system flash`, not normally at runtime.
  - NVS through `nvs_flash_init()` in `drv_wifi.c:143` and `arch/xtensa_esp32s3/hal/hal_wifi.c:78`.
  - The SD card is on a separate SPI bus and does not suspend the cache.
- **ESP-IDF v6.0.1 primitives** (local tree `~/.espressif/v6.0.1/esp-idf`):
  - On ESP32-S3, IBUS (`0x42000000`) and DBUS (`0x3C000000`) share one MMU linear address space. Pages are 64 KiB and there are 512 entries (`soc/esp32s3/include/soc/ext_mem_defs.h:17-24`, `:70-73`, `:105-110`; `hal/esp32s3/include/hal/mmu_ll.h:31-56`, `:66-71`).
  - The PSRAM heap is mapped on DBUS with R/W caps only (`esp_psram/system_layer/esp_psram.c:290-306`).
  - `esp_mmu_map()` and `ESP_MMU_MMAP_FLAG_PADDR_SHARED` (`esp_mm/include/esp_mmu_map.h:53`, `:84`), plus `esp_mmu_vaddr_to_paddr()`/`esp_mmu_paddr_to_vaddr()` (`:137`, `:152`), allow an instruction-bus view of a PSRAM physical range.
  - `esp_cache_msync()` with `ESP_CACHE_MSYNC_FLAG_DIR_C2M` / `TYPE_DATA` / `TYPE_INST` / `INVALIDATE` (`esp_mm/include/esp_cache.h:25-81`) handles DCache writeback and ICache invalidation. The header (`esp_cache.h:67-68`) forbids calling it during flash operations unless XIP-from-PSRAM is enabled.
  - ESP-IDF's own PSRAM XIP path copies and maps text the same way (`esp_psram/xip_impl/mmu_psram_flash.c:96-129`, `mmu_psram_flash_v2.c:88-96`, `:161`).
  - The S3 has a single `CACHE_BUS_IBUS0`, already enabled (`hal/esp32s3/include/hal/cache_ll.h:23`, `:559-586`).
  - ESP-IDF itself keeps `.literal` with `.text` on IBUS (`esp_system/ld/esp32s3/sections.ld.in:256-270`), so L32R from an IBUS address is the normal case.
  - The ICache defaults to 16 KiB (`esp_system/port/soc/esp32s3/Kconfig.cache:5`) and is shared with the kernel's flash-resident code.
- **App build flags.** Apps are built with `-mlongcalls` (`tools/dbt/constants.py:76`), so calls to the kernel go through L32R literals, not CALL8 range. L32R only needs each literal within 256 KiB *before* the instruction, which holds inside one contiguous exec block.
- **Precedent for an opt-in measurement build.** BLE-01: an env var plus an `sdkconfig.*` overlay appended to `SDKCONFIG_DEFAULTS` (`CMakeLists.txt:55-60`) and separate build dirs (`build-*/`, `.gitignore:4`). `dbt qemu` already passes an alternate build dir and `SDKCONFIG` and runs `enforce_sdkconfig` on it (`tools/dbt/qemu.py:1028-1030`, `toolchain/esp_idf.py:269-279`). bspgen refuses watchdog `kconfig:` overrides and should not carry experiment toggles.
- **Headless access to the T-Embed.** The `t-embed-gfx` profile starts `usb_shell` on the CDC port at normal boot (`restart: always`) together with `launcher` and `logd`. `reboot download` exposes the ROM port (303a:0009), which `dbt flash kernel --port` and `dbt system flash --port` handle with `--before no-reset` (`tools/dbt/serial_ports.py:11`, `:65`).
- **Knowledge base.** The rgkb index is fresh (status: not stale). No rgkb note exists on the exec pool or PSRAM; none is relied on.

## Scope

1. **Feasibility write-up** in `docs/dev/psram-app-exec.md`, also linked from ADR 057. It covers, each with ESP-IDF v6.0.1 `file:line` citations:
   - how an executable PSRAM view is obtained on ESP32-S3 (the shared I/D linear space alias vs a second `esp_mmu_map` mapping), and which one the prototype uses and why;
   - cache coherence after the loader writes code (DCache writeback, then ICache invalidate, then `isync`);
   - alignment and granularity: cache line, 64 KiB MMU page;
   - L32R range;
   - the cache-suspended windows and the code paths in DuneOS that open them;
   - whether any IRAM-safe ISR or callback can reach app code;
   - why `CONFIG_SPIRAM_XIP_FROM_PSRAM` is off on the T-Embed and what turning it on would change.
2. **Prototype behind a new opt-in Kconfig `CONFIG_DUNEOS_PSRAM_APP_EXEC`** (default `n`, only available on an S3 build with `SPIRAM`, never under `DUNEOS_TARGET_QEMU`). When it is `y`:
   - app `.text`/`.literal` are placed in PSRAM and executed through the instruction bus;
   - the internal IRAM exec pool is not allocated;
   - loading, relocation and unload otherwise behave as today.
   When it is `n` or unavailable, the build is byte-for-byte the current behaviour.
3. **Opt-in switch for the A/B run.** A root overlay `sdkconfig.psram-exec` sets the symbol. It is applied only through `python3 tools/dbt.py flash kernel --psram-exec`, which builds and flashes from its own build dir and sdkconfig, so the default build is never contaminated.
4. **Measurement tooling:**
   - a loader klog line per launch stating the exec placement and the load duration (AC9);
   - a launcher frame-time log line;
   - a headless benchmark bin, `execbench`, shipped in the `t-embed-gfx` profile together with the shell commands the board run needs.
5. **ADR 057 (status Proposed).** Records the study, the costs and the recommendation as "pending board run". The orchestrator completes it from the board results.

## Acceptance criteria

- [ ] **AC1. Kconfig symbol.** `kernel/duneos_loader/Kconfig` declares `config DUNEOS_PSRAM_APP_EXEC` (bool) with `default n`, and a `depends on` that includes `SPIRAM`, `IDF_TARGET_ESP32S3` and `!DUNEOS_TARGET_QEMU`.
  - Verified by `tools/dbt/tests/test_psram_exec_kconfig.py`, which parses the tracked Kconfig and asserts the default and each dependency.
- [ ] **AC2. Off everywhere by default.** No tracked file other than `sdkconfig.psram-exec` sets `CONFIG_DUNEOS_PSRAM_APP_EXEC=y`. The checked files are `sdkconfig.defaults`, every `boards/*/board.yaml`, every `profiles/*/profile.yaml`, `CMakeLists.txt`, and bspgen's output for `lilygo-t-embed-cc1101` regenerated into `tmp_path`.
  - Same test file. It uses no gitignored artefact (the root `conftest.py` guard passes).
- [ ] **AC3. Overlay.** `sdkconfig.psram-exec` exists at the repo root and contains exactly one non-comment line, `CONFIG_DUNEOS_PSRAM_APP_EXEC=y`.
  - The root `CMakeLists.txt` appends it to `SDKCONFIG_DEFAULTS` only when the environment variable `DUNEOS_PSRAM_EXEC` is set and not `0`, after the board fragment, following the `DUNEOS_BLE_PROBE` pattern.
  - Asserted by `test_psram_exec_kconfig.py` on the tracked `CMakeLists.txt` text.
- [ ] **AC4. `dbt flash kernel --psram-exec`.** The flag sets `DUNEOS_PSRAM_EXEC=1` for the ESP-IDF call, and uses `build-psram-exec/` with `SDKCONFIG=build-psram-exec/sdkconfig` for both build and flash, including with `--build-only` and `--flash-only`. It runs `enforce_sdkconfig` on that sdkconfig.
  - Without the flag, the build dir stays `build/` and the env var is not set.
  - On a board whose `board.yaml` has no PSRAM, the flag exits non-zero with a message naming the missing PSRAM, before any build.
  - Verified by `tools/dbt/tests/test_flash_kernel_psram_exec.py`. The test enters through `dbt.cli.main()` with the toolchain plugin monkeypatched to record its arguments and environment, and never invokes `tools/dbt.py`.
- [ ] **AC5. Default-build guard.** `dbt flash kernel` without `--psram-exec` refuses, exiting non-zero with a message naming `--psram-exec`, when the root `sdkconfig` contains `CONFIG_DUNEOS_PSRAM_APP_EXEC=y`.
  - Covered by a case in `test_flash_kernel_psram_exec.py` against an sdkconfig written into `tmp_path`.
- [ ] **AC6. Pure helper, host-tested.** The address and size computation the prototype relies on lives in `kernel/duneos_loader/src/exec_psram.c` and `kernel/duneos_loader/include/duneos/exec_psram.h`, with no ESP-IDF or FreeRTOS include. It covers translating a data-bus external-memory address to its instruction-bus address, refusing out-of-window input, and rounding the block size to the cache-line granularity.
  - `tests/host/test_exec_psram.c`, wired into `tests/host/Makefile`, compiles the shipped source and passes under `make -C tests/host test`.
  - Cases covered:
    - an in-window address maps to the expected instruction-bus address;
    - an address below or above the window is refused;
    - a block that crosses the window end is refused;
    - the size is rounded up to the line size and a zero size is refused.
- [ ] **AC7. Both kernel configs build on the T-Embed.** With `.duneos_board=lilygo-t-embed-cc1101`, both `python3 tools/dbt.py flash kernel --build-only` and `python3 tools/dbt.py flash kernel --psram-exec --build-only` succeed with no new compiler warning.
  - `grep CONFIG_DUNEOS_PSRAM_APP_EXEC build-psram-exec/sdkconfig` prints `=y`, and the same grep on the root `sdkconfig` prints `# CONFIG_DUNEOS_PSRAM_APP_EXEC is not set`.
  - If the worktree's `.duneos_board` is not `lilygo-t-embed-cc1101`, the Builder does not edit it (it is per-developer); it reports which board it built and the orchestrator runs the T-Embed builds at the board run.
- [ ] **AC8. CardPuter unaffected.** With `.duneos_board=m5stack-cardputer`, `python3 tools/dbt.py flash kernel --build-only` succeeds with no new warning, and `CONFIG_DUNEOS_PSRAM_APP_EXEC` does not appear as `=y` in the resolved `sdkconfig`.
  - The symbol is unavailable without `SPIRAM`.
- [ ] **AC9. Exec placement + load time logged per launch.** The loader writes one `klog_i` line per successful load: `exec: '<name>' <n> B at 0x<hex> (<iram|psram>) load <n> us`, where `<n> B` is the app's `.text`+`.literal` bytes, the address is the start of its code as executed, and `load` is the wall-clock duration of the load call (`duneos_hal_monotonic_us()`).
  - If MEM-01's `launch mem:` line is present on the branch when built (rebase), the same placement and duration are not duplicated there; this line is the single source.
  - `abi.h` and `DUNEOS_ABI_VERSION` are unchanged.
  - Verified by reading the diff, plus the kernel builds in AC7/AC8.
- [ ] **AC10. `execbench` app.** `apps/system/execbench/` exists with a `duneos.yaml` declaring `permissions: 96` (FS_READ | FS_WRITE). `python3 tools/dbt.py build` in that directory succeeds and passes the build's symbol check (no unresolved import, no missing permission bit).
  - `python3 tools/dbt.py info` there reports `.text` + `.literal` ≤ 32768 B.
  - Its output contract, checked against the source:
    - first line: `execbench: code=0x<hex> region=<iram|psram|other>`, where the region comes from the address of the benchmark's own code;
    - one line per mode: `execbench <mode>: runs=<N> min_us=<a> med_us=<b> max_us=<c>`, with N ≥ 5;
    - last line: `execbench: done`, then exit code 0;
    - an unknown argument prints usage and exits 2.
  - Modes:
    - `loop`: small-footprint integer arithmetic;
    - `bigcode`: executes ≥ 16 KiB of distinct code per run, enough to exceed the 16 KiB ICache;
    - `icons`: renders the built-in icon set from `tools/iconproto/icon_data.h` at every icon size the board displays, in memory, with the same renderer sources iconcache uses;
    - `flash`: writes 64 KiB to `/data/execbench.tmp` in 4 KiB writes, then unlinks it, per run.
  - With no argument, `loop`, `bigcode` and `icons` run; `flash` runs only when named.
- [ ] **AC11. Launcher frame timing.** `apps/user/launcher/launcher.c` writes one `DLOGI` line `frame: first <us> us code=0x<hex>` after its first full frame is drawn. It also writes `frame: n=32 avg_us=<a> max_us=<b>` once per 32 drawn frames. The draw time excludes the time spent reading icon files.
  - Verified by reading the source, and by `python3 tools/dbt.py build` in `apps/user/launcher` succeeding.
- [ ] **AC12. Profile.** `profiles/t-embed-gfx/profile.yaml` `apps_flash` contains `execbench`, `klog` and `rm` in addition to its current entries.
  - `python3 tools/dbt.py system check --profile t-embed-gfx` passes, and the existing `tools/dbt/tests/test_assets_sd.py` profile tests stay green.
- [ ] **AC13. Docs.**
  - `docs/dev/psram-app-exec.md` exists, is listed in `mkdocs.yml` under "Kernel & contributing", contains the feasibility sections listed in *Scope* item 1 with ESP-IDF `file:line` citations, and has a "Board run results" and a "Recommendation" section whose bodies read `pending board run`.
  - `docs/adr/057-app-code-in-psram.md` exists with status `Proposed`, and has a row in `docs/adr/README.md`.
  - `docs/dev/build-and-flash.md` documents `--psram-exec`.
  - `docs/dev/kernel-internals.md` mentions the opt-in placement.
  - `ROADMAP.md` and `CHANGELOG.md` have a PSRAM-EXEC-01 entry.
  - `CLAUDE.md`'s two ADR counts read 58 (000 to 057).
  - Verified by `grep`.
- [ ] **AC14. Gates.** `python3 tools/dbt.py test` exits 0 after the change is committed, and `python3 tools/dbt.py buildall` succeeds.
- [ ] **AC15. Board-run placeholders in this spec.** This spec's *Board run results* table and *Recommendation* section contain `pending board run` at delivery from the Builder. The orchestrator fills them; see *Delivered when*.

## Board run (orchestrator, T-Embed CC1101, headless)

**Preconditions**
- The board is on USB.
- An SD card is inserted with the icon cache already deployed (as in the 2026-12-15 campaign).
- The worktree is on the delivery branch. `<CDC>` is the board's usb_shell port (303a:4dae) and `<ROM>` is the port that appears after `reboot download` (303a:0009). Tell boards apart by USB path.

**Build both configurations once**
```
echo lilygo-t-embed-cc1101 > .duneos_board
echo <CDC> > .duneos_port
python3 tools/duneos-bspgen.py boards/lilygo-t-embed-cc1101/board.yaml
python3 tools/dbt.py system use t-embed-gfx
python3 tools/dbt.py flash kernel --build-only
python3 tools/dbt.py flash kernel --no-psram-exec --build-only
python3 tools/dbt.py system build
```

**Flash configuration A (internal IRAM)** (since the default-on change this is the `--no-psram-exec` build; the study run used the build that then was the default)
1. In usb_shell on `<CDC>`: `reboot download`.
2. Run `python3 tools/dbt.py flash kernel --no-psram-exec --flash-only --port <ROM>`.
3. When usb_shell is back, type `reboot download` again.
4. Run `python3 tools/dbt.py system flash --no-build --port <ROM>`.
5. Wait for usb_shell on `<CDC>`.

**Flash configuration B (PSRAM exec, the default build today)**
1. In usb_shell: `reboot download`.
2. Run `python3 tools/dbt.py flash kernel --flash-only --port <ROM>`.
3. The sysbin image is identical, so do not reflash it.

**Session, identical for A and B.** Use profile `t-embed-default` (build with `system use t-embed-default` and `system build`, flash the sysbin the same way) for the `execbench` modes: under `t-embed-gfx` configuration A cannot load `execbench` (exec pool full beside the launcher), and repeated `stop launcher` / `start launcher` leaks the pool before MEM-01, so do not restart the launcher in a loop. `run <app>` does not route stdout to usb_shell: copy `execbench.dap` to `/sd/bin/` and invoke it as a command. `t-embed-gfx` ships no `grep`, `rm` or `tail`; delete icons over MTP. Wait for each prompt.
```
free
execbench
execbench bigcode
execbench icons
execbench flash
free
```
Repeat on 7 runs per mode. Then switch to `t-embed-gfx`, boot once per configuration, and record:
```
free
ps
cat /sd/log/launcher.log
```
Delete three icons per size over MTP, then:
```
iconcache
ls /sd/share/icons/<theme>/<size>
klog
```

**Reading the logs.** If `klog` over CDC drops bytes, read `/sd/log/kernel.log` with `cat` or over MTP. Pull every `exec:` line (AC9) and any `alloc failed: exec pool` line.

**Expected**
- A: `execbench: code=0x403…` with `region=iram`. B: `region=psram` with a `0x42…` address.
- Both: `execbench: done`, and no panic, `Backtrace`, canary or WDT line in `klog`.
- `ps` after `execbench flash` still lists `launcher`.
- A: `iconcache` beside the launcher fails with `alloc failed: exec pool` (the known baseline).
- B: `exec: 'iconcache' … (psram)` and the three `.dr` files reappear.

## Board run results

Run 2026-12-15 on the LilyGo T-Embed CC1101 from commit `2516ba17`; A = default build, B = `flash kernel --psram-exec` build. `med_us` over 7 runs unless noted.

| Measure | A (IRAM) | B (PSRAM) | Source line |
| --- | --- | --- | --- |
| `execbench` code address | `0x403bb6a8` region=iram | `0x42132e60` region=psram | execbench |
| `execbench loop` | min 10127, med 10155, max 10181 | min 10133, med 10155, max 10186 | execbench |
| `execbench bigcode` (16.8 KiB straight-line, above the 16 KiB ICache) | min 147, med 148, max 158 | min 540, med 587, max 1253 (about 4x slower) | execbench |
| `execbench icons` (iconcache renderer, built-in set) | min 91266, med 91311, max 92962 | min 91618, med 91844, max 92146 (+0.6%) | execbench |
| `execbench flash` (64 KiB write to /data + unlink, cache-disabled window) | min 436201, med 467387, max 486639; no crash | min 467081, med 507401, max 537460 (+8.6%); no crash, no panic, canary or WDT line | execbench, klog |
| launcher `frame: first` (one boot per configuration, t-embed-gfx) | 158582 us, code=`0x403b8b04` | 160301 us, code=`0x4212fae0` (+1.1%) | /sd/log/launcher.log |
| launcher `load` us (median of 5) | not measured (see deviations) | not measured | `exec:` |
| execbench `load` us | 105952-144923 | not captured | `exec:` |
| internal RAM free / largest block, t-embed-default after boot | 107559 / 31744 | 173087 / 94208 | free |
| internal RAM free / largest block, t-embed-gfx with launcher | 84887 / 31744 | 150419 / 73728 | free |
| `free` kernel line | `DuneOS kernel 121804 (incl 65536 exec pool)` | `DuneOS kernel 56260 (incl 0 exec pool)`; loader logs `exec placement: psram (no IRAM exec pool)` | free, klog |
| `iconcache` beside launcher (3 icons x 3 sizes deleted, then `iconcache`) | fails, exec pool full (known baseline, also seen in the MEM-01 board run) | `exec: 'iconcache' 21084 B at 0x42138880 (psram) load 61192 us`; 13 to 16 `.dr` in each of dune/32, 40, 64; launcher still running | `exec:` |

No panic, backtrace, canary, watchpoint or WDT line in either configuration.

**Deviations from the written procedure** (the procedure text above is corrected to match):

- Configuration A with profile `t-embed-gfx` cannot load `execbench` (31448 B `.text`): `exec pool full (31448 B requested, 15732 B free)`. Repeated `stop launcher` / `start launcher` also leaks the bump-allocated exec pool on this branch (before MEM-01): the second `start launcher` fails with `exec pool full (21332 B requested, 14780 B free)`. `execbench` was therefore measured under profile `t-embed-default` (usb_shell, btn_gpio, battery_daemon only) in both A and B, and launcher frame timing comes from one boot per configuration under `t-embed-gfx`; the median of 5 restarts was not feasible.
- `run <app>` does not route the app's stdout to usb_shell, so `execbench` output is visible only when it is invoked as a command from `/bin` or `/sd/bin`. It was copied to `/sd/bin/execbench.dap` and run as `execbench` and `execbench flash`.
- `t-embed-gfx` ships no `grep`, `rm` or `tail`; the three icons were deleted over MTP.

## Recommendation

**Outcome: adopt on boards with PSRAM; the Kconfig default stays OFF until the owner decides.** This is the study's recommendation, not a decision. ADR 057 stays Proposed.

Benefits, measured on the T-Embed:

- Internal RAM: the 64 KiB exec pool disappears. Free internal RAM after boot goes from 107559 to 173087 B (`t-embed-default`) and from 84887 to 150419 B (`t-embed-gfx` with the launcher). The largest internal block goes from 31744 B to 94208 B and 73728 B respectively.
- The exec-pool limit is gone. In A, `execbench` (31 KiB) does not fit beside the launcher, and a restarted launcher leaks the bump pool until the next load fails. In B the same loads succeed, and `iconcache` runs beside the launcher (21 KiB at `0x42138880`, 16 `.dr` per size regenerated), which A cannot do. This removes the reason MEM-01 needs its handoff on PSRAM boards.

Costs:

- Code that misses the 16 KiB ICache runs about 4x slower (`bigcode` med 148 us to 587 us, max 1253 us). It matters only for a hot loop over more than 16 KiB of distinct code; `loop` is identical (10155 us both) because it stays cached.
- Ordinary app code and rendering are within 1%: `icons` +0.6%, launcher first frame +1.1% (one boot per configuration, so indicative only).
- Flash writes are 8.6% slower (med 467387 us to 507401 us for 64 KiB) because the cache-disabled window is longer. No crash, panic, canary or WDT line in either configuration over 7 runs.
- Load time: `iconcache` loaded in 61192 us in B; A's `execbench` loaded in 105952-144923 us. B's `execbench` load time was not captured, so there is no like-for-like load comparison.

Levers not built: the 32 KiB ICache (costs 16 KiB of internal RAM, shrinks the `bigcode` penalty), and a hybrid that keeps a small IRAM pool for hot apps (costs internal RAM again).

What turning it on by default would need:

1. Board runs of the full profile set on every PSRAM board that would get it (only the T-Embed ran here; `t-embed-default` and `t-embed-gfx` only). The non-PSRAM CardPuter is unaffected and keeps the IRAM pool.
2. The launcher median of 5 restarts and a like-for-like load-time table, which this run could not produce.
3. Merge ordering with MEM-01: both change `loader.c` and the exec-pool path, so whichever merges second rebases onto the other.
4. An owner decision, then ADR 057 moves to Accepted and the Kconfig default changes in its own change.
5. The LEG-37 board run for the load path on `main_task` for the default build.

## Default-on change (owner decision, 2026-12-15: "1. Oui")

The owner made app code in PSRAM the default on the T-Embed, after MEM-01 merged. Mechanism: the new `board.yaml` key `psram_app_exec: true` (ESP32-S3 with PSRAM, validated by bspgen, emitted as `CONFIG_DUNEOS_PSRAM_APP_EXEC=y` in `sdkconfig.board`), set in `boards/lilygo-t-embed-cc1101/board.yaml` only. The Kconfig default stays `n`; a raw Kconfig override stays refused, so the board key is the route. The opt-out is the key itself, or the A/B build `dbt flash kernel --no-psram-exec` (`kconfig/sdkconfig.no-psram-exec`, `DUNEOS_NO_PSRAM_EXEC`, `build-<board>.no-psram-exec/` through `builddir.kernel_build_dir(board, "no-psram-exec")`). `--psram-exec` and `build-psram-exec/` no longer exist.

Acceptance criteria of this change (all host-checkable; `tools/dbt/tests/test_psram_exec_kconfig.py`, `test_flash_kernel_psram_exec.py`):

- [ ] **D1.** bspgen regenerated into `tmp_path` emits `CONFIG_DUNEOS_PSRAM_APP_EXEC=y` for the T-Embed and never for any other board, the CardPuter (`CONFIG_SPIRAM=n`) included.
- [ ] **D2.** bspgen refuses `psram_app_exec: true` without PSRAM or off `cpu: esp32s3`, and a non-boolean, each naming the key.
- [ ] **D3.** `flash kernel` resolves `build-<board>/` with no overlay; `--no-psram-exec` resolves `build-<board>.no-psram-exec/`, sets the env var only for the call and passes the overlay to the stale-`sdkconfig` check; it refuses before any build on a board without the key.
- [ ] **D4.** `kconfig/sdkconfig.no-psram-exec` carries only `# CONFIG_DUNEOS_PSRAM_APP_EXEC is not set` and the root `CMakeLists.txt` appends it, env-gated, after the board fragment.
- [ ] **D5.** `ram_budget.yaml` of the T-Embed has no IRAM exec pool figure (`exec_pool: null`, reason in `source`).
- [ ] **D6.** ADR 057, `docs/dev/psram-app-exec.md`, `build-and-flash.md`, `kernel-internals.md`, `adding-a-board.md`, CHANGELOG and ROADMAP say the same thing.

### Default-on board run (for the orchestrator; human present only to move the board)

Build once with the board's default: `echo lilygo-t-embed-cc1101 > .duneos_board`, `python3 tools/duneos-bspgen.py boards/lilygo-t-embed-cc1101/board.yaml`, `python3 tools/dbt.py flash kernel --build-only`, and check `grep CONFIG_DUNEOS_PSRAM_APP_EXEC build-lilygo-t-embed-cc1101/sdkconfig` prints `=y`. If a directory built before the key is refused by the stale-`sdkconfig` check, delete that one directory and rebuild. For each profile below: `python3 tools/dbt.py system use <profile>`, `system build`, `reboot download`, `flash kernel --flash-only --port <ROM>`, `reboot download`, `system flash --no-build --port <ROM>`. Wait for each prompt.

For every profile:

1. The board boots with no panic, canary, WDT or `IllegalInstruction` / `InstrFetchProhibited` line in `klog`; every load logs `exec: '<name>' ... (psram)`.
2. `free`, then `ps` once the boot set is up. Record internal free and largest block (expected near 150 KB free and a 73-94 KB largest block with the launcher, per the study).
3. Every boot-set app of the profile starts and stays up (`ps`).

| Profile | Boots to | Then launch |
|---|---|---|
| `t-embed-recovery` | `usb_shell` only | `ps`, `services`, `reboot`; nothing else is expected to load. |
| `t-embed-default` | `usb_shell`, `btn_gpio`, `battery_daemon` | `execbench`, `execbench bigcode`, `execbench icons`, `execbench flash`; from the SD: `hello_world`, `gfx_demo`, `g_shell`, `tcp_client`, `uart_echo`. |
| `t-embed-gfx` | splash, then the launcher (`logd`, `battery_daemon`, `usb_shell` behind it) | From the launcher: `settings`, `wifi`, snake and radar (the SD `.dap` copies), `iconcache` beside the launcher; then `execbench` and `execbench bigcode` from `usb_shell`. Three launcher restarts (`stop launcher`, `start launcher`) with no failed load. |
| `t-embed-release` | splash, the launcher, `usb_shell`, `logd`, `battery_daemon` | From the launcher: `settings`, `wifi`, snake and radar from the SD; `iconcache`; `ifconfig`, `ping`, `grep`, `sed`. |

Once, on `t-embed-default` (a flash write stalls PSRAM-resident code):

4. SD write throughput: copy a 4 MiB file to `/sd` and read it back, `cp` timed against `date` or `execbench flash` for the 64 KiB LittleFS write, and compare with the study's 467387 us (IRAM) and 507401 us (PSRAM) medians; record the figure and whether a USB CDC byte is dropped while it runs.
5. `execbench` medians against the study table (`bigcode`, `icons`, `loop`, `flash`).
6. LEG-37: the board boots three times with the end-of-stack watchpoint silent.

Record each figure in `docs/dev/psram-app-exec.md` ("Default-on board run") and close the ROADMAP §6 row.

## Out of scope

- The CardPuter (no PSRAM) and flash XIP for apps, which the owner has set aside.
- (Study only; superseded by *Default-on change* below.) Turning the symbol on by default, or setting it in any `board.yaml`, profile or `sdkconfig.defaults`. Still out of scope after the change: any board but the T-Embed, any profile line, `sdkconfig.defaults`.
- Any change to `abi.h`, `DUNEOS_ABI_VERSION`, `duneos_meminfo_t` or the exported symbol table (`symbols.c`). `execbench` uses only existing exports, such as `clock_gettime`.
- Bspgen-generated files (`sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`) and `psram_kernel_exec` on any board.
- The plain-ESP32 and RISC-V loader paths, and the QEMU write path (`CONFIG_DUNEOS_TARGET_QEMU`).
- iconcache's behaviour, MEM-01's extent allocator and handoff policy, the release profiles, and the CI workflow.
- Changing the ICache size or `CONFIG_SPIRAM_XIP_FROM_PSRAM`. These may appear in the recommendation as levers but are not built.

## Risks

- **The prototype cannot be proven before the board run.** The Builder has no hardware, so an incorrect alias, mapping or cache maintenance shows up as an `IllegalInstruction` or `InstrFetchProhibited` at the first B launch. In that case the recommendation records the failure and the study iterates; it does not merge a default.
- **Cache-suspended windows.** On the T-Embed, every `/data` LittleFS write, NVS access or flash erase suspends the external cache. Tasks running PSRAM code stall for that time, which tasks with PSRAM stacks and data already do. Any IRAM-safe ISR or callback that reaches app code would fault; the feasibility write-up must state that none exists. A long erase stalls the launcher's frames.
- **Calling `esp_cache_msync()` during a flash operation is forbidden** (`esp_cache.h:67`). The load path must not overlap a flash write by another task. The supervisor's loader lock does not cover `/data` writers.
- **ICache contention.** On the S3, app code in PSRAM shares the 16 KiB ICache with the kernel's flash-resident code, and the shared MSPI with flash fetches. The kernel itself may slow down, which is why launcher frame time and load time are measured, not only `execbench`.
- **LEG-37.** New frames on the load path, which runs on `main_task` at boot, consume a stack measured to the byte on this board (`board.yaml:16-20`). Helpers must stay out of line and shallow, and the board run is mandatory before `main`.
- **Crash diagnostics.** A backtrace with PC in `0x42…` points into the kernel's flash IROM range on DBUS-alias arithmetic and can be misread as kernel code. The write-up must say how to tell the two apart.
- **Memory.** PSRAM use grows by each app's `.text` (about 20-30 KiB per app). The cost is negligible on 8 MB, but loads now depend on PSRAM heap health.
- **Fit in configuration A.** `execbench` must fit in the IRAM pool with the launcher stopped. It is capped at 32 KiB; if A cannot load it, the board run records `free` and the B-only figures.
- **Rebase conflict with MEM-01** (PR #174, open) in `loader.c`. Kept small by AC9 being a separate loader line and by the prototype not editing the pool allocator.
- **Leaving the switch on by accident.** If a sdkconfig cached with the symbol on were reused for a default build, the experiment would silently become the product. AC4 and AC5 guard against this.

## Open questions

- Q1 — How the B configuration places code: (a) a separate PSRAM allocation per app, freed on unload; (b) one fixed PSRAM exec pool reusing the pool allocator; (c) PSRAM only for apps that do not fit the IRAM pool (hybrid).
  Default: (a) with no internal IRAM pool at all. This measures the full internal-RAM gain and the worst-case speed. (b) and (c) are costed in the recommendation, not built.
  Answer: (a) with no internal IRAM pool at all. This measures the full internal-RAM gain and the worst-case speed. (b) and (c) are costed in the recommendation, not built. (default applied automatically)
- Q2 — How to get the executable view: the IBUS alias of the existing DBUS PSRAM heap mapping (shared linear space), or a second `esp_mmu_map(..., ESP_MMU_MMAP_FLAG_PADDR_SHARED)` mapping with EXEC caps.
  Default: the IBUS alias, since it adds no MMU entries and no mapping bookkeeping. The write-up documents the alternative and the Builder falls back to it if ESP-IDF refuses or flags the alias in a way it can see at build time.
  Answer: the IBUS alias, since it adds no MMU entries and no mapping bookkeeping. The write-up documents the alternative and the Builder falls back to it if ESP-IDF refuses or flags the alias in a way it can see at build time. (default applied automatically)
- Q3 — How the A/B switch is exposed: a `dbt flash kernel --psram-exec` flag over an env-gated overlay, an env var alone (BLE-01 style with raw `idf.py`), or a new `board.yaml` key.
  Default: the dbt flag with a separate build dir and sdkconfig (AC3 to AC5). The env-only route can leave the setting in the cached root `sdkconfig`, and a `board.yaml` key would be a product change.
  Answer: the dbt flag with a separate build dir and sdkconfig (AC3 to AC5). The env-only route can leave the setting in the cached root `sdkconfig`, and a `board.yaml` key would be a product change. (default applied automatically)
- Q4 — Where `execbench` ships: in `t-embed-gfx` `apps_flash`, in `apps_sd`, or in a new benchmark-only profile.
  Default: `t-embed-gfx` `apps_flash`, together with `klog` and `rm`. This is the probe profile the campaign used, a headless run cannot write the SD card without MTP, and `test_assets_sd.py` already allows system bins in flash.
  Answer: `t-embed-gfx` `apps_flash`, together with `klog` and `rm`. This is the probe profile the campaign used, a headless run cannot write the SD card without MTP, and `test_assets_sd.py` already allows system bins in flash. (default applied automatically)
- Q5 — Whether the launcher frame-time lines are permanent or gated.
  Default: permanent `DLOGI`. Two cheap lines (first frame, then one per 32 frames) are measurement tooling the next display work can reuse. They are removed if the recommendation says so.
  Answer: permanent `DLOGI`. Two cheap lines (first frame, then one per 32 frames) are measurement tooling the next display work can reuse. They are removed if the recommendation says so. (default applied automatically)
- Q6 — What `free` and `exec_pool_stats` report in configuration B, where there is no IRAM pool.
  Default: size 0, used = bytes of app code currently live in PSRAM, with no struct or ABI change. `free` then prints `exec pool <used> / 0`, and the write-up notes it.
  Answer: size 0, used = bytes of app code currently live in PSRAM, with no struct or ABI change. `free` then prints `exec pool <used> / 0`, and the write-up notes it. (default applied automatically)
- Q7 — Whether to measure with a 32 KiB ICache (`CONFIG_ESP32S3_INSTRUCTION_CACHE_32KB`) as a third configuration.
  Default: no. Measure at the shipped 16 KiB, and list the 32 KiB ICache in the recommendation as a lever, with its internal-RAM cost.
  Answer: no. Measure at the shipped 16 KiB, and list the 32 KiB ICache in the recommendation as a lever, with its internal-RAM cost. (default applied automatically)
- Q8 — Whether iconcache's real end-to-end render time should be measured, which needs a timing line in iconcache, rather than `execbench icons`.
  Default: `execbench icons` measures the render on the same renderer sources, and the real iconcache run is used only to show it fits beside the launcher. iconcache's code stays untouched.
  Answer: `execbench icons` measures the render on the same renderer sources, and the real iconcache run is used only to show it fits beside the launcher. iconcache's code stays untouched. (default applied automatically)
- Q9 — Whether the Kconfig is offered on other SPIRAM S3 boards (esp32s3-devkitc runs the kernel from PSRAM with XIP, `psram_kernel_exec` default `psram`).
  Default: yes. It is visible wherever its `depends on` holds, but untested and documented as such. On an XIP-from-PSRAM build the flash-write stall does not apply.
  Answer: yes. It is visible wherever its `depends on` holds, but untested and documented as such. On an XIP-from-PSRAM build the flash-write stall does not apply. (default applied automatically)
- Q10 — Where the final results live.
  Default: in this spec's *Board run results* and *Recommendation* sections and in `docs/dev/psram-app-exec.md`, both filled by the orchestrator in the same delivery. ADR 057 moves from Proposed to Accepted or Rejected only on the owner's decision.
  Answer: in this spec's *Board run results* and *Recommendation* sections and in `docs/dev/psram-app-exec.md`, both filled by the orchestrator in the same delivery. ADR 057 moves from Proposed to Accepted or Rejected only on the owner's decision. (default applied automatically)
