Status: DELIVERED
Blocking questions: none
Files scope: tools/duneos-bspgen.py, kernel/duneos_kernel/src/vfs.c, tools/dbt/tests/test_bspgen_sd_sibling_cs.py, tools/dbt/magic.py, docs/dev/adding-a-board.md, ROADMAP.md, .duneos_board, .duneos_idf, .duneos_port
Depends on: none
Priority: 2

# SPEC — SD-01: reliable SD mount on a shared SPI bus

## Context

- On the LilyGO T-Embed CC1101, three devices share SPI2 (MOSI 9, MISO 10, SCK 11). The SD card uses CS 13 (`spi[id=2].cs_pin`, `boards/lilygo-t-embed-cc1101/board.yaml:49-55`, `sd_card.spi_id: 2` at `:57-60`). The ST7789 uses CS 41, declared in the legacy form `display.spi_host: SPI2_HOST` with `cs_pin: 41` (`:87-90`). The CC1101 uses CS 12 (`lora.spi_id: 2`, `cs_pin: 12`, `:117-120`). With a known-good card, boot logs `sdmmc_send_cmd returned 0x108, status 0xff04`. The owner confirms that the shared bus caused the same failure on his previous firmware.
- `duneos_vfs_mount_sd()` (`kernel/duneos_kernel/src/vfs.c:244-304`) calls `spi_bus_initialize` (`:258`) and then `esp_vfs_fat_sdspi_mount` (`:278`). Nothing drives the other chip-selects first. After reset they float, so a CC1101 that sees itself selected drives MISO while the SD is answering. LilyGO's factory firmware avoids this with `board_spi_deselect_all()`: it drives every CS on the bus as an output at level 1 before `SPI.begin`.
- The power rail is not the cause. `main/main.c:151-156` raises `DUNEOS_BOARD_PWR_EN_PIN` (GPIO15, which also powers the CC1101) and waits 50 ms. Only after that does `duneos_vfs_init()` (`:162`) reach the SD mount (`vfs.c:451-455`).
- bspgen already decides whether the SD's bus is shared (`tools/duneos-bspgen.py:488-502`, `DUNEOS_SD_BUS_SHARED`). It resolves the display's host through `_display_spi_id()` (`:396-412`), which handles both the `spi_id` and the legacy `spi_host` forms. The kernel `board_config.h` does not carry `lora` today: that section is read only by boardgen (`duneos-bspgen.py:183-185`).
- Board survey, from tracked `board.yaml` files: only the T-Embed has other CS lines on the SD's host. The CardPuter puts the SD alone on SPI2; its display is on `spi_id: 3` (`boards/m5stack-cardputer/board.yaml:67-73,131`). esp32s3-devkitc, esp32p4-devkitm and esp32c3-devkitc have an SD and nothing else on its host. esp32s3-qemu, esp32s3-qemu-psram and kincony-A16 set `has_sd: false`.
- SD frequency gap: bspgen emits `DUNEOS_SD_FREQ_KHZ` (`:477,485`) — 40000 on the T-Embed, which is the shared bus's `max_freq_hz`, not an SD figure. `vfs.c` never reads it; `host.max_freq_khz` stays at the `SDSPI_HOST_DEFAULT()` value. The macro is dead. Wiring it would move the T-Embed SD to 40 MHz on the very bus this spec is stabilising, so it is left out (Q2).
- LEG-37 applies: the change alters what a physical board runs at boot. The T-Embed `main_task_stack: 5120` comment (`board.yaml:16-27`) says its measurement was taken with no SD card; once the mount succeeds, the deeper paths run for the first time.

## Scope

1. bspgen (`tools/duneos-bspgen.py`), in the SD block of `generate()`, emits `DUNEOS_SD_SIBLING_CS_COUNT` (number of sibling CS pins) and `DUNEOS_SD_SIBLING_CS_PINS` (the pins, as a C17 initializer list). A sibling CS is any `cs_pin >= 0` declared by a top-level `board.yaml` section other than `sd_card` whose SPI host resolves to the SD's `spi_id`. The display's host is resolved through `_display_spi_id()` (so the legacy `spi_host` form counts); `lora` and other sections use their `spi_id`. The SD's own CS is excluded; the list is deduplicated and kept in declaration order. With no siblings the macros are still emitted with count 0 and must compile cleanly.
2. `duneos_vfs_mount_sd()` drives every pin in that list as an output at level 1 before `spi_bus_initialize`. Count 0 does nothing. A failure to configure a pin logs a warning and the mount continues (SD stays best-effort). The `DUNEOS_SD_BUS_SHARED` free/no-free behaviour is unchanged.
3. Host test `tools/dbt/tests/test_bspgen_sd_sibling_cs.py`.
4. Docs in the same change: `docs/dev/adding-a-board.md` (`sd_card` row: a CS declared on the SD's host is held high before the mount); `ROADMAP.md` SD-01 entry.

## Acceptance criteria

- [ ] AC1 — For the tracked `boards/lilygo-t-embed-cc1101/board.yaml`, `generate()` emits `DUNEOS_SD_SIBLING_CS_COUNT` = 2 and a `DUNEOS_SD_SIBLING_CS_PINS` list containing exactly {41, 12}, with 13 absent. Test `test_t_embed_lists_display_and_cc1101_cs` passes under `python -m pytest tools/dbt/tests -q`.
- [ ] AC2 — For the tracked `boards/m5stack-cardputer/board.yaml`, `generate()` emits count 0 and an empty list; display CS 37 (SPI3) must not appear. Test `test_cardputer_lists_no_sibling`.
- [ ] AC3 — For a board dict constructed in the test with `has_sd: false` and no `sd_card`, `generate()` emits neither macro. Test `test_board_without_sd_emits_nothing`.
- [ ] AC4 — Constructed fixtures pin the rules, each in its own named test: a display declared with `spi_id` on the SD host is listed, and so is one in the legacy `spi_host` form; a display on another host is not listed; a `cs_pin: -1` is not listed; a section whose CS equals the SD CS is not duplicated into the list.
- [ ] AC5 — Tests reach generator output only by calling `generate()` in-process or regenerating into `tmp_path`; they never open `boards/*/board_config.h` or any gitignored path. The root `conftest.py` guard (LEG-38) does not fail any SD-01 test.
- [ ] AC6 — In `vfs.c`, inside `duneos_vfs_mount_sd`, the use of `DUNEOS_SD_SIBLING_CS_PINS` comes before the `spi_bus_initialize(` call. Test `test_vfs_deselects_before_bus_init` asserts the order, reading `vfs.c` from the git index (as `test_magic_literals.py` does).
- [ ] AC7 — `vfs.c` introduces no GPIO number literal; `tools/dbt/tests/test_magic_literals.py` still passes.
- [ ] AC8 — With `.duneos_board` set to `lilygo-t-embed-cc1101` and to `m5stack-cardputer` in turn (bspgen re-run, full clean between them), the kernel build passes with no warning the pre-change build did not emit.
- [ ] AC9 — The full `python -m pytest tools/dbt/tests -q` passes, including the unchanged `test_bspgen_shared_spi_bus.py`.
- [ ] AC10 — `DUNEOS_ABI_VERSION` unchanged; no file under `libdune/`, `sdk/` or `apps/` modified.
- [ ] AC11 — `docs/dev/adding-a-board.md` states that any CS declared on the SD's SPI host is driven high before the SD mount. `ROADMAP.md` carries an SD-01 row linking this spec, open until the two hardware runs of `Delivered when:` are recorded.
- [ ] AC12 (hardware, T-Embed) — The `Delivered when:` run: three cold boots with a card, each logging `SD mounted at /sd`, no `0x108`; launcher renders; `subghz_replay` CC1101 probe succeeds; no stack-overflow or watchpoint report.
- [ ] AC13 (hardware, CardPuter) — A cold boot with a card logs `SD mounted at /sd` and the display renders the launcher, as before.

## Out of scope

- bspgen-generated files (never hand-edited); using `DUNEOS_SD_FREQ_KHZ` or changing the SD clock (Q2); declaring the nRF24 shield in `board.yaml` (Q1); per-transaction deselection or arbitration after boot (only the pre-mount state is in scope); `DUNEOS_SD_BUS_SHARED` semantics, `spi_bus_free`, `duneos_vfs_deinit`; the slow-flash-read-with-SD-mounted issue (`docs/backlog.md:22`); re-tuning `main_task_stack`; boardgen and the app-side `<duneos/board.h>`; the ABI.

## Risks

- **Main-task stack (LEG-37).** The T-Embed's 5120 B was measured with the SD mount failing early. A successful mount runs deeper FatFS/sdmmc paths on `main_task`. `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` reports an overflow if it happens; AC12 watches for it. If it fires, re-measuring the stack is a follow-up — do not widen it blindly here.
- **Slower system once the SD mounts.** The flash-read slowdown in `docs/backlog.md:22` (~2.26 s per `fopen`) will show on every boot with a card. Expected, not a SD-01 regression.
- **Drivers re-claiming CS pins.** Configuring CS 41 and 12 as plain GPIO outputs before `st7789_hw.c` and `drv_spi`/libcc1101 claim them must not prevent those drivers from taking them back. AC12's display and CC1101 checks cover it.
- **Wrongly listed pin.** A mis-resolved host would drive a non-CS pin (possibly a strapping pin). AC2/AC4 cover it.
- **Empty initializer list** is a GNU extension in C17. AC8 on the CardPuter covers it.
- **Unrelated root cause.** If AC12 still shows `0x108` after deselection, the cause is elsewhere (frequency, signal integrity): the spec is not delivered and Q2 becomes the next lead.

## Open questions

- Q1 — The optional nRF24 header shield also sits on SPI2 (CS 44, CE 43, `ROADMAP.md:1392`); those pins are declared as UART0 TX/RX in the T-Embed `board.yaml:37-41`. Leave it undeclared and out of the list, add an `nrf24:` section, or hard-code it?
  Default: leave it undeclared and out of the list. The shield is optional, and driving GPIO44 as an output would fight the declared UART0 RX; the generic rule picks it up once a later spec declares it.
  Answer: leave it undeclared and out of the list. The shield is optional, and driving GPIO44 as an output would fight the declared UART0 RX; the generic rule picks it up once a later spec declares it. (default applied automatically)
- Q2 — `DUNEOS_SD_FREQ_KHZ` is dead (emitted, never read; on the T-Embed it is the bus's 40 MHz). Leave it out, wire it to `host.max_freq_khz`, or add `sd_card.freq_khz`?
  Default: leave it out of SD-01, so AC12 can tell which fix worked; a follow-up deletes or wires it.
  Answer: leave it out of SD-01, so AC12 can tell which fix worked; a follow-up deletes or wires it. (default applied automatically)
- Q3 — A non-SD section declaring the same `cs_pin` as the SD is a board mistake. Silently exclude it, or make bspgen fail naming both sections?
  Default: silently exclude it (smallest change; no tracked board has such a collision).
  Answer: silently exclude it (smallest change; no tracked board has such a collision). (default applied automatically)
- Q4 — Should the mount log which pins it deselected?
  Default: no new log line; `SD mounted at /sd` and the absence of `0x108` are enough, and klog after splash stays quiet on the T-Embed.
  Answer: no new log line; `SD mounted at /sd` and the absence of `0x108` are enough, and klog after splash stays quiet on the T-Embed. (default applied automatically)

## Board run (post-merge)

Owner decision 2026-12-13: this spec merges on green CI; the board run below is done afterwards in a grouped hardware session and recorded in the spec's ROADMAP row, which stays "board run open" until then. It is **not** an acceptance criterion of the build cycle: the verifier does not wait for it and must not fail the cycle for its absence. Criteria above marked hardware or MANUAL are this same run: the verifier reports them as pending, never as failed.

- [ ] MANUAL (post-merge) — On the LilyGO T-Embed CC1101 with a known-good FAT card, three consecutive cold boots log `SD mounted at /sd` and no `sdmmc_send_cmd returned 0x108`, the launcher renders on the ST7789 and `subghz_replay` passes its CC1101 PARTNUM/VERSION probe, with no stack-overflow or end-of-stack watchpoint report. On the M5Stack CardPuter, a cold boot with a card still mounts `/sd` and the display still works (LEG-37 regression run).
