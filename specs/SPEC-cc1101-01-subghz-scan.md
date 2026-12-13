Status: DELIVERED
Blocking questions: none
Files scope: sdk/radio/**, tools/dbt/capabilities.py, tools/dbt/boardgen.py, tools/dbt/tests/test_radio_capability.py, tests/host/Makefile, tests/host/.gitignore, tests/host/test_cc1101.c, apps/user/subghz_scan/**, boards/lilygo-t-embed-cc1101/board.yaml, tools/duneos-bspgen.py, ROADMAP.md, specs/SPEC-cc1101-01-subghz-scan.md, tools/dbt/magic.py, tools/dbt/tests/test_boardgen_charger.py
Depends on: SPEC-req-01-manifest-requires
Priority: 2

# SPEC — CC1101-01: userspace CC1101 library, `radio` capability, receive-only `subghz_scan`
## Context
- ROADMAP §6bis.1 (`ROADMAP.md:1155-1160`) asks for a userspace `sdk/radio/libcc1101.c` plus a `radio` capability, "same shape as the battery backend". §6ter "First app" (`ROADMAP.md:1260-1266`) defines `subghz_scan` as a receive-only RSSI sweep that uses register polling only and declares `requires: {radio: cc1101}`. Both are "Not started", and the inventory row at `:1125` still says "`lora:` declared, no driver".
- Board declaration (`boards/lilygo-t-embed-cc1101/board.yaml:99-107`): `lora: {type: cc1101, spi_id: 2, cs_pin: 12, gdo0_pin: 3, gdo2_pin: 38, sw1_pin: 47, sw2_pin: 48, pwr_enable_pin: 15}`. SPI2 (`:48-55`) is `role: raw`, shared with the SD card (CS 13) and the ST7789 (CS 41), and is exposed as `/dev/spi-1`. Power rail GPIO15 is already driven high at boot (`main/main.c:151-155`, from bspgen `DUNEOS_BOARD_PWR_EN_PIN`), so `lora.pwr_enable_pin` needs no new code.
- **Missing from board.yaml:** (1) the CC1101 crystal frequency (26 MHz is assumed); (2) the RF-switch truth table. `sw1_pin`/`sw2_pin` are declared, but nothing says which levels select which band (the board pins are named SW1/SW0, not SW1/SW2). See Q1 and Q2.
- `/dev/spi-N` userspace contract (`kernel/duneos_kernel/include/duneos/spi_ioctl.h`): `SPI_SET_MODE`, `SPI_SET_SPEED`, `SPI_SET_CS` and full-duplex `SPI_TRANSFER`. CS is asserted around each transfer. Devices are pooled per CS pin (`drv_spi.c:20-35, 153-200`). `sdk/display/libst7789.c:55-104` is the reference userspace consumer (opens `/dev/spi-<DUNEOS_DISPLAY_DEV_INDEX>` and `/dev/gpiochip0`). Raw-bus index N is computed in `tools/dbt/boardgen.py:64-71`.
- Capability resolution: `CAPABILITY_MAP` in `tools/dbt/capabilities.py:86-150` (battery pattern: `board_key` + `{sdk}/…/lib{driver}.c`). A board without the key raises `CapabilityMissing` (`:233-240`), which `builder.py:193-205` turns into a `SKIP`. Per-capability `_board.h` blocks are listed in `CAPABILITY_TO_BLOCKS` (`boardgen.py:325-330`). The `lora` key is listed in bspgen as "declared hardware not modelled by any generator yet" (`tools/duneos-bspgen.py:156,169-170`).
- REQ-01 / ADR 045 (`docs/adr/045-manifest-requires.md`): a `requires` capability token is checked only by dbt (`tools/dbt/requires.py:85-105`). PO answer to REQ-01 Q3 (`specs/SPEC-req-01-manifest-requires.md:64-66`): build-skip stays, so on the CardPuter `subghz_scan` is skipped by capability and is never warned about. That contradicts `ROADMAP.md:1263` ("it warns on the CardPuter").
- Input: nine intents through `sdk/input/libinput.c` + `libinput_fd.c` (ADR 042). `waves/duneos.yaml` is the pattern. The T-Embed has a rotary encoder, VALIDATE (pin 0) and BACK (pin 6) (`board.yaml` buttons/encoder). The display is 320×170 and uses `/dev/fb0` on this PSRAM board (`boardgen.py:61-62`).
- Host C tests: `tests/host/Makefile` compiles each test against the shipped SDK source with `-std=c17 -Wall -Wextra -Werror` (e.g. `test_input_intent`). `dbt test` runs `make -C tests/host test` (`tools/dbt/testing.py:221-222`).

## Scope
1. `sdk/radio/libcc1101.c` + `sdk/radio/include/duneos/cc1101.h`. Register and strobe framing, burst access, FREQ2/1/0 maths, RSSI conversion, and PARTNUM/VERSION reads, all over an injected SPI transport. The production transport uses `/dev/spi-1` (CS from `_board.h`) and `/dev/gpiochip0` for the RF switch. The pure part has no ESP-IDF, FreeRTOS or fd dependency.
2. A `radio` entry in `CAPABILITY_MAP` (`board_key: ["lora","type"]`, source `{sdk}/radio/lib{driver}.c`), plus a `radio` block in `boardgen.CAPABILITY_TO_BLOCKS` that emits the device path and pins from the `lora:` section.
3. `apps/user/subghz_scan`: receive-only RSSI sweep drawn as a bar graph, intent-driven, with no GDO interrupt and no TX.
4. A host test `tests/host/test_cc1101` and a pytest `tools/dbt/tests/test_radio_capability.py`.
5. ROADMAP updates (6bis.1 status line, plus corrections of the claims this work makes stale).

## Acceptance criteria
- [ ] AC1 — `sdk/radio/libcc1101.c` and `sdk/radio/include/duneos/cc1101.h` exist. Every source file under `sdk/radio/` that `tests/host/test_cc1101` links compiles with the Makefile's flags and includes no `esp_*`, `freertos/*` or `driver/*` header. Verified by `make -C tests/host test_cc1101` and `grep -rE '#include [<"](esp_|freertos/|driver/)' sdk/radio/` returning nothing.
- [ ] AC2 — `tests/host/test_cc1101.c` exists. It is listed in `TESTS` in `tests/host/Makefile`, its binary is listed in `tests/host/.gitignore`, it is compiled against the shipped `sdk/radio/*.c`, and `make -C tests/host test` passes. Through a fake transport that records the bytes sent, it asserts the following header bytes:
  - single read of FREQ2 (0x0D) → `0x8D`;
  - burst read 0x0D ×3 → `0xCD` followed by 3 bytes clocked in one transfer;
  - single write 0x0D → `0x0D`; burst write → `0x4D`;
  - status register PARTNUM (0x30) read → `0xF0`, VERSION (0x31) → `0xF1`, RSSI (0x34) → `0xF4` (burst bit set, per datasheet);
  - strobes SRES/SRX/SIDLE → the single bytes `0x30`/`0x34`/`0x36`;
  - a burst write of N bytes is a single transfer of N+1 bytes (CS held across header and data).
- [ ] AC3 — The same test asserts the frequency maths for a 26 MHz crystal, using round-to-nearest of `f·2^16/26e6`: 433.92 MHz → FREQ2/1/0 = `0x10 0xB0 0x71`; 315.00 MHz → `0x0C 0x1D 0x8A`; 868.35 MHz → `0x21 0x65 0xE8`. It also asserts that converting the word `0x10B071` back gives 433 919 830 Hz ±1 Hz, and that an out-of-band frequency (e.g. 500 MHz) is rejected with a negative errno.
- [ ] AC4 — The same test asserts RSSI conversion with RSSI_offset 74 (datasheet: raw ≥128 → (raw−256)/2 − 74, else raw/2 − 74): raw `0x00` → −74 dBm, `0x80` → −138, `0xD0` → −98, `0x7E` → −11.
- [ ] AC5 — `CAPABILITY_MAP["radio"]` exists. `tools/dbt/tests/test_radio_capability.py` passes under `python -m pytest tools/dbt/tests -q` and asserts:
  - `resolve(["radio"], <T-Embed board.yaml>)` returns `sdk/radio/libcc1101.c`;
  - a board dict with no `lora:` section raises `CapabilityMissing`;
  - `requires.unmet({"requires": {"radio": "cc1101"}}, <T-Embed cfg>)` is empty;
  - with `lora.type` set to `sx1276`, the result contains `radio: cc1101 (board has sx1276)`.

  The test uses dicts it builds itself or tracked board.yaml files, never a gitignored path (LEG-38, root `conftest.py`).
- [ ] AC6 — `boardgen.generate(<T-Embed cfg>, "lilygo-t-embed-cc1101", ["radio"])` emits `DUNEOS_RADIO_DRIVER "cc1101"`, `DUNEOS_RADIO_SPI_DEV "/dev/spi-1"`, a CS of 12, GDO0 3, GDO2 38, SW pins 47/48, plus the crystal and RF-switch facts that Q1/Q2 settle. With capabilities `["display"]` it emits no `DUNEOS_RADIO_` line. Asserted in the AC5 test file.
- [ ] AC7 — `apps/user/subghz_scan/duneos.yaml` declares:
  - `capabilities: [display, radio]` and `requires: {radio: cc1101}`;
  - `$SDK/input/libinput.c` and `libinput_fd.c` under `sources:`;
  - a `heap_size` > 0 (spawned mode, see CLAUDE.md "Captured apps");
  - `permissions` that include the SPI (bit 2) and GPIO (bit 0) bits.

  With `.duneos_board` = `lilygo-t-embed-cc1101`, `python tools/dbt.py buildall` builds `subghz_scan` with no new compiler warning and prints no `⚠ app 'subghz_scan' requires` line.
- [ ] AC8 — With `.duneos_board` = `m5stack-cardputer`, `python tools/dbt.py buildall` exits 0 and prints a `SKIP capability 'radio' not available on this board` line for `subghz_scan`. No other app changes status compared with `main`.
- [ ] AC9 — `apps/user/subghz_scan` source has no `GPIOCHIP_SET_IRQ`, no `STX`/0x35 strobe and no TX-FIFO write (`grep -nE 'GPIOCHIP_SET_IRQ|STX|0x3F' apps/user/subghz_scan sdk/radio` shows no TX-FIFO or TX-strobe use). It reads input only through `duneos_input_read` intents. No buffer passed to `read()` is file-scope `static` (CLAUDE.md, api_read validation): `grep -n '^static .*\[' apps/user/subghz_scan/*.c` shows none used as a read buffer.
- [ ] AC10 — `git diff main --stat` touches no file under `kernel/`, `main/`, `arch/` or `lib/`, and no bspgen-generated file (`boards/*/sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`). `DUNEOS_ABI_VERSION` is unchanged.
- [ ] AC11 — `ROADMAP.md` is updated as follows:
  - 6bis.1 carries a `Status:` line (code-complete for receive and register polling; capture, replay and GDO interrupt open; hardware run open, naming AC12/AC13);
  - the "First app" paragraph no longer says it "warns on the CardPuter" and states it is build-skipped by capability (REQ-01 Q3);
  - the `:1125` row and the "No pin, no line of driver code" paragraph (`:1179-1182`) no longer claim the CC1101 has no driver.

  In the same edit, the `tools/duneos-bspgen.py:156,169` comment stops calling `lora` "not modelled by any generator" (comment only; `KNOWN_BOARD_KEYS` content unchanged). Verified by `grep -n "lora.*no driver\|not modelled by any generator yet" ROADMAP.md tools/duneos-bspgen.py` showing no stale claim about `lora`.
- [ ] AC12 — (Hardware, T-Embed, later.) `subghz_scan` reads PARTNUM = `0x00` and VERSION = `0x14` and shows them on screen or in klog. Recorded in the PR or ROADMAP status line.
- [ ] AC13 — (Hardware, T-Embed, later.) With a 433.92 MHz remote pressed near the board, the bar at 433.92 MHz is the sweep's maximum. The rotary moves a cursor that shows frequency and dBm, and BACK exits to the launcher.

## Out of scope
- TX, replay, capture storage, any GDO0/GDO2 interrupt or GPIO-interrupt path to userspace, and modulation decoding (later 6bis.1 slices, 6bis.6).
- Kernel, loader, HAL and the ABI. Any bspgen-generated file. Changing `CapabilityMissing` build-skip semantics (REQ-01 Q3).
- Bands other than the one Q3 fixes. Adding the app to a profile (Q4). CLAUDE.md status table rows.
- Renaming the board.yaml `lora:` key.

## Risks
- **CHIP_RDYn.** The CC1101 expects the host to wait for SO low after CSn falls. Hardware CS in `drv_spi` does not wait. Right after SRES or power-up, the first bytes can be garbage (see Q5).
- **Shared SPI2.** The SD card and the kernel's `/dev/fb0` ST7789 use the same host at 40 MHz. The CC1101 allows at most 10 MHz single access and 6.5 MHz burst. Pool entries are per-CS, so the speed set on CS 12 must not leak to the other devices. Bus contention during heavy fb flushes slows the sweep.
- **Status-register read errata.** RSSI and MARCSTATE can return a corrupt value if they change mid-read (CC1101 errata, SPI read synchronisation).
- **RF switch.** A wrong SW level routes the antenna to the wrong matching network. The sweep still works, but the 433.92 peak may be tens of dB low, which makes AC13 ambiguous.
- **GDO0 = GPIO3** is an ESP32-S3 strapping pin. It is left alone (the CC1101 drives a clock on IOCFG0 by default). The library must not reconfigure it as an ESP output.
- LEG-37 does not apply as long as AC10 holds: no boot-path or kernel change.

## Open questions
- Q1 — Crystal frequency: (a) hard constant 26 MHz in libcc1101; (b) a `lora.xosc_hz` key in board.yaml emitted by boardgen, with 26 MHz as the default when absent.
  Default: (b). It is a board fact, it is hand-edited board.yaml (not a generated file), and it costs one line. Absent key → 26 000 000.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — RF-switch truth table (SW1=47, SW0/"sw2"=48) per band: (a) hard-code it in libcc1101; (b) declare it in board.yaml under `lora:` (e.g. `rf_switch: {315: [1,0], 433: [1,1], 868: [0,1], 915: [0,1]}`) and emit it through boardgen.
  Default: (b), with the table copied from LilyGO's T-Embed CC1101 example sources and cited in a board.yaml comment. Only the 433 entry is exercised by AC13. If the source cannot be found, declare only `433` and note it as unverified.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Sweep range and step.
  Default: the 433 MHz ISM band 433.05–434.79 MHz, with the bar count derived from `DUNEOS_DISPLAY_WIDTH` (no hard-coded 320). Other bands come later.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Ship `subghz_scan` in `profiles/t-embed-gfx` flash, or only side-load it with `dbt deploy`?
  Default: side-load only (like `test_requires_psram`). No flash-image or boot change.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Handling CHIP_RDYn: (a) after SRES, wait a fixed ≥ 1 ms and check status-byte bit 7 (CHIP_RDYn) on every access, returning `-EBUSY` if it is still set after a bounded retry; (b) ignore it.
  Default: (a), asserted in `test_cc1101` with a fake transport that returns status `0x80`.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — RSSI status read hardening.
  Default: read RSSI until two consecutive reads agree (bounded, e.g. 4 tries), per the CC1101 errata. Asserted in `test_cc1101` with a fake transport that returns a changing value.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q7 — SPI clock for CS 12.
  Default: mode 0 at ≤ 5 MHz, set through `SPI_SET_SPEED` on the library's own fd.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q8 — Hardware VERSION value: the datasheet says `0x14`, and some clone modules report `0x04`.
  Default: AC12 expects `0x14`. Any other value is reported on screen, not treated as fatal.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q9 — Unit for the RSSI conversion result: whole dBm (odd raw values truncate a half-dB) or half-dB units.
  Default: whole dBm, rounded toward −∞. AC4 uses only even raw values so it holds either way. The header documents the choice.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
