# ADR 057 — App code in PSRAM: an opt-in study build, not a default

**Status:** Proposed · 2026-12-15 — the board run is recorded (study done, results recorded, owner decision pending); it moves to Accepted or Rejected only on the owner's decision after PSRAM-EXEC-01's board runs (ROADMAP §6).

## Context

Every app's `.text`/`.literal` is carved from `s_exec_pool`, one internal IRAM block of `CONFIG_DUNEOS_EXEC_POOL_KB` (64 KiB). On the T-Embed CC1101 (ESP32-S3, 8 MB PSRAM) it is the limiting resource: `iconcache` cannot load beside the launcher (`alloc failed: exec pool`). The same apps' data, heap and stack are already in PSRAM on PSRAM boards. The T-Embed runs the *kernel* from flash (`psram_kernel_exec: flash`, PSRAM-01: app load 4.0 s with the kernel in PSRAM, 1.16 s without), so every SPI1 flash write there (`/data` LittleFS, NVS) suspends the external-memory cache and stalls anything fetched from, or reading, PSRAM.

## Decision

**Study it, prototype it behind an opt-in switch, and decide from measurements.** Nothing in the default product changes.

- `CONFIG_DUNEOS_PSRAM_APP_EXEC` (`kernel/duneos_loader/Kconfig`): `bool`, `default n`, `depends on SPIRAM && IDF_TARGET_ESP32S3 && !DUNEOS_TARGET_QEMU`. Set only by the overlay `sdkconfig.psram-exec`, which the root `CMakeLists.txt` appends when `DUNEOS_PSRAM_EXEC` is set, which only `dbt flash kernel --psram-exec` does, in its own `build-psram-exec/` and `SDKCONFIG`. No `board.yaml` key, no profile or `sdkconfig.defaults` line; the default `flash kernel` refuses a root `sdkconfig` with the symbol on.
- When on: each app's code is one PSRAM block (cache-line aligned and sized, per-app, freed on unload), written through the heap's data-bus pointer and executed through the **instruction-bus alias** of the same pages (`0x3C000000 + x` to `0x42000000 + x`: the S3 shares one MMU entry between the two buses, so there is no new mapping). The loader writes the data cache back, invalidates the instruction cache for the range and `isync`s before the app runs. No IRAM exec pool is allocated; `exec_pool_stats` reports size 0 and used = live code bytes.
- `exec_psram.c` holds the pure arithmetic (bus-address translation, line rounding), compiled by `tests/host`.
- Measurement tooling ships with the study: one `exec: '<name>' <n> B at 0x<hex> (<iram|psram>) load <n> us` loader line per launch, launcher frame-time lines, and the `execbench` bin in the `t-embed-gfx` flash profile. The board procedure and results table are in `specs/SPEC-psram-exec-01-study.md`.
- The feasibility write-up, with ESP-IDF `file:line` citations, is [`docs/dev/psram-app-exec.md`](../dev/psram-app-exec.md): the executable-view options, cache coherence, alignment, L32R range, the cache-suspended windows and the DuneOS code paths that open them, why no IRAM-safe ISR reaches app code, and why `CONFIG_SPIRAM_XIP_FROM_PSRAM` is off on the T-Embed.

**No ABI change**: no export, no struct, no `DUNEOS_ABI_VERSION` bump.

## Alternatives considered

- **A second `esp_mmu_map(..., ESP_MMU_MMAP_FLAG_PADDR_SHARED)` mapping with execute capability.** The documented route, and the fallback if the alias faults on the board; it costs 64 KiB of MMU address space per app and a mapping handle to release. Not built.
- **One fixed PSRAM exec pool reusing the pool allocator**, or **PSRAM only for apps that do not fit the IRAM pool.** Both cost less PSRAM churn and keep the small apps fast; they depend on MEM-01's allocator (PR #174) and are costed in the recommendation, not built.
- **XIP-from-PSRAM for the kernel** (`psram_kernel_exec: psram`): removes the flash-write stall for everything, at the PSRAM-01 load-time regression. A lever, not part of this study.
- **A 32 KiB instruction cache** (`CONFIG_ESP32S3_INSTRUCTION_CACHE_32KB`): helps PSRAM-resident code, costs 16 KiB of internal RAM. A lever, not built.

## Consequences

- The prototype cannot be proven without hardware. An incorrect alias, mapping or cache maintenance shows as `IllegalInstruction` or `InstrFetchProhibited` on the first PSRAM-exec launch; the recommendation then records the failure.
- On the T-Embed, app code in PSRAM stalls for the duration of every flash write; a long erase stalls the launcher's frames. App code also shares the 16 KiB instruction cache and the MSPI with the kernel's flash fetches, so the kernel itself may slow.
- `esp_cache_msync()` must not run during a flash operation. The loader lock does not cover `/data` or NVS writers, so a load that overlaps one is a documented hazard of the prototype, not a prevented one.
- LEG-37: the load path runs on `main_task`. The new helpers are out of line and hold no large locals; the board run is mandatory before any default.
- A PC in `0x42xxxxxx` can be the kernel's flash code or an app's PSRAM code; the `exec:` line's range tells them apart.
- `execbench` is capped at 32 KiB of code so it loads in both configurations.

## Recommendation

Study done, results recorded in `docs/dev/psram-app-exec.md` (T-Embed, 2026-12-15). The study recommends adopting it on PSRAM boards: 64 KiB of internal RAM freed (largest internal block 31 KiB to 74-94 KiB) and the exec-pool limit removed, against code that misses the 16 KiB ICache running about 4x slower, flash writes 8.6% slower, and ordinary app code and rendering within 1%. No panic, canary or WDT line. The Kconfig default stays OFF and this ADR stays Proposed until the owner decides; the work needed to make it the default is listed in the write-up.

## Related

[008](008-memory-fragmentation.md) (static-first memory), [039](039-qemu-test-bench.md) (what the bench does not cover), `docs/dev/psram-app-exec.md`, ROADMAP PSRAM-EXEC-01 and PSRAM-01.
