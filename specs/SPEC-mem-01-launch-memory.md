# SPEC — MEM-01: launcher launch memory and iconcache on both boards

Status: APPROVED
Blocking questions: none
Files scope: kernel/duneos_loader/src/loader.c, kernel/duneos_loader/src/exec_pool.c, kernel/duneos_loader/include/duneos/exec_pool.h, kernel/duneos_loader/CMakeLists.txt, lib/elf/elf_parse.c, lib/elf/include/duneos/elf_parse.h, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/app_heap.c, kernel/duneos_kernel/include/duneos/app_heap.h, kernel/duneos_kernel/include/duneos/supervisor.h, apps/user/launcher/launcher.c, apps/user/launcher/duneos.yaml, apps/user/launcher/launcher_model.c, apps/user/launcher/launcher_model.h, tests/host/test_launcher_model.c, apps/system/iconcache/iconcache.c, apps/system/iconcache/iconcache_scan.c, apps/system/iconcache/iconcache_scan.h, apps/system/iconcache/duneos.yaml, tests/host/test_exec_pool.c, tests/host/test_app_heap.c, tests/host/test_iconcache_scan.c, tests/host/Makefile, tests/host/stubs/*, tools/dbt/rambudget.py, tools/dbt/elfinfo.py, tools/dbt/system.py, tools/dbt/cli.py, tools/dbt/tests/test_rambudget.py, tools/dbt/tests/test_enomem_logged.py, boards/m5stack-cardputer/ram_budget.yaml, boards/lilygo-t-embed-cc1101/ram_budget.yaml, docs/dev/kernel-internals.md, docs/dev/dbt/system-images.md, docs/dev/sdk/app-manifest.md, docs/user/the-launcher.md, docs/adr/008-memory-fragmentation.md, docs/adr/023-app-icon-assets.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md, specs/SPEC-mem-01-launch-memory.md, apps/system/shell_core/shell_cmds.c
Depends on: none
Priority: 1
Delivered when: the orchestrator's headless campaign passes board checks B0–B9 below on the CardPuter (cardputer-full and cardputer-release) and the T-Embed (t-embed-release and t-embed-gfx), and their numbers are recorded in the Measurements section.
Verified: factory-run-20261215-164236

## Context

Board campaign 2026-12-15 on current `main` (c7a27f7): the CardPuter no longer starts its launcher under cardputer-full or cardputer-release (`failed to start '/bin/launcher.dap': Not enough space`, i.e. ENOMEM); a hardware bisect names #163 (ICONS-02, 090f723) as the first bad merge, #162 (fd4713c) boots. iconcache cannot do its job on either board (CardPuter: heap pool fails then every I/O is EFAULT; T-Embed: `exec pool full`).

What ICONS-02 changed that matters here: it added `ui_themes.c` and the iconcache start/poll code to the launcher (`apps/user/launcher/launcher.c`, `duneos.yaml`), added `iconcache` to `apps_flash` (not `init_flash`) of the four CardPuter/T-Embed profiles, and made the launcher start `/bin/iconcache.dap` in its own slot (`duneos_supervisor_launch`) on the first icon miss, once per boot and theme (mark file `/tmp/.iconcache`).

Relevant code:
- Loader (`kernel/duneos_loader/src/loader.c` `duneos_loader_load`) order: `duneos_elf_image_open` (`shdrs`, `shstrtab` mallocs, `lib/elf/elf_parse.c:222,240`) → `load_read_symbols` (`symtab`, `strtab` mallocs, `:1437,1465`) → `load_alloc_app` (`:1493,1496`) → `extract_manifest` (raw manifest malloc `:1119`) → `load_sections` (exec block bump-allocated from the pool `:453-465`; data pool from the app arena, else kernel heap `:523`) → `apply_relocations`, which does **one `malloc(rsh->sh_size)` per RELA section** (`:958`) while symtab+strtab are still alive → `load_release` frees transients only on return.
- On ESP32-S3 relocations are written through the exec block's DRAM alias: **there is no staging copy** (`:498-504`); the staging copy exists only on plain ESP32.
- Exec pool: bump allocator, reclaimed only when the unloaded app is the top block (`:2002-2004`) — a hole below a live app is lost until reboot.
- Supervisor (`launch_policy_keeping`, `supervisor.c:1021-1216`): heap pool and stack are allocated **after** the loader freed its transients. A heap-pool failure is logged and **non-fatal** (`:1118-1121`): the app runs with `heap_handle == NULL`, so its `malloc` is routed to the general heap (`supervisor.c:1975`), while `duneos_supervisor_check_app_writable_ptr` (`:2079-2131`) accepts only data pool, heap pool and stack → every `read` into such a buffer is EFAULT.
- ENOMEM paths already logged: exec pool full, exec staging, data pool, slot calloc, stack, task create. Silent: shdrs, shstrtab, symtab, strtab, app descriptor, `section_bases`, raw manifest, cJSON, every relocation buffer.
- Pool sizes: `CONFIG_DUNEOS_EXEC_POOL_KB=64` (`kernel/duneos_loader/Kconfig`), `CONFIG_DUNEOS_APP_ARENA_KB=64` (`sdkconfig.defaults:123`, no-PSRAM only), `CONFIG_DUNEOS_CAPTURED_POOL_KB` 8 (no-PSRAM, carved from the arena) / 32 (PSRAM).
- Existing size gate: `dbt system size` (`system.py:584 report_sizes`), run per board in CI (`ci.yml:445-456`); it is flash-only. Nothing checks RAM.

## Measurements

**Measured on device (campaign 2026-12-15, c7a27f7 — do not re-derive):**

| Fact | Value |
| --- | --- |
| CardPuter INTERNAL, launcher absent | total 311308, used 249344, free **61964**, largest **31744** |
| CardPuter breakdown | IDF/startup 20152, DuneOS kernel 185900 (incl 65536 exec pool), services 43292 |
| CardPuter exec pool, launcher absent | 29688 / 65536 used (free 35848) |
| CardPuter app arena, launcher absent | size 65536, free **29848**, largest **22528** |
| CardPuter usb_shell stack | `app arena could not serve 20480 B — kernel heap used` |
| CardPuter launcher failure | ENOMEM, no loader or supervisor error line → silent path |
| CardPuter iconcache | `heap pool alloc failed (32768 B) — using global heap` → repeated EFAULT, exit 0, "0 rendered, 0 failed" |
| T-Embed iconcache with launcher running | `exec pool full (21084 B requested, 15960 B free)`, pool 50568/65536 |
| Launcher manifest (built) | stack 5728, heap 8192 |

| Launcher section (CardPuter build) | fd4713c (good) | c7a27f7 (bad) | Δ |
| --- | ---: | ---: | ---: |
| .text | 17710 | 21848 | +4138 |
| .rodata | 2292 | 3514 | +1222 |
| .bss | 11872 | 11948 | +76 |
| .symtab | 4384 | 5120 | +736 |
| .strtab | 3375 | 4071 | +696 |

**Board run 2026-12-15 (CardPuter, MEM-01 image 222c9337, profile cardputer-default; WiFi floor and WiFi stack).** After boot, before any WiFi init (wifi_daemon idle, radio not started): INTERNAL free **80844**, largest **31744**, low-water 57748; EXEC free 48812, largest 18432; exec pool 23824/65536; "DuneOS kernel 185900 (incl 65536 exec pool)", "services 23532 (apps + WiFi)"; app arena free 5756, largest 5632. `iw scan` started the WiFi driver with no ENOMEM refusal. After WiFi up: INTERNAL free **39744**, largest **29696**, low-water 32196; EXEC free 9764, largest 7680; DMA free 31956. So the WiFi stack holds **41100 B** of internal RAM and leaves a 29696 B largest block; the `drv_wifi.c` pre-flight passes at boot (80844 >= 56320). Recorded in `boards/m5stack-cardputer/ram_budget.yaml` (`wifi_baseline`, `wifi_stack`).

*Why the gate said 39976.* The old `wifi_baseline` was a different boot (cardputer-full, 56068 free, launcher + battery_pub + logd resident). The floor row charges every app of the profile that is not in the baseline and gives no credit to one that is in the baseline and absent, so cardputer-default (which has none of those three) was charged wifi_daemon 16092 B and credited nothing. The ~40.9 KB gap to the board's 80844 is that missing credit (modelled costs launcher 21496 + battery_pub 6584 + logd 8488 = 36568 B, against 16092 B for wifi_daemon: predicted 76544 B, 4300 B under the measured 80844, conservative); it equals the WiFi stack's 41100 B only by coincidence, the S1 floor row never subtracted the stack. The baseline is now the cardputer-default boot itself, taken before WiFi init. Model residual elsewhere: for the same boot the "internal RAM + arena" row needs 60416 B where the board used about 76000 B (105256 + 65536 - 8192 - (80844 + 5756)), so that row under-estimates by about 15 KB.

**Derived from measured values (arithmetic, not measured):** INTERNAL free at kernel ready = 311308 − 20152 − 185900 = **105256**; services take 43292 of it, leaving the measured 61964. Arena used by services + captured pool = 65536 − 29848 = 35688 (of which 8192 captured pool).

**Computed from code — the launcher's launch peak on the CardPuter (current loader):**

| Phase | Allocation | Size (B) | Served from | Fits? |
| --- | --- | ---: | --- | --- |
| persistent | exec block = .text + .literal | 21848 + L | exec pool (35848 free) | yes if L < 14000 |
| persistent | data pool = .rodata+.data+.bss (4-rounded) | ≥ 15464 + D | arena (largest 22528) | yes if D < ~7000 |
| persistent | heap pool | 8192 | arena, else kernel heap | yes (total free 91812) |
| persistent | stack (16-aligned) | 5728 | arena, else kernel heap | yes |
| persistent | `duneos_app_t` + `section_bases` (e_shnum×4) + mailbox | < 2048 | kernel heap | yes |
| transient | `shdrs` (e_shnum×40) + `shstrtab` | ~900 (e_shnum 18: 720 + 144, measured) | kernel heap | yes |
| transient | raw manifest + cJSON tree (freed before sections) | ≤ 4097 + tree | kernel heap | yes |
| transient | symtab + strtab (alive through relocation) | 5120 + 4072 | kernel heap | yes |
| transient | **largest `.rela.*` section, one malloc** | **R = 38988** (29592 at fd4713c) | kernel heap (**largest 31744**) | **only if R ≤ ~31744 — it is not** |

Persistent need (exec aside) ≈ 31 KB against 91812 B free across arena and heap: not the constraint. The one allocation that scales with code size and has no log line is R. The tracked fixture `tools/dbt/tests/test_info_footprint.py:75,81` pairs `.rela.text` 22476 B with `.symtab` 3456 B (ratio 6.5); applied to the launcher it gives R ≈ 28.5 KB before ICONS-02 (fits under 31744) and ≈ 33 KB after (does not) — **indicative, not measured**.

**Measured on the host by the Builder (AC4), CardPuter builds, section headers of `apps/*/build/app.elf` after `dbt buildall`** (fd4713c built from a detached `git worktree` of that commit; sizes are `sh_size`, L = Σ round4(`.text*`+`.literal*`), D = Σ round4(`.rodata*`+`.data*`+`.bss*`)):

| App @ commit | L (exec) | D (data) | e_shnum | shstrtab | `.rela.text` | `.rela.xt.prop` | `.rela.rodata` | `.rela.xt.lit` | all `.rela.*` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| launcher @ fd4713c | 17712 | 14164 | 18 | 143 | 29592 | 14820 | 924 | 228 | 45564 |
| launcher @ HEAD (pre-D2 tree) | 21944 | 15572 | 18 | 143 | **38988** | 18516 | 1092 | 276 | 58872 |
| iconcache @ HEAD | 21224 | 6456 | 18 | 143 | 28404 | 14436 | 1164 | 180 | 44184 |

H1 holds numerically: the launcher's largest relocation buffer was 29592 B at fd4713c (under the 31744 B largest free block) and is 38988 B at HEAD (over it). There is no `.literal` section (literals are inside `.text`); the `.rela.xt.prop` section has no loaded target and is skipped by the loader. Launcher symtab 5152 / strtab 4096 at HEAD (4384 / 3375 at fd4713c). T-Embed builds at HEAD: launcher L 21200, D 15532, `.rela.text` 37560; iconcache L 21224, D 6456, `.rela.text` 28404.

Still to be measured on device (orchestrator, B0, B3): the `alloc failed` line B0 captures; INTERNAL largest free at kernel ready on both boards; T-Embed INTERNAL figures (none measured yet).

**Launcher slimming (owner decision 2026-12-15, round 2).** CardPuter build, launcher `app.elf` before: `.bss` 11948 B, of which `s_paths` 9216 B (64 x 144 B in the owner's figure; the source table was `MAX_APPS` 32 x `LM_PATH_LEN` 288 B), `s_names` 1024 B, `s_icon_names` 1024 B; manifest `heap_size` 8192 against `ps` HEAP use/rsv 96/8192. The full path per app is gone: the scan keeps a one-byte index into its three directories (`/bin`, `/sd/bin`, `/sd/apps`) and the 32-byte `.dap` file name (`lm_app_path()` rebuilds the path at launch), so the table is 32 x (1 + 32) = 1056 B, `.bss` -8160 B. `MAX_APPS` 32 and the `+` cap indicator are unchanged. A `.dap` whose file name is 32 bytes or longer is no longer listed (still counted in `total_dap`); no shipped app is near it. `s_names` and `s_icon_names` stay at 32 B per row: shortening them would truncate display names, so it is not cheap. After (CardPuter build, `dbt system build --profile cardputer-full`): `.text` 22124 (+276, the path helper), `.rodata` 1852, `.bss` 3796 (-8152), heap 6144 (-2048), stack 5792; the launcher's data pool falls from 15572 to 7512 B. cardputer-full gate: S1 `internal RAM + arena` headroom 41396 B, S3 exec headroom 4084 B, S2a still hands off by design.

Launcher `heap_size` is 6144 (was 8192), computed from the allocation paths of the code the launcher links, not measured on a board: gfx context and `ui_t` (~100 B kept, `ps` 96 B), the wallpaper and icons stream through a stack row (no malloc), and the one transient is `appmeta_read` during the scan: ELF section headers + names (864 B on every shipped app, freed first) then the manifest (`MANIFEST_MAX` 4097 B worst case; the largest shipped manifest is 1200 B, `nfc_read`), while a directory handle and one open file (about 0.6 KiB each on FAT) may be live. Worst case 100 + 4097 + 2 x 600 = 5.4 KiB, rounded to 6 KiB; D4 refuses a launch whose pool cannot be served, and a pool below this makes `appmeta_read` return NULL and the app disappear from the grid. B1 must confirm no `alloc failed` and no missing apps.

**RAM gate, WiFi scenarios (round 2).** The launcher is never resident while a child runs (ADR 031), so "launcher + WiFi init" does not occur. The gate now models the two real cases: (a) a profile with `wifi_daemon` among its boot services (S1) must pass the `duneos_wifi_init()` pre-flight floor with those services resident (`wifi_baseline`, as before, but only in that case); (b) a profile that ships `wifi_daemon` and the launcher gets scenario **S3 WiFi up**: S1 plus `wifi_daemon`, against the capacity left by `wifi_stack` (`internal_bytes`, `internal_largest_after` in `ram_budget.yaml`). `null` prints `not measured` and passes. cardputer-full and cardputer-release start no `wifi_daemon` at boot, so only S3 applies to them.

## Root cause (hypothesis H1, to be confirmed by B0)

The launcher fails in `apply_relocations`: a single `malloc` of its largest `.rela` section grew past the CardPuter's 31744 B largest free block when ICONS-02 added 4138 B of code (relocation entries are 12 B each and their count grows with code). The path returns `ESP_ERR_NO_MEM` silently. Every other launch allocation is either logged or smaller than its sources' free blocks (table above).

iconcache: (CardPuter) a 32768 B heap request exceeds both the arena's largest block (22528) and the heap's (31744); then the non-fatal fallback yields an app whose every I/O is EFAULT. (T-Embed) the exec pool is a bump allocator: its free space is only the region above the top live block (15960 B); holes left by `splash` and relaunched apps are unusable.

## Design (what; the how is the Builder's)

- **D1 Measure.** Every ENOMEM path of `duneos_loader_load` (and of `elf_image_open` as called by it) and of `launch_policy_keeping` logs one `klog_e` line containing `alloc failed`, what, bytes requested, source (`exec pool`/`arena`/`heap`/`psram`), and that source's largest free block and total free at that moment. Every successful launch logs one `klog_i` line `launch mem:` with app name, exec bytes, data/heap/stack bytes each with its source, the load's transient peak, and INTERNAL largest free before load. D1 is a **separate first commit** so it can be flashed alone (B0).
- **D2 Bounded load transient.** The loader keeps no buffer whose size follows a `.rela` section: relocations are read in fixed chunks ≤ 1 KiB, never on the stack (LEG-37). After D2 the manifest is parsed and freed before the symbol tables are read, so the launcher's transient peak = shdrs + shstrtab + max(manifest phase, symtab + strtab + chunk) = shdrs + shstrtab + symtab + strtab + chunk ≈ 12 KB.
- **D3 Exec pool reuses holes.** A freed exec extent anywhere in the pool can serve a later load of equal or smaller size; adjacent free extents coalesce; the failure log reports the largest free extent. Pure C module, host-tested, no ESP-IDF/FreeRTOS headers; metadata never in IRAM.
- **D4 No app with an unusable heap.** When `heap_size ≥ MULTI_HEAP_MIN_SIZE` and no pool block can be had from any source, the launch fails: image unloaded, slot released, `alloc failed` logged, `-ENOMEM` returned. An app with a declared heap never runs without one.
- **D5 iconcache tells the truth and fits.** A `.dap` whose manifest cannot be read counts as `unreadable`; iconcache exits non-zero and logs why when `failed + unreadable > 0`. Its `heap_size` drops to its computed buffer peak with ≥ 2 KiB headroom (Q4); stack unchanged unless measured.
- **D6 Regeneration on both boards.** The launcher starts iconcache in the background first (current behaviour); if that launch fails, it hands off to it (`duneos_supervisor_chain`, ADR 031) and is relaunched when iconcache exits. The `/tmp/.iconcache` mark keeps at most one attempt per boot and theme; a failed handoff is logged and never loops.
- **D7 RAM budget gate** — see Gate design.

## Gate design (D7)

- `tools/dbt/rambudget.py` reads built ELF section headers: per app exec = Σ round4(`.text*`, `.literal*`); data = Σ round4(alloc `.rodata*`/`.data*`/`.bss*`); transient = shdrs + shstrtab + max(manifest raw + 1 + 2048 cJSON allowance, symtab + strtab + D2 chunk); plus manifest `heap_size`, `stack_size` (supervisor default stack when 0).
- Board capacity: tracked hand-edited `boards/<board>/ram_budget.yaml` (not bspgen-generated): `exec_pool`, `arena`, `captured_pool`, `psram`, `internal_free_at_kernel_ready`, `internal_largest_at_kernel_ready`, per-resource margins (default 8 KiB internal/arena, 4 KiB exec), each figure with date + source; unmeasured = `null`. CardPuter seed: exec 65536, arena 65536, captured 8192, free 105256 (derived), largest 31744 (measured with services up — conservative). T-Embed: exec 65536, rest `null` until B3.
- Scenarios per profile: **S1 boot** = every `init_flash` entry with `restart` ≠ `no`; **S2a background** = S1 + iconcache (when in `apps_flash`); **S2b handoff** = S1 − launcher + iconcache.
- Checks per scenario: Σ exec ≤ exec_pool − margin; on no-PSRAM boards Σ(data+heap+stack+per-slot overhead) + max transient ≤ free + arena − captured − margin; on PSRAM boards there is no arena, so the internal checks cover heap pools, stacks and transients (the data pool is in PSRAM); every single block ≤ largest free of its source − margin. A `null` field prints `not measured`, never a silent pass.
- S1 and S2b must fit, else `dbt system size` exits non-zero naming resource, scenario, shortfall in bytes and the three largest contributors. S2a is reported (`fits` / `does not fit — the launcher will hand off`), non-gating.
- A service whose ELF is not built fails the gate with `unbuilt` (like the sysbin gate, LEG-38), never skipped.
- Runs inside `dbt system size`, which CI already runs per board after building (`ci.yml:445-456`): no workflow change.

## Scope

D1–D7; Measurements recorded in this file; docs: kernel internals (loader memory, exec pool), app manifest (`heap_size` failure semantics), system images (RAM gate), user launcher page (brief handoff while icons render), ADR 008 addendum (exec pool hole reuse, bounded load transient), ADR 023 addendum (background then handoff); `ROADMAP.md` MEM-01 entry + B0–B9 in §6 "Pending board runs"; `CHANGELOG.md`; one `CLAUDE.md` Hard-Won Lesson (a load transient scaling with code size behind a silent ENOMEM).

## Acceptance criteria

- [ ] AC1 — `tools/dbt/tests/test_enomem_logged.py` passes: from the git index, every `return -ENOMEM` / `return ESP_ERR_NO_MEM` / `goto` reaching ENOMEM in `loader.c` and in `launch_policy_keeping` (`supervisor.c`) is preceded in the same block by a `klog_e`/`klog_w` whose format contains `alloc failed`; a success path logs `launch mem:`.
- [ ] AC2 — The D1 commit is the branch's first commit and `python3 tools/dbt.py flash kernel --build-only` passes on it with no new warning (`git log` shows it; the orchestrator flashes it for B0).
- [ ] AC3 — `loader.c` contains no allocation sized from a RELA section's `sh_size` and no local array > 64 B on the load path: checked by `test_enomem_logged.py` (index scan for `malloc(rsh->sh_size)` and for arrays > 64 B in `apply_relocations`), and on device by B1's `launch mem:` transient peak ≤ shdrs + shstrtab + symtab + strtab + 1024.
- [ ] AC4 — The Measurements section carries no remaining to-be-measured marker for L, D, e_shnum, shstrtab, `.rela.*` sizes of the launcher at fd4713c and HEAD and of iconcache at HEAD, each from host `readelf -S` of `python3 tools/dbt.py buildall` outputs.
- [ ] AC5 — `tests/host/test_exec_pool.c` is in `tests/host/Makefile` and passes under `make -C tests/host test`, compiled `-Werror` against the shipped exec-pool source: freeing a middle block then a load ≤ its size reuses it; two adjacent freed blocks coalesce and serve their combined size; a top block is reclaimed; a full pool returns failure and reports the largest free extent; every returned offset is 4-aligned; a seeded random alloc/free sequence ≥ 1000 steps never yields overlapping live blocks and never loses free bytes.
- [ ] AC6 — A host test (`tests/host/test_app_heap.c`, extended) asserts the launch decision: declared `heap_size ≥ MULTI_HEAP_MIN_SIZE` with no pool block → `-ENOMEM`, not a launch on the general heap; `heap_size` 0 → launch proceeds unchanged.
- [ ] AC7 — `tests/host/test_iconcache_scan.c` passes: a probe failure on a `.dap` increments `unreadable` and does not stop the scan; the exit decision is non-zero for (`failed` > 0) and for (`unreadable` > 0), zero for (0 missing) and for (all missing rendered); `iconcache.c`'s summary line prints `unreadable`.
- [ ] AC8 — `apps/system/iconcache/duneos.yaml` `heap_size` ≤ 28672 with a comment listing the buffer arithmetic it comes from, and the gate's S2b scenario fits on cardputer-full with the 8 KiB internal margin.
- [ ] AC9 — `tools/dbt/tests/test_rambudget.py` passes, using only ELFs and capacity files built in `tmp_path` (no gitignored read, no `tools/dbt.py` subprocess; entry through `dbt.cli.main()` where the CLI is exercised): (a) a fitting profile exits 0 and prints each resource's headroom; (b) an over-sum heap exits non-zero naming resource, scenario and shortfall; (c) one block larger than the largest free block exits non-zero; (d) an unbuilt service exits non-zero with `unbuilt`; (e) a `null` capacity field prints `not measured`; (f) a launcher pair matching the measured c7a27f7 sizes against the CardPuter seed capacity, modelled with a whole-section relocation buffer of R = 33000, fails, while the D2 model passes — showing the gate would have stopped ICONS-02.
- [ ] AC10 — `boards/m5stack-cardputer/ram_budget.yaml` and `boards/lilygo-t-embed-cc1101/ram_budget.yaml` exist with source + date per figure; `python3 tools/dbt.py system size --profile <p>` exits 0 for cardputer-full, cardputer-release, t-embed-release and t-embed-gfx after `python3 tools/dbt.py system build --board <b>`, and its output is pasted in the PR.
- [ ] AC11 — The launcher falls back to `duneos_supervisor_chain` when the background iconcache launch fails, logging the reason once; `python3 tools/dbt.py buildall` passes.
- [ ] AC12 — `python3 tools/dbt.py test` and `make -C tests/host test` pass; `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `.duneos_board` m5stack-cardputer and for lilygo-t-embed-cc1101.
- [ ] AC13 — `git diff main -- kernel/duneos_kernel/include/duneos/abi.h` is empty: no ABI change, `duneos_meminfo_t` layout unchanged.
- [ ] AC14 — The docs listed in Scope are updated in the same branch; `ROADMAP.md` lists MEM-01 and B0–B9 under §6; `CHANGELOG.md` has a MEM-01 entry.

## Board checks (orchestrator, headless, after delivery)

- **B0** — CardPuter, D1 commit only, cardputer-full: boot; record the `alloc failed` line naming the launcher's failing allocation into Measurements. If it does not name the relocation buffer, H1 is refuted — report before judging B1.
- **B1** — CardPuter, HEAD, cardputer-full: boot, no keypress. Launcher drawn; klog has no `failed to start`, no `alloc failed`; the launcher's `launch mem:` line shows transient peak ≤ (largest free before load − 8192). Record the line.
- **B2** — CardPuter, HEAD, cardputer-release: same as B1.
- **B3** — Both boards: `free` after boot; record INTERNAL free/largest, arena free/largest, exec pool used and kernel-ready figures; fill each `ram_budget.yaml`'s `null` fields from them. The gate's predicted S1 free must be within ±4 KiB of the measurement.
- **B4** — CardPuter, cardputer-full, regeneration: `rm /sd/share/icons/<theme>/<size>/<app>.dr` for one app on the home screen, `rm /tmp/.iconcache`, `restart launcher`. Expected: exactly one iconcache start (background, or `handoff: 'launcher' exited → launching '/bin/iconcache.dap'`); a background failure, if any, logged as `alloc failed …`; iconcache summary ≥ 1 rendered, 0 failed, 0 unreadable, exit 0; the `.dr` present again; launcher back showing the icon; zero `EFAULT` lines.
- **B5** — CardPuter: open and leave an app from the launcher 5 times, then `free`: exec pool used identical (±0) after the 1st and 5th return.
- **B6** — T-Embed, t-embed-release and t-embed-gfx: B1 and B4 equivalents; with the launcher running, `ps` shows iconcache and launcher active together unless the gate's S2a said `does not fit`, in which case the handoff path is accepted and recorded.
- **B7** — Both boards: run iconcache from usb_shell with an unreadable `.dap` on SD (truncated copy, e.g. `head -c 100 /bin/ls.dap > /sd/apps/bad.dap`): summary `unreadable 1`, non-zero exit code; then `rm /sd/apps/bad.dap`.
- **B8** — Both boards: three cold boots in a row reach the launcher; no watchdog reset, no stack-overflow or watchpoint report (LEG-37).
- **B9** — CardPuter: `stop launcher`, then `start launcher` from usb_shell: it starts and logs its `launch mem:` line. (`run launcher` is foreground by design: the shell prints `run: started; this shell waits until the app exits` and stays silent until the launcher, which never exits, does. Board run 1 read that wait as a hang.)

## Out of scope

bspgen-generated files and `board.yaml` schemas; `DUNEOS_ABI_VERSION` and `duneos_meminfo_t`; pool Kconfig defaults (`DUNEOS_EXEC_POOL_KB`, `DUNEOS_APP_ARENA_KB`, `DUNEOS_CAPTURED_POOL_KB`) unless a question below is answered otherwise; shrinking the launcher's `.bss` unless the gate's S1 fails after D2–D5; EFAULT for `heap_size: 0` apps reading into general-heap buffers (pre-existing, separate); the plain-ESP32 staging copy; PSRAM-backed heap pools; WiFi memory.

## Risks

- LEG-37: D1's log calls and D2's chunk loop sit on `main_task`'s load path (3584 B stack). The chunk buffer must not be on the stack; any new frame must be checked on both boards (B8).
- D4 turns a degraded launch into a refused one: an app whose pool silently failed and that only did I/O through stack buffers now stops starting. B1/B6 klog must show no new `alloc failed`.
- D3 changes exec-pool reclaim; a metadata bug would hand out overlapping code — AC5's randomized invariant guards it. Metadata never written to IRAM with byte stores.
- Chunked relocation reads add SD reads; record boot-to-launcher time in B1 against fd4713c.
- The gate models fragmentation crudely (largest block ≤ capacity − margin): a tripwire, not a proof; B3 calibrates it.
- With handoff, the CardPuter's home screen disappears while icons render (seconds, once per boot and theme) — user-visible (docs/user).
- On the T-Embed, background concurrency may still not fit after D3 (contiguity decides, not totals): that is Q2.

## Open questions

- Q1 — On the CardPuter, true concurrency of launcher + iconcache needs ≈ 11–16 KiB more exec pool (computed: 29688 + launcher exec ≈ 25–27 K + 21084 > 65536), taken from the internal heap WiFi and the arena rely on. Options: (a) background first, handoff on failure (D6); (b) raise the exec pool by 16 KiB on no-PSRAM boards; (c) always hand off.
  Default: (a) — regenerates the icon with no reserved-pool change; (b) is the owner's call if concurrency itself matters.
  Answer: (a) — regenerates the icon with no reserved-pool change; (b) is the owner's call if concurrency itself matters. (default applied automatically)
- Q2 — If the T-Embed's S2a still does not fit after D3: (a) accept the handoff fallback; (b) raise the exec pool on SPIRAM boards by an 8 KiB-rounded (iconcache exec − largest free extent + 4 KiB), ≈ 8–16 KiB of internal RAM.
  Default: (a), numbers recorded in Measurements for the owner.
  Answer: (a), numbers recorded in Measurements for the owner. (default applied automatically)
- Q3 — Heap-pool failure: fail the launch (D4), or keep the app with general-heap allocations accepted by pointer validation?
  Default: fail — no single fallback block exists to validate, and accepting arbitrary general-heap pointers would weaken validation for every app.
  Answer: fail — no single fallback block exists to validate, and accepting arbitrary general-heap pointers would weaken validation for every app. (default applied automatically)
- Q4 — iconcache `heap_size`: computed peak (8192 arena + pixels for the largest size the board displays + 2049 SVG + 4097 manifest + ELF headers) + ≥ 2 KiB, or keep 32768 for PSRAM boards only?
  Default: one value ≤ 28672, the pixel buffer sized from `board_sizes()`'s maximum.
  Answer: one value ≤ 28672, the pixel buffer sized from `board_sizes()`'s maximum. (default applied automatically)
- Q5 — Measured board capacity in `boards/<board>/ram_budget.yaml` or a `ram_budget:` section of `board.yaml`?
  Default: separate file — bspgen and its validation stay untouched.
  Answer: separate file — bspgen and its validation stay untouched. (default applied automatically)
- Q6 — Boards without a capacity file (devkitc, qemu, kincony, p4, c3): fail the gate or print `not measured`?
  Default: print `RAM budget: board not measured` and pass; only the physical CardPuter and T-Embed carry files.
  Answer: print `RAM budget: board not measured` and pass; only the physical CardPuter and T-Embed carry files. (default applied automatically)
- Q7 — Margins 8 KiB internal/arena, 4 KiB exec: enough?
  Default: yes. CardPuter target after D2: ≥ 8 KiB headroom on the largest block at the launcher's load (≈ 20 KiB computed) and ≥ 8 KiB on S1 and S2b totals.
  Answer: yes. CardPuter target after D2: ≥ 8 KiB headroom on the largest block at the launcher's load (≈ 20 KiB computed) and ≥ 8 KiB on S1 and S2b totals. (default applied automatically)
- Q8 — Level of the `launch mem:` line: info or debug?
  Default: info — one line per launch, the only device-side evidence the gate is calibrated against.
  Answer: info — one line per launch, the only device-side evidence the gate is calibrated against. (default applied automatically)
