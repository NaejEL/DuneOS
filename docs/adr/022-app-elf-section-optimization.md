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

## Addendum (SDK-SLIM-02): the font once, the palettes out of the apps

Two `.rodata` tables were paid for by every app that reached them, on the **data** side (internal RAM on the CardPuter, PSRAM on the T-Embed). Figures are `rambudget.read_app` exec / data per app, measured at `140cd52e` (before) and at `92c47062` (after, a clean build of each board with `dbt buildall`).

**Font (kept).** `font8x8_basic` was `static` in a header: one 768 B copy per translation unit. It is now defined once, with external linkage, in `gfx.c`; `gfx_alpha.c` reads the same copy. Only the T-Embed launcher links both files: its data drops by 768 B from this change alone (8880 -> 8112 B, exec -4 B). Every pixel of every byte value is pinned by `tests/host/test_gfx_font_pin.c`, committed before the change.

**Palettes (kept).** `ui_themes.c` no longer expands `ui_themes_table.h`: 11 rows of 76 B plus their names, 988 B in each of 15 apps. `dbt` writes the table to `/share/themes.bin` and an app reads one record, no heap ([ADR 054](054-persisted-system-preferences.md) addendum). Per app, `cardputer-full` / `t-embed-full`:

| App | exec before -> after | data before -> after |
| --- | --- | --- |
| launcher (CardPuter) | 18248 -> 18340 (+92) | 7904 -> 6968 (-936) |
| launcher (T-Embed) | 21088 -> 21176 (+88) | 8880 -> 7176 (-1704) |
| settings (CardPuter / T-Embed) | 19992 -> 20108 (+116) / 18936 -> 19052 (+116) | 4472 -> 3540 / 4412 -> 3480 (-932) |
| iconcache (both) | 19000 -> 19124 (+124) | 6392 -> 5460 (-932) |
| every other app that links `ui_themes.c` | +92 | -932 to -936 |

| Totals (exec + data) | before | after |
| --- | --- | --- |
| `cardputer-full`, 13 apps changed | 481296 B | 470396 B (-10900) |
| `t-embed-full` | 540996 B | 529324 B (-11672) |
| `cardputer-release` | 194764 B | 191452 B |
| S1 boot set exec need (`cardputer-full`, `cardputer-release`) | 37472 B | 37564 B (+92) |
| S3, settings beside launcher and WiFi | 42540 B | 42632 B |
| `cardputer-release` sysbin | 166 blocks | 167 blocks |

The exec bound the reader had to meet was +128 B per app. The first version cost +164 B (+252 in settings); what brought it under: one function that opens, checks the header and loops (no separate open helper), a 1-byte magic compared together with the version, one `strcmp`, a count made by the lookup rather than a second header path, the Settings app reading the count once per panel and building its rows without a name helper, and `ui_theme_save` returning the lookup's errno instead of telling "unknown name" from "no file" with a second read.

**Rejected, with the numbers.**

| Lever | Measured or estimated | Why not |
| --- | --- | --- |
| F-B: rows 0-6 of 0x21..0x7E plus row 7 of the eight descender glyphs (`, ; _ g j p q y`), pixel-identical | measured on the CardPuter launcher: font object 675 B (658 + 17), data 6968 -> 6876 B, exec 18348 -> 18432 B (the unpacking function is 84 B plus its literals): **-8 B net** | the bound was 48 B; the pinning test passed, the saving did not exist |
| F-C: an opt-in range 0x20..0x5F, lowercase drawn as uppercase | -256 B per opting app (estimate) | every in-tree candidate shows lowercase text ("Game Over", "Paused"): a visible change for 256 B |
| 7-column bit packing | about -90 B more than F-B (estimate) | +30..60 B of exec and two exception glyphs |
| Font read from a file at run time, from flash by XIP, or from the kernel | 0 B on the heap; the other two are ruled out | the file puts the same bytes on the heap |
| T1: a compact linked table (RGB565 roles, `cat[]` only for `iconcache`) | about -616 B per app (estimate) | T2 saves about 330 B more per app and lets a theme be added without rebuilding apps; T1 stays the fallback |
| T3: only the active theme linked at build time | - | impossible: the theme is a run-time pref |

RISC-V app builds are not measured and their link is unchanged.

## Addendum (FIT-01): relocation entries that change nothing, five more flags, shell tables on demand

The second integration train no longer fit the CardPuter (`cardputer-full` 24 blocks free against a margin of 26) nor the M5Stack Core (`ntpd -q` short by 398 B of internal RAM). Seven reductions were kept and measured, each against the parent (`train/2-services-shell`, same profiles, same sources otherwise).

**1. `SLOT0_OP` entries the loader would write back unchanged are not shipped.** `ld -r` already writes into the instruction the offset to a target in the same section, and a section is loaded in one piece, so that offset never moves. The loader's `reloc_slot0.c` recomputes the same bytes at load time. `relocprune.prune_noop_relocs` now drops, on Xtensa only, a `SLOT0_OP` entry when both hold: the symbol it names is in the section it patches, and `slot0_apply` (a port of `duneos_reloc_slot0_op`) returns the instruction bytes already in the image at two load addresses. Any other entry stays: a wrong offset, a target in another section (every `L32R` to a literal), an instruction form the loader does not handle, an undefined or absolute symbol. RISC-V images are unchanged. The loader and the ABI are untouched, and an older `.dap`, which keeps every entry, still loads. A second pass drops nothing.

Checked on every image the three Xtensa boards build, before the entries are dropped, by running the loader's own `reloc_slot0.c` (compiled for the host) on each dropped entry at three load addresses: **253 images, 152586 `SLOT0_OP` entries, 134872 dropped, 0 bytes changed** (CardPuter 88 images, M5Stack Core 72, T-Embed 93; 88007 entries of the two types the loader already ignored went too). `dbt build` prints the count per image.

**2. Five compiler flags for Xtensa apps and libdune**: `-fno-cse-follow-jumps -fno-move-loop-invariants -fno-tree-tail-merge -fno-tree-dominator-opts -fno-tree-loop-im`, after the three of SDK-SLIM-01. They stop the optimiser trading size for speed under `-Os`. Code over the 83 CardPuter apps this change does not edit: at most 12 B larger, 6420 B smaller in all.

**3. The resident shells' tables are taken when needed.** The Tab-completion names (2 KB) exist only while a Tab press is handled; the variable table (2.5 KB) is taken at the first assignment and given back when the last variable is unset (with no memory: `shell: out of memory`, `$?` is 1); the `help` text (1.3 KB) is `share/<shell>/help.txt`, read when `help` runs. `read_line` and four `icon_svg.c` functions are kept out of line (smaller than the inlined copies under these flags). `wpa_supplicant` builds its reply (2.8 KB) on the heap for one request, wipes and frees it.

| Check | Parent | FIT-01 |
| --- | --- | --- |
| `cardputer-full` free blocks (margin 26) | 24, fails | 87 |
| `cardputer-release` free blocks | 27 | 88 |
| `cardputer-net`, `cardputer-default` free blocks | 53, 69 | 103, 114 |
| M5Stack Core profiles free blocks (margin 52) | 212, 175, 205 | 299, 275, 294 |
| T-Embed profiles free blocks (margin 52, `full`, `release`) | 236, 268 | 314, 338 |
| Guition free blocks (margin 77, RISC-V: the two help files only) | 373 | 367 |
| S2a launcher + iconcache, exec pool | short 6892 B | short 5280 B |
| `cardputer-net`, `ntpd -q`, exec pool | short 608 B | 676 B spare |
| M5Stack Core, `ntpd -q`, internal RAM | short 398 B | 8222 B spare |
| `usb_shell` code / rodata / data + bss | 23625 / 3744 / 7404 | 23009 / 2480 / 2740 |
| `telnetd` code | 24377 | 23641 |
| `iconcache` code | 18808 | 18096 |
| `wpa_supplicant` code, computed stack (`stackusage.recommend`) | 7886, 11184 | 8110, 7840 |

**Rejected, with the numbers.**

| Lever | Measured or estimated | Why not |
| --- | --- | --- |
| The launcher logs to the kernel ring only | code -752, data -292 (measured) | loses the launcher's log file and its frame times; not needed |
| One table of built-in names, one pipeline splitter, one "out of memory" helper | code about 0 to -16, data -56 (measured) | too small to pay for the churn |
| `start-stop-daemon` moved to the SD card | 2 blocks | a board with no card could start nothing that outlives its shell |
| `wpa_migrate` folded into the daemon | 4 blocks (2 after reduction 1) | adds about 1.5 KB to a resident image and breaks the 8192 B code limit of the M5 Core; it also writes the file `SAVE_CONFIG` needs |
| Fallback of `help` built with a copy loop instead of `snprintf`, `help` read a byte at a time | code +24, -16 | no gain worth the code |

RISC-V keeps every entry: dropping them there was not measured.

**Review follow-up.**

- The variable table is taken on demand and can now fail. A failed `var_set` (a `for` variable, `local`, `export`, an assignment, the table a subshell hands back) prints `shell: out of memory`, sets status 1 and never runs the body; `local` ends the function. The table stays allocated while a function or subshell frame is open, so restoring a saved variable never needs memory; it goes back when the last variable is unset and no frame is open. A table kept for the life of the shell would hold about 2.5 KB per shell once any variable was set, which is what the on-demand table gave back.
- `cmd_help` is a function of its own: inlined, it grew `dispatch`, on the recursive path, from 32 to 128 B.
- `stackusage` follows a const table of function pointers: a function that calls through a pointer may land on any entry of a table that it, or a function above it on the path, names (read from the relocations of the objects). The computed stack changes for `dnsmasq` (+704 B), `mkfs.vfat` and `mount` (+272 B each), `umount` (+112 B) and `wpa_supplicant`; the latter stays at its 8192 B manifest because the daemon's start-up and `auto_connect` frames were moved out of `app_main`.

