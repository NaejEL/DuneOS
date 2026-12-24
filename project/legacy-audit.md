# Legacy audit — the 2026-09 technical debt

This page is the full record of the 2026-09 legacy audit: findings LEG-01 to LEG-41, STACK-01 and
TLSF-ARENA, with their milestones and their status. It moved here from the old fifth section of the roadmap
(DOCS-SYNC-01) to keep the roadmap under the tracked-file size bound. The text below is unchanged,
apart from the ID count and LEG-35's board run, brought up to date.

The live status of the rows that were still open on 2026-12-20 is in "Open rows" below, which moved here from the
front page `ROADMAP.md`. Every other row here is DONE or FIXED.

The LEG-17 row states the number of host C suites in `tests/host/Makefile`;
`tools/dbt/tests/test_gates_cover.py` reads it from this page. Bump it when a suite is added.

## Open rows

| ID | Finding | Severity | Size | Depends on | Spec | Status |
|---|---|---|---|---|---|---|
| LEG-23 | No git tag across 213 commits, no VERSION and no CHANGELOG | minor | S | — | [specs/SPEC-release-01-version-and-dbt-release.md](../specs/SPEC-release-01-version-and-dbt-release.md) | DONE — version source (`DUNEOS_VERSION_STRING`) and `CHANGELOG.md`; tag `v0.5.0` pushed 2026-12-14, GitHub pre-release with both boards' images |
| NET-STACK-01 | The socket layer hands lwIP its `api_msg` on the **calling task's stack** (`tcpip_api_call` from `vfs_socket.c` and lwIP's socket calls): a caller killed or timed out inside a socket call leaves the TCP/IP thread pointing at a dead stack, the same defect NET-CORE-01 removed from the netdev layer and the DHCP-server seam. | major | M | NET-CORE-01 | — | OPEN: recorded by NET-CORE-01 (`netdev_call` and `hal_lwip_dhcps.c` now use a driver-owned block and a sequence number); the socket layer keeps its own. |

| ID | Finding | Reason |
|---|---|---|
| TLSF-ARENA | The app arena's own `multi_heap` (`s_app_arena_heap`, `supervisor.c`) is registered with no lock, like the per-app pools were before TLSF-01. `duneos_supervisor_arena_alloc`/`_free` run from whichever task launches (init, a shell, a handoff) and from the supervisor's reap, so two launches, or a launch and a reap, can interleave on it | **DONE** — `kernel/duneos_kernel/src/app_arena.c` takes every arena call (malloc, aligned malloc, free, info) under one spin lock, so a launch and a reap no longer interleave; `tests/host/test_app_arena.c` drives the shipped source with tasks in parallel. A spin lock, not a mutex: a task killed mid-section never held it, because a stop is not delivered inside one (ADR 060). |
| LEG-24 | `arch/riscv32/` had no `arch.cmake` and no `hal/` | Closed by PORT-P4-01: `arch.cmake` and `reloc/` exist; the portable HAL files are shared, no `hal/` needed (ADR 074). |

---


**This section speaks a different language from the phases above and below it.** A phase is a
decision about what DuneOS becomes. A **LEG finding** is an observation about what the repository
already is and should not be. Nothing is promoted from one vocabulary to the other: a finding that
gets fixed stays a finding with a `DONE` status, and a phase never absorbs one.

### Where these findings come from

Produced by `/legacy-audit` on 2026-09-02, revised 2026-09-03, 2026-09-05 and **2026-09-06**
(this merge). **Complete sweep, not sampled**: the four families `hygiene`, `portability`,
`quality`, `safety-net` across **396 tracked files**. **24 raw findings, 24 confirmed by adversarial
validation, 0 rejected.** No `critical` finding: no committed secrets, no tracked build artefacts,
no observed data loss. Priority criterion chosen at arbitration: **risk first**.

**38 IDs at the 2026-09-06 revision = 24 audit findings + 3 enablers + 11 found by building,
running and reviewing.** LEG-39, LEG-40 and LEG-41 were added after that revision, which brings the
total to 41.
LEG-25/26/27 are enablers decided at arbitration. LEG-28/29/30 are defects the Milestone 0 bench
found while being built, fixed in the same PR. LEG-31/32/33 are findings from the same work, specced
but not executed. LEG-34/35 came out of the LEG-26 corpus. LEG-36/37/38 came from flashing hardware
and from reading two pull requests. **None of the last fourteen came from the sweep** — they came
from running the thing the sweep asked for, which is the point of the paragraph below. Knowing which
kind a finding is changes how much you trust its severity, so provenance is stated per finding and
not averaged away.

Execution order is carried by milestone order, then table order, then "Remaining execution order" at
the end of this section, which overrides table order where the two disagree.

### Why a Milestone 0 before any hardening

The maintainer has no hardware on hand. The most severe findings in this audit (LEG-01 to LEG-03)
sit on the application loading path: hardening `elf_validate()` without being able to run
`flash → scan → load .dap` end to end amounts to **fixing blind**, on code where a regression makes
the system entirely unusable. The safety net therefore comes before the hardening.

This test bench is achievable with no hardware and without emulating a single peripheral:

- Espressif's `qemu-xtensa` supports `esp32` and `esp32s3`, and `qemu-riscv32` supports `esp32c3`
  (ESP-IDF v6.0.1 `tools.json`, version `esp_develop_9.2.2_20250817`).
- `idf.py qemu` ships with IDF v6.0.1 (`tools/idf_py_actions/qemu_ext.py`): it produces
  `qemu_flash.bin` + `qemu_efuse.bin`, exposes serial on `socket:5555` and GDB on `3333`.
- DuneOS mounts its LittleFS `sysbin` filesystem **first** and scans `/bin` before the SD card, and
  `dbt system flash` already builds that image with embedded apps. **The end-to-end `.dap` path is
  therefore testable under QEMU with no emulated peripheral.**
- `tests/host/Makefile` already exists with three tests and the CI job `Run host unit tests`
  already runs them: the host bench is grafted onto it, not created from scratch.

**Deliberately narrow bench scope:** QEMU covers **boot and the loader via the flash filesystem
only**. Zero emulated peripherals, no emulated SD card (SDMMC/SPI-SD support in QEMU S3 is
unconfirmed and stays out of scope), no display or keyboard mock. **Peripheral mocks belong to the
Linux simulator of ADR 007 (Phase 26), not to QEMU** — this boundary is deliberate and must not be
crossed along the way.

Relevant targets: `m5stack-cardputer` and `esp32s3-devkitc` (Xtensa); `esp32c3-devkitc` as a RISC-V
bonus. The repository contains no non-S3 `esp32` board.

### Milestone 0 — Test bench (prerequisite for all hardening)

The structural decision behind this milestone — **a minimal QEMU bench before hardening, peripheral
mocks deferred to the Phase 26 Linux simulator** — is recorded in
[ADR 039](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/039-qemu-test-bench.md), **Accepted** (2026-09-05, once SPEC-leg-27/28/29/30
shipped the bench it describes); it fixes the shape LEG-27 implements (QEMU targets are ordinary
boards declaring only what QEMU models, driven from dbt through `plugin.run_qemu()`) and it carries
its own supersession — step two, booting the shipping CardPuter configuration under emulation, can
**not** be done by putting `qemu: true` on a real board's `board.yaml`, because that flag now
selects an exec write path that is wrong on silicon (`docs/adr/039:43`, and the Consequences bullet
"The `qemu:` key constrains step two" at `:49`).

The hard blocker came first: `kernel/duneos_loader/src/loader.c` (1720 lines) includes
`freertos/FreeRTOS.h`, `freertos/task.h`, `freertos/semphr.h`, `esp_heap_caps.h`, `esp_rom_sys.h`,
`soc/soc.h`, plus `duneos/supervisor.h`, `duneos/api.h`, `duneos/klog.h`, `duneos/shellpipe.h` and
`cJSON.h`. Nothing in it compiled on the host as it stood.

| ID | Finding | Severity | Size | Depends on | Spec | Status |
|---|---|---|---|---|---|---|
| LEG-25 | ELF parser/validator not extractable: `loader.c` is coupled to FreeRTOS, the IDF heap and the supervisor | enabler | L | — | [specs/SPEC-leg-25-extract-elf-parser-host.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-25-extract-elf-parser-host.md) | DONE (`8f1d3e6`) |
| LEG-05 | `duneos_loader_load()` 272 lines (not the 229 the audit recorded — it had grown), 10 steps, 6 resources on a single `out` label | minor | M | LEG-25 | [specs/SPEC-leg-05-split-loader-load.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-05-split-loader-load.md) | **DONE** — 76 lines, a flat sequence of named `static` steps with all state in a `load_state_t` and one `load_release()`. _(rest: the spec's "Roadmap record")_ |
| LEG-26 | No tests and no malformed-ELF corpus for the validation path | enabler | M | LEG-25 | [specs/SPEC-leg-26-host-harness-elf-corpus.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-26-host-harness-elf-corpus.md) | **DONE** — `tests/host/elf_corpus.c` + `test_elf_validate.c` + `fuzz_elf_validate.c`, run by CI (`ci.yml:14-15` host suites, `ci.yml:55-89` the libFuzzer job) |
| LEG-27 | No way to run `flash → scan → load .dap` without hardware | enabler | M | — | [specs/SPEC-leg-27-smoke-qemu-s3.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-27-smoke-qemu-s3.md) | DONE (PR #4, `1d8a14d`) |
| LEG-28 | `esp_adc` linked unconditionally: its `.init_array` constructor busy-waits forever under `qemu-xtensa` on a board with no ADC | major | S | LEG-27 | [specs/SPEC-leg-28-adc-linked-unconditionally.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-28-adc-linked-unconditionally.md) | DONE (PR #4, `1d8a14d`) |
| LEG-29 | Loader's exec path unreachable under QEMU (IRAM/DRAM alias) | major | M | LEG-27 | [specs/SPEC-leg-29-qemu-iram-dram-alias.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-29-qemu-iram-dram-alias.md) | DONE (PR #4, `1d8a14d`) |
| LEG-30 | `esp32s3-qemu-psram` exhausts the external-memory vaddr window and cannot find `sysbin` | major | M | LEG-27 | [specs/SPEC-leg-30-qemu-psram-vaddr-exhaustion.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-30-qemu-psram-vaddr-exhaustion.md) | DONE (PR #4, `1d8a14d`) |

LEG-25, LEG-26 and LEG-27 are not audit findings: they are **enablers** decided at arbitration.
LEG-27 is independent of the other three and could run in parallel.

LEG-28, LEG-29 and LEG-30 are not audit findings either: they are **blockers discovered by LEG-27's
bench during its own construction**, and were fixed in the same pull request that delivered it.
They are recorded here rather than in a milestone of their own because they exist only as
consequences of Milestone 0, and because they are the evidence for the paragraph below.

#### What the bench cost and what it found

The bench was argued for on the grounds that hardening blind is not hardening. It paid for itself
before it was finished. Building it surfaced **five real defects**, each of which would have
mis-attributed a later failure:

1. **`esp_adc`'s constructor** — `WHOLE_ARCHIVE` force-linked an ADC HAL no board asked for, and
   its `.init_array` calibration busy-waited forever under `qemu-xtensa` (LEG-28).
2. **IRAM/DRAM alias** — the loader's exec path was unreachable under emulation (LEG-29).
3. **`fd 1` routing** — console output not reaching the expected descriptor, fixed in PR #4.
4. **PSRAM vaddr exhaustion** — the external-memory window filled and `sysbin` could not be found
   on `esp32s3-qemu-psram` (LEG-30).
5. **`.duneos_board` race** — concurrent board resolution during the build, fixed in PR #4.

Three further findings came out of the same work and are now closed:
**LEG-31**, **LEG-32** and **LEG-33** (Milestones 2 and 3). None of the eight was visible to the
static audit that produced this roadmap; all eight came from running the system. **That is the
argument for Milestone 0, and it is now an observation rather than a prediction.**

### Milestone 1 — ELF loader robustness

The loader parses ELF files coming from a removable SD card, that is, from an untrusted source.
Three findings described the same defect class: indices and offsets read from the file used without
bounds checking. `duneos_loader_scan()` walks this path for **every file encountered**, so a single
file dropped on the SD card triggers it, without launching an app. **The three are now fixed
(SPEC-leg-01, `Status: APPROVED`), each guard verified at its site.**

| ID | Finding | Severity | Size | Depends on | Spec | Status |
|---|---|---|---|---|---|---|
| LEG-01 | `e_shstrndx` unbounded before indexing `shdrs` | major | XS | LEG-26 | [specs/SPEC-leg-01-harden-elf-validation.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-01-harden-elf-validation.md) | **DONE** — `elf_parse.c:36` `if (hdr->e_shstrndx >= hdr->e_shnum) return -EINVAL` (`DUNEOS_ELF_REJ_SHSTRNDX`) |
| LEG-02 | `sh_link` unbounded before indexing `shdrs` | major | XS | LEG-01, LEG-26 | same spec | **DONE** — bounded once at parse time (`elf_parse.c:138-145`, only for the section types that actually index with it) and again at the site that indexes (`loader.c:1292-1297`, guard deliberately duplicated where the index is used). The link's TARGET TYPE is bounded alongside it since SPEC-leg-34's verification (`elf_parse.c:147-154`, `loader.c:1305-1312`): an in-range index to a `SHT_NOBITS` section still carried an unbounded `sh_size` into `malloc()` |
| LEG-03 | `sh_name` / `st_name` offsets unbounded before `strcmp` | major | S | LEG-01, LEG-26 | same spec | **DONE** — `sh_name` at `elf_parse.c:131-137`, every string read through `duneos_elf_string()` at `elf_parse.c:243-248`, and all `st_name` bounded in one pass at `loader.c:1328-1336` before any of the three lookups |
| LEG-04 | `calloc` exposed to apps without `n * size` overflow detection | major | XS | — | [specs/SPEC-leg-04-calloc-overflow.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-04-calloc-overflow.md) | **DONE** (PR #8) — `supervisor.c:1301` `if (__builtin_mul_overflow(n, size, &total)) return NULL;`, the same primitive `heap_caps_calloc_base()` uses, so the slot-heap and global-heap branches agree by construction. _(rest: the spec's "Roadmap record")_ |
| LEG-34 | No section extent check: `sh_offset + sh_size` may wrap past `UINT32_MAX` or run past EOF and is still read; `duneos_elf_io_t` carries no file size | major | S | LEG-26 | [specs/SPEC-leg-34-bound-section-extents.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-34-bound-section-extents.md) | **DONE** — `duneos_elf_io_t` carries the image size; `elf_parse.c` `check_section_extents()` rejects `sh_offset > size` (`DUNEOS_ELF_REJ_SH_OFFSET`) then `sh_size > size - sh_offset` (`DUNEOS_ELF_REJ_SH_SIZE`), before any allocation, so the 2.4 GiB `malloc` the CI fuzzer found is unreachable through `duneos_elf_image_open()` — including through `shdrs[symtab->sh_link]`, whose target must now be an `SHT_STRTAB` (`DUNEOS_ELF_REJ_SH_LINK_TYPE`). _(rest: the spec's "Roadmap record")_ |
| LEG-35 | A zero-size `.symtab` is not refused by the validator: `symcount = 0`, `malloc(0)`, and the image is rejected only later by an `app_main not found` message that names the wrong cause | minor | XS | LEG-26 | [specs/SPEC-symtab-01-empty-symtab.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-symtab-01-empty-symtab.md) | **DONE** — AC12 board run 2026-12-14 (main `fc8c2e7`): the device refuses an empty symtab with the right message. _(rest: the spec's "Roadmap record")_ |
| LEG-36 | `dbt flash sysbin` ignores the active profile and stages every built app (71 files, 1263 KiB) into a 1024 KiB partition, failing with a raw `LittleFSError -28` traceback; _(rest: the spec's "Roadmap record")_ | major | S | — | [specs/SPEC-leg-36-40-dbt-verbs.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-36-40-dbt-verbs.md) | **DONE** — `dbt flash sysbin` and `dbt flashimg` are deleted; both refuse by name and point at `dbt system flash`. `_stage()` takes a profile or raises, the partition size is read from `partitions.csv`, and a byte pre-flight plus a wrapped LittleFS write turn an overflow into one named error. The three profile-less boards got mechanical profiles from their `init.yaml` |
| LEG-37 | `main_task` runs the whole boot — LittleFS mount, SD mount, and the loader scan of every `.dap` — on the 3584 B ESP-IDF default stack, with no measured margin. _(rest: the spec's "Roadmap record")_ | major | S | — | [specs/SPEC-leg-37-per-board-main-stack.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-37-per-board-main-stack.md) | FIXED |
| STACK-01 | The 2026-12-13 board run measured the CardPuter's `main_task` below the 844 B floor LEG-05/LEG-41 held every change to: 828 / 812 / 796 / 764 / 748 / 732 B free, worst peak 4388 B of 5120 B. Fixed by raising `main_task_stack` in `boards/m5stack-cardputer/board.yaml` from 4608 to 5120 (5632 B real, 1244 B free at that peak, 1184 B after the watchpoint, +512 B of DRAM), and by `tools/dbt/tests/test_main_task_stack_floor.py`, which holds every declaring board to the floor. | major | S | LEG-37 | [specs/SPEC-stack-01-main-task-stack.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-stack-01-main-task-stack.md) | **DONE** — board run 2026-12-14 (main `fc8c2e7`): CardPuter boot-stack free 1260-1436 B over many boots (floor 844 B) |

**One detail of LEG-36 generalised past it and was fixed separately.** `flashimg.py` hardcoded `_SYSBIN_SIZE = 0x100000` — an unlinked duplicate of the partition table. It now reads the board's `sysbin` row through `system.parse_partition_sizes()` and refuses by name when there is none. `duneos-bspgen.py` keeps its own constant: it is the producer.

**LEG-37 was found the hard way, and it is the most important entry in this table.** Merging
LEG-25/27/28/29/01 bricked a working CardPuter into a reboot loop. Bisecting on hardware isolated
LEG-25 — the ELF parser extraction whose commit message says "extraction at constant behaviour" —
and a control build proved it was not a pre-existing bug: baseline clean, LEG-25 corrupt, same
board, same SD, same heap poisoning. The extraction added one struct local and one call frame on a
path that reaches `lfs_bd_crc`, and 3584 B left nothing to absorb it. The failure mode is what makes
it costly: no stack-overflow message, just a corrupted heap detected thousands of instructions
later, at a different place on each boot. `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` named it in one
run — that flag belongs in the diagnostic playbook.

**What no bench caught, and why.** ADR 039 bounds the QEMU bench to "the loader, the VFS and the
boot sequence, not the CardPuter": no display, no SD, no TinyUSB, and a different stack watermark.
The host corpus runs the parser with a host-sized stack. Both did exactly what they were specified
to do. What was missing is a rule, not a tool: **a change that alters what a physical board links or
how deep it recurses must be run on that board before it reaches `main`.** (Also recorded in
CLAUDE.md's Hard-Won Lessons, where every agent reads it.)

**LEG-34 and LEG-35 were found by the LEG-26 corpus, not by the audit sweep**, and were both
outside SPEC-leg-01's scope: that spec bounds indices and string offsets, while these two needed a
notion the pure unit did not have. LEG-34 is now fixed by SPEC-leg-34, which gave `duneos_elf_io_t`
the image size and bounded every section extent against it; its corpus case is green and its
`UNPLANNED` marker is gone. Its adversarial verification found two ways the same exemption stayed
reachable and both were closed in that spec's own change rather than deferred: an `SHT_SYMTAB`
whose `sh_link` named a `SHT_NOBITS` section handed the loader an unbounded `sh_size` to `malloc`
(the fuzzer's 2.4 GiB request through another field — corpus case `symtab_strtab_nobits`), and an
`SHF_ALLOC` `.bss` with `sh_size = 0xfffffffe` wrapped `(sh_size + 3) & ~3` to 0 in 32-bit `size_t`
and got a 4 GiB `memset` into a zero-sized placement — heap corruption, invisible on a 64-bit host,
now capped in `load_sections()` before the round-up. LEG-35 is code complete by SPEC-symtab-01, which
turned its corpus case green and deleted the last `UNPLANNED` marker; its board run (AC12) passed
on 2026-12-14.

### Milestone 2 — Foundations: hygiene, licensing and build reproducibility

| ID | Finding | Severity | Size | Depends on | Spec | Status |
|---|---|---|---|---|---|---|
| LEG-06 | No LICENSE file on a public repository open to PRs | major | XS | — | [specs/SPEC-leg-pin-and-share-dependencies.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-07 | `.gitignore:15` (`*.lock`) hid `dependencies.lock`, which commit `6328583` had already dropped from the index — the audit's "tracked today" reading was wrong. Rule removed, lock re-tracked | major | XS | — | [specs/SPEC-leg-pin-and-share-dependencies.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-08 | The dbt pytest step could not prove it had run anything: no collection root, no count floor, no proof the job goes red. Delivered with LEG-38 | major | XS | — | [specs/SPEC-leg-38-08-gates-that-test-nothing.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-38-08-gates-that-test-nothing.md) | DONE |
| LEG-09 | `_DEPS` (`tools/dbt.py:25`) and the four `pip install` lines in CI without version constraints. Pinned in `tools/constraints.txt`, wired in with `-c` at every site | major | S | — | [specs/SPEC-leg-pin-and-share-dependencies.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-10 | CI covered 3 boards of 8 and 1 profile of 10. The matrix is now derived from the tree by `tools/dbt/ci_matrix.py`: a board is built when `arch/<arch_dir>/arch.cmake` exists for its `cpu`. _(rest: the spec's "Roadmap record")_ | major | M | — | [specs/SPEC-leg-10-ci-matrix-derived.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-10-ci-matrix-derived.md) | DONE |
| LEG-11 | `.devcontainer/` gitignored: development environment not shared. Now tracked and pinned to the CI ESP-IDF tag | minor | XS | — | [specs/SPEC-leg-pin-and-share-dependencies.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-12 | No `.gitattributes` despite `ci/factory.ps1` and Windows contributors. Root file added; the index held no CRLF, so nothing renormalised | minor | XS | — | [specs/SPEC-leg-pin-and-share-dependencies.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-13 | `duneos_logo.png` 1.5 MB tracked and referenced by nothing — the splash chain reads `boards/<board>/etc/splash/logo.png`. Deleted; a test now caps any tracked file at 256 KiB | minor | XS | — | [specs/SPEC-leg-pin-and-share-dependencies.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-14 | No CONTRIBUTING file and no "Contributing" section | minor | XS | — | [specs/SPEC-leg-pin-and-share-dependencies.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-15 | `file(GLOB)` over `arch.cmake` and over `firmware/blobs/*.dap` without `CONFIGURE_DEPENDS`. Both carry it now, guarded off in CMake script mode where it is a hard error | minor | XS | — | [specs/SPEC-leg-pin-and-share-dependencies.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-16 | 4 IDF components at `version: "*"` (lan87xx, ksz80xx, rtl8201, ip101). Bounded at the versions an esp32 resolution actually selects | minor | S | LEG-07 | [specs/SPEC-leg-pin-and-share-dependencies.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-31 | Latent compile break: `CONFIG_DUNEOS_DRV_I2C` means "an I2C section exists" but gates code that dereferences bus 0 by name — a board declaring `i2c: [{id: 1}]` does not build. _(rest: the spec's "Roadmap record")_ | major | S | — | [specs/SPEC-leg-31-32-33-board-config-correctness.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-31-32-33-board-config-correctness.md) | DONE |
| LEG-32 | `CONFIG_DUNEOS_DRV_LOGIC=y` emitted for every board against a `default n` Kconfig. Now gated on a bare `logic:` key, declared by `m5stack-cardputer` alone; `CONFIG_DUNEOS_DRV_GPIO` became `default y` rather than the reverse, GPIO being platform and not peripheral. Verified on `esp32s3-qemu`: no logic object compiled, `drv_logic_register` absent from `duneos.map` | minor | M | — | [specs/SPEC-leg-31-32-33-board-config-correctness.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-31-32-33-board-config-correctness.md) | DONE |
| LEG-38 | A test that reads a gitignored build artefact is green only on the machine that produced it — four recorded instances, the last three green having tested nothing. The root `conftest.py` now fails any test that opens one, ignore status coming from git | major | S | — | [specs/SPEC-leg-38-08-gates-that-test-nothing.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-38-08-gates-that-test-nothing.md) | DONE |

LEG-31 and LEG-32 come from the Milestone 0 bench work, not from the audit sweep. Both are build
reproducibility, which is why they sit here rather than in Milestone 1.

LEG-31 was **latent** — no board instantiated it — so the observable behaviour is now the
rejection: bspgen refuses the board rather than the compiler refusing the kernel.

LEG-32 landed with `CONFIG_DUNEOS_DRV_GPIO` absorbed as agreed: emitted for every board, so
`default y`. The pinning test holds the unconditional set at `{NULL, UART, KLOG, GPIO}`.

### Milestone 3 — Remaining test safety net and documentation consistency

| ID | Finding | Severity | Size | Depends on | Spec | Status |
|---|---|---|---|---|---|---|
| LEG-17 | ADR 012 prescribed Greatest, a `dbt test` verb and `docs/testing.md`; the tree grew `tassert.h` and **209 suites** instead. ADR 041 supersedes it clause by clause, `dbt test` ships in `tools/dbt/testing.py`, `docs/testing.md` is written. LEG-39 closes with it: `pytest` is in `_DEPS`, so the venv dbt bootstraps can run the gate | major | M | — | [specs/SPEC-leg-17-18-19-21-tests-that-cover.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-17-18-19-21-tests-that-cover.md) | DONE |
| LEG-18 | `test_known_yaml.c` compiled a copy of the wifi_daemon parser that had already diverged on the missing-file return the seed fallback branches on. **Validated on-board** on an m5stack-cardputer, 2026-09-13. _(rest: the spec's "Roadmap record")_ | major | S | — | [specs/SPEC-leg-17-18-19-21-tests-that-cover.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-17-18-19-21-tests-that-cover.md) | DONE |
| LEG-19 | Untested pure logic. `tests/host/test_ld2450.c` covers both protocol worked examples, absent slots, bad header/tail and resync; `tools/dbt/tests/test_pure_logic.py` covers `validate_manifest`, `decode_perms` and `resolve` with their rejection paths | major | M | LEG-08 | [specs/SPEC-leg-17-18-19-21-tests-that-cover.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-17-18-19-21-tests-that-cover.md) | DONE |
| LEG-20 | `font8x8.h` duplicated byte-for-byte between `apps/user/g_shell` and `sdk/display/include/duneos`; plus the stale `/flash/...` path sweep (LEG-20.5, LEG-20.6) | minor | XS | — | [specs/SPEC-leg-20-doc-coherence-batch.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-20-doc-coherence-batch.md) | DONE — the `/flash` sweep (2026-12-13: ADR 005 body, ADRs 011/015/023/024/026/027/033/039, `docs/`, code comments, `main.c`'s autoboot comment) and the font duplication ([specs/SPEC-dup-10-small-duplication-sweep.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-dup-10-small-duplication-sweep.md)) |
| LEG-21 | No test command in CLAUDE.md or README. `CONTRIBUTING.md` is now the single copy of the four pre-PR gates; CLAUDE.md, README and `docs/testing.md` link to it and a test enforces the uniqueness | minor | XS | — | [specs/SPEC-leg-17-18-19-21-tests-that-cover.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-17-18-19-21-tests-that-cover.md) | DONE |
| LEG-22 | The ADR count was announced as 17 against 41 actual. Both `README.md:23` and `CLAUDE.md` then said **42** (47 since PERM-01, 48 since PERM-02), the real count of `docs/adr/*.md` minus `README.md` | minor | XS | — | [specs/SPEC-leg-20-doc-coherence-batch.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-20-doc-coherence-batch.md) | DONE |
| LEG-23 | No git tag across 213 commits, no VERSION and no CHANGELOG | minor | S | — | [specs/SPEC-release-01-version-and-dbt-release.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-release-01-version-and-dbt-release.md) | DONE — version source (`DUNEOS_VERSION_STRING`) and `CHANGELOG.md`; tag `v0.5.0` pushed 2026-12-14, GitHub pre-release with both boards' images |
| LEG-33 | REQUIRES over-declaration in `arch.cmake` / kernel `CMakeLists.txt`, plus the WiFi opt-out polarity in bspgen. `driver`, `esp_netif` and `esp_ringbuf` deleted — the `m5stack-cardputer` map holds the same 4741 symbols before and after; every surviving entry names a consumer by `file:line`. WiFi is opt-in, so `esp32p4-devkitm` stops claiming a radio it has no hardware for | minor | XS | — | [specs/SPEC-leg-31-32-33-board-config-correctness.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-31-32-33-board-config-correctness.md) | DONE |
| LEG-40 | `dbt tui` exposes 13 actions and **no test action** (zero occurrences of qemu/pytest/test/fuzz in `tui.py`), though `_stream()` + `RichLog` already stream a `Popen` live. _(rest: the spec's "Roadmap record")_ | minor | M | LEG-17 | [specs/SPEC-leg-36-40-dbt-verbs.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-36-40-dbt-verbs.md) | **DONE** — `t` runs `dbt test`, `T` adds `--fuzz --qemu`, `x` cancels the child. ~~Second blocker~~: `testing._probe_qemu()` already reports the gate unavailable when `.duneos_board` names no QEMU board and never writes that file, so the TUI passes no `--board`. Exit 3 renders as "could not run", not as a failure |
| LEG-41 | **Unbounded cJSON recursion on the boot stack, driven by file content.** `loader.c:1124` parses each `.dap`'s embedded manifest with `cJSON_ParseWithLength()`; _(rest: the spec's "Roadmap record")_ | major | S | — | [specs/SPEC-leg-41-manifest-json-recursion.md](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-leg-41-manifest-json-recursion.md) | **DONE** — `duneos_manifest_scan_depth()` walks the raw section bytes in one loop with four scalar locals: no recursion, no VLA, no callee, verified a **32 B leaf** in the linked image (`entry a1, 32`, and `objdump -r` shows only self-referential branches). _(rest: the spec's "Roadmap record")_ |
| NET-STACK-01 | The socket layer hands lwIP its `api_msg` on the **calling task's stack** (`tcpip_api_call` from `vfs_socket.c` and lwIP's socket calls): a caller killed or timed out inside a socket call leaves the TCP/IP thread pointing at a dead stack, the same defect NET-CORE-01 removed from the netdev layer and the DHCP-server seam. | major | M | NET-CORE-01 | — | OPEN: recorded by NET-CORE-01 (`netdev_call` and `hal_lwip_dhcps.c` now use a driver-owned block and a sequence number); the socket layer keeps its own. |

LEG-33's deletions are proven by link identity, not by grep: the `driver` umbrella's transitive
dependencies appear in no `#include`. `esp32s3-devkitc`, `lilygo-t-embed-cc1101` and `kincony-A16`
— none of them built by CI — were each built clean after the trim. Its `main/main.c:72`
stale-comment item migrated to LEG-20's batch.

### Deferred — not scheduled in this cycle

| ID | Finding | Reason |
|---|---|---|
| TLSF-ARENA | The app arena's own `multi_heap` (`s_app_arena_heap`, `supervisor.c`) is registered with no lock, like the per-app pools were before TLSF-01. `duneos_supervisor_arena_alloc`/`_free` run from whichever task launches (init, a shell, a handoff) and from the supervisor's reap, so two launches, or a launch and a reap, can interleave on it | **DONE** — `kernel/duneos_kernel/src/app_arena.c` takes every arena call (malloc, aligned malloc, free, info) under one spin lock, so a launch and a reap no longer interleave; `tests/host/test_app_arena.c` drives the shipped source with tasks in parallel. A spin lock, not a mutex: a task killed mid-section never held it, because a stop is not delivered inside one (ADR 060). |
| LEG-24 | `arch/riscv32/` has **no `arch.cmake` and no `hal/`**: an `esp32c3-devkitc` build would proceed with no arch HAL. **The relocations are not the gap** — `apply_riscv_reloc()` is implemented in `loader.c:735` with its table at `elf.h:89-108`; `arch/riscv32/reloc/loader_reloc_riscv.c` is a 24-line comment stub. What is missing is the build glue and the six HAL files | Severity lowered at arbitration: acknowledged and documented STUB. To reopen when Phase 28 opens — see Phase 28, whose RISC-V bullets carry the same correction. |

### Findings rejected at validation

**None.** All 24 raw findings survived adversarial challenge, each piece of evidence having been
re-read at the source by an independent validator. Two estimate corrections were applied: LEG-24
lowered in severity, and LEG-05 corrected — the claim "only function above 200 lines" was false,
`supervisor_task` is about 213.

### Remaining execution order

Milestone order and table order carry the default sequencing. Every spec this section originally
sequenced is executed (LEG-26, then LEG-01/02/03, then LEG-04, then the corpus findings below), so
what is left of that decision is one piece of reasoning worth keeping.

LEG-04 is executed (PR #8). LEG-35, the last corpus finding, is done too (SPEC-symtab-01, CardPuter
run AC12 passed on 2026-12-14), as is its sibling LEG-34 (SPEC-leg-34). LEG-36 and LEG-40 shipped
together (SPEC-leg-36-40), so nothing is left to sequence here.

**LEG-31, LEG-32 and LEG-33 shipped together**, in one branch, once the loader hardening that
motivated Milestone 0 was done.

