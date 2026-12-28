# ADR 008 — Memory fragmentation strategy: design layer, not allocator

**Status:** Accepted · 2026-05-19

## Context

DuneOS targets RAM-constrained MCUs. The smallest validated board (M5Stack CardPuter, ESP32-S3FN8) has 320 KiB of internal DRAM and no PSRAM. With four concurrent app slots, several kernel daemons, FreeRTOS overhead, and driver state, the working set is tight. The classic failure mode on such systems is not running out of memory — it's fragmentation: `malloc(8192)` fails not because there's no memory but because no contiguous block of 8 KiB exists.

The roadmap had silently relied on three anti-fragmentation mechanisms that were never named as a strategy:

1. **Per-app pools** (Phase 20, shipped): per-app allocations returned whole when the app exits — implicit "compaction on exit" for free.
2. **A TLSF allocator inside the app's pool** (Phase 20): O(1) best-fit for the in-pool `malloc`/`free`, minimising internal fragmentation.
3. **Static-storage handles** (now [[ADR-002]]): kernel tasks/mutexes/semaphores/queues never `malloc`, so the bulk of kernel-side allocations is gone.

Without a centralised statement, every future code change risks re-introducing fragmentation through a careless `heap_caps_malloc` in a hot path. There's also the question of compaction: without an MMU, pointers are absolute, so live objects can't be moved. This needs to be made explicit so nobody wastes a phase trying to "add a defrag pass".

## Decision

DuneOS treats memory fragmentation as a **design-layer concern**, addressed through four pillars and one explicit non-goal:

**Pillar 1 — Static-first for kernel handles.** Per [[ADR-002]], OSAL primitives use caller-provided storage. No malloc-allocated tasks, mutexes, semaphores, or queues in the kernel. This eliminates the bulk of per-operation allocations.

**Pillar 2 — Per-app pools, freed whole.** An app's backing memory is not one block but separate allocations: its code in the loader's exec pool, and its data pool (`.data`/`.bss`/`.rodata`), task stack and, when the manifest declares `heap_size`, heap pool, each carved from the app arena — a contiguous DRAM block reserved at boot and served by its own `multi_heap` (ADR 025; skipped on PSRAM boards, where they come from the general heap). When the app exits the supervisor frees each of them whole (`slot_heap_free` for the heap pool). **This is the closest thing DuneOS has to "defragmentation on app exit" — and it's already in place.** No additional defrag pass is needed or possible.

**Pillar 3 — TLSF inside the app pool, run by the kernel.** *Amended by TLSF-01 (2026-12).* The allocator is ESP-IDF's `multi_heap`, which is TLSF (Two-Level Segregated Fit: O(1) allocate and free, low fragmentation under real workloads — `multi_heap.c` calls `tlsf_create_with_pool`). It stays in the kernel rather than in `libdune.a`: a copy in every `.dap` would cost about 3 KiB of exec pool per app, take `heap_used` away from `ps`, and isolate nothing more, since the allocator's metadata sits in the same pool either way. An app reaches it through `malloc`/`calloc`/`realloc`/`free` in `duneos_mem_api_t`, which the kernel routes to the caller's pool: for the app's own task by its slot, for a pthread by the owner it inherited at creation (transitively), checked against the slot's generation so a thread that outlives its app gets `NULL` instead of a freed pool. A free or realloc classifies its pointer first (`app_heap.c`): the live pool, app memory with no live pool (ignored, logged), or the kernel heap — never handing pool or arena memory to `heap_caps_free`. The pool takes a spinlock only while the app has threads: a task cannot be deleted inside a critical section, so the reap never finds the lock held by a task it killed, and a single-task app keeps the unlocked path where an allocator fault stays an app crash. **The cost: in an app that has threads, an allocator fault in its pool — a TLSF header the app overwrote, for instance — happens with interrupts masked and panics the kernel, where it used to kill the app only.** `ps` reads `heap_used` as the drop of `multi_heap_free_size()` since the pool was empty, an O(1) counter read, never a walk of a pool its app may be changing. A `realloc` that moves a block in a shared pool copies outside the critical section; if the app is reaped during that copy, a thread that outlived it writes into the freed pool — the one window where such a thread still touches pool memory, alongside its ordinary reads and writes of blocks it already holds. An app without `heap_size` still allocates from the kernel heap. *Amended by TLSF-02 (2026-12): a captured run has a pool too.* `captured_pool_init()` carves one fixed pool (`CONFIG_DUNEOS_CAPTURED_POOL_KB`, 8 KiB) from the app arena at boot, first, while the arena is whole, and never frees it. The loader's `run_captured` brackets the app body with `duneos_supervisor_captured_enter`/`leave`: enter lends the pool to the shell's slot by swapping its `heap_handle`/`heap_pool_*` (`captured_pool.c`, pure and host-tested), so the captured app's `malloc` takes the exact TLSF-01 path of a pooled app, and leave swaps the slot's own binding back and resets the pool by registering the same block again. Leave runs after the `setjmp` on both the return and the `duneos_exit` longjmp path; `slot_heap_free` also returns the pool before freeing the slot's own, so a host killed mid-run never frees the shared block. Whatever the run leaked is reclaimed with the reset; a captured pointer kept past it classifies as orphan (in the arena, in no live pool) and `free` ignores it. Where no pool was carved (a no-PSRAM board whose arena shrank below four times the pool, or a PSRAM carve that failed at boot) the run stays on the kernel heap; PSRAM boards carve their pool from PSRAM since TLSF-03. The pool is one block shared by the one captured run at a time (`captured_acquire` is exclusive). **Trade-off:** the 8 KiB pool is carved first from the 64 KiB default arena, so spawned apps' stacks and data pools have 8 KiB less to share; on a no-PSRAM board such as the CardPuter that moves the point where a spawned app falls back to the general heap earlier. While the pool is lent, every owner resolving to the shell's slot (its pthreads included) allocates from it, and its blocks die with the reset.

**Pillar 4 — Caps as placement strategy.** Per [[ADR-003]], large allocations (>8 KiB — framebuffers, app pools, network buffers) request `OSAL_MEM_EXTERNAL` to land in PSRAM on boards that have it, reducing DRAM pressure. Small frequent allocations stay in `OSAL_MEM_DEFAULT` (DRAM). The 8 KiB threshold is heuristic, not a hard rule — callers use judgment.

**Non-goal: compaction.** DuneOS has no MMU. Pointers are absolute. Moving a live object is impossible without a recompile. **No phase will attempt compaction.** The only "free defrag" event is app exit, and Pillar 2 already captures it.

**Operational policy — no new runtime allocations in kernel hot paths.** Code review for every kernel-side PR asks: "does this introduce a `heap_caps_malloc` / `osal_mem_alloc` that runs after kernel init?" If yes, the contributor must justify in the PR description why pre-allocation at init or static storage doesn't suffice. Drivers may allocate at init; nothing should allocate in `read()`, `write()`, ISR paths, or supervisor scheduling decisions.

**Tripwire — log allocation failures distinguishably.** When `osal_mem_alloc` returns NULL on a path that isn't a one-shot init, log via `klog_w("memory: alloc %u B failed (possibly fragmenting)", size)`. If kernel-side allocation failures start appearing in `klog` on long-running boards, fragmentation is winning and a code review is overdue.

## Consequences

- Pillar 3's TLSF is load-bearing — it's the only allocator-level anti-fragmentation mechanism, and the rest of the strategy assumes it's there. It only holds for what lands in the pool, which is why TLSF-01 routes every task of an app to it.
- New phases (especially 26-27) inherit a clear rule: prefer pre-allocation, prefer static storage, prefer per-app pools. PR review gets a concrete checklist.
- The kernel's existing `vfs_tmp.c` (heap-backed RAM filesystem) and `klog` ring buffer (static since RAM-03: RTC SLOW memory on the ESP32-S3) are already pre-allocated at init — they conform. Future kernel features must follow the same model.
- An eventual MMU-equipped target (deep future, not in current roadmap) could revisit Pillar 4 (compaction becomes possible), but the other three pillars remain valid regardless.
- No defrag/compaction work appears in the roadmap. If a contributor proposes one, this ADR is the answer: it's impossible by construction (no MMU), and the existing pillars already capture every defrag opportunity that exists.

## Alternatives

- **Add a compaction pass at idle** — rejected, impossible without MMU. Documented here so the discussion doesn't reopen.
- **Single global heap + manual reference counting** — rejected. Fragments globally with no per-app cleanup boundary; loses the implicit defrag-on-exit benefit.
- **Pool-per-object-type (slab allocator)** — considered, deferred. Could supplement Pillar 1 if profiling shows fragmentation from small irregular allocations. Adds complexity; not justified until measured pressure appears.
- **Larger pre-allocation buckets in supervisor** — rejected. Would waste memory on small apps to benefit large ones. The per-app declared `heap_size` already captures this — apps that need more ask for more.

## Addendum — TLSF-03: Pillar 3 on PSRAM boards (2026-12-13)

The fixed captured pool of TLSF-02 now exists on PSRAM boards as well: 32 KiB carved once at boot from PSRAM (`OSAL_MEM_EXTERNAL`), where the no-PSRAM boards carve 8 KiB from the app arena. Leaks of a captured run are reclaimed there too, and an over-pool request returns `NULL`/`ENOMEM`. See the ADR 016 addendum for the classification rule and the DMA assumption.

## Addendum — HEAP-PSRAM-01: per-app pools follow Pillar 4 (2026-12-15)

The per-app heap pool was the one app block that ignored Pillar 4: on a PSRAM board it came
from internal RAM, whose largest free block was 31744 B, so the T-Embed refused `radar`
(`heap_size` 40960; 49152 B asked) with 8 MB of PSRAM free. A pool above 8 KiB is now one
`OSAL_MEM_EXTERNAL` block, falling back to the internal path (with one `klog_w`) only if PSRAM
fails; pools of 8 KiB or less and every no-PSRAM board are unchanged. Task stacks stay internal
(ESP-IDF PSRAM stacks need `CONFIG_SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY` and break while the cache
is disabled). A PSRAM pool is not DMA-capable; see `docs/dev/kernel-internals.md` for why no
driver needs it to be.

## Addendum — MEM-01: bounded load transient and exec-pool hole reuse (2026-12-15)

ICONS-02 grew the CardPuter launcher by 4 KiB of code and the board stopped starting
it: the loader read each `.rela.*` section with one `malloc`, and the launcher's
`.rela.text` (38988 B) outgrew the 31744 B largest free block, failing with an
unlogged `ENOMEM`. Two rules follow. **No load buffer scales with the code**: relocations
are read through a fixed 1020 B chunk, so the transient peak is the section tables, symtab
and strtab plus that chunk. **The exec pool reuses holes**: freed extents anywhere serve
later loads and coalesce, replacing the bump allocator that lost a hole under a live app
until reboot. Every launch allocation that fails logs `alloc failed` with the source's
largest free block, and `dbt system size` carries a RAM gate calibrated on measured
board capacity (`boards/<board>/ram_budget.yaml`).

## Addendum — RAM-02: heap code in flash, autoboot list off `.bss` (2026-12-16)

The owner rules out shrinking the 64 KiB app arena (fragmentation, above), so WiFi on the
CardPuter (`duneos_wifi_init()` refuses below 56320 B free / 16384 B largest) has to come
from elsewhere. Two changes, measured on a `cardputer-full` board run (main `170a0cac`
as B0, + RAM-02 as B2): idle free 62248 B -> 90880 B, largest block 31744 B -> 46080 B,
heap total 310028 B -> 338264 B. With WiFi up the launcher still loads (free 30796 B,
largest 18432 B), and `wifi init deferred` is gone.

- `launch_autoboot()` (in the boot core, `kernel/duneos_boot/duneos_boot.c`; formerly the ESP-IDF `main` component) held `static duneos_app_info_t apps[DUNEOS_MAX_APPS]`,
  12928 B of permanent `.bss` for a path taken only when `/init.yaml` is missing. It is a heap
  block for the length of the call, freed after `duneos_supervisor_launch()` has copied the path.
- `CONFIG_HEAP_PLACE_FUNCTION_INTO_FLASH=y` (`sdkconfig.defaults`, every board): TLSF,
  `multi_heap_*`, `heap_caps_*` and the libc `malloc`/`free` wrappers run from flash
  (`_heap_start` 29056 B lower on the CardPuter). ESP-IDF then also moves the SPI master ISR
  to flash (`SPI_MASTER_ISR_IN_IRAM` depends on `!HEAP_PLACE_FUNCTION_INTO_FLASH`).

**The IRAM-ISR rule: no ISR registered with `ESP_INTR_FLAG_IRAM`, and no `IRAM_ATTR` function,
may call the heap.** The option is safe only on that condition: heap code is no longer
fetchable while the flash cache is off. The audit of DuneOS (specs/SPEC-ram-02) found no such
path: every DuneOS ISR is registered without the IRAM flag (so it is masked during a flash
operation), the one `IRAM_ATTR` function (the encoder PCNT callback) calls no heap function,
and the kernel's exception, stack-overflow and ROM-printf paths use static buffers.
`tools/dbt/tests/test_ram02_static_ram.py` enforces both halves. The residual risk is
ESP-IDF's own: the WiFi and coex adapters keep `IRAM_ATTR` wrappers that allocate
(`esp_adapter.c`, `esp_coex_adapter.c`), which only a board run with WiFi traffic during
LittleFS writes can exercise. That LEG-37 run, on the CardPuter and the T-Embed, gates the merge.

## Addendum — RAM-03: four more internal-RAM levers (2026-12-16)

On RAM-02 the CardPuter idles at about 90.4 KB free; with WiFi up it keeps 27 KB, and a
2-minute stress (an `iw scan` loop, `cp` to `/sd` and `/data`, the launcher on screen) fell to a
6348 B low-water. The target is a stress low-water above 30 KB. Four levers, in the order the
owner fixed. All are static placements or lifetimes, so [ADR 003](003-allocation-classes.md)
(allocation classes) is unchanged.

1. **The klog ring lives in RTC SLOW memory** (`RTC_NOINIT_ATTR`, `CONFIG_DUNEOS_KLOG_RING_RTC`,
   on by default for the ESP32-S3 and, since the M5Stack Core's RAM work, the plain ESP32; other targets
   keep a 16 KiB DRAM ring behind the same code. The plain ESP32's RTC SLOW is the same 8 KiB, reachable by
   both CPUs, and the link of the `m5stack-core` kernel leaves 284 B of it free, from its linker map).
   Since 2026-12-27 the ESP32-P4 too, with 16 KiB in its 32 KiB of low-power memory.
   RTC SLOW is 8 KiB and already holds the liveness and TWDT records, so the ring shrinks from
   16384 B to 7680 B plus a 20 B header, and all of it leaves DRAM `.bss` (`_heap_start` drops by
   about 16 KB). The header (magic, layout version, capacity, a check word over those, and the
   write position) is validated once per boot by `klog_ring.c`, a pure unit tested on the host:
   a valid header keeps the ring (so the lines of the previous boot survive a warm or panic reboot,
   in `/sys/fs/pstore/console-ramoops-0`), anything else resets it. RTC
   FAST is not used: it is already given to the heap.
2. **The supervisor stack is measured before it is cut.** `CONFIG_DUNEOS_SUPERVISOR_STACK_SIZE`
   (default 7168 since the 2026-12-16 board run: worst peak 3676 B + 3072 B, rounded up to 1024; was 24576) and a `supervisor stack peak <used> of <total> B` line in klog.
   The default drops to the worst peak plus 3072 B (rounded up to 1024) only after a board run
   covered the deep paths (LEG-37). `app_main` now returns after the boot stack mark, so
   ESP-IDF frees `main_task` (stack 5120 + 512 B and its TCB) instead of leaving it blocked in
   `wait_all()`. The failure paths keep `kernel_idle()`.
3. **The MTP payload buffer is per SendObject.** The 8 KiB buffer was taken when a host
   configured USB and kept until a bus reset, on every battery-less run. `mtp.c` now takes it
   through an allocator it receives at init when SendObject starts, and gives it back when the
   transfer ends, however it ends. Datasets use their own 1 KiB buffer, allocated when the host
   configures USB. If the payload cannot be allocated, SendObject answers `General_Error`
   before the file is opened (an existing file is not truncated), one `klog_w` line is written,
   and the session stays usable. Under memory pressure a copy can now fail where it worked;
   before, MTP was missing altogether.
4. **`wifi_daemon` holds no survey buffer.** `static s_survey[32]` and its blob (about 3 KB of
   `.data`/`.bss` held for a feature only `wifiscan` uses) became one block taken before
   `duneos_wifi_survey()` and freed after the file is published, on every path
   (`apps/system/wifi_daemon/wifi_survey.h`, host-tested).

**`restart: no` cleanup.** Four profiles write `restart: no` unquoted, which YAML 1.1 reads as
`False`; three writers then printed `restart: False`, which the kernel's `parse_restart` maps to
the no-restart policy by accident. `load_profile` now maps `False` to `"no"`, and the three
writers and the diff print `no`. The kernel is unchanged.

Board figures and the supervisor resize are recorded in the PR and `ROADMAP.md` once the board
run is done.


## Addendum - exec placement on the plain ESP32

The plain ESP32 has no linear data alias for the part of its internal RAM that only holds code, and it spent the executable pool in 8-bit RAM through the per-word D/IRAM alias, with a code-sized staging copy for every load. The pool is now the IRAM-only range from the end of the kernel's code to the D/IRAM alias, reserved from the heap by the HAL (`SOC_RESERVE_MEMORY_REGION`, `hal_exec_ram.c`: carved through the allocator it lost about 3 KB to its control block and bucket rounding), sized at boot to that range less a 512 B guard and capped by `CONFIG_DUNEOS_EXEC_POOL_KB` (128 on the ESP32); it is 68832 B on the M5 Core. The loader writes it with aligned 32-bit accesses only (`exec_write.c`, tested against a memory that aborts on any other access) and the staging copy is gone. When one app's code does not fit, an overflow range, sized to that app, is taken from the 8-bit heap for as long as the app lives (at most 12288 B across all the ranges), with one warning, and returned when its last block is freed. The pool is the IRAM-only range plus up to four overflow ranges and a block never straddles two, so a code image larger than the IRAM-only part's largest free extent must still fit the overflow bound. Placement is the pool's best fit across the ranges, so an app of 4096 B or more is sent to the overflow when placing it in the IRAM-only part would break the one whole extent a board keeps for its biggest app (`CONFIG_DUNEOS_EXEC_KEEP_BYTES`, `exec_keep_bytes` in `board.yaml`; 47216 on the M5 Core for `bala`). On the M5 Core `uart_shell`, `btn_gpio`, `battery_daemon` and `bala` fit together in the 68832 B pool, so the 8-bit heap holds no code at idle and `wifi_daemon` is the one resident that runs from the overflow. A board whose IRAM-only region is under 8 KiB plus the guard falls back to a D/IRAM pool. `duneos_meminfo_exec_split()` reports the IRAM-only part apart; `duneos_meminfo_t` is unchanged, so the ABI stays 16.

## Addendum - MAIN-FIX-02 (2026-12-22): the arena fallback warnings of a shell command are expected

A board run printed `app arena could not serve N B (arena: largest ..., free ...) - kernel heap used` for 4688 B at boot and for 5568 B and 4656 B after the shell's `ps` and `free`. The warning is the SUP-03 rule (every arena fallback of 4096 B or more is logged); each line is the arena being full, not a fault.

- **At boot, CardPuter `cardputer-full`:** the boot set (`splash`, `kb_iomatrix`, `usb_shell`, `battery_pub`, `logd`, the launcher) takes data, heap and stack from the 64 KB arena in launch order. After `battery_pub` the arena's largest free block is 1152 B (free 1292 B), so the 4688 B stack of `logd` comes from the kernel heap. The launcher that follows is served from the arena's remaining blocks.
- **After boot, both boards:** the arena's largest block is 3712 to 3968 B (free 4.3 to 7.2 KB). A foreground command's stack is the size its manifest declares: `ps` 5568 B, `free` 4656 B, `klog` 4080 B. The first two do not fit and take the kernel heap (a `klog` stack of 4080 B is under the 4096 B logging threshold, so it falls back silently). They are released with the command.
- **Not a regression:** the M5Stack Core build before NET-RAM-04 (`63e7185d`) logs the same `ps` and `free` fallbacks with the same sizes.

The boot set is meant to fill the arena: a stack that falls to the kernel heap there is accepted by design, and the 4 KiB threshold is only for operator visibility. Neither the arena size nor any `stack_size` changes. A fallback of a foreground command is worth reading only when the heap's largest block would not serve it either (`alloc failed` with the source's largest free block names that case).

## Addendum — RAM-04: ISR code out of IRAM, a ROM flash driver and a 16 KiB data cache (2026-12-22)

On the ESP32-S3 every byte of IRAM past the first 16 KiB is a byte of heap that is not there: the linker reserves the same span from DRAM (`.dram0.dummy`). RAM-02 used this for the heap's own code; RAM-04 does it for ISR-side ESP-IDF code and adds two per-board levers.

**Lever A', in `sdkconfig.defaults` (every ESP-IDF board).** Static figures from `build-<board>/duneos.elf`, one build per step on the CardPuter, each step added to the previous one:

| Option | `.iram0.text` delta (CardPuter) | Adopted |
| --- | --- | --- |
| `RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH=y` | -2796 B | yes |
| `I2C_MASTER_ISR_HANDLER_IN_IRAM=n` | -816 B | yes |
| `GDMA_ISR_HANDLER_IN_IRAM=n` with `SPI_SLAVE_ISR_IN_IRAM=n` | -1936 B (alone, `GDMA_ISR_HANDLER_IN_IRAM=n` changes nothing: the SPI slave option selects it back on) | yes |
| `LIBC_LOCKS_PLACE_IN_IRAM=n` | -820 B | yes |

Totals: CardPuter 62739 -> 56371 B (`_heap_start` 0x3fca2610 -> 0x3fca0d10, 6400 B lower), T-Embed 70259 -> 63935 B (`.dram0.dummy` 55040 -> 48640, `_heap_start` 0x3fca60b0 -> 0x3fca47b0), M5Stack Core 60695 -> 55199 B (`_iram_end` 0x4008f11c -> 0x4008dba4, 5496 B lower, which grows the executable pool there by 5488 B, 68832 -> 74320 B on the board).

**AC4 audit, ESP-IDF v6.0.1.** The moved code is unreachable with the cache off, so nothing that runs with the cache off may call it.
- Ring buffers: the only `ESP_INTR_FLAG_IRAM` handlers linked are LEDC's fade ISR (`esp_driver_ledc/src/ledc.c:1597`, which touches no ring buffer or lock), the RTC handler (`esp_hw_support/rtc_module.c:100` allocates `rtc_isr`, `:74`, which walks a handler list under a spinlock), the brownout handler (`power_supply/brownout.c:101` registers `rtc_brownout_isr_handler` through `rtc_isr_register` with `RTC_INTR_FLAG_IRAM` on the ESP32 and ESP32-S3, `:104` being the other chips' branch; handler `:44-83`: register writes, `esp_rom_output_tx_wait_idle`, `esp_rom_software_reset_system`) and the VBAT handler (`power_supply/vbat.c:30`, `VBAT_INTR_ALLOC_FLAG`), none of which calls a ring buffer, a libc lock, I2C or GDMA; and, only under `CONFIG_PCNT_ISR_IRAM_SAFE`/`I2C_ISR_IRAM_SAFE`/`I2S_ISR_IRAM_SAFE`, none of which is set. The UART driver strips `ESP_INTR_FLAG_IRAM` from its interrupt unless `CONFIG_UART_ISR_IN_IRAM` is set (`esp_driver_uart/src/uart.c:2006-2016`, allocation at `:2057`); it is unset, so the UART ISR, which feeds the UART ring buffer, runs from flash with the cache on, which is the combination `RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH` requires. The USB-Serial-JTAG ISR allocates with flags 0 (`usb_serial_jtag.c:231`).
- TinyUSB (T-Embed, `espressif/tinyusb` in `dependencies.lock`): the link map of the T-Embed kernel (`build-lilygo-t-embed-cc1101/duneos.map`) places all 212 `espressif__tinyusb` input sections in flash (0x42...) and none in IRAM, so its DWC2 interrupt handler (`dcd_dwc2.c`) is not IRAM code and cannot be what the moved functions must be reachable from; the `esp_intr_alloc` call of that driver sits in `managed_components/`, which this audit could not open, so its flag is inferred from the placement, not read.
- WiFi blob: it does not register its interrupt through `esp_intr_alloc` at all; the adapter hands it `set_intr_wrapper` and `set_isr_wrapper` (`esp_wifi/esp32s3/esp_adapter.c:178`, `:638-640`), so no `ESP_INTR_FLAG_IRAM` allocation exists for it, and in the cross-reference table of the CardPuter map the first referrers of `xRingbuffer*`, `_lock_*` and `gdma_*` are `usb_serial_jtag`, `efuse`, `spi_common` and `rmt_tx`, never a WiFi archive. That table lists only the first referrer of each symbol, so it is evidence, not proof; the blob's own IRAM (11453 B on the M5) is not moved by this change, and AC12's flash writes with WiFi associated exercise it on the board.
- I2C master: IRAM-flagged only under `CONFIG_I2C_ISR_IRAM_SAFE` (`i2c_master.c:1494`), not set.
- GDMA: `gdma.c:982` and `:1014` ask for an IRAM interrupt only for a channel allocated with `isr_cache_safe`; the callers that set it are SPI master under `CONFIG_SPI_MASTER_ISR_IN_IRAM` (`spi_common.c:275`), I2S under `CONFIG_I2S_ISR_IRAM_SAFE` (`i2s_common.c:820`) and RMT transmit under `CONFIG_RMT_TX_ISR_CACHE_SAFE` (`rmt_tx.c:35`); none is set. SPI slave is not linked (nothing in `kernel`, `arch`, `platform` or `lib` uses it).
- libc locks: LEDC takes its lock only from task code (`ledc.c:426`, `:1668`), not from `ledc_fade_isr` (`:1217`).
- DuneOS: no source registers `ESP_INTR_FLAG_IRAM` and the one `IRAM_ATTR` function, `pcnt_event_cb` (`arch/xtensa_esp32s3/hal/hal_encoder.c:80`), calls only `pcnt_unit_get_count`, the decoder and the input push (`drv_input.c`, `portYIELD_FROM_ISR`). `tools/dbt/tests/test_ram04_iram.py` fails when an `IRAM_ATTR` function calls a ring buffer, `_lock_*`, `__retarget_lock_*`, `i2c_master_*` or `gdma_*` function, and when `pcnt_event_cb` or the input push do.

The residual risk is the one RAM-02 named: only a board run with flash writes under load can exercise an ESP-IDF path that was not read.

**Levers A and B, per board.** `flash_driver: rom | idf` (`CONFIG_SPI_FLASH_ROM_IMPL`) and `dcache_kb: 16 | 32 | 64` are typed keys validated by `duneos-bspgen.py` (ESP32-S3 only; `rom` refused with octal flash and a raw `kconfig:` entry for either symbol is refused). A board declares `flash_driver: rom` only after its flash manufacturer ID is read and found in the ESP32-S3 ROM driver's supported list, and `dcache_kb: 16` only if its throughput stays within the board run's bounds. On the CardPuter (GD25Q64, covered by the ROM driver) lever A is rejected: the loader reads every `.dap` through the flash driver and the ROM one made every app load about 60 % slower (launcher 44283 -> 69843 us). Lever B is declared there (`dcache_kb: 16`): +15924 B free over lever A' alone (155104 B at idle) with the launcher load unchanged (42167 us). The T-Embed declares neither (its data cache also serves PSRAM). The figures are recorded in the spec's board-run sections.

## Addendum — RAM-05: the S3's idle 48 KB serves the heap, or /tmp, never both (2026-12-23)

After the first WiFi use the CardPuter's largest free internal block fell from 114688 to 71680 B and stayed there: about 27 small permanent blocks (the lwIP thread, fourteen semaphores, a `/tmp` chunk, a supervisor slot) sat above the memory the WiFi driver gives back. Meanwhile 48 KB of internal RAM was unused. ESP-IDF 6.0.1 gives the two regions the type `DRAM`, served at medium priority, while the main `DIRAM` heap is at high priority, so both stay empty until the main heap is full.

- **The 32 KB bank at `0x3FCF0000`** exists when the data cache is 16 or 32 KB. It lies inside the data and DMA ranges, so it may hold data, stacks and DMA buffers. It is reserved at link time and added back at the very start of the boot with the `DRAM` type's own capabilities moved to high priority, never `EXEC` or `RETENTION`, so it serves every internal request before the main heap. The resident small blocks then land there and the main heap keeps its large contiguous run.
- **The 16 KB half-cache at `0x3C000000`** exists only with a 16 KB data cache (`dcache_kb: 16`, the CardPuter). It is read through the data cache, so it may hold only data that task code touches: a stack there fails the flash-operation stack check, a DMA buffer there is not DMA-capable, and anything read during a flash write faults. ESP-IDF advertised it as `INTERNAL` and `DMA`, a last resort a full main heap could have used for a stack. It is reserved at link time and **never given back to the allocator**: `/tmp` owns it as a fixed pool of 8 chunks of 2048 B, with the free list inside the free chunks. No capability bit is involved and no other code can obtain that memory.
- **Policy and checks.** The choice follows the chip, `dcache_kb` and whether the board has PSRAM; there is no new board key. Any other chip, an S3 with a 64 KB cache, or an S3 with PSRAM (the T-Embed) gets an empty implementation: on the T-Embed the 32 KB bank served first raised the largest block by 24 to 28 kB but INTERNAL free fell by 3.4 to 4.0 kB in every state, a cost whose cause was not found, so its image keeps ESP-IDF's own map. The build stops (`#error` in `hal_heap_map.c`: `ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(6, 1, 1)`) on any ESP-IDF version other than 6.1.1 (it was 6.0.1 when this was written; the 6.1.1 re-read is the addendum below), and static assertions pin the region constants, so an upgrade has to re-read the memory layout. Each boot checks the region table against the constants and prints one line, or `heap map check failed: <reason>`: a 64 B internal probe lands in the bank, a DMA probe is DMA-capable, no allocator heap overlaps the 16 KB window, and a pattern written to the pool reads back. A failed pool check leaves `/tmp` on the heap; a failed bank check lets the boot continue.
- **Light sleep.** The data cache is invalidated entirely after a CPU power-down when tag retention is off (`rtc_cntl_hal.c`), which would wipe the pool. Nothing enters light sleep today. A change that does must clear or retain the pool first.
- **Free.** INTERNAL free drops by up to 16384 B (less the `/tmp` chunks that moved out of the heap) because the 16 KB half-cache leaves the allocator; that space was a last resort and unsafe for stacks.

## Addendum — ESP-IDF 6.1.1: the IRAM-ISR audit redone (2026-12-24)

The RAM-02 and RAM-04 rule (no handler registered with `ESP_INTR_FLAG_IRAM`, and no `IRAM_ATTR` function, reaches the heap, a ring buffer, a libc lock, I2C or GDMA code, all of it in flash) was re-read against ESP-IDF v6.1.1 (`components/`). Method: every `ESP_INTR_FLAG_IRAM` site in the tree, in sources and in the private headers where most drivers define their flags, then the Kconfig symbol that gates it, then the body of the handler for `malloc`/`free`/`heap_caps_*`, `xRingbuffer*`, `_lock_*`/`__retarget_lock_*`, `i2c_master_*`, `gdma_*`. "Linked" is read from the link maps of the four bench kernels (`build-<board>/duneos.map`: CardPuter and T-Embed, ESP32-S3; M5Stack Core, ESP32; Guition, ESP32-P4), built with 6.1.1 on 2026-12-24. The column shows the CardPuter, and names another board where it differs (all with `HEAP_PLACE_FUNCTION_INTO_FLASH=y`, `RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH=y`, `LIBC_LOCKS_PLACE_IN_IRAM` and `GDMA_ISR_HANDLER_IN_IRAM` unset). In the CardPuter's map no IRAM (`0x403...`) input section comes from `esp_ringbuf` or `heap`, `esp_libc` contributes only `abort`, `assert` and `stdatomic`, `esp_driver_dma` only `gdma_link`, and none from `esp_driver_uart` or `esp_driver_i2c`.

| Handler (6.1.1 source) | Registered with the IRAM flag when | Linked | Body reaches heap, ring buffer, lock, I2C, GDMA |
| --- | --- | --- | --- |
| `rtc_isr`, `esp_hw_support/rtc_module.c:74`, `:100` | always | yes (IRAM) | does not reach: a spinlock and a list walk |
| `rtc_brownout_isr_handler`, `power_supply/brownout.c:44-83`, `:101` | `ESP_BROWNOUT_USE_INTR=y` | yes | does not reach: register writes, `esp_cpu_stall`, ROM print and reset; the callback is null, DuneOS registers none |
| `vbat_isr_handler`, `power_supply/vbat.c:81`, `:175` | `esp_vbat` started; DuneOS never starts it | no | does not reach: `xSemaphoreGiveFromISR`, sleep-mode registers |
| `SysTickIsrHandler`, `freertos/port_systick.c:72`, `:127` to `xPortSysTickHandler` `:191` | always | yes (`0x4037dd6c`) | does not reach: `xTaskIncrementTick`; the tick hooks are the interrupt watchdog's only (DuneOS registers an idle hook, `osal_freertos.c:571`, not a tick hook) |
| `timer_alarm_isr`, `esp_timer/src/esp_timer_impl_systimer.c:87`, `:198` | `ESP_TIMER_IN_IRAM=y` (the 6.1.1 default; the 6.0.1 audit did not list it) | yes | does not reach: `timer_alarm_handler` (`esp_timer.c:564`) only does `vTaskNotifyGiveFromISR`; `ESP_TIMER_SUPPORTS_ISR_DISPATCH_METHOD` is unset, DuneOS timers use the task dispatch (`osal_freertos.c:469`), and the `free(it)` of `timer_process_alarm` (`:505`) runs only in `timer_task` (`:551`) |
| `esp_crosscore_isr`, `esp_system/crosscore_int.c:42`, `:98` | `ESP_SYSTEM_IN_IRAM=y` (the 6.1.1 default; not listed in 6.0.1) | yes | does not reach: yield, spinlock, `esp_backtrace_print` and `task_wdt_timeout_abort` (`task_wdt.c:374`, early log only; the `calloc`/`free` of `task_wdt.c` are in add/delete/init/deinit, `:179`, `:217`, `:522`, `:659`) |
| interrupt watchdog (`int_wdt.c`) and `esp_ipc_isr` (`port/arch/xtensa/esp_ipc_isr_port.c`) | high-level interrupts, no `esp_intr_alloc` | yes | does not reach: no heap, lock or ring-buffer symbol in either file |
| `ledc_fade_isr`, `esp_driver_ledc/src/ledc.c:1222`, `:1609` | only after `ledc_fade_func_install` | yes on the CardPuter and the Guition, where IRAM holds only control functions | not registered: nothing in `kernel`, `arch`, `platform` or `lib` calls `ledc_fade_*`; the body only gives a semaphore (`:1324`), its `free` (`:1354`) is in the task-side deinit |
| `gdma` channel interrupts, `esp_driver_dma/src/gdma.c:1132`, `:1178` | channel created with `isr_cache_safe` | `gdma.c` linked | not registered: the callers that set it are SPI master under `SPI_MASTER_ISR_IN_IRAM` (`spi_common.c:295`, which `depends on !HEAP_PLACE_FUNCTION_INTO_FLASH`, and `spi_common.c:929` refuses an IRAM `intr_flags` without it), I2S under `I2S_ISR_IRAM_SAFE` (`i2s_common.c:1010`), RMT TX under `RMT_TX_ISR_CACHE_SAFE` (`rmt_tx.c:36`); none is set |
| I2C master, `esp_driver_i2c/i2c_private.h:42`, `i2c_master.c:1154` | `I2C_ISR_IRAM_SAFE` | `i2c_master.c`, `i2c_common.c` (the legacy `driver/i2c/i2c.c` is not) | not registered: the option is unset |
| UART, `esp_driver_uart/src/uart.c:2104-2113` | `UART_ISR_IN_IRAM`, which `depends on !RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH` | yes | not registered: the driver clears the flag; its ISR feeds the ring buffer from flash with the cache on |
| USB-Serial-JTAG, `usb_serial_jtag.c:225` | never (flags 0) | yes | `xRingbufferSendFromISR` and `ReceiveUpToFromISR` (`:80`, `:144`) run from flash with the cache on, as RAM-04 requires |
| PCNT, `esp_driver_pcnt/src/pulse_cnt.c:46` | `PCNT_ISR_IRAM_SAFE` (unset) | T-Embed only (275 B of IRAM: its control functions) | not registered; DuneOS's own `pcnt_event_cb` (`hal_encoder.c:84`) is `IRAM_ATTR` and still calls no heap function (`test_ram02_static_ram.py`) |
| GPIO, `esp_driver_gpio/src/gpio.c:570`; DuneOS `hal_gpio.c:97` | `gpio_install_isr_service(0)`: flag not given | yes | not registered |
| RMT TX `esp_driver_rmt/src/rmt_private.h:64`, RMT RX `:70` | `RMT_TX_ISR_CACHE_SAFE`, `RMT_RX_ISR_CACHE_SAFE` (both unset) | TX on the S3 boards and the Core; RX on the T-Embed only (sub-GHz and IR capture) | not registered. The RX handler still sits in IRAM (1046 B, `RMT_RX_ISR_HANDLER_IN_IRAM=y` by default); its interrupt has no IRAM flag, so it never runs with the cache off |
| 2D DMA `esp_driver_dma/src/dma2d_priv.h:33`, used by the PPA behind the Guition's rotation | `DMA2D_ISR_IRAM_SAFE` (unset) | Guition only (1920 B of IRAM) | not registered |
| SDMMC host `esp_driver_sdmmc/src/sd_host_sdmmc.c:104` | never (flags 0; `SD_HOST_SDMMC_ISR_CACHE_SAFE`, unset, only moves its memory) | Guition only, in flash | not registered |
| gptimer `gptimer_priv.h:50`, `adc_monitor.c:133` | `GPTIMER_ISR_CACHE_SAFE`, always | not linked on any of the four | not linked |
| TinyUSB (`dcd_dwc2.c`) | managed component, source not readable here | 212 sections in flash (`0x42...`), none in IRAM | not registered, inferred from the placement (as in RAM-04) |
| PSRAM and MSPI error handlers, `esp_psram/system_layer/esp_psram_mspi.c:35`, `esp_hw_support/mspi/mspi_intr/mspi_intr.c:25` | `ESP_PANIC_HANDLER_IRAM` (unset in the CardPuter build; `default n`) | compiled out on the S3 and the ESP32: `MSPI_LL_INTR_EVENT_SUPPORTED` and `PSRAM_CTRLR_LL_INTR_EVENT_SUPPORTED` exist only in the `esp32p4`, `esp32c5`, `esp32c61`, `esp32h4`, `esp32s31` HALs | on the Guition `esp_psram_mspi.c` is linked and registered with flags 0 (its code is in flash); on the T-Embed the object holds a 5 B stub; if it were, the handler logs and calls `abort()`, no heap (`mspi_intr.c:38-93`, `esp_psram_mspi.c:69-80`) |
| WiFi and coex, `esp_wifi/esp32s3/esp_adapter.c:178-191`, `esp_coex_adapter.c` | no `esp_intr_alloc`: the blob's interrupt goes through `xt_set_interrupt_handler` | yes | **not verifiable**: the adapter's `IRAM_ATTR` wrappers allocate (`wifi_malloc` `:71`, `wifi_calloc` `:97`, `calloc_internal_wrapper` `:417`, `esp_coex_common_malloc_internal_wrapper` `:127`), and whether the closed blob calls them from its interrupt is unreadable. This is the residual of RAM-02 and RAM-04, unchanged |
| P4 only: `esp_lcd_panel_dpi.c:286`, `esp_driver_dma/src/dw_gdma.c:52` (the DSI's DMA), `esp_eth_mac_esp.c:1200`, CSI/ISP/TWAI/parlio/touch/analog-comparator drivers | DSI under `LCD_DSI_ISR_CACHE_SAFE` and DW-GDMA under `DW_GDMA_ISR_IRAM_SAFE` (both unset), Ethernet under `ETH_MAC_FLAG_WORK_WITH_CACHE_DISABLE`; the others unconditionally | on the Guition: the DSI panel and DW-GDMA only | not registered: DuneOS sets no such flag and calls none of the unconditional drivers (the Guition's DSI vsync callback, `hal_dsi_display.c:57`, only gives a semaphore from the interrupt) |

Plain ESP32 (`m5stack-core` link map; `kincony-A16` uses the same sources): the same `rtc_module`, `brownout`, `port_systick`, `esp_timer`, `crosscore_int`, UART, I2C, I2S, SPI, RMT and LEDC sources apply, gated by the same symbols; the legacy ADC-over-I2S handler (`esp_adc/esp32/adc_dma.c:48`) is linked only by the continuous-ADC driver, which DuneOS does not use. `hli_api.c:204` is Bluetooth-only. The map confirms it: neither `adc_dma.c`, `dac_dma.c`, `ledc.c`, `gdma.c` nor `pulse_cnt.c` is linked on the Core, and its `esp_timer` alarm is `esp_timer_impl_lac.c:259`, whose interrupt body clears the alarm and calls the same `timer_alarm_handler`.

Every object whose source, or the private header it includes, names `ESP_INTR_FLAG_IRAM` or a cache-safe ISR option was looked up in the four link maps: the ones present are the rows above and nothing else.

**Verdict: no handler reaches the heap, a ring-buffer ISR function, a libc lock, I2C or GDMA code, except possibly through the WiFi blob, which cannot be read (flash writes with WiFi up are its run-time check).** The two new entries against 6.0.1, the esp_timer and crosscore handlers, were not in the earlier list; both are clean. `tools/dbt/tests/test_ram02_static_ram.py` and `test_ram04_iram.py` still hold the DuneOS half of the rule; the ESP-IDF half is the reading above and must be redone at the next ESP-IDF bump.

**Two safety nets change with 6.1.1.**

- The check that a task's stack is in internal RAM before a flash write now exists only under `CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM` (`spi_flash/cache_utils.c:124-125`, `assert(esp_task_stack_is_sane_cache_disabled())`). That option `depends on SPIRAM` (`freertos/Kconfig:573`) and defaults to `y` except on the plain ESP32, so a board without PSRAM (CardPuter, M5Stack Core) has neither the option nor the assertion: a stack placed in memory that is unreadable with the cache off (the 16 KB half-cache of RAM-05 is the case to watch) faults at the flash write with no early diagnosis. The stack placement rules of RAM-05 (`hal_heap_map.c`) and the arena are the only guard there. A PSRAM board keeps the assertion unless the option is turned off.
- The interrupt watchdog timeout default is 300 ms without PSRAM and 800 ms with it (`esp_system/Kconfig:281-285`). The T-Embed and the Guition P4 therefore run at 800 ms unless `board.yaml` sets it; the CardPuter stays at 300 ms (its build `sdkconfig` reads 300) and the `kincony-A16` sets 3000 ms itself. A longer timeout hides a long interrupt-off section for longer: the flash-write and `liveness_guard` budgets (BRICK-01) are what bound it, not this watchdog.

**RAM cost of the move, and the octal flash driver.** 6.1.1 took 3040 B of boot heap on the CardPuter, 3296 B on the T-Embed, 2576 B on the M5Stack Core (and 1360 B of its exec pool) and 2288 B on the Guition; every row is attributed in `project/net-ram-ledger.md`. ESP-IDF also links, on every ESP32-S3, a driver for octal Macronix flash: 2.1 KB of IRAM and 0.55 KB of DRAM. It is reached from two places. `esp_opiflash_init()` (`spi_flash/esp32s3/spi_flash_oct_flash_init.c`) runs at start-up only when the eFuse says the flash is octal, and `esp_flash_chip_mxic_opi` is one entry of the driver list that is matched by chip ID. The CardPuter and the T-Embed have GigaDevice quad chips (0xC8 0x4017 and 0xC8 0x4018), so neither place can use it: were their eFuse to say octal, the driver would refuse the GigaDevice ID and these boards would already abort today. They declare `flash_mode: quad` (ADR 040) and leave it out, which brings their losses to 176 B and 416 B. The owner accepted the remaining figures on 2026-12-24, the Core's 2576 B of heap and 1360 B of exec pool included, together with the `flash_mode` key. Most of the Core's loss (1852 B) is the WiFi blob and `wpa_supplicant`, which a port of the drivers to the LL headers does not touch; that port may offset it by savings in other drivers, to be measured by its stage LL-0. On an octal chip the missing driver is fatal: `esp_opiflash_init()` finds no driver, logs `No detected Flash chip` and calls `abort()` before the heap exists. That is why only a declared quad flash drops it.

## Addendum — BENCH-FIX-01: where a daemon lands in the exec pool (2026-12-23)

The loader takes the best-fitting extent from its low end. A daemon started by a foreground app therefore landed right behind that app; when the app left, the free space was cut in two, and the next foreground app of 20 to 26 KiB found no extent whole although the sum of the code fit (the CardPuter refused Settings with `hostapd` and `wpa_supplicant` resident). A sum cannot see that.

Placement now has two zones (`duneos_exec_pool_alloc_zoned`, used where the pool is one range): an app of at most `DUNEOS_EXEC_POOL_TOP_MAX` (10240 B) goes to the high end of the highest extent that holds it, the others keep the best fit from the low end. Daemons, services and commands cluster at the top; the big foreground apps (`usb_shell`, the launcher, Settings, the wifi app) keep one run of free space below them. The plain ESP32's IRAM-only range with overflow keeps its own rule. The host replay of the CardPuter's boot, the access-point and the Wi-Fi paths (`tests/host/test_exec_replay.c`) finds room for each relaunch with the new rule and reproduces the refusal with the old one. `dbt system size` carries the same model (`ExecPool` in `tools/dbt/rambudget.py`) and gates it per network daemon on a board without PSRAM.

The zones are not enough by themselves: `splash` and `networking` load at boot and leave, and a resident small service loaded between them keeps their two holes apart. With `cardputer-full`'s measured sizes the holes were 5604 B and 5008 B, and neither held `hostapd` (5876 B) or `wpa_supplicant` (6008 B) once Settings was resident, by 272 B and 404 B. The CardPuter profiles therefore start the services that stay (`kb_iomatrix`, `usb_shell`, `syslogd`) before `splash`, so the two holes are one run at the top. `dbt system size` replays the profile's own `init_flash` order, so an order that splits them is red.

## Addendum — an exec overflow on the ESP32-S3 without PSRAM (2026-12-24)

On the CardPuter the loader refused Settings, 27636 B of code at the time ("largest free extent 17748 B") while the internal heap held 147 KB with a 128 KB largest block, all of it D/IRAM and executable. The pool stays the first range, 64 KB at the same address with the same fast path. A load that no free extent of it serves now takes one range of the internal heap sized to that app (`exec_overflow_open`, the same machinery as the plain ESP32's overflow, `DUNEOS_EXEC_POOL_MAX_OVERFLOW=2` for this chip) and gives it back with its last block. Nothing about the write path changes: every address of that heap has the pool's linear alias, so relocations are written through it in place, and each app keeps its own exec block, so the exception and watchdog attribution, `ps` and the pointer checks need no pool bound. Placement is the pool's zoned allocation first (no `keep` rule on this chip), so a small app never goes to the overflow while the pool has room. The ranges hold at most `CONFIG_DUNEOS_EXEC_OVERFLOW_KB` (32 KB) together, and a range is refused, with one error line, when what remains of the internal heap would fall under `wifi_min_free_internal` (the watermark the WiFi driver already enforces) with the radio down, or under `CONFIG_DUNEOS_EXEC_OVERFLOW_FLOOR_NET` with it up (see the floor paragraph below). `dbt system size` models it (`_exec_rows`, `exec_overflow_max` in `boards/m5stack-cardputer/ram_budget.yaml`, source `computed` until the board run) and charges the overflow to the heap of the same scenario. PSRAM-exec boards, RISC-V and the plain ESP32 are unchanged. The M5 Core's overflow bound goes from 12288 B to 12544 B, the smallest rounded value that holds `wpa_supplicant` and `wpa_migrate` together during a `save_config`.

**What the overflow controls in the shared heap, and what it does not.** Controlled: the size (a range is the app's code rounded to 4 B, at most `CONFIG_DUNEOS_EXEC_OVERFLOW_KB` over all ranges, two ranges at most), the floor (refused under the radio-down or radio-up floor of internal heap left), that the range is one contiguous block, and that it goes back to the byte (a range is freed with its last block; `tests/host/test_exec_pool_s3.c` runs 20 cycles on the extent arithmetic and `tests/board/exec-overflow-s3.yaml` reads `MemFreeBytes` after the first and the twentieth). Not controlled: where in the heap the block lands, and which allocation lands beside it while it is held, since the heap is shared with every other task and driver and there is no allocator of our own for it. The heap serves a request from the smallest free block that holds it, so the block is normally cut from a smaller region and the largest free block stays, but nothing guarantees it. The one case that costs the largest block is a request only the largest block can serve: `dbt system size` now carries that as a row ("Network floor: exec overflow block", one contiguous block against the largest block the network leaves) and the board script prints `MemLargest` before, during and after 20 cycles with WiFi up and fails if it is not back within 1 kB. Taking the block from the high end of the largest region would need an allocator placement hint the heap does not offer, so the default placement stays; the comparison with it is a board measurement, not a figure here.

**The floor, and what the radio changes.** With the radio down the overflow keeps `wifi_min_free_internal` (44144 B on the CardPuter) free, the watermark the start itself tests. With the radio up its start reserve is spent and the heap serves its dynamic RX/TX buffers (8 + 8 of 1600 B, 25600 B) and each TCP connection (6144 B): the loader then keeps `CONFIG_DUNEOS_EXEC_OVERFLOW_FLOOR_NET` (32768 B, the ledger's `in_flight` plus one `tcp_connection`, rounded up) free. The loader asks the driver (`duneos_wifi_radio_up()`, true once a start has finished and until a stop begins). A start that begins after that read meets its own pre-flight and is refused cleanly with `ENOMEM`; one that began before it has not finished, so the larger down-floor applies and covers what the rest of the start takes (about 41 KB against 44144 B). The block is checked again once taken (a start that took the memory between the read and the allocation makes the loader free the block and refuse). The one window left is that read-to-allocation gap, with no sleep in it. A block outside `SOC_DIRAM_IRAM_LOW`..`HIGH` (RTC fast RAM is `MALLOC_CAP_EXEC` without the linear alias) is freed and refused. `dbt system size` applies the same two floors in every stage, reading the Kconfig value, and models the refusal as a row ("internal heap kept by the exec overflow", and the radio-up floor inside "Network floor: internal free").

**Growing the pool instead, with the corrected gate (cardputer-full, figures of 2026-12-24).** The earlier statement that both network stages were charged for the overflow was false: the daemon stages charged it to the internal RAM row only and the station and access-point floors did not carry it. They now carry it and the floor above, and credit back the launcher that handed off.

Inputs. Measured, 2026-12-24, build 54b86363: idle with the launcher (kb_iomatrix, usb_shell, syslogd, launcher) 150348 B free, largest block 128 to 132 kB; Settings and hostapd with the access point on 88 kB free, 78 kB largest; `tests/board/ram05_heap_map.yaml` on cardputer-train: idle 166776 B, the access point costing 41136 B (driver init 31168, lwIP 4012, wlan0 attach 544, ap0 up 5056, addressing 356). Measured earlier (2026-12-20, 5937e080): the station 41304 B, the largest block with it 31744 B. Code sizes (built, `dbt system size`): launcher 20564 B, usb_shell 23144 B, Settings 28936 B, wpa_supplicant 8128 B, hostapd 5500 B. Computed by the gate (`dbt system size`, `_daemon_rows` and `_scenario_checks`): every headroom below, and the larger pools' cost, which is their extra bytes taken from the idle free figure (a pool of 80 KB: 16384 B, 96 KB: 32768 B).

Load order of a stage: the boot services, the launcher when it is resident, the network daemon, then Settings asked back last. "Resident" means the launcher stays loaded; "stopped" means it handed off, which is how Settings is entered from it. Each cell is the worst headroom of any row of the stage in bytes, with the row that binds it; the figures are computed.

| Case | Pool 64 KB + overflow 32 KB | Pool 80 KB | Pool 96 KB |
| --- | --- | --- | --- |
| Idle free, launcher up (measured, minus the pool) | 150348 | 133964 | 117580 |
| WiFi up, launcher up (computed) | 109044 | 92660 | 76276 |
| Largest app (Settings, 28936 B) | one heap block while it runs | in the pool | in the pool |
| Launcher + Settings, radio down | 3832 (overflow bound) | 132 (exec pool) | 16516 (exec pool) |
| Settings + wpa_supplicant, launcher stopped | 280 (Settings' placement beside it) | 12568 (exec pool) | 15360 (largest block) |
| Settings + wpa_supplicant, launcher resident | 280 (the same placement) | -7996 (exec pool) | 8388 (exec pool) |
| Settings + hostapd, launcher stopped | 280 (placement sequences a to d) | 15196 (exec pool) | 31580 (exec pool) |
| Settings + hostapd, launcher resident | 280 (the same sequences) | -5368 (exec pool) | 11016 (exec pool) |

For the 64 KB pool with the overflow the cell is the placement of Settings in the pool's extents, not the heap. The heap rows of the same stages have more room: internal free after the overflow and the radio-up floor 28136 B (station, launcher stopped), 5984 B (station, launcher resident), 28180 B and 6028 B (access point), and the overflow block of 28936 B against the largest block the mode leaves: 31744 B for the station (headroom 2808 B), 79872 B for the access point (headroom 50936 B).

Reading it: the 64 KB pool with the overflow passes every case, launcher stopped or resident, at a tightest margin of 280 B, which is a placement figure and is the same with or without the overflow; its tightest heap figure is 2808 B for the station's largest block. It costs nothing at idle or with WiFi up. The 80 KB pool fails whenever the launcher is resident beside a daemon (Settings does not fit the pool then); the 96 KB pool passes every case with more room but takes 32768 B of every boot. Recommendation: keep the 64 KB pool and the overflow. The sizes are not changed here.

## Addendum — the heap of the Espressif boards is DuneOS's own (2026-12-27)

ESP-IDF's `heap` component is no longer built for any board. `lib/heap` takes its place: one allocator, the pieces of memory of each chip with what they can do, a lock of its own, and an ESP-IDF component of the same name that answers the 20 `heap_caps_*` functions the images link. The arena, the app pools and the captured pool run on the same allocator.

**Why not TLSF.** Three allocators ran the same calls, compiled for 32 bits. The figure is the smallest region, tables included, in which a trace runs without one refusal.

| Trace (mean of 6 to 8) | ESP-IDF 6.1.1 | TLSF 3.2 unmodified | `lib/heap` |
| --- | --- | --- | --- |
| kernel, apps, radio on and off | 278.9 KB | 281.9 KB | 270.3 KB |
| random, main region of the CardPuter | 222.4 | 222.2 | 216.1 |
| random, DRAM of the M5Stack Core | 135.5 | 140.1 | 130.5 |
| random, 16 KB app pool | 15.9 | 18.4 | 14.9 |
| table of a 300 KB region, of a 16 KB one | 1772, 416 B | 3200, 3200 B | 272, 208 B |

- ESP-IDF's copy of TLSF hands out the size rounded up to its class: 7 to 35 bytes lost per block at the peak against 6.5 for the other two. Unmodified TLSF does not, but its table is 3.2 KB whatever the region, and no option shrinks it.
- `lib/heap` keeps four classes per doubling, looks at 14 free blocks at most and keeps the one that fits best, cuts blocks up to 1 KB from the high end of the free block and larger ones from the low end, and cuts at the size asked.
- Time, counted in Xtensa instructions for a `malloc` and a `free`: 372 on average, 412 for TLSF, 362 for ESP-IDF's; the worst `malloc` seen is 594, against 442 and 409. Interrupts are masked meanwhile, as before. Reading how much is free no longer walks the heap with interrupts masked, and a `realloc` that moves copies with interrupts on.

**If `lib/heap` ever has to give way.** TLSF 3.2 left the tree once no board compiled it: it was the RP2350's, and the RP2350 takes `lib/heap`. It stays one clone away, `mattconte/tlsf` at commit `046e303`, under BSD-3-Clause. Coming back to it means writing again what it lacks to be a kernel's heap, the regions of a chip and their lock (`dheap_regions.c` does that for `lib/heap`), and running the three traces above first: its table takes 3.2 KB of every region, a fifth of a 16 KB pool.

**On the boards.** With the same script and system image, WiFi connected, the CardPuter ends nine minutes with 94676 B free and a largest block of 84 kB, against 89076 B and 57 kB for ESP-IDF's heap (images with the call trace); the M5Stack Core has 103120 B free at idle against 99484. Interrupts are masked for 11.3 us (median) and 105 us at worst per served call on the CardPuter, against 22.1 and 121. On the Core the worst is 193 us with the flash at 40 MHz on two lines and 52 us while running (70 at the start) at 80 MHz on four: the time is that of reading the code, not of the search, so the code stays in flash. The recorded calls, replayed on the PC, leave more free memory and a larger block with `lib/heap` than with ESP-IDF's or TLSF on all three traces.

**A full region is passed over without its lock**, on its bitmap. A block another core has off its list for a moment is missed that way, so nothing is refused before every region was asked under its lock.

**What the chips give.** The memory of the two start-up stacks becomes one piece with the main heap instead of a heap of its own. Two parts of the ROM's variables that no image uses are given to the heap: the ROM's USB driver (764 B) and the Bluetooth controller's interface (1620 B) on the ESP32-S3, the USB driver on the ESP32-P4, the SDIO loader (1088 B) on the ESP32. A build with Bluetooth or with the ROM's USB console keeps its own.

**The RP2350** has the same heap since the Espressif boards ran it, in the place of TLSF and of the list heap for small pools. Its interrupt stacks and core 1's start keep banks 8 and 9; what the area kept over a reset leaves (4296 B) is a piece of its own, served first. Blocks are multiples of 8 bytes there, which GCC for Arm counts on. In QEMU, after the shell and the tests: 187968 B free and 168 kB in one piece, against 185284 and 144.

**Not from an interrupt.** The heap refuses there and names the caller. The radio's interrupt handler, read in the closed libraries of the ESP32 and the ESP32-S3, reaches no allocation: it posts to a queue.

**Not offered**, because nothing calls it: allocation tracing, a list of blocks per task, block counts, regions with several levels of poisoning. `CONFIG_DUNEOS_HEAP_DEBUG` finds a write past a block and a write after free.
