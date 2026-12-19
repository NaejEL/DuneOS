# ROADMAP archive

Text moved verbatim out of `ROADMAP.md` to keep it under the repository size bound (`test_no_tracked_file_exceeds_the_size_bound`). Each block is a delivered row or a closed section; the row in `ROADMAP.md` keeps its title, status and a link here. Nothing was reworded.

## Phase 25: dbt system, image recipes and verification

<a id="s-p25"></a>

### Phase 25 — dbt system (image recipes & verification)

A Yocto without Yocto's complexity. The central concept is the **profile**: a YAML file in `profiles/<name>/profile.yaml` declaring board + apps_flash + init_flash + apps_sd + init_sd. A repo has many profiles (as it has many boards and many apps). The user chooses which one through `dbt system use <name>` or a per-command `--profile` flag.

**Sub-phases**:

- [x] **25.1 — Foundation** (shipped 2026-05-21)
  - `profiles/<name>/profile.yaml` schema (name, board, description, apps_flash, init_flash, apps_sd, init_sd)
  - `tools/dbt/capability_map.py`: `DUNEOS_PERM_*` ↔ `CONFIG_DUNEOS_DRV_*` table (parsed from `boards/<board>/sdkconfig.board`)
  - `tools/dbt/system.py`: parser + active-profile resolver + check/build/flash logic
  - `dbt system list`: lists the available profiles, marks the active one
  - `dbt system use <name>`: writes `.duneos_profile` (gitignored) + aligns `.duneos_board`
  - `dbt system check [--profile X]`: validates app references + init_flash/sd coherence + warnings on perms vs kernel CONFIG
  - `dbt system build [--profile X]`: compiles only the profile's apps (apps_flash + apps_sd, deduplicated)
  - `dbt system flash [--profile X]`: stages only apps_flash + renders init_flash → flashes the sysbin (reuses `cmd_flashimg` with the profile attached)
  - `dbt system deploy <sd> [--profile X]`: copies apps_sd to the SD card (reuses `deploy_single`)
  - 4 example profiles delivered: `cardputer-default`, `cardputer-recovery`, `t-embed-default`, `t-embed-recovery`
- [x] **25.2 — TUI refactor** (shipped 2026-05-21)
  - `ProfilePickScreen`: profile selector (similar to BoardPickScreen), Enter writes `.duneos_profile` + aligns `.duneos_board`
  - `ProfileEditorScreen`: two-column editor with flash/SD side by side, `←→` navigation between columns, `↑↓` cursor, `Space` cycles (□/☑/☑+init), `R` cycles the restart policy, `S` saves → `profiles/<active>/profile.yaml`
  - Round-trip YAML serialisation (`yaml.safe_dump` block style, key order preserved)
  - Menu reorganised into sections: Image composition (profile edit/pick/check) / Flash device (kernel/sysbin/monitor) / SD / Build / Legacy / Settings
  - 3 new `DbtApp` handlers: `_run_profile_edit`, `_run_profile_pick`, `_run_system_check` (captures check_profile's stdout to display it in the RichLog)
  - The legacy `InitCfgScreen` (boards/<board>/init.yaml) is **kept** for boards without a profile — labelled "Init Config (board legacy)"
- [x] **25.3 — Polish** (shipped 2026-05-22)
  - `dbt system size`: reports kernel + sysbin + SD with `[████░░] X KB / Y KB (pp%)` bars. Parses `boards/<board>/partitions.csv` for `factory` (kernel) and `sysbin` (flash). Lists the top-5 apps by size for the flash image and for /sd. Non-zero exit when an overflow is detected.
  - `dbt system diff <other>`: compares the active profile against another, reads `apps_flash`/`apps_sd`/`init_flash`/`init_sd`, shows +/- per section; flags differing boards as a warning.
  - `system.py`: helpers `parse_partition_sizes(board)`, `app_elf_size(name)`, `kernel_image_size()`, `compute_image_sizes(profile)`, `_fmt_kb`, `_bar`, `report_sizes`, `report_diff`.
  - TUI editor: each column's border title becomes a live progress bar `[██░░░░░░] 157.7/1024 KB 15%`. Updated on every cycle. `✗ OVERFLOW` status when the `sysbin` partition is exceeded. The SD column shows count + total (informational, since SD card storage is dynamic).
  - TUI editor: an orange `⚠` indicator in front of every app whose perms mismatch the kernel CONFIG (reads `sdkconfig.board` once at load). Each app's size shown in an `N.N KB` column.
- [x] **25.5 — Standard config + image format** (shipped 2026-05-22)
  - The `/etc/<app>/config.yaml` convention is the DuneOS standard. The libdune helper `duneos_config_path(app_name, buf, sz)` returns the canonical path. `boards/<board>/etc/` is the source of truth; `dbt flashimg` copies it verbatim to `/etc/` in the LittleFS sysbin (skipping `.example`/`.template`). `.gitignore` targets the sensitive files (wifi credentials); a documented `config.yaml.example` stays committed for the schema.
  - `.dr` raster format (Dune Raster): an 8-byte header `{ magic=0xD12E, w, h, fmt=0 (RGB565 LE) }` + raw pixels. `sdk/image/libimage.c` loads the file into a malloc → a buffer ready for `gfx_blit()`. No external dependency; PNG decoding stays in the backlog (`libimage_png`).
  - Converter `dbt img convert <input.png> <output.dr> [--resize WxH] [--background R,G,B]` — lazy Pillow import (a clear error if absent, no effect on the daily build).
  - `wifi_daemon` migration: reads `/etc/wifi_daemon/config.yaml` (`:` or `=` separator), with a `/sd/wifi.conf` fallback for the transition.
  - `splash` migration: if `/etc/splash/config.yaml` contains `logo: /sd/etc/splash/logo.dr`, blit the logo centred (libimage), otherwise procedural dune art. The CardPuter tracks `boards/m5stack-cardputer/etc/splash/logo.png`; `dbt system deploy` converts it to `/sd/etc/splash/logo.dr` (aspect-preserving, downscaled to the panel); flash holds no logo (ASSETS-01). No `.dr` is tracked, and the root `duneos_logo.png` it was once said to derive from is gone (LEG-13).
  - Backlog: `libimage_png` (a full PNG decoder when the need arises — picopng or the ESP-IDF jpeg_decoder), writable state, now `/data/<app>/` (DATA-01).
- [x] **25.4 — Branding + sequenced boot** (shipped 2026-05-22)
  - Kernel: an `after:` field in `init.yaml` (`duneos_service_desc_t.after`), an exit observer in `supervisor.c` (`duneos_supervisor_set_exit_observer`), `duneos_init_run()` orchestrating immediate vs deferred launch with a pending-queue mutex. Refuses dependencies on `restart: always` services (warns but launches anyway). `main.c` delegates to `duneos_init_run`.
  - `apps/user/splash`: a one-shot libgfx STREAM mode — desert gradient + dune silhouette + centred "DuneOS" wordmark, ~1.5 s then exit. The CardPuter `init.yaml` launches `splash` then defers `kb_iomatrix` through `after: splash` (a demo).
  - `duneos.yaml`: the `icon:` field is recognised (string ≤ 64 chars), with parse validation and a warning on unknown keys (typo guard). Embedded as-is in the JSON manifest; no ABI bump (consumed by the future launcher).
  - `dbt` TUI: a `SplashScreen` with an ASCII "DuneOS" wordmark + desert tagline, 1 s at startup, dismissable by any key. Can be suppressed through `DUNEOS_TUI_NO_SPLASH=1` (CI).

- [x] **25.7 — Headless board shell (`dbt shell`)** (owner, 2026-12-14; [spec](../specs/SPEC-25-7-dbt-shell-run.md))
  - Delivered on the host: `dbt shell run "<cmd>"` (output, `[exit N]`, exit 0..123 / 1 / 124 timeout / 125 dbt error), `wait`, `klog [--this-boot]`, `script FILE` over `tests/board/*.yaml` (first script `smoke.yaml`), `--usb <path>` on the shell family and `dbt reboot` (`--wait-prompt`), one session per board. The interactive console is `dbt flash kernel --monitor`; there is no `dbt monitor`.
  - Also delivered: deploy and sysbin staging refuse an `app.elf` not recorded (`build/app.board`) for the target board. Existing build dirs must be rebuilt once.

## Semantic duplication (ROADMAP section 4ter)

<a id="s-4ter"></a>

## 4ter. Semantic duplication — HIGH PRIORITY (2026-11-11)

The same hardware, wire format or algorithm implemented **twice by different
code**, under different names, in different trees. The 2026-09 legacy audit did
not see this class: its lens was *textual* — it found LEG-18 (a verbatim copy of
a parser) and LEG-20 (a byte-identical font) — and two implementations of one
controller with different APIs do not look alike textually.

Found 2026-11-11 while debugging a t-embed's display: the ST7789 is driven by
two separate code paths depending on board topology, and they had already
diverged. Full survey the same day.

**Why this sits above the legacy debt.** It is not cosmetic redundancy: each
pair is a place where a fix reaches only half the repo. The ELF hardening of
LEG-01/34/41 — two host suites and a fuzzer — protected `elf_parse.c` only,
while `libappmeta.c` read the same untrusted files from `/sd` with none of
those bounds and not one test. DUP-01 closed that one by making the two sides
one compile unit; DUP-02 did the same for the ST7789 command layer, and DUP-04 gave bspgen and boardgen one Python source: no pair still holds.

| # | Pair | Duplicated | Diverged | Exercised | Size | Status |
| --- | --- | --- | --- | --- | --- | --- |
| DUP-01 | `kernel/duneos_loader/src/elf_parse.c` ↔ `sdk/app/libappmeta.c` | ELF32 parse + `.duneos_manifest` | yes — SDK side had no bounds, no tests | one only | M | **DELIVERED (host, build and QEMU gates), CardPuter pass open** — the one reader now lives at `lib/elf/elf_parse.c`, [specs/SPEC-dup-01-elf-parse-dedup.md](../specs/SPEC-dup-01-elf-parse-dedup.md) |
| DUP-02 | `kernel/.../display/st7789_hw.c` ↔ `sdk/display/libst7789.c` | ST7789 init + windowing, RGB565 byte-swap | yes — init order, `RAMCTRL` | one board each | M | **DELIVERED (host and build gates), board runs open** — one command layer at `lib/st7789/st7789_seq.c` (T-Embed sequence retained, `RAMCTRL` now also on the CardPuter), [specs/SPEC-dup-02-st7789-shared-layer.md](../specs/SPEC-dup-02-st7789-shared-layer.md) |
| DUP-03 | `arch/xtensa_esp32/arch.cmake` ↔ `arch/xtensa_esp32s3/arch.cmake` | guarded HAL list + `REQUIRES` | yes — stated in the file itself | one copy never compiled | S | DELIVERED — [specs/SPEC-dup-10-small-duplication-sweep.md](../specs/SPEC-dup-10-small-duplication-sweep.md) |
| DUP-04 | `tools/duneos-bspgen.py` ↔ `tools/dbt/boardgen.py` | 15 `DUNEOS_*` macros, MADCTL table, `/dev/spi-N` index | yes — `HAS_SD` source (`has_sd` vs `sd_card`), legacy `spi_host` for `DISPLAY_DEV_INDEX`, `FREQ_HZ`/`BL_PIN` defaults, `MADCTL` `int()` cast | both | M | DELIVERED — one module, `tools/dbt/board_facts.py`; [specs/SPEC-dup-04-board-macros-dedup.md](../specs/SPEC-dup-04-board-macros-dedup.md) |
| DUP-05 | `apps/user/wifi/wifi.c` ↔ `apps/system/bin/iw/iw.c` | *writing* `known.yaml` | yes — overflow handling | both | S | **DELIVERED (host and build gates), board run open** — one writer, `known_yaml_serialize`/`known_yaml_save`/`known_yaml_store_save` in `sdk/net/known_yaml.c`; [specs/SPEC-dup-05-known-yaml-writer.md](../specs/SPEC-dup-05-known-yaml-writer.md) |
| DUP-06 | `ambient.h` ↔ `boardgen.py` ↔ `bin/battery.c` | `/tmp/battery` path and blob format | no | all three | XS | DELIVERED — [specs/SPEC-dup-10-small-duplication-sweep.md](../specs/SPEC-dup-10-small-duplication-sweep.md) |
| DUP-07 | `shell_cmds.c sh_globmatch` ↔ `bin/find/find.c globmatch` | glob matcher | no — identical | both | XS | **DONE** (board run 2026-12-14, main `fc8c2e7`) — [specs/SPEC-dup-10-small-duplication-sweep.md](../specs/SPEC-dup-10-small-duplication-sweep.md) |
| DUP-08 | `sdk/sensor/libbq27220.c` ↔ `sdk/i2c/smbus.c` | 16-bit SMBus register read | no | one only | XS | **DONE** (board run 2026-12-14, main `fc8c2e7`) — [specs/SPEC-dup-10-small-duplication-sweep.md](../specs/SPEC-dup-10-small-duplication-sweep.md). The same hand-built `I2C_RDWR` pattern remains in `libbq25896.c` and `bqinfo.c` |
| DUP-09 | `abi.h` ↔ `tools/dbt/capability_map.py` | permission bitmask (ABI) | no | no cross-check test | XS | DELIVERED — [specs/SPEC-dup-10-small-duplication-sweep.md](../specs/SPEC-dup-10-small-duplication-sweep.md) |

`sdk/net/known_yaml.c` had `parse`/`read`/`load` but no writer, which forced
DUP-05. It now owns the writer too: the file is built whole first (`-ENOSPC` or
`-EINVAL` leave the existing list untouched), values that would not survive the
parser's trim are quoted, and a short write or failed `close` is `-EIO`. A
git-index gate in `test_gates_cover.py` fails if a second `.c` file emits the
entry format.

**DUP-01, delivered 2026-11-14.** The reader moved to a neutral `lib/elf/`
compiled in place by both sides ([ADR 043](../docs/adr/043-shared-pure-units.md));
`appmeta_read()` now goes through `duneos_elf_image_open()` and the field-offset
table, `rd16`/`rd32`, `read_name` and the batching fast path are gone. The dedup
ADDED the one check only the SDK side had (`e_shentsize`), with its own reject
enumerator and corpus case (24 cases now). `tests/host/test_appmeta` compiles
the shipped `libappmeta.c` against the shipped `elf_parse.c` and recorded 15
failures against the pre-change file. `dbt` gained a `$ROOT/` source prefix so
an app can name a unit under `lib/`.

Criteria 1-15 and 17 are green and were run, independently twice: host suites,
32 M fuzz runs, 709 pytest, `dbt flash kernel --build-only` with 0 warnings
(criterion 11; the moved unit's `git diff -M` is rename-pure plus the one added
`e_shentsize` check, and `objdump` gives byte-identical frames, so the loader's
documented 96 B / 672 B figures are unchanged by measurement), `buildall` 60/60
(criterion 12), `dbt qemu` exit 0 with `qemu_smoke` + `qemu_calloc` PASS
(criterion 15), and criterion 17's sweep over all 60 built `app.elf` plus all 22
`.dap` — field-for-field identical to the pre-change reader, ASan/UBSan clean.
Criterion 14's two figures: launcher code delta **+1100 B** (`.literal` +
`.text` + `.rodata.str1.1`, per object: old `libappmeta.o` 1294 B -> new
`libappmeta.o` 932 B + `elf_parse.o` 1462 B), inside the +2048 B budget; peak
transient heap **864 B** (max over the 60 ELFs: `e_shnum` 18, `shstrtab` 143 B,
manifest 428 B), leaving 7328 B in the 8 KiB pool, so the 2 KiB trigger is not
reached and `heap_size` is unchanged. **Open: criterion 16 only** — the
CardPuter launcher-grid before/after on real hardware.

**Not checked** by this survey, so not to be read as clean: USB (`drv_usb.c`,
`drv_usb_cdc.c`), Ethernet (`drv_eth.c` ↔ `hal_eth.c`/`hal_phy.c`),
`drv_raw80211.c`, `drv_wifi.c` against the userspace wifi ABI, the inside of
`sdk/ui/*` against `gfx.c`, `libdune/src/*` against the kernel VFS, `qemu.py`,
`tui.py`, `capabilities.py`, `kb_iomatrix.c` against `drv_input.c`, and the
`/tmp/state/wifi_scan` blob format.

## No magic value in kernel or arch code: rule, MAGIC-01 (ROADMAP section 4quater)

<a id="s-4quater-a"></a>

## 4quater. No magic value in kernel or arch code — HIGH PRIORITY (2026-11-11)

*Opened at the Product Owner's explicit request during the input-portability
cycle, not by that cycle's spec. MAGIC-02 and MAGIC-03 come from it; MAGIC-01
and MAGIC-04 are separate findings parked here because they are the same class.*

**The ADR already exists, twice. What is missing is enforcement.**

ADR 015 states the principle and names the symptom: *"the system pretends to be
configuration-driven but actually requires code edits at every level"*, and
promises that adding a display becomes *"one line in board.yaml … zero kernel
touch, zero app touch"*. ADR 018 goes further, mandates sizing tables from
`sizeof(descs)/sizeof(descs[0])` — *"no magic ceiling"* — and records that a
hardcoded value **contradicts ADR 015**.

Three violations were found in a single hardware session on 2026-11-11, and in
all three the ADR predated the code:

| Violation | Where | Effect |
| --- | --- | --- |
| Display geometry describing no real panel | `boards/lilygo-t-embed-cc1101/board.yaml` | 240x280 vs a 320x170 panel. Nothing contradicted it because no graphical app had ever run on that board. |
| A declared pin nothing drove | same, `pwr_enable_pin` under `lora:`/`rfid:` | bspgen kept the keys only so validation passed; no macro emitted, so the switched 3V3 rail (CC1101, LEDs, IR, speaker amp) stayed off; SD and display failed with it, most likely from the unpowered CC1101 loading the shared SPI2 lines. |
| A hardware constant in arch code | `arch/xtensa_esp32s3/hal/hal_encoder.c:28` `DETENT_COUNTS 4` | Imposes 4 counts per detent on every board of that architecture, upstream of and multiplicative with the board-declared divisor, so a board whose detent is 2 counts cannot be expressed at all. |

A further ADR restating the rule would change nothing: the rule was already there
and already written twice. **A check would.** bspgen owns the `DUNEOS_*` macro
vocabulary, so a pin number, a frequency, a count or a geometry literal in
`kernel/` or `arch/` that does not arrive through a generated macro is
detectable mechanically.

Owed, each its own cycle:

- **MAGIC-01** — **DONE.** `tools/dbt/magic.py` + `tools/dbt/tests/
  test_magic_literals.py`, carried by the existing pytest gate (no fifth pre-PR
  command). Three rules over the tracked content of `kernel/` and `arch/`: a
  `#define` whose name carries a hardware concept segment and whose value is a
  constant integer other than 0 or 1, unless one `DUNEOS_*` macro guarding it
  **repeats the quantity the literal carries, names every generator-known
  subsystem the literal names, and is not a presence flag** — four clauses,
  which together stop `#define SD_CS_PIN 10` hiding under
  `#if DUNEOS_HAS_SD`, under `#if DUNEOS_SD_CD_PIN >= 0` or under
  `#ifdef DUNEOS_DISPLAY_CS_PIN`. Requiring a single *shared* segment was not
  enough: nearly every generated pin macro carries `PIN`, so 9 of the 44 live
  guarded directives exempted every pin literal written inside them, including
  `#ifdef DUNEOS_HAVE_RECOVERY_PIN`, a presence flag. Two classes still pass,
  both declared and both pinned in `GUARD_PAIRS`: a sibling quantity on a
  subsystem the guard also names (`UART1_RTS_PIN` under
  `#ifdef DUNEOS_UART1_TX_PIN`), blind spot (f); and a *different device's*
  quantity whose device word no generator emits, which leaves the subsystem
  clause nothing to require (`TOUCH_RST_PIN` under
  `#if DUNEOS_DISPLAY_RST_PIN >= 0`, `LORA_TX_PIN`, `IMU_HOST`), blind spot (g)
  — sized exhaustively at 20 escaping combinations out of 75 guarded sites x 26
  realistic literals, where the round-2 rule was a universal key. A pin literal
  written into each of the 75 guarded sites the sweep enumerates is a test, and
  so is the neutering experiment: disabling `guard_exempts()` adds exactly 2
  findings to the whole tree, both `DETENT_COUNTS 4`, which is the evidence the
  conjunction is not over-tightened. Also: a `DUNEOS_*` guard on a macro no
  generator emits; and a translation unit reading a generated macro without
  reaching `board_config.h`. The vocabulary is harvested by *running* bspgen and
  boardgen over all 8 board YAMLs — 7 of the 26 guarded names are
  f-string-interpolated and a source grep reports them as unknown. The lexicon
  and its exclusion set partition that vocabulary's 142 segments exactly, in
  both directions: 56 concepts and 86 exclusions each carrying a reason, so a
  new bspgen macro whose segment is in neither reddens, and so does an exclusion
  nothing emits any more. Measured false-positive rate on the tree: 6
  candidates, all six waived with a reason in a pinned, self-expiring list (a
  waiver matching nothing reddens) — five genuine false positives (two register
  opcodes, two RAM buffer lengths, one driver-API default) and one real finding,
  MAGIC-05 below, since fixed (its waiver is gone).
  **Declared blind spots**, in the module docstring and tested: (a) a
  board-varying literal in an expression rather than a `#define` — 260 such
  literals, none defensibly separable from bit packing, protocol field widths
  and panel power-up delays; (b) a literal named only out of the 86 excluded
  segments, the measured extent of the hole rather than a `#define FOO 15`
  illustration, with the costliest exclusion (`GPIO`, five false positives)
  named as such; (c) an enum constant rather than a `#define`; (d) a body whose
  every literal is 0 or 1, `(1 << 0)` included; (e) a literal reached through
  another macro, since no expansion is performed; (f) a sibling literal inside
  the region guarded by its own subsystem's pin macro; (g) a literal whose
  device word no generator emits (`TOUCH`, `LORA`, `RADIO`, `IMU`, `OLED`,
  `TFT`, `KNOB`), which makes the subsystem clause vacuous — both per the guard
  rule above, and both measured rather than argued.
  `COUNT`, `NUM` and `N` were promoted out of the exclusion set after
  measurement — SPEC §1 sanctioned excluding `COUNT` as a capacity word, but
  bspgen emits `DUNEOS_BTN_GPIO_COUNT`, `DUNEOS_NUM_RAW_SPI_BUSES` and
  `DUNEOS_INPUT_N_{AXES,KEYS}` as board-varying integers and all three cost zero
  false positives. `MAX` (31) and `SIZE` (5) stay out, which is what §1 was
  about.

## MAGIC-02, MAGIC-03, MAGIC-04 (ROADMAP section 4quater)

<a id="s-4quater-b"></a>

- **MAGIC-02** — **DONE: wired 2026-11-13 (PR #21), confirmed on hardware
  2026-12-07** (PO session on the t-embed, main 827530d: slow rotation, one
  detent = one item, no phantom step); ENC-01's H5 re-confirms it on the fixed
  HAL.
  `DETENT_COUNTS` is board-declared: `encoder.counts_per_detent` →
  `DUNEOS_ENCODER_COUNTS_PER_DETENT` → both the PCNT backend (`hal_encoder.c`)
  and the polling fallback (`hal_encoder_fallback.c`), which had been two
  independent literals reading 4. The t-embed declares **2**, default stays 4.
  **Correction:** the 2026-11-12 "DONE, confirmed working at 2 on hardware"
  claim was wrong — neither TU `#include`d `board_config.h`, so the macro was
  undefined and both silently fell back to 4. The feature was inert; the knob
  ran at 4 the whole time. PR #21 added the include to both (caught by a ship-pr
  regressions reviewer). The one-notch-per-item feel at 2 was confirmed on
  hardware on 2026-12-07 (above).
- **MAGIC-03** — **DONE, confirmed on hardware 2026-12-07** (same session as
  MAGIC-02: no phantom detent at slow rotation; ENC-01's H5 re-confirms it).
  `encoder.glitch_filter_ns`
  (optional) → `DUNEOS_ENCODER_GLITCH_FILTER_NS`, fed to
  `pcnt_unit_set_glitch_filter` in the PCNT HAL (best-effort, `#ifdef`-guarded;
  a board that says nothing keeps today's behaviour). Validated to the PCNT
  window (1..12000 ns) and tested. The T-Embed declares 5000 ns, its known-good
  firmware's value. PCNT-only; the GPIO fallback has no hardware filter. The
  bounce-rejection effect itself is invisible to host tests; the on-device
  confirmation is the 2026-12-07 session.
- **MAGIC-04** — **DONE.** `MAX_APPS 32` capped the carousel silently. The scan
  now keeps counting past the cap, sets a flag, logs a `DLOGW` once, and shows a
  trailing `+` on the status-bar count when the list is truncated. The cap value
  is unchanged — it is now visible, not silent.

## - [x] **Per-app heap**: a spawned app that declares `heap_size` gets a pool carved from th

<a id="r-001"></a>

- [x] **Per-app heap**: a spawned app that declares `heap_size` gets a pool carved from the boot-reserved app arena and run by ESP-IDF's `multi_heap`, which is TLSF (`multi_heap.c` calls `tlsf_create_with_pool`). Data pool, stack and heap pool are three separate arena allocations, not one block; the pool is freed whole at unload.

## - [x] **Syscall validation**: `duneos_supervisor_check_user_ptr` (permissive, source buffe

<a id="r-002"></a>

- [x] **Syscall validation**: `duneos_supervisor_check_user_ptr` (permissive, source buffers) + `duneos_supervisor_check_app_writable_ptr` (strict, target buffers). Used by `api.c` (read/write) and `symbols.c`. Rejects the peripheral space and IRAM.

## - [x] **TLSF-02 — a pool for captured runs**: **DONE — board run 2026-12-14 (main `fc8c2e7

<a id="r-003"></a>

- [x] **TLSF-02 — a pool for captured runs**: **DONE — board run 2026-12-14 (main `fc8c2e7`)**: the pool reclaims a leaking captured bin on the CardPuter (8 KiB) and the T-Embed, `run test_crash` returns to the prompt ([spec](../specs/SPEC-tlsf-02-captured-pool.md)). A captured run is lent a fixed pool (`CONFIG_DUNEOS_CAPTURED_POOL_KB`, 8 KiB, carved from the app arena at boot) that is reset when the run ends, by return or by the `duneos_exit` longjmp. An allocator inside `libdune.a` is opened only if the in-kernel decision is revisited.

## - [x] **TLSF-03 — the captured pool on PSRAM boards**: **DONE — board run 2026-12-14 (main

<a id="r-004"></a>

- [x] **TLSF-03 — the captured pool on PSRAM boards**: **DONE — board run 2026-12-14 (main `fc8c2e7`)**: T-Embed 32 KiB pool in PSRAM, CardPuter 8 KiB unchanged, leaks reclaimed on both ([spec](../specs/SPEC-tlsf-03-captured-pool-psram.md)). PSRAM boards carve the TLSF-02 pool too: 32 KiB from PSRAM (`CONFIG_DUNEOS_CAPTURED_POOL_KB`, `default 32 if SPIRAM`), where a leaking captured run used to lose about 36 KB of PSRAM each time.

## - [x] **USB CDC (console)**: `drv_usb_cdc.c` — mutex-serialised TX (a single non-blocking 

<a id="r-005"></a>

- [x] **USB CDC (console)**: `drv_usb_cdc.c` — mutex-serialised TX (a single non-blocking `write_flush`, no collision), RX through a ring buffer + semaphore → `/dev/ttyUSB0`. `apps/system/usb_shell/` + `apps/system/shell_core/` replace `system/shell/`.

## - [x] **Circuit breaker in the supervisor**: by default a 4th counted exit within 30 s → `

<a id="r-006"></a>

- [x] **Circuit breaker in the supervisor**: by default a 4th counted exit within 30 s → `breaker_tripped`, restart skipped, klog "circuit breaker tripped, restart disabled". `breaker_max_crashes` and `breaker_window_ms` fields in the slot, defaults used when 0. An exit counts when its code is non-zero, or when it is 0 and the instance ran under 1 s; a user `exit` past that second, or `restart <name>`, does not count (SUP-03, below). A per-service configurable `init.yaml` field is deferred (the defaults are enough for development).

## - [x] **SHELL-02 — captured stdout keeps working, run after run and restart after restart*

<a id="r-007"></a>

- [x] **SHELL-02 — captured stdout keeps working, run after run and restart after restart** (`specs/SPEC-shell-02-captured-stdout-fd.md`). Hardware found SHELL-01's per-run close/`/dev/null` reopen of fd 1 failing for good after a few runs (T: after 4 restarts, M:

## - [x] **SHELL-SPAWN-01 — every shell command is a foreground child in its own task; pipeli

<a id="r-008"></a>

- [x] **SHELL-SPAWN-01 — every shell command is a foreground child in its own task; pipelines stream** (`specs/SPEC-shell-spawn-01.md`, [ADR 059](../docs/adr/059-shell-spawn-and-wait.md), ABI 7). Host and build gates done: `duneos_child_*` exports, streaming `/bin` pipes, Ctrl-C, `usb_shell` stack 20480 to 12288 B. Board runs M0-M10 passed (board run 4); M11 (WiFi on the CardPuter) met 2026-12-18 (§6).

## - [x] **SHELL-ARGS-01** ([spec](../specs/SPEC-shell-args-01.md)): no bin runs without its arg

<a id="r-009"></a>

- [x] **SHELL-ARGS-01** ([spec](../specs/SPEC-shell-args-01.md)): no bin runs without its args; `/tmp` keeps 8 KiB for them, and a command whose arguments cannot be written is refused (exit 126). Board run 2026-12-16 passed on both boards (CardPuter `cardputer-full` and T-Embed `t-embed-release`, spec "Board run (orchestrator, 2026-12-16)"). The refusal path was not forced on a board: it is covered by host tests only.

## - [x] **TWDT-01 — a killed app no longer leaks its select slot** (`specs/SPEC-twdt-01-kill

<a id="r-010"></a>

- [x] **TWDT-01 — a killed app no longer leaks its select slot** (`specs/SPEC-twdt-01-kill-watchdog.md`, [ADR 060](../docs/adr/060-stop-is-a-request.md)). Board run 2026-12-16 passed on both boards: the repro sequence 3 times in one boot and 10 run/kill cycles, no reset, no forced stop (spec "Board run 2026-12-16"). Orphan pthreads of a killed app stay out of scope (Q6).

## - [x] **LOADER-01 — an app with an unresolved symbol is refused** (`specs/SPEC-loader-01-u

<a id="r-011"></a>

- [x] **LOADER-01 — an app with an unresolved symbol is refused** (`specs/SPEC-loader-01-unresolved-symbols.md`). Board run 3 logged `unresolved symbol: 'strpbrk'` on every boot: the loader relocated the call to address 0 and `wifi_daemon` would crash saving a network. _(detail: the spec's "Roadmap record")_

## - [x] **Guaranteed USB MSC ordering before init**: verified in the `main.c` flow

<a id="r-012"></a>

- [x] **Guaranteed USB MSC ordering before init**: verified in the `main.c` flow — `duneos_vfs_init()` calls `drv_usb_preinit()` as its first action (TinyUSB + MSC + CDC drivers installed), then the VFS mounts, then `drv_usb_register()` (MSC phase 2), and only then `launch_from_init_yaml()`. USB CDC stays reachable even if every init.yaml service trips its breaker. Documented in the README.

## - [x] **Design: a pool of shared devices keyed by CS pin** — each `spi_bus_slot_t` has a `

<a id="r-013"></a>

- [x] **Design: a pool of shared devices keyed by CS pin** — each `spi_bus_slot_t` has a `pool[MAX_DEVICES_PER_BUS]`; the first fd to `SPI_SET_CS=N` creates the ESP-IDF handle, the following ones refcount++. Close decrements, the last user removes it from the bus. Last-writer-wins on SET_MODE/SPEED (acceptable for same-chip sharing). Public API unchanged, transparent for apps.

## - [x] **Second attempt `b19496b`**: lazy mutex (created on first use instead of in `regist

<a id="r-014"></a>

- [x] **Second attempt `b19496b`**: lazy mutex (created on first use instead of in `register_one_bus`) + klog tracing at each step. Boot OK + multi-app SPI tested on device — g_shell + gfx_demo concurrently with no GPIO conflict, no more g_shell freeze after gfx_demo.

## - [x] **I²C → i2c-dev**: `struct i2c_msg {addr, flags, len, buf}` + `I2C_M_RD`, `I2C_SLAVE

<a id="r-015"></a>

- [x] **I²C → i2c-dev**: `struct i2c_msg {addr, flags, len, buf}` + `I2C_M_RD`, `I2C_SLAVE`/`I2C_RDWR` ioctls (array of msgs), kernel primitive `i2c_transfer()`. A probe is a write msg of len 0. Drivers (drv_i2c, expanders, libbq27220) migrated; `i2c_bus_write_read`/`I2C_SET_ADDR` removed from the ABI.

## - [x] **PO call — settled 2026-11-13**: the spec's criterion 1 and the first `ui_wave` pan

<a id="r-016"></a>

- [x] **PO call — settled 2026-11-13**: the spec's criterion 1 and the first `ui_wave` pan/zoom assignment together inverted waves' arrows on the CardPuter, against criterion 18's "unchanged". The PO kept the CardPuter: `ui_wave_intent` now maps PREV/NEXT→zoom and ALT→pan (the topology makes UP/DOWN the primary pair), and a **double-click of VALIDATE** toggles an ALT latch in `libinput` so the T-Embed wheel pans too. See ADR 042 and the five double-click tests in `tests/host/test_input_intent.c`.

## - [x] `dbt`: icon install — prefers a hand-authored `apps/<app>/icon.dr`, falls back to th

<a id="r-017"></a>

  - [x] `dbt`: icon install — prefers a hand-authored `apps/<app>/icon.dr`, falls back to the build-time `build/icon.dr`, under the manifest's `icon:` name. It was staged into the sysbin as `/share/icons/<icon-name>.dr`; since ASSETS-01 `dbt system deploy` writes it to `/sd/share/icons/` instead (`flashimg.stage_sd_assets`). `deploy.py` copies the `.dr` next to the `.dap` on the SD card.

## - [x] launcher: name→file resolution in `sdk/ui/ui_carousel.c`

<a id="r-018"></a>

  - [x] launcher: name→file resolution in `sdk/ui/ui_carousel.c` — (1) a `.dr` adjacent to the `.dap` (the side-loaded case), (2) `/share/icons/<icon-name>.dr` by manifest name, (3) `/share/icons/application.dr` as the generic fallback. ASSETS-01 (milestone item 6) added the SD step: each of (2) and (3) tries `/sd/share/icons/` before flash. Carousel UI delivered.

## - [x] a generic fallback shipped in the image

<a id="r-019"></a>

  - [x] a generic fallback shipped in the image — superseded by ICONS-02: `icons.render_flash_icons` renders `assets/icons/application.svg` into `/share/icons/dune/<size>/application.dr` (the only icon flash holds); the 48 px PNG pipeline (`_install_default_icons`, `build_app_icon`) is removed.

## - [x] **POSIX-01 — Conformance inventory, generated** ([`docs/dev/posix-conformance.md`](d

<a id="r-020"></a>

- [x] **POSIX-01 — Conformance inventory, generated** ([`docs/dev/posix-conformance.md`](../docs/dev/posix-conformance.md), `dbt posix`). Check every PSE52 + sockets + spawn interface against what an app can actually link and call: _(detail: the spec's "Roadmap record")_

## - [x] **POSIX-02 — Pure libc in the app, not in the ABI.** Pure functions (`string.h`, `ct

<a id="r-021"></a>

- [x] **POSIX-02 — Pure libc in the app, not in the ABI.** Pure functions (`string.h`, `ctype.h`, `stdlib` `qsort`/`bsearch`/`strto*`, `strtok_r`, `snprintf` family) compile into each app from the toolchain's libc or a vendored subset, instead of being exported one by one. This grows neither the ABI nor the kernel. Only functions that touch kernel state stay in the export table. The LOADER-01 build gate then rejects only true kernel gaps. DELIVERED (code and host gates; board run in §6). `dbt build` relinks an app with the `libc.a`/`libgcc.a` members it imports and the table does not export (`tools/dbt/purelibc.py`, policy `tools/dbt/libc_pure.yaml`, TLS-free members only); libdune defines what needs `errno` or state (`strtoll`, `strtoull`, `atol`, `atoll`, `strtok`, `rand`, `srand`, `strdup`, `strndup`). **ABI unchanged (7):** no export was removed. The small names already exported stay: de-exporting them would add about 27 KB across the 43 flash apps of `cardputer-release` (7 blocks) at a time the profile had 0 spare blocks of margin, and the `snprintf` family and `sscanf` cost 6 to 8 KB each per app. Every profile has the same block count with and without the change (measured on the same tree: 230/213/227/189 before DAP-SLIM-01; 201/188/197/171 after it, 55/68/59/85 free). `strtod`/`strtof`/`atof`, `strtoimax`/`strtoumax` and `strerror_r` followed with OSAL-03 (the app libc has no TLS). The `snprintf` family and `sscanf` stay exports.

## - [x] **CTRL-01 — Daemon control-plane ADR** ([ADR 044](docs/adr/044-daemon-control-plane.

<a id="r-022"></a>

- [x] **CTRL-01 — Daemon control-plane ADR** ([ADR 044](../docs/adr/044-daemon-control-plane.md)).
  Bless the convention wifi converged on before the battery, BLE and audio daemons each copy it
  divergently: short command verbs over the supervisor
  mailbox (payload capped at `DUNEOS_MSG_DATA_MAX` = 64 bytes, `supervisor.h:32`), binary state in
  `/tmp/state/*` ([ADR 027](../docs/adr/027-ambient-system-state.md)), credentials and config in
  files. Credentials never transit the mailbox. Depends on: nothing. Verified by:
  `docs/adr/044-*.md` Accepted and indexed in `docs/adr/README.md`.

## - [x] **SUP-03 — A clean exit no longer trips the restart circuit breaker** ([spec](specs/

<a id="r-023"></a>

- [x] **SUP-03 — A clean exit no longer trips the restart circuit breaker**
  ([spec](../specs/SPEC-sup-03-breaker-clean-exit.md)). Found on the T-Embed: typing `exit` four
  times in 30 s in `jtag_shell` tripped the breaker and left the board with no console. The
  decision moved into the pure `duneos_supervisor_breaker_record()` (host suite
  `tests/host/test_svc_policy.c`): an exit counts when its code is non-zero, or when it is 0 and
  the instance ran under 1 s (the `btn_gpio` stub on a board without buttons); a user `exit` past
  that second, or `restart <name>`, never counts and leaves the window alone. Thresholds
  unchanged: the 4th counted exit within 30 s trips. Known limit: a captured bin that crashes
  kills its shell with code 127, so four `run test_crash` in 30 s still trip the console; a
  cooldown for that case is a separate follow-up after the ADR 016 on-device test. Board run
  2026-12-14 (main `fc8c2e7`): repeated `exit` restarts do not trip the breaker.

## - [x] **SUP-03c — ~2.1 KB of internal RAM lost after a series of SD app runs** ([spec](spe

<a id="r-024"></a>

- [x] **SUP-03c — ~2.1 KB of internal RAM lost after a series of SD app runs**
  ([spec](../specs/SPEC-sup-03-restart-keeps-arena.md)). Second loss of board run 4, not explained by
  the restart path of SUP-03b (those are captured runs on the shared pool, a different cause).
  **Closed as by design (2026-12-14)**: not a leak. `test_hardening`'s `/tmp/.hw_state` (one 2 KiB
  chunk) plus ~124 B once on the first pthread use.

## - [x] **TMPFS-03 — `ls /tmp` lists every file, `run` finds `/bin` commands** ([spec](specs

<a id="r-025"></a>

- [x] **TMPFS-03 — `ls /tmp` lists every file, `run` finds `/bin` commands**
  ([spec](../specs/SPEC-tmpfs-03-readdir-and-run-path.md)). Board run 4 found `ls /tmp` showing one of
  eight files and `run test_crash` failing on the T-Embed (no SD apps). `tmpfs_opendir` returned a
  context that did not begin with a `DIR`, so ESP-IDF's `dd_vfs_idx`/`dd_rsv` write overwrote the
  scan cursor; the context now starts with a `DIR` member (`devfs` already did, no other in-tree
  driver has an `opendir`). `run <name>` searches `/bin`, `/sd/bin`, `/sd/apps` (the loader's
  order) through `shell_run_path.h`. Host suites `test_tmpfs_readdir` and `test_shell_run_path`.
  Board run 2026-12-14 (main `fc8c2e7`), both boards: 8 files listed, `run test_crash` found on the T-Embed.
  TMPFS-01 and TMPFS-02 (pipe and redirect spool in `/tmp`) passed the same run, with the pipe cap of SHELL-02 (~17 KB on the CardPuter).

## - [x] **`supervisor.c`, `task.c`, `symbols.c`, `klog.c`, `api.c`** — done in OSAL-02. `vAp

<a id="r-026"></a>

- [x] **`supervisor.c`, `task.c`, `symbols.c`, `klog.c`, `api.c`** — done in OSAL-02. `vApplicationStackOverflowHook` now lives in `osal_freertos.c` and calls the supervisor's handler through `osal_set_stack_overflow_handler`; the WDT tick is an `osal_timer_t`.

## - [x] **`esp_rom_printf` → `osal_panic_print()`**: done — `supervisor.c` and `loader.c` no

<a id="r-027"></a>

- [x] **`esp_rom_printf` → `osal_panic_print()`**: done — `supervisor.c` and `loader.c` no longer call `esp_rom_printf`; `osal_panic_print` (ESP-IDF → `esp_rom_printf`, host → `stderr`) is in `osal.h` and used in the crash paths. No `klog_e()` fallback, as required.

## - [x] **`drv_fb_st7789.c`**: PSRAM framebuffer through `osal_mem_alloc(size, OSAL_MEM_EXTE

<a id="r-028"></a>

- [x] **`drv_fb_st7789.c`**: PSRAM framebuffer through `osal_mem_alloc(size, OSAL_MEM_EXTERNAL)`, its lock an `osal_mutex_t`. On a board with no PSRAM `OSAL_MEM_EXTERNAL` now falls back to internal RAM instead of failing (the driver is only enabled on PSRAM boards).

## - [x] **`third_party/picolibc`**: git submodule at the tag `1.8.10`, unpatched upstream (t

<a id="r-029"></a>

- [x] **`third_party/picolibc`**: git submodule at the tag `1.8.10`, unpatched upstream (the same strategy as cJSON/LittleFS). `dbt` builds it with PicoLibc's CMake project, without TLS and with `errno` through `__errno()`, cached under `build/applibc/` (`tools/dbt/applibc.py`); apps link its members through `purelibc` and compile against its headers with the SDK's POSIX layer laid over them. Delivered in code and host gates; the board run (`test_posix_libc` on both boards, LEG-37) is in §6.

## - [x] **The decision and the seam it needs under every option** (P1-P5), delivered on host

<a id="r-030"></a>

- [x] **The decision and the seam it needs under every option** (P1-P5), delivered on host and build gates with S3: the ADR 013 addendum (options, the retained one, the trigger, the options record); lwIP includes confined to an allow-list and no ESP-IDF lwIP identifier under `kernel/` (`test_lwip_confinement.py`; the stack start lives in `arch/xtensa_esp32s3/hal/lwip_start_idf.c`, no exemption); the compile-time freeze of `duneos/socket.h` against the compiled lwIP (`socket_abi_freeze.c`, `test_socket_abi_freeze.py`; it found that the four `MSG_*` flags of the header were not lwIP's; corrected, ABI 9); the options record (`test_lwip_options.py`).

## - [x] **`kernel/duneos_kernel/include/duneos/hal_phy.h`**: MDIO abstraction — `hal_phy_rea

<a id="r-031"></a>

- [x] **`kernel/duneos_kernel/include/duneos/hal_phy.h`**: MDIO abstraction — `hal_phy_read/write/get_link`. **Exists**, implemented in `arch/xtensa_esp32/hal/hal_phy.c`, dispatching across LAN8720 / KSZ8081 / RTL8201 / IP101 at runtime (`kernel/duneos_kernel/idf_component.yml:20-35` gates the four PHY components on `target == esp32`). Same caveat as `hal_eth.h`: delivered, pre-Phase-27 backend.

## - [x] **S2** (`/dev` and `/tmp` native; `select`/`poll` on the native wait queues): merged

<a id="r-032"></a>

  - [x] **S2** (`/dev` and `/tmp` native; `select`/`poll` on the native wait queues): merged (#211), board run passed 2026-12-17 (§6). Host and build gates (`test_vfs_devfs`, `test_vfs_dispatch`, `test_vfs_wait`, the migrated `test_tmpfs_*`). The ADR 060 forced-delete leak of `esp_vfs_select` allocations is gone for `/dev` waits. Sockets and the `/sd`, `/data` and root file systems still go through `esp_vfs` (S3, S4).

## - [x] **S4** (LittleFS and FatFS native; `joltwallet/littlefs` removed): merged (#214), bo

<a id="r-033"></a>

  - [x] **S4** (LittleFS and FatFS native; `joltwallet/littlefs` removed): merged (#214), board runs passed 2026-12-17 (§6). Host and build gates (`test_vfs_lfs` on a flashimg image and an esp_littlefs-configured image, `test_vfs_fat_map`, `test_lfs_fixture.py`). R7 (the owner's `/data` settings and WiFi credentials survive the first boot on it) passed first. Root and `/data` are `vfs/vfs_lfs.c` over `hal_flash.h`, `/sd` is `vfs/vfs_fat.c` over FatFS's core ([ADR 062](../docs/adr/062-native-vfs.md) S4).

## - [x] **Userspace GPIO IRQ**: `GPIOCHIP_SET_IRQ` **delivered 2026-06-06** (2026 sprint)

<a id="r-034"></a>

- [x] **Userspace GPIO IRQ**: `GPIOCHIP_SET_IRQ` **delivered 2026-06-06** (2026 sprint) — arms a line for edge detection, `gpio_event_t` events read through `read()` on `/dev/gpiochip0`, `select()`-able. Linux gpio chardev line-events model ([ADR 019](../docs/adr/019-linux-device-interface-semantics.md)). Did not need to wait for the native VFS.

## - [x] **ESP32 MAC (not the S3)**: the **kincony-A16** reference board delivered (`feature/

<a id="r-035"></a>

- [x] **ESP32 MAC (not the S3)**: the **kincony-A16** reference board delivered (`feature/kincony-a16`). Arch `xtensa_esp32`, LAN8720 PHY, `arch/xtensa_esp32/hal/hal_eth.c` + `hal_phy.c`, kernel driver `/dev/eth0` (`drv_eth.c`), `duneos_eth_get_info` + `ifconfig` eth0. Hardware-validated: 100M FD link → DHCP → IP in ~3 s. **Pre-Phase-27 backend = `esp_netif` + esp_eth** (will be rewritten on vendored lwIP + `struct netif` here).

## - [x] **lwIP decision (owner, 2026-12-17)**: ESP-IDF's lwIP behind a narrow seam on ESP-ID

<a id="r-036"></a>

   - [x] **lwIP decision (owner, 2026-12-17)**: ESP-IDF's lwIP behind a narrow seam on ESP-IDF targets, upstream lwIP vendored at the first non-ESP-IDF target (ADR 013 addendum, `specs/SPEC-net-lwip-01-stack-decision.md` option A). Its seam work P1-P5 is delivered with S3 (host and build gates); P6 (NET-ETH-01) is a separate slice.
1b. **The POSIX section (POSIX-02..07, §6 "POSIX")**, so the interface the port must keep is the one
   already measured. POSIX-02 is delivered (board run passed on both boards 2026-12-18).
1c. **Phase 28.5 — ESP-IDF decoupling of the entry point, the build root and dbt** (board run passed 2026-12-17: three boots per board on the release profile, launcher reached, boot-stack peaks M 4500/4452/4420 and T 4488/4552/4504 of 5632, T-Embed `/sd` mounted at first boot, no reset record, 0 alerts; cold boots by power cut not run): the boot
   sequence is the SDK-neutral `kernel/duneos_boot` and each SDK has a `platform/<sdk>/` directory. It draws the
   core/SDK line the port has to respect, so it comes before Phase 28, not after.
2. **Power management**, pulled forward from Phase 31.

## - [x] **SDK-SLIM-01 — smaller SDK code in every app** ([spec](../specs/SPEC-sdk-slim-01.md), 

<a id="r-037"></a>

   - [x] **SDK-SLIM-01 — smaller SDK code in every app** ([spec](../specs/SPEC-sdk-slim-01.md), ADR 022 addendum). `cardputer-full` exec 322216 -> 304840 B (-5.4%), launcher 19680 -> 18248 B, settings 20860 -> 19992 B. Board run passed 2026-12-18 (headless, §6).

## - [x] **`DUNEOS_ARCH` variable introduced**: the triple guard (`CONFIG_IDF_TARGET_ARCH_XTE

<a id="r-038"></a>

- [x] **`DUNEOS_ARCH` variable introduced**: the triple guard (`CONFIG_IDF_TARGET_ARCH_XTENSA` + `IDF_TARGET_ARCH` + `DUNEOS_ARCH`) is already in place in `arch/xtensa_esp32s3/arch.cmake`. The CLAUDE.md documentation describes the pattern to reproduce for new arches.

## - [x] **`arch/riscv32/reloc/loader_reloc_riscv.c`**: the RISC-V relocation arithmetic, ext

<a id="r-039"></a>

- [x] **`arch/riscv32/reloc/loader_reloc_riscv.c`**: the RISC-V relocation arithmetic, extracted from `loader.c` and host-tested (`test_reloc_riscv`); `duneos_arch_ops_t` registration stays open with the Xtensa extraction above. `R_RISCV_JAL`/`BRANCH` hit the loader's `default:` reject, and `dbt build` refuses them too.

## - [x] **The SDK-agnostic boot** is `kernel/duneos_boot/duneos_boot.c`, `void duneos_boot_r

<a id="r-040"></a>

- [x] **The SDK-agnostic boot** is `kernel/duneos_boot/duneos_boot.c`, `void duneos_boot_run(void)`: the 16 steps of the old `main.c`, no SDK header, the SDK reached through `duneos/platform.h` (four hooks). Host-tested with a fake platform (`tests/host/test_boot_core.c`).

## - [x] **Root `CMakeLists.txt`** reads `board.yaml`'s `sdk:` (default `esp-idf`) and includ

<a id="r-041"></a>

- [x] **Root `CMakeLists.txt`** reads `board.yaml`'s `sdk:` (default `esp-idf`) and includes `platform/<sdk>/setup.cmake` before `project()`; `kernel/duneos_kernel/sources.cmake` and `kernel/duneos_loader/sources.cmake` hold the neutral source lists.

## - [x] **`tools/dbt/setup.py`** (61 ESP-IDF references): it is an IDF install wizard (clone

<a id="r-042"></a>

- [x] **`tools/dbt/setup.py`** (61 ESP-IDF references): it is an IDF install wizard (clone esp-idf, install.sh, export.sh, find_idf_root, build_idf_env, etc.). All the IDF-specific logic moves into `plugin.setup_wizard()`, `plugin.find_toolchain_root()`, `plugin.build_env()` methods. `setup.py` becomes a dispatcher calling the active plugin. The generic logic (`_BOARD_FILE`, `_PORT_FILE`, board/port pickers) stays.

## - [x] **`tools/dbt/tui.py`** (51 references): hardcoded labels `"ESP-IDF v6.0.x"`, `"IDF v

<a id="r-043"></a>

- [x] **`tools/dbt/tui.py`** (51 references): hardcoded labels `"ESP-IDF v6.0.x"`, `"IDF v6"`, `"echo ~/esp/esp-idf > .duneos_idf"`. Replace with `f"{plugin.SDK} {plugin.version()}"`, `f"echo … > .duneos_{plugin.SDK_SLUG}"`. Every `find_idf_root()` → `plugin.find_toolchain_root()`. The private `_idf_env()` / `_idf_cmd()` functions become `_sdk_env()` / `_sdk_cmd()`, delegating to the plugin.

## - [x] **`tools/dbt/flashimg.py`** (12 references): `_find_esptool()` + a direct esptool ca

<a id="r-044"></a>

- [x] **`tools/dbt/flashimg.py`** (12 references): `_find_esptool()` + a direct esptool call to flash the sysbin partition. On the RP2040 it would be `picotool`; the pattern is identical (binary image → partition offset → flash tool). Delegate: `plugin.flash_partition(image_path, partition_offset, partition_name, port)`. The esp-idf plugin implements it with esptool, the pico-sdk plugin with picotool. `flashimg.py` stays generic: builds the LittleFS image, reads the offset from `partitions.csv`, calls `plugin.flash_partition()`.

## - [x] **`tools/dbt/kernel.py`** (4 references): clean usage through `plugin.find_toolchain

<a id="r-045"></a>

- [x] **`tools/dbt/kernel.py`** (4 references): clean usage through `plugin.find_toolchain_root()` but writes `.duneos_idf` hardcoded (`_IDF_FILE.write_text(...)`). Replace with `plugin.write_toolchain_path_marker(root)`, which knows which per-SDK file to use (`.duneos_idf` for ESP-IDF, `.duneos_pico_sdk` for the pico-sdk).

## - [x] **`dbt flash kernel --build-only` stays green** after fronts 1-3 on the boards that 

<a id="r-046"></a>

- [x] **`dbt flash kernel --build-only` stays green** after fronts 1-3 on the boards that built before (CardPuter, T-Embed, DevKitC, kincony-A16); the ESP32-C3 and ESP32-P4 boards did not build before and still do not. `sdkconfig` and the compiled source list are unchanged on the two bench boards (PR record).
