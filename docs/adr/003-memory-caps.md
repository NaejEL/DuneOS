# ADR 003 — Memory caps: placement hints with silent DRAM fallback

**Status:** Accepted · 2026-05-19

## Context

ESP32-S3 exposes heterogeneous memory: internal DRAM (fast, small, ~320 KiB), external PSRAM (large, slower, optional), IRAM (instruction-side, scarce), DMA-capable regions. ESP-IDF surfaces these via `heap_caps_malloc(size, MALLOC_CAP_*)` flags. RP2040 has none of this — one flat SRAM. STM32H7 has TCM, DTCM, and external SDRAM. The simulator Linux has only whatever the kernel hands out.

The OSAL needs an allocator API that:

- Lets callers express *intent* (large block → prefer external; DMA buffer → must be DMA-capable; small frequent alloc → keep close).
- Never fails silently because of capability mismatch on platforms that lack the hierarchy (the simulator should not reject a `MALLOC_CAP_DMA` request — it should just allocate from the only memory it has).
- Doesn't multiply per-caller fallback logic (every caller writing `try DMA, if NULL try DEFAULT` is code duplication and a fragmentation source — see [[ADR-008]]).

## Decision

```c
void *osal_mem_alloc(size_t size, uint32_t flags);
void  osal_mem_free(void *ptr);
bool  osal_mem_caps_available(uint32_t flags);
```

Flags are a bitmask. `flags == 0` means `OSAL_MEM_DEFAULT`. Other flags:

| Flag | Intent | Backend mapping (ESP32-S3) | Mapping when unsupported |
|---|---|---|---|
| `OSAL_MEM_DEFAULT` (0) | Caller has no preference | DRAM internal | DRAM (always available) |
| `OSAL_MEM_EXTERNAL` | Prefer large/slow memory; usable for >8 KiB | PSRAM if board has it | DRAM (silent fallback) |
| `OSAL_MEM_DMA` | Must be DMA-capable | DRAM internal (DMA-capable region) | DRAM (silent fallback — caller must validate alignment separately) |
| `OSAL_MEM_FAST` | Hot code/data; latency-critical | IRAM if free | DRAM (silent fallback) |

**Fallback policy: silent fallback to DRAM whenever the requested capability is not available on the target.** Allocation only fails (returns NULL) when there is genuinely not enough memory in any pool the OSAL can reach.

**Callers who must distinguish "got DMA-capable" vs "got fallback DRAM" use `osal_mem_caps_available(flags)` before allocating.** Example: a DMA-driven SPI driver checks once at init; if `false`, it falls back to PIO mode instead of triggering a DMA transfer on non-DMA memory. The check is platform-static (no per-call overhead).

Alignment is *not* a flag — `osal_mem_alloc_aligned(size, align, flags)` is a separate function if needed (deferred until a real caller demands it).

## Consequences

- The kernel and apps that use OSAL allocations get a predictable interface: any allocation succeeds as long as there is enough memory total, regardless of platform capability variations. This eliminates a class of "works on T-Embed (PSRAM) but crashes on CardPuter" bugs.
- DMA-capable validation moves from the allocator to the caller: drivers needing DMA must verify with `osal_mem_caps_available` and refuse the operation up-front if not satisfied. This is the right level — the allocator can't know what the caller intends to do with the buffer.
- The "fragmentation by placement" benefit of [[ADR-008]] is achievable: large allocs ask for `EXTERNAL`, small ones use `DEFAULT`, naturally reducing DRAM pressure on PSRAM boards.
- ESP-IDF backend implementation is a near-direct mapping to `heap_caps_malloc` flags; the Linux simulator backend is one `malloc`.
- `osal_mem_free` takes only the pointer — no size, no flags. The allocator tracks the source pool internally (heap_caps does this naturally; the simulator just calls `free`).

## Alternatives

- **Strict (NULL on cap mismatch)** — rejected. Forces every caller to write fallback logic, duplicating code and introducing inconsistent retry patterns. Worse for fragmentation, not better.
- **Enum instead of bitmask** — rejected. `EXTERNAL | DMA` (large-but-DMA-capable) is a real combination on some platforms; bitmasks express it naturally.
- **Per-pool API (`osal_mem_alloc_external`, `osal_mem_alloc_dma`)** — rejected. Adds functions without expressive power; combining hints is awkward.
- **Carry alignment in flags** — rejected. Conflates two concerns; alignment is a property of the buffer's use (DMA controller requirement, SIMD lane), not of the memory pool.

## Addendum — OSAL-02 (2026-12): what shipped

The code differs from the Decision above, deliberately; this records it.

- **Names and signatures.** `osal_mem_alloc(size, flags)`, `osal_mem_calloc`, `osal_mem_realloc`, `osal_mem_free(ptr)`, `osal_mem_aligned_alloc(align, size, flags)` (the "deferred until a real caller demands it" aligned variant; the loader's 16-byte exec pool and the supervisor's pool allocator are those callers, and the argument order follows `heap_caps_aligned_alloc`) and `osal_mem_info(flags, &info)` for the heap statistics the supervisor and `vfs.c` print. `osal_mem_caps_available` was not written: no caller needs it, because the one board-dependent class (`EXTERNAL`) is the only one with a fallback. The default class is spelled `OSAL_MEM_INTERNAL` (0), not `OSAL_MEM_DEFAULT`.
- **Classes, not a mergeable bitmask.** The value is exactly one class, encoded as distinct single bits (`INTERNAL` 0, `EXTERNAL` 1, `EXEC` 2, `DMA` 4, `ANY` 8, `BYTE` 16). `EXEC` (instruction RAM, word access only), `DMA`, `ANY` (what a plain `malloc` serves) and `BYTE` (any byte-addressable RAM) were added for the kernel's own pools and accounting; `OSAL_MEM_FAST` was not. The "Enum instead of bitmask — rejected" alternative stands in spirit: `EXTERNAL | DMA` is not a combination any target serves, so the allocator does not pretend to. ORing classes, or passing an unknown value, is invalid: `osal_mem_class_valid()` is false and every alloc call returns `NULL` (`osal_mem_info` reports zeros). The earlier shipped numbering (`DMA == 3 == EXTERNAL|EXEC`) let such a mistake silently select a third memory type; single bits make it detectable.
- **Fallback policy narrowed.** Only `EXTERNAL` falls back silently to internal RAM (no PSRAM on the target). `EXEC` and `DMA` return `NULL` rather than hand out memory that cannot be executed from or used for DMA: a silent DRAM fallback for those would be a latent crash, not a convenience.
- Host backend: every valid class is the one libc heap; `osal_mem_info` reports zeros.

## Addendum — RAM-05: no class for the S3's data-cache RAM (2026-12-23)

The classes above are unchanged. On the ESP32-S3 the 32 KB bank at `0x3FCF0000` is ordinary internal RAM: it is added to the allocator with the capabilities ESP-IDF already gives that region and serves `INTERNAL`, `BYTE`, `ANY` and `DMA` requests first. The 16 KB half of the data cache at `0x3C000000` is deliberately **not** a class and carries no capability bit: it is read through the cache, so it can hold neither a stack nor a DMA buffer, and it is handed to one owner, the `/tmp` chunk pool, outside the allocator. A new class or a private capability would let any caller reach it. See [ADR 008](008-memory-fragmentation.md), RAM-05 addendum.
