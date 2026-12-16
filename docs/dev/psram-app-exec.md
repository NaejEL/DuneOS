# App code in PSRAM (PSRAM-EXEC-01)

A study, then a board.yaml choice, of running an app's `.text`/`.literal` from PSRAM on
an ESP32-S3 board that has it, instead of from the internal IRAM exec pool. Decision
record: [ADR 057](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/057-app-code-in-psram.md)
(Accepted for the T-Embed on the owner's decision of 2026-12-15; the default-on board run passed on 2026-12-16, see [Default-on board run](#default-on-board-run)). Spec: `specs/SPEC-psram-exec-01-study.md`.

Paths below under `esp-idf/` are ESP-IDF v6.0.1.

## Why

Today every app's code is carved from `s_exec_pool`, one internal IRAM block of
`CONFIG_DUNEOS_EXEC_POOL_KB` (default 64 KiB, `kernel/duneos_loader/Kconfig`). On the
T-Embed that pool is the scarce resource: `iconcache` does not fit beside the launcher
(`alloc failed: exec pool`). The data, heap and stack of apps are already in PSRAM on
PSRAM boards (`OSAL_MEM_EXTERNAL`); only the code is not. Moving it frees the pool's
internal RAM and lifts the "sum of live `.text` ≤ pool" limit, at a price in speed and in
exposure to flash-write stalls, which this study measures rather than guesses.

## How an executable PSRAM view is obtained

On the ESP32-S3 the two cache buses share one MMU linear space. IBUS covers
`0x42000000..0x44000000` and DBUS `0x3C000000..0x3E000000`
(`esp-idf/components/soc/esp32s3/include/soc/ext_mem_defs.h:17-24`); both are 32 MiB
windows of 64 KiB pages and 512 entries (`:70-73`), and the header asserts that the two
buses' linear address ranges are the same (`:105-110`, the `_Static_assert` at `:109`).
`mmu_ll_vaddr_to_laddr()` keeps the low 25 bits and `mmu_ll_laddr_to_vaddr()` ORs them onto
the bus base (`esp-idf/components/hal/esp32s3/include/hal/mmu_ll.h:31-56`); the page size is
always 64 KiB (`:66-71`). One MMU entry therefore serves a page on both buses: a PSRAM page
reached at `0x3C000000 + x` is reached at `0x42000000 + x` with no new MMU entry.

The PSRAM heap is mapped on DBUS only, with read/write capabilities
(`esp-idf/components/esp_psram/system_layer/esp_psram.c:290-312`), and only the data bus
is enabled for it there (`:311-312`); the single `CACHE_BUS_IBUS0` is already on for the
kernel's flash code (`esp-idf/components/hal/esp32s3/include/hal/cache_ll.h:23`,
`:559-586`).

Two ways to get an instruction-bus view of a PSRAM block:

1. **The alias (prototype, Q2).** The heap hands out a DBUS pointer `p`; the executable
   address is `p - 0x3C000000 + 0x42000000`. No new mapping, no bookkeeping, nothing to
   release. The cost is that ESP-IDF's virtual-address allocator does not know the IBUS
   range is in use; nothing else allocates from it on this build, but a future component
   that maps the whole IBUS window with `esp_mmu_map()` would collide.
2. **A second mapping.** `esp_mmu_map(..., ESP_MMU_MMAP_FLAG_PADDR_SHARED)` over the block's
   physical range with execute capability (`esp-idf/components/esp_mm/include/esp_mmu_map.h:53`,
   `:84`), the block's physical address from `esp_mmu_vaddr_to_paddr()` and back with
   `esp_mmu_paddr_to_vaddr()` (`:137`, `:152`). ESP-IDF's own PSRAM-XIP path maps text this
   way (`esp-idf/components/esp_psram/xip_impl/mmu_psram_flash.c:96-129`,
   `mmu_psram_flash_v2.c:88-96`, `:161`). It costs MMU entries (whole 64 KiB pages per
   mapping, 512 in total) and a handle per app to unmap.

The prototype uses the alias. The pure arithmetic is `kernel/duneos_loader/src/exec_psram.c`
(`exec_psram_ibus_addr`, host-tested by `tests/host/test_exec_psram.c`): it refuses any block
that is not wholly inside the DBUS window, so a heap that ever returned internal memory is
a load error, never a jump to a wrong address. If the first board run shows the alias
faulting, the second route is the fallback; the loader's placement function is the only
code that changes.

## Placement and the load path

With `CONFIG_DUNEOS_PSRAM_APP_EXEC=y` (`loader.c`, `exec_psram_place()`):

- `duneos_loader_init()` allocates no IRAM pool and logs `exec placement: psram`.
- `load_sections()` sizes `.text*`/`.literal*` as before, then allocates that many bytes,
  rounded up to a cache line, with `osal_mem_aligned_alloc(64, n, OSAL_MEM_EXTERNAL)`. The
  pointer is the *write* view; the alias is `app->exec_block`, the base every section
  address, relocation and `app_main` entry is computed from.
- Relocations write through the DBUS pointer in place: `to_write_ptr()` already redirects
  addresses in `[s_build_exec_base, +size)` to a write buffer, and here that buffer is the
  heap block. No staging copy, no `iram_word_dram_alias` (PSRAM takes byte stores).
- `load_commit_exec()` publishes the code (next section), then `isync`.
- `unload_locked()` frees the block; there is no LIFO reclaim.
- `exec_pool_stats` reports size 0 and used = bytes of app code currently live in PSRAM, so
  `free` prints `exec pool <used> / 0` (Q6). `duneos_meminfo_t` and the ABI are unchanged.

Every successful load logs one line, in either placement, the single source for
placement and duration:

```text
exec: '<name>' <n> B at 0x<hex> (<iram|psram>) load <n> us
```

## Cache coherence after the loader writes code

The loader writes the code through the data cache, which is write-back for PSRAM on the S3
(`SOC_CACHE_WRITEBACK_SUPPORTED`, `esp-idf/components/soc/esp32s3/include/soc/soc_caps.h:148`),
and the CPU then fetches it through the instruction cache from the same physical page.
`exec_psram_publish()` does, in order:

1. `esp_cache_msync(dbus_ptr, bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_TYPE_DATA)`
   — write the dirty data lines back to PSRAM (`esp-idf/components/esp_mm/esp_cache_msync.c:142-157`;
   C2M is the default direction, `esp-idf/components/esp_mm/include/esp_cache.h:20-47`).
2. `esp_cache_msync(ibus_ptr, bytes, ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_INST)`
   — invalidate the instruction-cache lines for the range, which may hold the previous
   tenant of the same PSRAM block (`esp_cache_msync.c:130-141`). C2M does not support the
   instruction type (`:144-146`), hence M2C.
3. `isync`, so the fetch pipeline discards anything already prefetched.

A failure of either call fails the load with `-EIO` rather than running unsynchronised code.

`esp_cache.h:67-68` forbids calling `esp_cache_msync()` during any flash operation unless
XIP-from-PSRAM is on. The loader serialises loads with `s_loader_lock`, but that lock does
not cover a `/data` LittleFS or NVS write by another task, so the rule is not enforced by
construction; the risk is recorded in ADR 057.

## Alignment and granularity

- **Cache line.** `esp_cache_msync()` rejects an unaligned address or size unless
  `ESP_CACHE_MSYNC_FLAG_UNALIGNED` is set (`esp_cache_msync.c:123-127`). The S3 line sizes are
  16, 32 or 64 B, so the block is aligned to and sized in multiples of 64 B
  (`EXEC_PSRAM_LINE`), which also keeps a neighbouring allocation out of any line that is
  written back or invalidated.
- **MMU page.** 64 KiB (`mmu_ll.h:66-71`) is the granularity of *mapping*, not of this
  allocation: the alias adds no mapping, so a 20 KiB app costs 20 KiB (plus the heap's own
  overhead). The second-mapping route would cost 64 KiB of address space per app.
- Section alignment inside the block is unchanged (4 B rounding in `load_sections()`).

## L32R range

Apps are built with `-mlongcalls` (`tools/dbt/constants.py`), so a call to the kernel is an
`L32R` load of the target address from a literal followed by `CALLX8`, not a `CALL8`
(±512 KiB). `L32R` reaches a literal up to 256 KiB *before* the instruction; `.literal` is
placed with `.text` in one contiguous block, so the range holds exactly as in the IRAM pool
(the benchmark app's 31 KiB of code and literals is the largest case built so far). ESP-IDF itself keeps `.literal`
next to `.text` on the instruction bus (`esp-idf/components/esp_system/ld/esp32s3/sections.ld.in:256-270`).
The distance from app code (`0x42…` PSRAM alias) to the kernel's own flash code (`0x42…` as well)
is irrelevant: it is never an immediate.

## What stalls app code: the cache-suspended windows

On the T-Embed `psram_kernel_exec: flash` builds with `CONFIG_SPIRAM_FETCH_INSTRUCTIONS=n`
and `CONFIG_SPIRAM_RODATA=n` (`tools/duneos-bspgen.py:1171-1183`; ROADMAP §4bis, PSRAM-01),
so `SPI_FLASH_CACHE_NO_DISABLE` is false
(`esp-idf/components/spi_flash/spi_flash_os_func_app.c:32`). Every SPI1 flash operation then
runs `spi_flash_disable_interrupts_caches_and_other_cpu()`: the other CPU is parked in
`spi_flash_op_block_func`, interrupts not in IRAM are disabled
(`esp-idf/components/spi_flash/cache_utils.c:161`, `:181-187`), and the external-memory
cache is suspended (`:340-347`, `esp_cache_suspend_ext_mem_cache()`). While it is off,
**nothing may be fetched from, or read from, PSRAM**, by either CPU.

Code paths in DuneOS that open such a window on the T-Embed:

- LittleFS on the `userdata` partition mounted at `/data` through `esp_littlefs`
  (`kernel/duneos_kernel/src/vfs.c`): system preferences (ADR 054) and the MTP index.
  This is the one a user can trigger repeatedly and the one `execbench flash` measures.
- NVS, `nvs_flash_init()` in `drv_wifi.c` and `arch/xtensa_esp32s3/hal/hal_wifi.c`, and
  every later NVS write the WiFi stack makes.
- The `sysbin` root, which tools write; not normally at runtime.
- Not a source: the SD card, on its own SPI bus.

An app whose code is in PSRAM stalls for the window's duration, like the tasks that already
have PSRAM stacks and data; it does not fault, provided it was *waiting* (the window is
entered with the CPU parked, so execution resumes at the next instruction). A long sector
erase stalls the launcher's frames; that is the figure the board run records. On the
XIP-from-PSRAM configuration the stall does not apply (`SPI_FLASH_CACHE_NO_DISABLE`), which
is the argument for turning it on (below).

## Can an IRAM-safe ISR or callback reach app code?

No path exists today. An ISR registered with `ESP_INTR_FLAG_IRAM` keeps running while the
cache is off, and must touch only IRAM/DRAM; if it called into PSRAM code it would fault
(`InstrFetchProhibited`/`LoadProhibited`). The kernel's own ISRs (GPIO edge handlers in
`drv_gpio.c`, the quadrature encoder, the I2S/SPI/USB callbacks) call only kernel code. The
ABI table and the libdune surface export no ISR or signal registration
(`api.h`/`libdune.h` carry none), so an app cannot install a function pointer that an
interrupt would call. App-supplied function pointers run on tasks: thread entries
(`pthread_create`) and nothing else. The one thing to keep true is that a future export that
runs an app callback from an interrupt must reject PSRAM-resident code; the loader's
`app->exec_block` range makes that check a single comparison.

## Why `CONFIG_SPIRAM_XIP_FROM_PSRAM` is off on the T-Embed, and what turning it on would change

`CONFIG_SPIRAM_FETCH_INSTRUCTIONS` plus `CONFIG_SPIRAM_RODATA` copy the *kernel's* code and
read-only data into PSRAM at boot and run them from there (`mmu_psram_flash.c:96-129`). That
removes the flash-write stall for the whole system. DuneOS measured the price
(ROADMAP §4bis, PSRAM-01): an app load took 4.0 s with them on and 1.16 s with them off,
because every kernel instruction then competes with app data for the PSRAM bus and the
16 KiB instruction cache. `psram_kernel_exec: flash` is therefore the T-Embed's setting.

Turning XIP on would (a) remove the cache-suspended windows and allow
`esp_cache_msync()` during flash operations (`esp_cache.h:68`), (b) put the kernel itself in
PSRAM, costing the load-time and frame-time regression above, and (c) use PSRAM for the
copy of the kernel image. It is not built here; it is a lever in the recommendation. The
`esp32s3-devkitc` board already runs this way (`psram_kernel_exec` default `psram`), where the
prototype is selectable but untested (Q9).

## Crash diagnostics

A backtrace PC in `0x42xxxxxx` is ambiguous: the kernel's own flash code is on IBUS too. Tell
them apart with the loader's log: each launch prints `exec: '<name>' … at 0x42xxxxxx (psram)`,
and the app's range is `[at, at + n B)`. A PC inside that range is app code (the app's ELF
symbols apply, relative to `at`); outside it the address is the kernel's, resolved against
`build/duneos.elf` as usual. An `InstrFetchProhibited` with the PC in an app's range right
after a `/data` write points at the cache-suspended window, not at the app.

## Prototype boundaries

- The symbol is `default n` and depends on `SPIRAM && IDF_TARGET_ESP32S3 &&
  !DUNEOS_TARGET_QEMU`. Only `psram_app_exec: true` in a `board.yaml` turns it on (bspgen
  emits the line; the T-Embed sets it). A board with no PSRAM, including the CardPuter, is
  unchanged. The opt-out is the A/B build, `dbt flash kernel --no-psram-exec`, whose overlay
  is `sdkconfig.no-psram-exec`.
- Q1: a separate PSRAM block per app, no IRAM pool at all. A fixed PSRAM pool (b) or PSRAM
  only for apps that do not fit (c) are costed in the recommendation, not built.
- LEG-37: the new helpers on the load path are out of line and hold no large locals; the
  only new frame state is one `uint64_t` timestamp in `duneos_loader_load()`. The board run
  is mandatory before this reaches `main`.
- `execbench` is limited to 32 KiB of `.text` + `.literal` so it loads in the IRAM
  configuration too.

## Measuring

The board procedure (build both configurations, flash A then B, the session typed into
`usb_shell`, with the deviations the first run needed) is in the spec's *Board run* section. Tools it uses:

- the `exec:` line above (placement, size, load time);
- the launcher: `frame: first <us> us code=0x<hex>` once, then, every 8th frame of a screen,
  `frame: screen=<cats|apps> n=<N> avg_us=<a> max_us=<b> flush_px=<avg flushed pixels> sd_opens=<files opened during frames> intents=<k>`
  (on a board with the pixel caches, such as the T-Embed, followed by the per-frame averages of where the time went: `bg_us=<wallpaper restore> bar_us=<top and bottom bar> icon_us=<icons and label> flush_us=<panel flush> drain_us=<input drain>`; the five add up to `avg_us`, `icon_us` being what is left once the other four are taken out)
  (one set of figures per screen, session figures, never reset), in `/sd/log/launcher.log` and
  only there: since TEMBED-UI-02 these lines use `dlog_sd()`, so a board with no card writes
  nothing to the flash `/log`. A frame is everything the user waits for: icon path resolution,
  the `.dr` reads, the wallpaper and the panel flush. `flush_px` is the pixels presented per
  frame (the rectangles of `ui_carousel_dirty()`, never the full 54,400 px unless the screen
  changed); `sd_opens` is the cumulative count of files opened while drawing, so it stays flat
  once the icon and wallpaper caches are warm; `intents` above `n` means knob detents were
  coalesced into one frame. At start the launcher also logs `icons: cached|streamed <B> B` and
  `wallpaper: cached|streamed <B> B`, the mode the heap allowed. On a board with the caches the launcher also
  warms the icon cache while the input is idle (one picture per 2 ms wake-up, categories
  first), and remembers a picture it could not use, so after that pass `sd_opens` no longer
  moves on either screen. Nothing is kept across a relaunch: the pool is freed at every
  handoff, so each return to the launcher decodes the wallpaper again (about 0.1 s of card
  reads) and the pictures of the first screen, and the rest is warmed in the background;
- `execbench [loop] [bigcode] [icons] [flash]` (`apps/system/execbench`, in the
  `t-embed-gfx` flash profile): `execbench: code=0x<hex> region=<iram|psram|other>`, then
  `execbench <mode>: runs=<N> min_us=<a> med_us=<b> max_us=<c>` per mode and
  `execbench: done`. `loop` is integer arithmetic; `bigcode` runs about 16.8 KiB of distinct
  straight-line code per run, more than the 16 KiB instruction cache; `icons` renders the
  built-in icon set at every size under `/share/icons/dune` with the renderer sources
  `iconcache` uses; `flash` writes 64 KiB to `/data/execbench.tmp` in 4 KiB writes and
  unlinks it, the hazard probe.

## Board run results

Run 2026-12-15 on the LilyGo T-Embed CC1101 from commit `2516ba17`; A = the IRAM-pool build (today `--no-psram-exec`), B = the PSRAM build (today the default; at the time of the run, `--psram-exec`). `med_us` over 7 runs unless noted.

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

Decision and what is left (owner, 2026-12-15): it is the default on the T-Embed, through `psram_app_exec: true` in `boards/lilygo-t-embed-cc1101/board.yaml`. The CardPuter has no PSRAM and is unaffected; other PSRAM boards opt in one by one after their own board run. The full-profile T-Embed board run ("Default-on board run" below) passed on 2026-12-16. Still open: a launcher median of 5 restarts, a like-for-like load-time table, and the LEG-37 run of the load path on `main_task` (the three boots recorded below are not yet signed off as that run).

## Default-on board run

Run 2026-12-16 on the T-Embed from `5a9427f0` (orchestrator, headless over the CDC shell). Every load logged `exec: '<name>' ... (psram)`; no panic, canary, `IllegalInstruction` or `InstrFetchProhibited` line in any profile.

| Profile | Boot set up | Internal free / largest after boot | Launches |
|---|---|---|---|
| `t-embed-recovery` | `usb_shell` | not read (no `cat`/`free` in the profile) | `ps` |
| `t-embed-default` | `usb_shell`, `btn_gpio`, `battery_daemon` | 175515 / 98304 (A build: 109731 / 32768) | `execbench` all modes, `hello_world`, `gfx_demo` (exit 0), `g_shell` (runs until killed), `tcp_client` (exit 1, no network), `uart_echo` (exit 0) |
| `t-embed-gfx` | splash, launcher, `logd`, `battery_daemon`, `btn_gpio`, `usb_shell` | 154819 / 81920 | — |
| `t-embed-release` | same as `t-embed-gfx` | 154847 / 77824 | `settings`, `wifi` (radio up), snake, radar (heap 49204/57344 in PSRAM), `iconcache` beside the launcher (9 icons re-rendered) |

- `execbench` medians: `loop` 10154 us, `bigcode` 585-633 us, `icons` 91975-92070 us — as in the study.
- `execbench flash` (64 KiB LittleFS write), same image, A/B: PSRAM 619346-689049 us, IRAM (`--no-psram-exec`) 709365-762467 us, three runs of 7 each. Both are above the study's 467387/507401 us: the cost follows the state of `/data`, not where the code runs; placement adds nothing measurable here.
- LEG-37: three boots of `t-embed-default`, end-of-stack watchpoint silent, four PSRAM loads each.
- Found, not caused by this change: on `t-embed-release`, launching and killing `settings`, `wifi`, snake and radar, then `start launcher` and `iconcache`, ends in a task-watchdog reset. The A build resets too on the same sequence (second pass), and before that cannot relaunch the launcher at all (`alloc failed: exec pool 21604 B (largest free extent 17656 B)`). Tracked as its own item.
