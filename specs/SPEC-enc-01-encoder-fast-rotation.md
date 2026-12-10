Status: DELIVERED
Blocking questions: none
Files scope: arch/xtensa_esp32s3/hal/hal_encoder.c, kernel/duneos_kernel/src/drivers/input/hal_encoder_fallback.c, kernel/duneos_kernel/src/drivers/input/enc_decode*, kernel/duneos_kernel/include/duneos/hal_encoder.h, kernel/duneos_kernel/src/drivers/input/drv_input.c, kernel/duneos_kernel/src/vfs_dev.c, kernel/duneos_kernel/include/duneos/vfs.h, kernel/duneos_kernel/CMakeLists.txt, tests/host/Makefile, tests/host/test_enc_decode.c, tests/host/.gitignore, boards/lilygo-t-embed-cc1101/board.yaml, ROADMAP.md, specs/SPEC-enc-01-encoder-fast-rotation.md
Depends on: MAGIC-02 (delivered, PR #21), MAGIC-03 (delivered)
Priority: 1

# SPEC — ENC-01: the rotary encoder misbehaves under fast rotation on the LilyGO T-Embed CC1101

## Context

PO hardware finding, 2026-12-07, board `lilygo-t-embed-cc1101`, main 827530d, profile `t-embed-gfx`:
slow rotation is correct (one detent = one item, no phantom steps); fast rotation makes the carousel jump
several items and sometimes move against the knob.

Evidence (rgkb index fresh; no note covers the encoder):

- **PCNT backend** (`arch/xtensa_esp32s3/hal/hal_encoder.c`): watch points ±`DETENT_COUNTS` (`:112-113`)
  = ±2 on this board (`counts_per_detent: 2`); limits ±`2*DETENT_COUNTS` = ±4 (`:68-71`; the `:67`
  comment still says "±8"). The callback (`:47-56`) takes its sign from `edata->watch_point_value`
  (`:52`), calls `pcnt_unit_clear_count()` (`:53`), emits ±1. `accum_count` = 0 and no watch point on a
  limit, so a limit hit silently resets the counter to 0 with no interrupt.
- **ESP-IDF v6.0.1 PCNT** (`~/.espressif/v6.0.1/esp-idf/components/esp_driver_pcnt/`): for a threshold
  event `edata.watch_point_value` is the configured threshold, not the live count (`src/pulse_cnt.c` ISR
  `:1027`, threshold branch ~`:1104-1111`). `flags.accum_count` (`include/driver/pulse_cnt.h:68`) makes the
  ISR add `low_limit`/`high_limit` to `accum_value` per limit event (`pulse_cnt.c:1044-1049`).
  `pcnt_unit_get_count()` returns hardware count + `accum_value`, compensating a pending unserviced
  overflow (`:486-520`), and is ISR-allowed (`pulse_cnt.h:253`). `pcnt_unit_clear_count()` also zeroes
  `accum_value` (`:477-479`). `PCNT_ISR_IRAM_SAFE` and `PCNT_CTRL_FUNC_IN_IRAM` default `n`
  (`Kconfig:3,11`), unset in `sdkconfig.defaults`, so the ISR is held off during flash operations. The
  glitch threshold is `APB_MHz * ns / 1000` cycles (`:381`): 5000 ns = 400 APB cycles (S3 max ~12.7 µs).
- **Event path.** `enc_quadrature.c:22-32` pushes `REL_WHEEL` with `value = delta` via
  `drv_input_push_event()` (`drv_input.c:48-67`), which calls `xSemaphoreGive()` (`:63`) and
  `duneos_dev_select_notify()` (`:66`, `vfs_dev.c:368`) from the PCNT ISR — task-context APIs, while an
  `_isr` variant exists (`vfs_dev.c:384`). Ring: 64 events (`drv_input.c:30`). `libinput.c:185-186` drops
  partial accumulation on direction reversal; `:201` clamps the batch.
- **Carousel wrap.** `sdk/ui/ui_carousel.c:110,114` selects modulo `n`: on N items an overshoot of N−k
  looks exactly like k steps backwards. **The launcher alone cannot tell overshoot from reversal**; a raw
  dump of `/dev/input/event0` can (`apps/system/bin/input/input.c` prints `REL  wheel  ±1`).
- **Fallback** (`hal_encoder_fallback.c`): polls every 2 ms (`:76`; `CONFIG_FREERTOS_HZ=1000`,
  `sdkconfig.defaults:14`), accumulates one transition at a time and emits at exactly ±D (`:66-72`) — no
  remainder lost, phase kept. Linked but overridden on every current board: only the T-Embed declares
  `encoder:`, and with the kernel component `WHOLE_ARCHIVE` (`kernel/duneos_kernel/CMakeLists.txt:245`)
  the strong PCNT symbol wins. `arch/xtensa_esp32/arch.cmake:60-61` also compiles the S3 `hal_encoder.c`.
- **CardPuter** declares no `encoder:`, so bspgen never emits `CONFIG_DUNEOS_DRV_INPUT_ENCODER`
  (`duneos-bspgen.py:1036-1037`); none of `enc_quadrature.c`, `hal_encoder_fallback.c`, `hal_encoder.c` is
  compiled for it (`CMakeLists.txt:156-160`, `arch.cmake:59-60`).
- **Existing gates on these files:** `tools/dbt/tests/test_magic_literals.py:128-136` (`MAGIC02_FIXED`:
  both HAL files must produce zero findings), `test_bspgen_encoder_glitch.py`, `test_input_topology.py`.
- **Stale comments:** `boards/lilygo-t-embed-cc1101/board.yaml:214-216` ("watches ±DETENT_COUNTS (4) and
  clears the counter in the callback"); headers `hal_encoder.c:7-9`, `hal_encoder_fallback.c:9` (4 counts
  per detent).

### Root cause, weighed against "overshoot AND reversal"

1. **Clear in the callback (`:53`) — confirmed in principle, prime suspect.** Lost counts past the watch
   point explain only under-counting; the worse effect is **phase slip**. The ISR clears at whatever count
   it finds (fast-motion overshoot or a bounce state), so zero no longer sits on a detent rest. With D=2, a
   1-count slip parks rest one count from a watch point: rest at −1 → settle/bounce reaches −2 → a
   **reverse** step; rest at +1 → a **phantom forward** step. Concrete: physical 0→1→2 (event latched) →3
   (ISR clears, counter = phys−3); the knob springs back into detent 2 → counter −1; a bounce reaches −2 →
   −1 emitted. One mechanism, both symptoms. A reference moved only by exact multiples of D, never zeroed
   mid-cycle, removes it.
2. **±4 limit wrap — partially confirmed; the sign claim is ruled out.** Wrap is silent and costs exactly
   2 counts (a whole detent at D=2): lost steps, no phase move. The sign cannot invert (it comes from the
   configured threshold). Needs ≥2 counts of ISR latency — plausible only while the non-IRAM-safe ISR is
   masked during flash writes. Contributes under-count, plus a late clear that triggers suspect 1.
3. **5000 ns filter swallowing edges — ruled out by arithmetic, pending H0.** 10 rev/s × ~30 detents ×
   D=2 ≈ 600 counts/s → edges ~1.7 ms apart, >300× the filter window. The filter cannot reject ms-scale
   bounce either; that bounce is harmless only if net counting is preserved, which suspect 1 breaks.
4. **Fallback — same class, aliasing not remainder.** 2 transitions within one 2 ms poll read as 0
   (silent loss + 2-count phase slip); 3 decode as one step **the other way**. No sampler fully
   disambiguates this. Latent: no board links the fallback.

## Scope

The PCNT backend stops clearing in the callback; detents derive from the accumulated count against a
reference moved by exact multiples of `DETENT_COUNTS`, remainder kept, limit hits lose no counts, limits
kept at ±`2*DETENT_COUNTS` (five comparators: every multiple of `DETENT_COUNTS` in range must raise an
event). The count→detent decode becomes a pure C17 unit (no IDF/FreeRTOS) called by both
backends, with a new host suite. The fallback uses the same unit and documents its alias limit in its
header. Stale comments corrected (`hal_encoder.c`, `hal_encoder_fallback.c`, `hal_encoder.h`,
`board.yaml:214-216` comment lines only). ROADMAP.md gets an ENC-01 entry with the root-cause outcome and
hardware results.

## Acceptance criteria

Host and build:

- [ ] AC1 — The decode unit is `kernel/duneos_kernel/src/drivers/input/enc_decode.c` (+ header), including
  no `esp_*`, `driver/*`, `freertos/*`, `soc/*` header. `make -C tests/host test` compiles it under
  `-Wall -Wextra -Werror` as target `test_enc_decode`, listed in `TESTS` and in `tests/host/.gitignore`.
- [ ] AC2 — `test_enc_decode` passes with at least, each for D=2 and D=4:
  (a) monotone +k counts fed one at a time and in bursts (+3 then +1; +9 at once) emit exactly ⌊k/D⌋ +1
  detents with the remainder carried; mirrored for −k.
  (b) oscillation of ±(D−1) counts around a rest emits nothing.
  (c) "flick and settle": positions 0→1→2→3→2→1→2 emit exactly one +1 and no −1; mirrored emits one −1.
  (d) a single jump of ±9 counts (accumulated across a hardware limit) emits 4 detents of the right sign,
  remainder ±1.
  (e) 1000 random ±1 walks returning to start emit net 0.
- [ ] AC3 — The test bites (rgkb note n-c048e7178e0e): the test file reimplements today's clear-on-reach
  rule (reach ±D, emit, zero at the sample where the ISR runs) as a reference model; case 2(c) must fail
  against that model and pass against the unit, and the test asserts both.
- [ ] AC4 — `grep -n pcnt_unit_clear_count arch/xtensa_esp32s3/hal/hal_encoder.c` returns only the call in
  `duneos_hal_encoder_open` (none from the event callback).
- [ ] AC5 — The `hal_encoder.h` callback contract is unchanged: each callback delivers ±1, k detents give
  k callbacks. `git diff 827530d -- kernel/duneos_kernel/include/duneos/abi.h
  kernel/duneos_kernel/include/duneos/input_ioctl.h sdk/ libdune/ tools/duneos-bspgen.py
  tools/dbt/boardgen.py` is empty; `DUNEOS_ABI_VERSION` unchanged.
- [ ] AC6 — `boards/lilygo-t-embed-cc1101/board.yaml` differs from 827530d in comment lines only;
  regenerating `board_config.h` into a temp dir is identical to the 827530d regeneration.
- [ ] AC7 — `python3 -m pytest tools/dbt/tests -q` green, including `test_magic_literals.py`: the new unit
  and both HAL files produce zero findings; no waiver added to `magic.py`.
- [ ] AC8 — With `.duneos_board` = `lilygo-t-embed-cc1101`: `python3 tools/dbt.py flash kernel
  --build-only` passes with no new warning; `python3 tools/dbt.py buildall` passes.
- [ ] AC9 — CardPuter linkage proven identical, not assumed: with `.duneos_board` = `m5stack-cardputer`
  (after a fullclean) build 827530d and the branch; `xtensa-esp32s3-elf-nm build/duneos.elf | grep -Ec
  'hal_encoder|enc_decode|enc_quadrature'` returns 0 on both, and `idf.py size` totals (DRAM, IRAM, flash
  code, rodata) are identical. Under LEG-37 identical linkage means no CardPuter run is required; if
  totals differ, a CardPuter boot to the launcher becomes mandatory.

Hardware (board-only, LEG-37, before merge, T-Embed on `/dev/ttyACM0`). The human tester reports results
in the PR. Raw-event runs count `REL wheel` lines from the `input` command (observation route: Q3).
"Fast" = one full revolution in a single flick, at least as fast as the speed that reproduced H0.

- [ ] H0 (baseline, 827530d) — the fast procedure of H2, 5 times; record line count and signs per run.
  Sets which symptom was real reversal (`-1` lines in a CW run) vs carousel wrap (count ≠ R, all `+1`);
  recorded in ROADMAP ENC-01.
- [ ] H1 — slow full revolution CW counting felt clicks: `+1` lines = clicks (call it R). CCW: R `-1`.
- [ ] H2 — five fast CW revolutions, mark to mark, one at a time: each prints exactly R lines, all `+1`.
- [ ] H3 — same CCW: exactly R `-1` lines per run, zero `+1`.
- [ ] H4 — two fast revolutions CW then two CCW, ending on the mark, ×3: net sum 0 each time, no
  opposite-sign line within a monotone leg.
- [ ] H5 — ten single slow detents each way: one line per click, no phantom (re-confirms MAGIC-02/03).
- [ ] H6 — launcher, `t-embed-gfx`, from a noted item: one fast revolution CW then one fast CCW back to the
  mark, ×5: lands on the start item every time. After a fast CW revolution alone it sits (R mod N) ahead.
- [ ] H7 — waves, `t-embed-gfx`: one fast revolution CW then one CCW back: zoom returns to its initial
  level, ×3.
- [ ] H8 — 2 minutes of mixed fast rotation in the launcher: no reboot, no stack-overflow/watchpoint
  report, no `klog` error from `duneos/enc_quadrature`.

Added by PO answers:

- [ ] AC10 — **ENC-02, ISR-safe input push.** `drv_input_push_event` (`drv_input.c:48-67`) no longer calls
  task-context APIs from an ISR: when called in ISR context (`xPortInIsrContext()`) it uses
  `xSemaphoreGiveFromISR` (with `portYIELD_FROM_ISR` on a woken higher-priority task) and the `_isr`
  select-notify variant (`vfs_dev.c:384`); task-context callers (`btn_gpio`, `kb_iomatrix`) keep today's
  path. Verified by inspection plus H8; CardPuter keyboard input unchanged — since `drv_input.c` is linked
  on the CardPuter, AC9's identical-linkage clause no longer holds, so **a CardPuter boot to the launcher
  with keyboard navigation and g_shell typing is mandatory (board-only, LEG-37; may be a later session,
  merge waits for it).**
- [ ] AC11 — The temporary E-level delta trace (Q3) is absent from the merged tree:
  `grep -n "klog_e" arch/xtensa_esp32s3/hal/hal_encoder.c` shows no per-delta trace.

## Out of scope

bspgen/boardgen, every generated file, board.yaml values (`counts_per_detent`, `glitch_filter_ns`,
`counts_per_step`). `counts_per_step` semantics (detents). `libinput.c`, `ui_carousel.c`, launcher, waves,
`abi.h`, `input_ioctl.h`. Fallback correctness beyond its
sampling rate. `arch/xtensa_esp32` beyond the builds AC8/AC9 imply.

## Risks

- LEG-37: the T-Embed links a new unit; the PCNT ISR does more work and may emit several events per
  interrupt on the default ISR stack. H8 + `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` cover it.
- A flash-resident decode function called from the `IRAM_ATTR` callback is fine only while the PCNT ISR is
  not IRAM-safe (true today); enabling `PCNT_ISR_IRAM_SAFE` later would crash during flash writes unless
  the unit moves to IRAM.
- Floor division of the absolute count without a hysteresis reference puts rests on boundaries and turns
  bounce at rest into ±1 pairs — AC2(b) guards it.
- With `accum_count`, `pcnt_unit_get_count` from the ISR relies on IDF's half-limit compensation
  (`pulse_cnt.c:500-511`, "TODO: DIG-683"); limits too narrow make it ambiguous.
- Correct counting may reveal a second limiter downstream (64-event ring overflow, libinput's batch
  clamp); H6 vs H2 separates them.
- Raw observation depends on a working shell on this board (Q3).

## Open questions

- Q1 — Extract the decode as a host-tested pure unit (AC1-AC3), or fix in place with hardware-only
  verification?
  Default: extract — the defect is counting logic, a hardware run alone cannot show the fix bites, the
  unit is ~20 lines with precedent (`kernel/duneos_loader/src/manifest_depth.c` +
  `tests/host/test_manifest_depth.c`); ADR 043 `lib/` is not used since nothing outside the kernel shares it.
  Answer: extract (default accepted by the PO).

- Q2 — `drv_input_push_event` calls `xSemaphoreGive` and the non-ISR select notify from the PCNT ISR
  (`drv_input.c:63,66`). Fix in ENC-01?
  Default: no — no mechanism links it to the symptom and it touches the ring shared with `btn_gpio` and
  `kb_iomatrix`. Recorded in ROADMAP as follow-up ENC-02.
  Answer: **fix it in this cycle (PO).** ENC-02 is folded into ENC-01: see AC10. No separate ROADMAP follow-up.

- Q3 — How are raw events observed on this board?
  Default: `t-embed-default` with `usb_shell` + `input`. If that fails, a temporary `klog_d` of each
  emitted delta, read with `klog` and removed before merge. No new profile.
  Answer: **temporary trace (PO).** usb_shell cannot run on this board (no `/dev/ttyUSB0`; proven on hardware 2026-12-07), so `t-embed-default` + `input` is not a route. During H0-H5 the HAL logs each emitted delta at **E** level (klog forwards only E to the USB-Serial-JTAG console, `klog.c:102`), read from the host side; the trace is removed before merge (AC11). PO adds: do not forget jtag_shell — once SAFE-01 lands, re-run H2/H3 with `input` over jtag_shell and record the result in the ENC-01 ROADMAP entry (stays `[~]` until then, or record it in the PR if SAFE-01 merged first).

- Q4 — Tolerance in H2/H3: exactly R, or R±1?
  Default: exactly R — PCNT counts every edge and the fix keeps the remainder; any deviation means the
  defect persists.
  Answer: exactly R (default accepted).

- Q5 — The PO's slow-rotation finding confirms the open MAGIC-02/03 hardware re-tests: mark them
  confirmed in ROADMAP?
  Default: yes, citing the 2026-12-07 session and H5.
  Answer: yes (default accepted).

- Q6 — The fallback cannot decode more than one transition per 2 ms poll: document only, or change the
  sampling rate?
  Default: document only — no board links the fallback, and a polling-cost change cannot be validated on
  hardware.
  Answer: document only (default accepted).
