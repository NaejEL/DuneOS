Status: DELIVERED
Blocking questions: none
Files scope: arch/xtensa_esp32s3/hal/hal_adc.c, kernel/duneos_kernel/include/duneos/hal_adc.h, kernel/duneos_kernel/src/drivers/battery/drv_battery_adc_simple.c, kernel/duneos_kernel/src/drivers/battery/*.h, kernel/duneos_kernel/src/drivers/battery/*.c, kernel/duneos_kernel/CMakeLists.txt, tests/host/test_battery_adc.c, tests/host/Makefile, tests/host/.gitignore, tools/dbt/magic.py, tools/dbt/tests/test_magic_literals.py, ROADMAP.md, docs/dev/adding-an-architecture.md, .duneos_board, .duneos_idf, .duneos_port
Depends on: none
Priority: 3

# SPEC — MAGIC-05: calibrated ADC millivolts for drv_battery_adc_simple

## Context

- `kernel/duneos_kernel/src/drivers/battery/drv_battery_adc_simple.c:15` defines `ADC_FULL_SCALE_MV 3100`. Line 52 converts linearly: `pin_mv = raw * 3100 / 4095`, then `voltage_mv = pin_mv * DUNEOS_BATTERY_VDIV_FACTOR`. That full scale is only right for `DUNEOS_ADC_ATTEN_12DB` (hardcoded at line 25); it skips the per-chip eFuse calibration, and the real ESP32-S3 transfer curve has offset and non-linearity.
- The MAGIC-01 gate (`tools/dbt/magic.py`) reports this literal; it is waived at `magic.py:255-263` (the waiver cites ROADMAP §4quater). `WAIVER_COUNT = 12` (`magic.py:347`) pins the list, asserted by `tools/dbt/tests/test_magic_literals.py:246`. ROADMAP.md:784-790 records MAGIC-05 as **owed**; ROADMAP.md:764 calls it "one real finding, MAGIC-05 below".
- The HAL `arch/xtensa_esp32s3/hal/hal_adc.c` uses `adc_oneshot` only and returns raw counts (`duneos_hal_adc_read`); it converts 1-based unit ids and maps `duneos_adc_atten_t` to IDF attenuations. Public header: `kernel/duneos_kernel/include/duneos/hal_adc.h`. The HAL is not in the app export table, so changing it is ABI-neutral.
- Users: only `boards/m5stack-cardputer/board.yaml:154-161` declares `battery.type: adc_simple` (`adc_unit: 1`, `adc_channel: 9` = GPIO10, `vdiv_factor: 2`, `full_mv: 4200`, `empty_mv: 3300`). `arch/xtensa_esp32/arch.cmake:56-57` (plain ESP32) compiles the same `hal_adc.c` when `CONFIG_DUNEOS_DRV_BATTERY_ADC_SIMPLE` is set; no ESP32 board enables it today.
- Consumers of `/dev/battery0` (`BATTERY_GET_INFO`): `apps/system/bin/battery/battery.c`, `apps/system/battery_pub/battery_pub.c`.
- Separate defect in the same function: `battery_ioctl` ignores `duneos_hal_adc_read`'s return; a failed read reports 0 mV / 0 % as success.
- Chosen fix: the HAL returns **calibrated millivolts at the pin** using ESP-IDF `adc_cali_*` (curve fitting on S3); the driver multiplies by `vdiv_factor` and needs no full-scale constant. No new `board.yaml` key, no new bspgen macro.

## Scope

1. HAL: `hal_adc.h` gains an operation returning a calibrated pin voltage in mV for an initialised handle (ADR 001: 0 / -errno). `hal_adc.c` implements it with ESP-IDF ADC calibration and releases the calibration resource in `duneos_hal_adc_deinit`.
2. Driver: cell voltage = calibrated reading × `DUNEOS_BATTERY_VDIV_FACTOR`; delete `ADC_FULL_SCALE_MV` and `ADC_MAX_RAW`; propagate a read failure from the ioctl instead of reporting 0 mV.
3. The pure conversion math (pin mV × divider → cell mV clamped to `uint16_t`; cell mV → percent between empty and full) is callable without ESP-IDF and covered by a host test.
4. Gate bookkeeping: remove the MAGIC-05 waiver from `magic.py`, `WAIVER_COUNT` 11, ROADMAP MAGIC-05 entry updated.
5. Docs: `docs/dev/adding-an-architecture.md` states an arch's `hal_adc.c` must provide the calibrated-mV operation.

## Acceptance criteria

- [ ] AC1 — `grep -rn "ADC_FULL_SCALE_MV\|ADC_MAX_RAW" kernel/ arch/` returns nothing; no `3100` in `drv_battery_adc_simple.c`.
- [ ] AC2 — `hal_adc.h` declares a function taking a `duneos_hal_adc_t *` and an `int *` out-parameter for pin millivolts, doc comment stating 0 / -errno. `hal_adc.c` defines it, calls an `adc_cali_` API, and calls the matching `adc_cali_delete_scheme_*` on the deinit path.
- [ ] AC3 — The calibration scheme is selected under ESP-IDF's `ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED` / `ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED` macros (both names appear in `hal_adc.c`), keeping the file compilable for the plain-ESP32 arch that reuses it.
- [ ] AC4 — When calibration is unavailable at init, the calibrated-mV operation returns a negative errno and `duneos_hal_adc_init` logs exactly one `klog_w`/`klog_e` naming the cause (Q1).
- [ ] AC5 — If the HAL read fails, `battery_ioctl(BATTERY_GET_INFO)` returns -1 with `errno` set (EIO unless the HAL's errno is propagated) and never reports `voltage_mv = 0` as success.
- [ ] AC6 — `tests/host/test_battery_adc.c` is in `TESTS` of `tests/host/Makefile`; `make -C tests/host test_battery_adc && tests/host/test_battery_adc` exits 0. It exercises the same conversion code the driver uses (no formula copy) and asserts at least: divider 2, full 4200, empty 3300 — pin 2100 → 4200 mV / 100 %; 1650 → 3300 / 0 %; 1875 → 3750 / 50 %; 1000 → 2000 / 0 %; 2500 → 5000 / 100 %; a product above 65535 clamps to 65535; full ≤ empty → 0 % (Q5).
- [ ] AC7 — `magic.py` has no `Waiver` for `drv_battery_adc_simple.c`; `WAIVER_COUNT == 11`; `test_magic_literals.py` passes after commit (index-read tests).
- [ ] AC8 — `python3 tools/dbt.py test` passes; no new test reads a gitignored path or invokes `tools/dbt.py`.
- [ ] AC9 — With the CardPuter board active (bspgen + full clean), `python3 tools/dbt.py flash kernel --build-only` passes with no new warning versus `main`.
- [ ] AC10 — ROADMAP's MAGIC-05 entry no longer says **owed**: code-complete with the hardware run open, naming the fix (calibrated mV via ESP-IDF ADC calibration; waiver removed; `WAIVER_COUNT` 11). "closing MAGIC-05 deletes it" is gone or reworded as done. ROADMAP.md:764 no longer implies the finding is still waived. `test_roadmap_no_longer_owes_magic01` still passes (the string `MAGIC-05` stays).
- [ ] AC11 — `docs/dev/adding-an-architecture.md` (the `hal_adc.c` item) states the arch ADC HAL must provide calibrated pin millivolts.
- [ ] AC12 — `DUNEOS_ABI_VERSION` unchanged; `libdune`/`sdk` untouched.
- [ ] AC13 (hardware, LEG-37) — The `Delivered when:` run; the PO records the `drv_battery_adc` boot line, the `battery` output and the reference reading for both power states.

## Out of scope

bspgen and its generated files; `board.yaml`; per-board attenuation (12 dB stays, Q2); averaging/multisampling, charge-state detection, percent curve shape; `battery_daemon`, `battery_pub`, the `battery` bin, `battery_info_t` layout, the ABI; the attenuation range table comment in `hal_adc.h`; the QEMU bench.

## Risks

- **LEG-37 / boot path:** calibration scheme creation runs in `battery_init` during boot (heap allocation, call depth) on the no-PSRAM CardPuter; the board run is mandatory; `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` names an overflow.
- **Reading shifts versus today:** the calibrated value can differ from `raw×3100/4095` by tens of mV, doubled at the cell. Against the pre-change reference, a deviation can be the fix working (Q3). Percent in the status bar and `/tmp/battery` shifts accordingly.
- **Uncalibrated silicon:** with Q1's default the battery reading disappears instead of approximating.
- **Plain ESP32 reuse:** line fitting only; no board exercises it (AC3 by inspection).
- **QEMU:** `esp_adc`'s calibration constructor hangs under QEMU (`docs/qemu-test-bench.md`); `hal_adc.c` stays gated on `CONFIG_DUNEOS_DRV_BATTERY_ADC_SIMPLE`, never unguarded.
- **Gate bookkeeping:** the `WAIVER_COUNT` pin; tests read the git index, so commit before measuring.

## Open questions

- Q1 — Calibration unavailable at init: (a) HAL returns -errno, ioctl fails, indicator disappears; (b) fall back to a nominal per-attenuation table in `hal_adc.c` (chip property) with a `klog_w`; (c) driver fails init, `/dev/battery0` never registered.
  Default: (a). It removes the constant entirely; ESP32-S3 production parts ship with calibration eFuses burnt.
  Answer: (a), owner 2026-12-13
- Q2 — Make attenuation a `board.yaml` key?
  Default: no; 12 dB stays in the driver, no board needs another value.
  Answer: default.
- Q3 — No meter and the calibrated reading differs from the pre-change one by more than ±50 mV: failure?
  Default: no. Within ±100 mV, with both power states plausible (USB-in ≥ on-battery, both within 3000-4300 mV), it is accepted and noted as unmetered.
  Answer: default.
- Q4 — Keep the raw `duneos_hal_adc_read`?
  Default: yes, unchanged.
  Answer: default.
- Q5 — Guard `full_mv <= empty_mv` in the pure function?
  Default: yes, 0 % and asserted in `test_battery_adc`.
  Answer: default.

## Board run (post-merge)

Owner decision 2026-12-13: this spec merges on green CI; the board run below is done afterwards in a grouped hardware session and recorded in the spec's ROADMAP row, which stays "board run open" until then. It is **not** an acceptance criterion of the build cycle: the verifier does not wait for it and must not fail the cycle for its absence. Criteria above marked hardware or MANUAL are this same run: the verifier reports them as pending, never as failed.

- [ ] MANUAL (post-merge) — on the M5Stack CardPuter, flashed from the merged tree, the board boots to the shell three times in a row with no watchdog reboot or stack-overflow report (LEG-37), and the `battery` bin's voltage is within ±50 mV of a multimeter reading across the cell (VBAT) in two runs: once on battery only and once with USB plugged in. Without a multimeter, the PO says so in the delivery record and compares against the pre-change build's `battery` reading taken minutes earlier in the same state (see Q3).
