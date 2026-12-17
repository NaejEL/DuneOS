# ADR 022 — App ELF section reduction at link time

**Status:** Accepted, option (B) delivered 2026-12-17 (see the addendum) · proposed 2026-06-06

## Context

DuneOS apps are `.dap` ET_REL objects produced by `ld -r` over the app's object
files (`tools/dbt/builder.py`). App TUs compile with `-ffunction-sections
-fdata-sections` (`CFLAGS_COMMON`), so every function and every static object
lands in its own section (`.text.foo`, `.bss.bar`, plus a `.rela` twin each).
The relocatable link keeps **all** of them — `ld -r` performs no garbage
collection — and the kernel loader (`loader.c`) then maps **every** `SHF_ALLOC`
section into memory: it has no GC either.

Two costs follow, and both surfaced as the multi-file `i2cscope` grew:

1. **Section-count inflation.** A multi-file app reaches the hundreds of
   sections. On 2026-06-06, `i2cscope` hit 584 and tripped the loader's
   `MAX_SECTIONS = 512`. **Stopgap shipped:** the cap was raised to 1024 (the
   bound only sizes `section_bases[]`, calloc'd per load, freed on unload —
   ~4 B/entry, transient). This buys headroom but does not address the cause.
2. **Dead code in the exec pool.** Unused library functions (e.g. `ui_*` /
   `gfx_*` an app never calls) are still linked in and still loaded into the
   shared **64 KB IRAM exec pool** ([[ADR-008]] territory). `-ffunction-sections`
   normally exists to enable `--gc-sections`, but the app link does not GC — so
   today the flag only inflates the section count and buys nothing back.

The exec pool is the scarcest resource on a no-PSRAM CardPuter, so loading dead
`.text` is the more important of the two costs long-term.

## Decision (proposed — measure before committing)

Reduce app section count **and** exec-pool footprint at app link time. The work
is to pick among (and possibly combine) these levers after measuring the real
dead-code weight of a representative app:

- **(A) Drop `-ffunction-sections`/`-fdata-sections` for app builds.** Each TU
  emits one `.text`/`.data`/`.rodata`/`.bss`. Section count collapses to a few
  per TU. Cheapest change; zero loader impact. Cost: granularity for any future
  GC drops to whole-TU. Since the app link does no GC *today*, this is currently
  a pure win (kills inflation, loses nothing real).
- **(B) Real function-level dead-code elimination.** Keep per-function sections
  and make the link drop unreferenced ones from the manifest/entry root. `ld -r`
  does not `--gc-sections`; this needs a partial-link strategy (entry +
  `KEEP`/`-u` roots, or a final-link-then-relocatable two-stage, or a loader that
  resolves on demand). Highest payoff (frees dead `.text` from the exec pool),
  highest complexity/risk.
- **(C) Merge sections post-link with a linker script.** `SECTIONS { .text :
  { *(.text .text.*) } … }` collapses the hundreds of `.text.*` into one per
  class. Fixes the count cheaply and keeps all code (no GC). Middle ground.

**Recommendation:** measure first (`size`/`readelf` on i2cscope: how many bytes
are unreferenced lib functions?). If dead code is negligible, take **(A)** — it
removes the section-count problem outright at zero cost. If dead code is a real
fraction of the exec pool, invest in **(B)**; keep **(C)** as the fallback that
at least solves the count. The `MAX_SECTIONS = 1024` bump stays regardless as
cheap headroom.

## Consequences

- App `.dap` layout changes (fewer, coarser sections). The loader handles merged
  sections already (it keys on section flags, not names), so (A)/(C) need no
  loader change. (B) may need loader cooperation depending on approach.
- Frees IRAM exec-pool budget on no-PSRAM boards — directly extends how large /
  how many apps can be co-resident. Ties into [[ADR-008]] (memory strategy).
- A `dbt`-level decision: the lever lives in `tools/dbt/constants.py`
  (`CFLAGS_COMMON`/`LDFLAGS`) and/or a new app linker script, not in app code.

## Cross-references

- [[ADR-008]] — memory fragmentation / budget strategy (exec pool is the scarce
  resource this optimisation protects).
- [[ADR-009]] — driver/SDK boundary (SDK libs are the main source of
  potentially-dead linked code).
- Loader cap: `kernel/duneos_loader/src/loader.c` `MAX_SECTIONS` (raised
  512→1024 as the 2026-06-06 stopgap).

## Addendum 2026-12-17 — option (B) delivered

The premise "`ld -r` performs no garbage collection" is false. GNU ld runs
`--gc-sections` under `-r` as soon as a root is given (`--require-defined=app_main`
and `KEEP`). The Xtensa app link is now:

- compile with `-ffunction-sections -fdata-sections` (`CFLAGS_SECTION_GC`, in the Xtensa
  flags only);
- link with `-Wl,--gc-sections -Wl,--require-defined=app_main -Wl,-T,tools/dbt/toolchain/app_gc_xtensa.ld`,
  through the plugin's `ldflags()`. The script folds what survives back into one `.text`
  (literals interleaved), `.rodata`, `.data`, `.bss`, `.xt.lit` and `.xt.prop`, every output
  section at VMA 0 (the loader relocates at `base + st_value`), and `KEEP`s
  `.duneos_manifest` and the section of `__duneos_api_ptr`. `-u __duneos_api_ptr` is not used:
  it would make the symbol an undefined import in an app that links no libdune wrapper,
  which symcheck refuses;
- the POSIX-02 relink (pass 2 of `link_pure_libc`) keeps the script and drops only
  `--gc-sections`: pass 1 already collected, and its merged `.data` has no relocation
  pointing at it;
- libdune's build directory is named after the compile flags
  (`libdune/build/<arch>-<hash>/`), so an archive built without sections is never reused.

RISC-V keeps today's link: not measured, and the script has no `.sdata`/`.sbss`/`.srodata`.
The loader is unchanged: it classifies by section-name prefix (`.rodata*`, `.text*`,
`.literal*`, `.data*`, `.bss*`), which the merged names satisfy. The API table layout is
untouched, so no ABI bump.

Measured with `dbt` itself (resident SHF_ALLOC bytes, 4-byte rounded):

| Set | Before | After |
| --- | --- | --- |
| CardPuter boot set (launcher, usb_shell, wifi_daemon, logd, battery_pub, kb_iomatrix) | 77088 B | 65704 B (-14.8%) |
| T-Embed boot set | 78784 B | 66048 B |
| launcher, CardPuter / T-Embed | 34128 / 37928 B | 27524 / 30920 B |
| settings, wifiscan, g_shell, files (CardPuter) | 31452, 28256, 35808, 30820 B | 25460, 23276, 31308, 25524 B |
| largest load-time table (launcher) | 7198 B | 4348 B |

`dbt system size` (exec pool need): cardputer-full and cardputer-release S1 48344 -> 39056 B,
S2a 69976 -> 58624 B (it was 8536 B short of the 61440 B pool and now fits), S3 55088 -> 44160 B;
cardputer-default S1 25288 -> 22236 B; t-embed-full and t-embed-release S1 51648 -> 41504 B,
S2a 73280 -> 61072 B; t-embed-default S1 20780 -> 18036 B. The sysbin images shrink by 32 to 39
blocks of 4 KB on the full and release profiles (cardputer-release 203 -> 169 of 256).

Every dbt post-link gate (TLS, imports, relocation types) passes on the 77 apps that build for
the CardPuter; only `R_XTENSA_32` and `R_XTENSA_SLOT0_OP` remain, and the worst L32R distance
is 19.8 KB (the limit is 256 KB). The section count is at or below the previous one.

**LTO was considered and rejected.** It left about 260 B more resident than section GC, and it
breaks ADR 029: the stack auto-sizing reads the per-translation-unit call graph that LTO erases.

## Addendum (SDK-SLIM-01): compile flags and the split-for-gc practice

Xtensa apps and libdune also compile with `-mno-target-align -fno-jump-tables -fno-tree-sra`
(`constants.CFLAGS_XTENSA_SIZE`). Measured on launcher, settings and files: 76364 -> 75560 B
resident (-1.1%); `-fno-jump-tables` -236, `-fno-tree-sra` -176, `-mno-target-align` about -130 per app.
Other flags tried (`-fno-ipa-*`, `-fno-tree-ter`, ...) were neutral or worse. RISC-V is not measured and unchanged.

With section GC an SDK function is only paid for by the apps that reach it, so a feature is split into
separate functions, or an `always_inline` specialisation on a constant argument (`gfx_open_mode`), when
that lets a caller drop the unused path. An external call costs about 10 B per site under `-mlongcalls`.

