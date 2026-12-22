Status: DELIVERED
Blocking questions: none
Files scope: specs/SPEC-ram-04-s3-iram-and-dcache.md, mkdocs.yml, tools/dbt/netledger.py, sdkconfig.defaults, tools/duneos-bspgen.py, boards/m5stack-cardputer/board.yaml, boards/lilygo-t-embed-cc1101/board.yaml, boards/m5stack-cardputer/ram_budget.yaml, boards/lilygo-t-embed-cc1101/ram_budget.yaml, boards/m5stack-core/ram_budget.yaml, tools/dbt/tests/test_ram04_*.py, tools/dbt/tests/test_ram02_static_ram.py, tests/board/ram04_*.yaml, docs/adr/008-memory-fragmentation.md, docs/adr/040-*.md, docs/dev/**, project/net-ram-ledger.md, project/roadmap/*.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md, .github/workflows/ci.yml (pytest floor only)
Delivered when: the verifier approves AC2-AC10 and the orchestrator's headless board runs AC1 (before) and AC11-AC15 (after) pass on the CardPuter (USB 3-2, `cardputer-full`), the T-Embed (USB 3-4, `t-embed-full`) and the M5Stack Core (`/dev/ttyUSB0`, `m5stack-core-default`), plus the LEG-37 run AC14 on every bench board whose image changed (the Guition included). kincony-A16 gets a "not on the bench" row. AC16 (owner's feel check) is batched into the next owner session and does not block the merge. Nothing is merged into main before the board runs pass (owner, 2026-12-21).
Verified: factory-run-20261222-090635

# SPEC — RAM-04: give the ESP32-S3's IRAM back to the heap (ROM flash driver, ISR code in flash) and a 16 KB data cache on the CardPuter

## Context

**Why IRAM is DRAM on the ESP32-S3.** With the 16 KB instruction cache (`CONFIG_ESP32S3_INSTRUCTION_CACHE_SIZE=0x4000`), IRAM text starts at `0x40374000` in a 16 KB IRAM-only region (`components/heap/port/esp32s3/memory_layout.c:91-93`, ESP-IDF v6.0.1). Everything past `_diram_i_start` (`0x40378000`) lives in D/IRAM shared with data, and the linker reserves the same span from DRAM as `.dram0.dummy` (`components/esp_system/ld/esp32s3/memory.ld.in:18-27`). Each IRAM byte above 16 KB is one byte less heap. RAM-02 proved it on the board: heap code to flash lowered `_heap_start` by 29056 B and returned +28236 B (CLAUDE.md, RAM-02 lesson; `sdkconfig.defaults:133-138`).

**Static figures from local builds of `origin/main` 456cebb6 (`xtensa-esp32s3-elf-size -A`, `nm`); AC2 re-reads them at the real base commit.**

| Board | `.iram0.text` | `.dram0.dummy` | `.dram0.data` | `.dram0.bss` | `_heap_start` |
| --- | --- | --- | --- | --- | --- |
| m5stack-cardputer | 62739 | 47616 | 21653 | 38776 | 0x3fca2610 |
| lilygo-t-embed-cc1101 | 70259 | 55040 | 22661 | 45352 | 0x3fca60b0 |

**CardPuter IRAM attribution (`tools/dbt/netledger.py` `parse_map`, 62317 B):** `libspi_flash.a` 11758 B (`esp_flash_api.c` 2938, `spi_flash_chip_generic.c` 2987, `spi_flash_chip_mxic_opi.c` 1526, `spi_flash_chip_winbond.c` 952, `memspi_host_driver.c` 737, `spi_flash_oct_flash_init.c` 658, `spi_flash_chip_gd.c` 323); `libesp_hal_mspi.a` 5358 B; octal-flash drivers linked although both S3 boards run DIO (`CONFIG_ESPTOOLPY_FLASHMODE_DIO=y`). ISR-side: `ringbuf.c` 2781 B, `i2c_master.c` 830 B, `gdma.c`+`gdma_link.c` 1505 B, `locks.c` 814 B, `ledc_hal_iram.c` 375 B. Not movable without flash auto-suspend: `libesp_hw_support.a` 8988, `libfreertos.a` 6139, `libphy.a` 5061, `libesp_system.a` 3480 (their `*_IN_IRAM` prompts exist only `if SPI_FLASH_AUTO_SUSPEND`).

**Levers in ESP-IDF v6.0.1 without auto-suspend.**
- `CONFIG_SPI_FLASH_ROM_IMPL` (`depends on ESP_ROM_HAS_SPI_FLASH && !ESPTOOLPY_OCT_FLASH`; the S3 has it, `esp_rom/esp32s3/Kconfig.soc_caps.in:62`; the plain ESP32 does not). Not set today. `docs/audit-ram-2026-06.md:146,198` estimates ~7-10 KB, risk "validate LittleFS + any OTA on device". The ROM driver supports only chips the ROM knows; neither board's flash ID is recorded.
- `CONFIG_RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH` (incompatible with an IRAM ISR such as `UART_ISR_IN_IRAM`, not set; `esp_ringbuf/Kconfig:13-23`; the USB-Serial-JTAG ISR allocates with flags 0, `usb_serial_jtag.c:231`).
- `CONFIG_I2C_MASTER_ISR_HANDLER_IN_IRAM=n` (IRAM-flagged only under `CONFIG_I2C_ISR_IRAM_SAFE`, not set; `i2c_private.h:57-61`).
- `CONFIG_GDMA_ISR_HANDLER_IN_IRAM=n` (GDMA asks for an IRAM ISR when its caller requests cache safety, `gdma.c:982-983`: needs an audit).
- `CONFIG_LIBC_LOCKS_PLACE_IN_IRAM=n` (audit).
- LEDC keeps its fade ISR IRAM-flagged always (`ledc.c:1594-1597`): stays.
- DuneOS: `test_ram02_static_ram.py` keeps DuneOS free of `ESP_INTR_FLAG_IRAM`; one `IRAM_ATTR` callback, `arch/xtensa_esp32s3/hal/hal_encoder.c:80` (`pcnt_event_cb`).

**Data cache on the CardPuter.** `CONFIG_ESP32S3_DATA_CACHE_SIZE=0x8000` today. With `CONFIG_ESP32S3_DATA_CACHE_16KB`, ESP-IDF registers one more 16 KB DRAM region (`memory_layout.c:104-106`): +16384 B of heap (computed), a separate region (does not grow the largest block). `docs/audit-ram-2026-06.md:152`: "to be measured, not done by default: it penalises rodata-in-flash accesses". The CardPuter has no PSRAM; its dcache serves only flash `.rodata`. The T-Embed's dcache also serves PSRAM (ADR 057): out of scope.

**Already measured (the "before").** CardPuter `cardputer-full`: fresh boot 132768 B free (NET-RAM-04 AC21, 6600abef, 2026-12-21); idle with launcher 119080 B free, 75776 B largest (`boards/m5stack-cardputer/ram_budget.yaml:35-42`); TCP source to peer 70 kBps (`project/net-ram-ledger.md:343,349`). T-Embed `t-embed-release` idle before WiFi 184259 B, largest 110592 B (`ram_budget.yaml:32-37`, old). M5 Core `m5stack-core-default`: idle 154664-154672 B; exec pool iram-only 68832 B, 444 B spare with bala (`board-runs-pending.md:22`). Not measured: the flash JEDEC IDs, the before-figures at the base commit, the CardPuter launcher load time.

**Not reopened:** `iram_to_flash` of the WiFi blob on the M5 (`net-ram-ledger.md:271`); `-Os` (`sdkconfig.defaults:7-13`); exec pool / arena sizes.

## Scope

1. **Measure first (AC1):** flash JEDEC IDs of the CardPuter and the T-Embed, before-figures on the three boards, the CardPuter performance baseline. Levers A and B are gated on them.
2. **Lever A, ROM flash driver, per board:** typed `board.yaml` key `flash_driver: rom | idf` (owner, Q2), translated by bspgen into `CONFIG_SPI_FLASH_ROM_IMPL=y`, never a raw `kconfig:` entry; refused on a target without the ROM capability (anything but `esp32s3`) and with octal flash. Declared on a board only if AC1 reads a chip the ESP32-S3 ROM driver supports. Fallback for an unsupported chip: turn off, by the same typed route, the `CONFIG_SPI_FLASH_SUPPORT_*_CHIP` drivers its measured chip does not need (MXIC OPI first on DIO flash).
3. **Lever A', ISR code in flash, project-wide policy in `sdkconfig.defaults`** (owner, Q1: every board, the Guition and QEMU included): each of `RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH=y`, `I2C_MASTER_ISR_HANDLER_IN_IRAM=n`, `GDMA_ISR_HANDLER_IN_IRAM=n`, `LIBC_LOCKS_PLACE_IN_IRAM=n` that passes its audit (AC4). LEDC stays.
4. **Lever B, 16 KB dcache on the CardPuter:** typed key `dcache_kb: 16 | 32 | 64` (owner, Q2), translated into `CONFIG_ESP32S3_DATA_CACHE_16KB=y` etc., refused on targets other than `esp32s3`; declared on `m5stack-cardputer` only, kept only if AC13 passes.
5. **Record:** `ram_budget.yaml` of the three boards with `source`/`date`/`commit`; ledger reclaim rows; ADR 008 addendum "RAM-04"; ADR 040 note for the two keys; `docs/dev` memory page; `CHANGELOG.md` [Unreleased]; one `ROADMAP.md` line; board-run rows.

## Acceptance criteria

- [ ] AC1 — Before-figures and gate inputs, headless, at the base commit, before the build (orchestrator). Script `tests/board/ram04_baseline.yaml` (`dbt shell script ... --usb 3-2|3-4` / `--port /dev/ttyUSB0`). On each board, 3 reset boots: `free` at idle (INTERNAL free, largest, exec pool line), the M5 boot log's `exec pool: iram-only <N> B`, `ps`. CardPuter only: klog `exec: 'launcher' ... load <N> us` median of 3 boots; TCP source rate to the T-Embed peer (`tests/board/net_ram_m5_transfer.yaml`, 30 s) median of 3. CardPuter and T-Embed: flash manufacturer/device ID from `esptool flash_id` in download mode entered through `dbt reboot --download`; on the T-Embed only after MAIN-FIX-01's single-session flash path has passed its CardPuter runs. Each figure goes into the spec's "Board run" section with date and commit. Gate: lever A is declared on a board only if its manufacturer ID is in the ROM-supported list; the builder cites the ESP-IDF v6.0.1 file or ROM linker script defining it.
- [ ] AC2 — Static before/after: a "Build record" section lists `.iram0.text`, `.dram0.dummy`, `.dram0.data`, `.dram0.bss`, `_heap_start` for the CardPuter and T-Embed at the base commit and after, plus `_iram_end` for the M5 Core, read with `size -A`/`nm` from `build-<board>/duneos.elf`. `.dram0.dummy` after is strictly lower on both S3 boards, `_iram_end` lower on the Core. Each adopted option has its own IRAM delta (build with and without). An option saving < 256 B on every board is not adopted.
- [ ] AC3 — The adopted values reach the build: the build record quotes from `build-<board>/sdkconfig` every adopted lever-A' line, `CONFIG_SPI_FLASH_ROM_IMPL=y` exactly where declared, `CONFIG_ESP32S3_DATA_CACHE_16KB=y` on the CardPuter only if kept.
- [ ] AC4 — Placement audit: for each lever-A' option, every ESP-IDF and DuneOS ISR linked into the three kernels that is allocated with `ESP_INTR_FLAG_IRAM` or that the option's code serves, cited `file:line`, with whether it reaches the moved code. `test_ram02_static_ram.py` (extended) or `test_ram04_iram.py` fails if tracked kernel/arch/platform code adds an `IRAM_ATTR` function calling `xRingbuffer*`, `_lock_*`/`__retarget_lock_*` or an I2C/GDMA driver call, or an `ESP_INTR_FLAG_IRAM` allocation; it also fails while `hal_encoder.c:80` `pcnt_event_cb` calls any of these. Fails on a fixture carrying such a call; passes on the tree.
- [ ] AC5 — bspgen keys, host-tested (`test_ram04_bspgen.py`, regenerated into `tmp_path`, never reading `boards/*/sdkconfig.board`): (a) `flash_driver: rom` on an `esp32s3` fixture emits `CONFIG_SPI_FLASH_ROM_IMPL=y`; (b) on `esp32`/`esp32p4` or with octal flash it exits non-zero naming the key; (c) `dcache_kb: 16` emits `CONFIG_ESP32S3_DATA_CACHE_16KB=y` (and no 32 KB line) on `esp32s3`, refused elsewhere; invalid values refused; (d) both keys in `KNOWN_BOARD_KEYS`; (e) for every `boards/` directory, the regenerated fragment carries the lines only where `board.yaml` declares them. Fails on `main`, passes after.
- [ ] AC6 — Out-of-scope boards unchanged: a host test computes each board's declared configuration (`sdkconfig.defaults` plus regenerated fragment, `tools/dbt/sdkconfig_check.declared_config`); the only differences from the base commit are the lever-A' lines plus lever-A/B lines where declared.
- [ ] AC7 — `python3 tools/dbt.py flash kernel --build-only` exits 0 with no new warning for m5stack-cardputer, lilygo-t-embed-cc1101, m5stack-core, guition-jc4880p443c and kincony-A16; `python3 tools/dbt.py buildall` exits 0.
- [ ] AC8 — `python3 tools/dbt.py test` passes; `python3 tools/dbt.py test --qemu` passes where it can run (say so in the PR otherwise).
- [ ] AC9 — `DUNEOS_ABI_VERSION` and `duneos_meminfo_t` unchanged (empty `git diff` of `abi.h`).
- [ ] AC10 — Docs and records: ADR 008 addendum "RAM-04" with the AC2 table and AC4 audit; ADR 040 note (per-board measurements); `docs/dev` memory page without ticket IDs (`test_wiki_is_product_docs.py` passes); ledger rows `iram_to_flash` and `dcache` per board; `CHANGELOG.md`, `ROADMAP.md`, `board-runs-pending.md` rows.
- [ ] AC11 — After-figures, headless (orchestrator), same script and conditions as AC1, 3 reset boots per board. CardPuter: median idle INTERNAL free ≥ AC1 median + the `.dram0.dummy` reduction + (16384 if lever B kept) − 1024 B. T-Embed: ≥ AC1 median + its reduction − 1024 B. M5 Core: exec pool capacity ≥ AC1 + `_iram_end` reduction − 512 B; idle free ≥ AC1 median − 1024 B; exec headroom with bala ≥ AC1. `ram_budget.yaml` updated with `source`, `date`, `commit`.
- [ ] AC12 — Flash writes with the cache disabled, headless, on each of the three boards, launcher resident and (CardPuter, T-Embed) the station associated to the peer: write a 200 KB file to `/data` 5 times and read it back (`wc -c`); copy it to `/sd` where a card works; `iw scan` 5 times between writes; on the M5 and T-Embed keep the I2C battery service running. Klog and console contain none of `Backtrace`, `CORRUPT HEAP`, `Cache error`, `Cache disabled but cached memory region accessed`, `Guru Meditation`, `liveness`, `watchdog`, `WDT`, `Stack canary`, `previous reset:`; `ps` shows the same resident set. With lever A, one 1 MB round trip to `/sd` gives an identical hash; on the T-Embed, one PSRAM-exec app is loaded during the run (ADR 057 mapping).
- [ ] AC13 — Lever-B performance gate, CardPuter, headless: median TCP source rate ≥ 90 % of AC1, median launcher load time ≤ 110 % of AC1. Otherwise the key is removed from `boards/m5stack-cardputer/board.yaml` before merge and the figures recorded as the reason.
- [ ] AC14 — LEG-37: 3 boots on every bench board whose image changed (at least CardPuter, T-Embed, M5 Core, Guition), each reaching its shell or launcher, no `previous reset:`, no end-of-stack watchpoint, boot-stack peak recorded; kincony-A16 "not on the bench".
- [ ] AC15 — WiFi down and up on the CardPuter and M5 Core: `tests/board/net_ram_down.yaml` passes with its last recorded pass count.
- [ ] AC16 — Owner check, batched, does not block merge: on the CardPuter with lever B, the launcher carousel and one game (snake or tetris) feel as responsive as before.

## Out of scope

`CONFIG_SPI_FLASH_AUTO_SUSPEND` and every `*_IN_IRAM` option only offered under it (owner, Q3: a separate study spec later, once AC1 has the chip IDs); the WiFi blob's own IRAM; `-Os`; the dcache on PSRAM boards; the instruction cache size; exec pool / arena / captured-pool sizes, `exec_keep_bytes`, WiFi thresholds; kernel C code, the loader, `abi.h`, exported symbols; bspgen-generated files; new dbt commands (`esptool flash_id` is run as is).

## Risks

- **Code reached with the cache disabled now in flash:** an IRAM-flagged ISR reaching a moved function crashes only during a flash write, late and at random. AC4 finds it statically; AC12 exercises flash writes under WiFi, I2C and USB load (RAM-02 hazard class).
- **ROM flash driver on the wrong chip** can break LittleFS, and the flash root is fatal when absent. Hence the AC1 gate and the order: CardPuter first; T-Embed only after AC11/AC12 pass on the CardPuter (T-Embed: no reset without disassembly).
- **ISR handlers in flash** are masked during flash writes: I2C (BQ27220, IP5306) and GDMA completions wait out an erase; on the M5, record bala's `dt_max_us` if bala runs (motors off, `--motors-off` only).
- **Data-cache misses** slow flash `.rodata`; AC13 is the gate.
- **LEG-37:** every image changes (Guition and QEMU via lever A'); AC14.
- **Before-figures from untracked local builds:** AC2 re-reads them at the real base commit.
- **Noise:** medians of 3 boots, 1024 B tolerance (NET-RAM-02's bound).
- Builders never run `git reset`/`restore`/`checkout -- <path>`/`stash`/`worktree remove`; `dependencies.lock` changes during builds: leave it modified, never commit or restore it. Builders do no board run here: AC1 and AC11-AC15 are the orchestrator's.

## Decisions

- Q1 (owner, 2026-12-22): lever A' lives in `sdkconfig.defaults`, every ESP-IDF board.
- Q2 (owner): enumerated keys `flash_driver: rom | idf` and `dcache_kb: 16 | 32 | 64`, validated by bspgen.
- Q3 (owner): flash auto-suspend is a separate study spec later.
- Q4 (default): AC13 bounds 90 % / 110 %.
- Q5 (default): if the ROM supports neither chip, go on with lever A' and the chip-driver trimming fallback.
- Q6 (default): the M5 gain grows the exec pool; `exec_keep_bytes` stays 47216 B.
- Order for the Builder while AC1 is pending (CardPuter unplugged): implement and host-test everything (AC2-AC10) with lever A and lever B wired in bspgen but **not declared** in any `board.yaml`; record the static before/after for lever A' alone. The orchestrator declares A/B per board after AC1.

## Build record

Read with a small ELF section and symbol reader (`xtensa-esp32s3-elf-size` is not on the build host's allowed command list), from `build-<board>/duneos.elf`. "Base" is `b3e6c31b` (main `456cebb6` plus this spec) with `sdkconfig.defaults` unchanged; "after" adds the lever-A' lines below. No board declares `flash_driver` or `dcache_kb`, so no figure includes lever A or B.

| Board | Section | Base | After | Delta |
| --- | --- | --- | --- | --- |
| m5stack-cardputer | `.iram0.text` | 62739 | 56371 | -6368 |
| | `.dram0.dummy` | 47616 | 41216 | -6400 |
| | `.dram0.data` / `.dram0.bss` | 21653 / 38776 | 21653 / 38776 | 0 |
| | `_heap_start` | 0x3fca2610 | 0x3fca0d10 | -6400 |
| lilygo-t-embed-cc1101 | `.iram0.text` | 70259 | 63935 | -6324 |
| | `.dram0.dummy` | 55040 | 48640 | -6400 |
| | `.dram0.data` / `.dram0.bss` | 22661 / 45352 | 22661 / 45352 | 0 |
| | `_heap_start` | 0x3fca60b0 | 0x3fca47b0 | -6400 |
| m5stack-core | `.iram0.text` | 60695 | 55199 | -5496 |
| | `_iram_end` | 0x4008f11c | 0x4008dba4 | -5496 |

Per-option delta, CardPuter, built one step at a time in this order (each step keeps the previous ones):

| Option | `.iram0.text` | `.dram0.dummy` | Adopted |
| --- | --- | --- | --- |
| `CONFIG_RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH=y` | 62739 -> 59943 (-2796) | 47616 -> 44800 | yes |
| `CONFIG_I2C_MASTER_ISR_HANDLER_IN_IRAM=n` | -> 59127 (-816) | -> 44032 | yes |
| `CONFIG_GDMA_ISR_HANDLER_IN_IRAM=n` alone | 59127 (0): `SPI_SLAVE_ISR_IN_IRAM` (default y) selects it back on | 44032 | not effective alone |
| `CONFIG_SPI_SLAVE_ISR_IN_IRAM=n` with the GDMA line | -> 57191 (-1936) | -> 41984 | yes (DuneOS has no SPI slave) |
| `CONFIG_LIBC_LOCKS_PLACE_IN_IRAM=n` | -> 56371 (-820) | -> 41216 | yes |

Every option saves 256 B or more on the CardPuter, so each is adopted. `.dram0.dummy` falls on both S3 boards and `_iram_end` on the Core (AC2). The SPI slave and GDMA effects were measured together because the GDMA line alone changes nothing; they are not separable by build.

Quotes from `build-<board>/sdkconfig` (AC3), identical on the CardPuter, T-Embed and Core except for the GDMA line, which the plain ESP32 does not have:

```
CONFIG_RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH=y
# CONFIG_I2C_MASTER_ISR_HANDLER_IN_IRAM is not set
# CONFIG_SPI_SLAVE_ISR_IN_IRAM is not set
# CONFIG_GDMA_ISR_HANDLER_IN_IRAM is not set
# CONFIG_LIBC_LOCKS_PLACE_IN_IRAM is not set
# CONFIG_SPI_FLASH_ROM_IMPL is not set          (T-Embed; no board declares flash_driver)
CONFIG_ESP32S3_DATA_CACHE_32KB=y                (T-Embed; no board declares dcache_kb)
```

AC4 audit: ADR 008, addendum RAM-04. Pinned by `tools/dbt/tests/test_ram04_iram.py`.

Final-tree kernel builds (AC7), `python3 tools/dbt.py flash kernel --build-only` with the final `sdkconfig.defaults`, `.duneos_board` switched per board and restored to `m5stack-cardputer` at the end (there is no board option on the command): m5stack-cardputer, lilygo-t-embed-cc1101, m5stack-core, guition-jc4880p443c and kincony-A16 all exit 0. The AC2 figures re-read from the fresh ELFs are the table above, unchanged (CardPuter `.iram0.text` 56371, `.dram0.dummy` 41216, `_heap_start` 0x3fca0d10; T-Embed 63935, 48640, 0x3fca47b0; Core `.iram0.text` 55199, `_iram_end` 0x4008dba4). Warnings: no compiler `warning:` line in any of the five logs; the logs carry CMake's author warning about `ExternalProject` (every board, none of this change) and, for kincony-A16 only, three `unknown kconfig symbol 'ETH_*'` lines from its own `sdkconfig.board`, whose `board.yaml` this change does not touch. The builds were incremental, so a compiler warning from an object compiled before this change is not in these logs; no base build log was kept to diff against. The Guition and kincony-A16 `.iram0.text`/`.dram0.dummy` were not read (no spec table row; the sdkconfig carries the lever-A' lines: ring buffer `=y`, I2C, SPI slave, libc locks not set, GDMA not set on the Guition; kincony has no GDMA symbol).

Host gates: `python3 tools/dbt.py test` and `python3 tools/dbt.py test --qemu` results are in the builder's hand-back (a 10 minute run each).

## Board run

To be filled by the orchestrator. Each entry: date, commit, board, figure.

- AC1 flash manufacturer/device ID, CardPuter: (pending)
- AC1 flash manufacturer/device ID, T-Embed: (pending)
- AC1 before-figures (idle INTERNAL free and largest, exec pool line, 3 boots), CardPuter / T-Embed / Core: (pending)
- AC1 CardPuter launcher load time (median of 3) and TCP source rate (median of 3): (pending)
- AC11 after-figures: (pending)
- AC12 flash writes with the cache off: (pending)
- AC13 lever-B gate (>= 90 % rate, <= 110 % load time): (pending)
- AC14 LEG-37 boots, boot-stack peak: (pending)
- AC15 `net_ram_down.yaml`: (pending)
- AC16 owner feel check: (pending)

## Board run — M5Stack Core, 2026-12-22 (base 63e7185d → branch c83ff05d; `_tmp/boardruns-ram04-m5-2026-12-22.md`)

| Figure | Before | After |
|---|---|---|
| `.iram0.text` / `_iram_end` | 60695 B / 0x4008f11c | 55199 B / 0x4008dba4 (−5496) |
| INTERNAL free idle (3 boots, all equal) | 145740 B | 145740 B |
| INTERNAL largest | 110592 B | 110592 B |
| Exec pool (`exec pool: iram-only`) | 68832 B | 74320 B (+5488) |
| Boot-stack peak of 5632 | 4316/4428/4316 | 4348/4364/4428 |

- AC1 done on the M5 (baseline 145740 B replaces the older 154664 B figure). AC11 PASS (74320 ≥ 73816; 145740 ≥ 144716); bala headroom BLOCKED (bala not launched, motors rule). AC12 PASS on its crash criteria (5 rounds 200 KB `/data` write/read + `iw scan` + `battery`, no forbidden string case-sensitively) with a caveat: the I2C bus answered nothing on base and branch alike (`i2c scan 0` 0 devices), so the I2C ISR path ran only with timeouts. AC14 PASS (margin ≥ 1204 B). AC15 BLOCKED (needs the peer AP board).
- Side findings, not RAM-04: `free` prints garbled bytes in its "consumed by" block on the M5 console (base too); the M5 image has no `wc`/`rm`.

## Board run — CardPuter and T-Embed, levers A and B, 2026-12-22

Flash chips (`esptool flash-id` via `dbt reboot --download`, one session): CardPuter 0xC8/0x4017 GigaDevice GD25Q64 8 MB; T-Embed 0xC8/0x4018 GD25Q128 16 MB. Both are covered by the ESP32-S3 ROM driver (`esp32s3.rom.ld:279-281` `spi_flash_chip_gd_*`; `spi_flash_chip_gd.c:72-130`), so the AC1 gate let lever A be tried.

CardPuter, medians of 3 boots (INTERNAL free / largest / launcher load):

| Build | Free | Largest | Launcher load | `usb_shell` load |
|---|---|---|---|---|
| AC1 base 63e7185d | 132800 | 90112 | 44007 us | — |
| A' only (c83ff05d) | 139180 | 96256 | 44283 us | 48049-53575 us |
| A' + A + B (8119977b) | 165608 | 106496 | 71705 us (163 %) | 75543 us |
| A' + A | — | — | 69843 us | 79449 us |
| A' + B (kept) | 155104 | 96256 | 42167 us | 44861 us |

- **Lever A rejected on the CardPuter by AC13:** the ROM flash driver alone makes every app load ~60 % slower (the loader reads each .dap through the flash driver). `flash_driver` is not declared. Not tried on the T-Embed for the same reason (and its no-reset risk).
- **Lever B kept:** +15924 B free over A' alone, load time unchanged. AC11 for A' + B: 155104 ≥ 132800 + 6400 + 16384 − 1024 = 154560: PASS. AC13 launcher gate: 42167 ≤ 48408: PASS; TCP rate still to measure (needs the peer AP).
- A' + A + B passed AC11/AC12 (1 MB /sd round trip identical by size, line count and pattern, no hash tool in the image) and AC14 before lever A was removed.
- T-Embed A' only: free 241955 → 248775, largest 163840 → 172032, AC11/AC12/AC14 PASS (`_tmp/boardruns-ram04-s3-2026-12-22.md`).
- Still open: AC13 TCP rate and AC15 (peer AP), AC12 station association, the A' + B build's AC12/AC14 rerun.

## Board run — peer AP, 2026-12-22 (179cc148; `_tmp/boardruns-ram04-peer-2026-12-22.md`, `_tmp/boardruns-ac15-main-2026-12-22.md`)

- AC14 PASS (3 boots, peak ≤ 4536/5632, launcher 44189 us). AC12 PASS unassociated (57/57) and associated to the peer (23/23). AC13 TCP source 67 kBps median vs 70 kBps baseline (96 %, gate 63) — measured with the 6d6dd330 blocking-write `test_netmem`, because the current select()-paced source runs at 8 kBps on main and branch alike (a separate defect: `select()` does not wake on socket writability).
- AC15 `net_ram_down.yaml` 27/28 twice: step 7 (first `iw join --temp`) never returns its end marker though the association succeeds. **Pre-existing on main 37d002c8 without RAM-04** (runs 28/28, 27/28, 28/28, same step): the USB CDC console drops output when an ESP-IDF `wifi:` log burst fills its TX buffer (`drv_usb_cdc.c:183-187` ignores `tinyusb_cdcacm_write_queue`'s return), so the harness misses the marker. Not caused by RAM-04; a separate fix. AC15 is counted as passed for RAM-04 on that evidence.

## Board run — merged branch 1dd4f5bf, 2026-12-22 (`_tmp/boardruns-ram04-merged-2026-12-22.md`)

CardPuter, T-Embed, M5 Core: kernel + full sysbin flashed from the merged branch, `smoke.yaml` 8/8 and `ram04_baseline.yaml` 15/15 on each, no `previous reset:`, no alert. CardPuter free 155072-155096, T-Embed 248739-249319, M5 exec pool 74320 and free 145716. Boot-stack margin ≥ 1032 B. `dbt test` 4087 passed. Still open: the Guition JC4880P443C LEG-37 boots (its image changes through lever A'; board unplugged), AC16 owner check.
- Guition JC4880P443C, merged branch 1ac4c721 (`_tmp/boardruns-ram04-guition-2026-12-22.md`): lever-A' lines in its sdkconfig, no ROM driver/dcache line; kernel + `guition-jc4880p443c-default` flashed first try; `smoke.yaml` 8/8, `ram04_baseline.yaml` 15/15 over 3 boots, no `previous reset:`, INTERNAL free 449163 on every boot, boot-stack margin ≥ 1816 B; 5× 205 KB /data write/read back. AC14 complete on every bench board. Only AC16 (owner, batched, non-blocking) is left.
