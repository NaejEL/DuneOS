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
   RTC SLOW is 8 KiB and already holds the liveness and TWDT records, so the ring shrinks from
   16384 B to 7680 B plus a 20 B header, and all of it leaves DRAM `.bss` (`_heap_start` drops by
   about 16 KB). The header (magic, layout version, capacity, a check word over those, and the
   write position) is validated once per boot by `klog_ring.c`, a pure unit tested on the host:
   a valid header keeps the ring (so `klog` after a warm or panic reboot still shows the previous
   boot, behind one `--- ring kept from previous boot ---` line), anything else resets it. RTC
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
- **Policy and checks.** The choice follows the chip, `dcache_kb` and whether the board has PSRAM; there is no new board key. Any other chip, an S3 with a 64 KB cache, or an S3 with PSRAM (the T-Embed) gets an empty implementation: on the T-Embed the 32 KB bank served first raised the largest block by 24 to 28 kB but INTERNAL free fell by 3.4 to 4.0 kB in every state, a cost whose cause was not found, so its image keeps ESP-IDF's own map. The build stops (`#error`) on any ESP-IDF version other than 6.0.1, and static assertions pin the region constants, so an upgrade has to re-read the memory layout. Each boot checks the region table against the constants and prints one line, or `heap map check failed: <reason>`: a 64 B internal probe lands in the bank, a DMA probe is DMA-capable, no allocator heap overlaps the 16 KB window, and a pattern written to the pool reads back. A failed pool check leaves `/tmp` on the heap; a failed bank check lets the boot continue.
- **Light sleep.** The data cache is invalidated entirely after a CPU power-down when tag retention is off (`rtc_cntl_hal.c`), which would wipe the pool. Nothing enters light sleep today. A change that does must clear or retain the pool first.
- **Free.** INTERNAL free drops by up to 16384 B (less the `/tmp` chunks that moved out of the heap) because the 16 KB half-cache leaves the allocator; that space was a last resort and unsafe for stacks.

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
