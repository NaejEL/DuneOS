Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/include/duneos/hal_ir.h, kernel/duneos_kernel/include/duneos/lirc_ioctl.h, kernel/duneos_kernel/src/drivers/ir/drv_ir.c, arch/xtensa_esp32s3/hal/hal_ir.c, sdk/ir/ir_encode.c, sdk/ir/ir_file.c, sdk/ir/include/duneos/*.h, apps/user/ir_remote/**, boards/lilygo-t-embed-cc1101/board.yaml, tools/duneos-bspgen.py, tools/dbt/boardgen.py, tools/dbt/capabilities.py, tools/dbt/tests/**, tests/host/Makefile, tests/host/test_ir_encode.c, tests/host/test_ir_file.c, .github/workflows/ci.yml, ROADMAP.md, docs/adr/019-linux-device-interface-semantics.md, specs/SPEC-ir-02-infrared-transmit.md
Depends on: SPEC-ir-01-infrared-receive
Priority: 2

# SPEC — IR-02: infrared transmit on the T-Embed CC1101, Flipper-compatible `.ir`
## Context

IR-01 shipped a receive-only path and reserved the transmit hardware for exactly this work:

- `/dev/lirc0` is the kernel node. `kernel/duneos_kernel/src/drivers/ir/drv_ir.c` claims the RMT **receiver** at `ir_open()` (drv_ir.c:74-101) and releases it at `ir_close()` (drv_ir.c:103-110); it exposes only `read`/`ioctl`/`readable` (drv_ir.c:178-185) — there is **no** `.write` callback today. A second `open()` returns `EBUSY` (drv_ir.c:78-82).
- The HAL is receive-only: `kernel/duneos_kernel/include/duneos/hal_ir.h` declares `duneos_hal_ir_rx_start/_set_timeout/_stop`; `arch/xtensa_esp32s3/hal/hal_ir.c` implements them over `rmt_new_rx_channel` (hal_ir.c:72-111). No TX channel, no carrier.
- `kernel/duneos_kernel/include/duneos/lirc_ioctl.h` records the IR-01 deviations and says in lirc_ioctl.h:22-23 "Only receive in mode2 exists: no transmit... no carrier report". The mode2 word encoding (`LIRC_MODE2_PULSE 0x01000000`, `LIRC_MODE2_SPACE 0x00000000`, value in `LIRC_VALUE_MASK`) is at lirc_ioctl.h:31-44. `LIRC_GET_FEATURES` returns only `LIRC_CAN_REC_MODE2` (lirc_ioctl.h:47, drv_ir.c:157).
- Permissions: `kernel/duneos_kernel/src/fs_perm.c:68` maps `lirc*` → `DUNEOS_PERM_GPIO` (abi.h:52, bit 0). The permission is per-node, so it already governs a future `write()`; no new bit is needed.
- The decoder to invert lives at `sdk/ir/ir_decode.c` + `sdk/ir/include/duneos/ir_decode.h`: `ir_frame_t {proto, address, command, extended, bits, repeat, toggle}` and protocols NEC / NEC-ext / RC5 / RC5X / SIRC12 / SIRC15 / SIRC20, each with its exact timing constants (NEC 9000/4500/562/1687 ir_decode.c:62-63; RC5 889 ir_decode.c:101; SIRC 2400/600/1200 ir_decode.c:138-139).
- Board: `boards/lilygo-t-embed-cc1101/board.yaml:202-207` declares `ir: { rx_pin: 1 }` and the comment at :204-205 states "GPIO2 drives the IR LED (TX/EN); it is reserved for IR-02 and nothing configures it yet, so it has no key here." `boards/m5stack-cardputer/board.yaml` has **no** `ir:` section.
- bspgen: `tools/duneos-bspgen.py:332-342` validates the `ir` mapping (only `rx_pin`/`active_low`; it does not reject extra keys) and :710-716 emits `DUNEOS_HAVE_IR`, `DUNEOS_IR_RX_PIN`, `DUNEOS_IR_ACTIVE_LOW`; :1132-1133 emits `CONFIG_DUNEOS_DRV_IR=y`. boardgen `tools/dbt/boardgen.py:425-432` emits the app-side `DUNEOS_IR_DEV "/dev/lirc0"` whenever `ir:` is a mapping. The `ir` capability is a marker with empty `sources` (`tools/dbt/capabilities.py:229-235`), so an app links the SDK pieces it needs and a board without `ir:` capability-skips the app at build time (as `apps/user/ir_read/duneos.yaml` already does: `requires: ir: true`, `capabilities: [display, ir]`).
- Host test harness: `tests/host/Makefile` compiles pure units with `gcc -Werror`; IR-01 added `test_ir_mode2` (Makefile:200-203) and `test_ir_decode` (Makefile:205-210), both in the `TESTS` list (Makefile:16). `.github/workflows/ci.yml:22-23` runs `make -C tests/host test`; the pytest FLOOR is `FLOOR=1095` (ci.yml:78) over `tools/dbt/tests`. The root `conftest.py` fails any test reading a git-ignored path; regenerate generated board files into `tmp_path` via the `regenerated_root` fixture (LEG-38).
- `DUNEOS_ABI_VERSION` is `3` (abi.h:23); it versions the exported function table only.

**Design decision (ADR 019, "pick one and justify").** Extend `/dev/lirc0` with a `write()` of mode2 pulse/space words plus a `LIRC_SET_SEND_CARRIER` ioctl — the Linux LIRC model, where one `/dev/lircN` node carries both directions. A sibling `/dev/lirc-tx0` is rejected: Linux never splits TX onto a separate node, and ADR 019 mandates copying the Linux structs/ioctl numbers/transfer model when one exists. RX stays on GPIO1 / an RMT RX channel; TX uses GPIO2 / an RMT TX channel with carrier modulation. Per ADR 009 criterion 2, the microsecond mark/space timing and the 38 kHz carrier only exist in the RMT peripheral, so they are kernel; protocol encoding and `.ir` file parsing are pure userspace (`sdk/ir/`).

**ABI:** no bump. `write()`/`ioctl()` travel through the VFS, not the exported symbol table; the SDK encoder and parser are compiled into the `.dap`, not exported; `DUNEOS_PERM_GPIO` already exists. `hal_ir.h` is a kernel-internal header, not part of abi.h. Record this reasoning in the PR.

## Scope

- Kernel TX path on `/dev/lirc0`: a `.write` callback transmitting LIRC mode2 words through a new RMT-TX HAL entry; `LIRC_SET_SEND_CARRIER` (and duty cycle) ioctls; `LIRC_GET_FEATURES` also reporting send capability; carrier default 38 kHz; TX RMT channel claimed on a writable `open()` and released on `close()`, mirroring the RX lifecycle and its `EBUSY` single-opener rule; fail-closed on `DUNEOS_PERM_GPIO` (the existing `lirc` row).
- New TX HAL in `hal_ir.h` + `arch/xtensa_esp32s3/hal/hal_ir.c` over ESP-IDF RMT TX with carrier modulation.
- `boards/lilygo-t-embed-cc1101/board.yaml`: add `tx_pin: 2` under `ir:`; bspgen validation + emission of `DUNEOS_IR_TX_PIN`.
- Userspace pure encoder `sdk/ir/ir_encode.{c,h}`: NEC / RC5 / SIRC (and the ext/X/12/15/20 variants the decoder knows) `ir_frame_t` → mode2 words; plus a raw-durations → mode2 helper.
- Userspace pure Flipper `.ir` parser `sdk/ir/ir_file.{c,h}`: both `type: parsed` (Protocol/address/command) and `type: raw` (frequency/duty_cycle/data) records, `#`-separated, with `name:`.
- App `apps/user/ir_remote` (spawned, intents-only, side-loaded): browse `.ir` files on SD, list their named buttons, transmit the selected one; reuses libgfx / libui / libinput like `ir_read`/radar/files.
- Host tests `tests/host/test_ir_encode.c` and `tests/host/test_ir_file.c`; new `tools/dbt/tests` for the `tx_pin` bspgen/boardgen path; FLOOR bump in `ci.yml`; ROADMAP 6bis.4 + ADR 019 rollout-table updates.

## Acceptance criteria

- [ ] AC1 — `kernel/duneos_kernel/include/duneos/hal_ir.h` declares a TX entry (e.g. `duneos_hal_ir_tx_send(int pin, uint32_t carrier_hz, uint32_t duty_pct, const uint32_t *words, size_t n)` and/or claim/release pair), pure-C, errno per ADR 001. Verify: the symbol(s) appear in the header and `arch/xtensa_esp32s3/hal/hal_ir.c` defines them using `rmt_new_tx_channel` and `rmt_apply_carrier` (grep), and `idf.py build` for `lilygo-t-embed-cc1101` completes with no new warning.
- [ ] AC2 (kernel carrier timing, ADR 009 crit 2) — `/dev/lirc0` gains a `.write` callback in the `duneos_dev_driver_t` at drv_ir.c:178-185; writing an array of `LIRC_MODE2_PULSE`/`LIRC_MODE2_SPACE` words emits them through the RMT TX path at the configured carrier (default 38 kHz). Verify: code review confirms `.write` routes to the HAL TX entry with the carrier field; `idf.py build` for the T-Embed passes. (On-air behaviour is AC12/AC13, post-merge.)
- [ ] AC3 — `LIRC_SET_SEND_CARRIER` and `LIRC_SET_SEND_DUTY_CYCLE` ioctls are handled: a value inside range returns 0 and takes effect on the next `write()`; an out-of-range value returns `-1`/`EINVAL`. `LIRC_GET_FEATURES` returns `LIRC_CAN_REC_MODE2 | LIRC_CAN_SEND_PULSE`. Verify: the new ioctl numbers/flags are defined in `lirc_ioctl.h`, handled in `ir_ioctl()`, and the header's deviation block (lirc_ioctl.h:18-27) is updated to drop "no transmit"/"no carrier". `idf.py build` passes.
- [ ] AC4 — TX resource lifecycle: an `open()` with write access claims the TX RMT channel and does **not** start the receiver; `close()` releases it; a second concurrent `open()` of `/dev/lirc0` returns `EBUSY`; `write()` on a board whose `ir:` has no `tx_pin` returns `-1`/`ENODEV`. Verify: code review of `ir_open`/`ir_close`/`ir_write` flag handling; `idf.py build` for the T-Embed (has tx_pin) passes. (Runtime lifecycle is AC13, post-merge.)
- [ ] AC5 — `boards/lilygo-t-embed-cc1101/board.yaml` declares `ir: { rx_pin: 1, tx_pin: 2 }`; the reserving comment at :204-205 is replaced by the active key. `tools/duneos-bspgen.py` validates `tx_pin` (integer GPIO 0..48) and emits `#define DUNEOS_IR_TX_PIN 2`. Verify: a new `tools/dbt/tests` test regenerates `board_config.h` into `tmp_path` (the `regenerated_root` fixture, LEG-38) and asserts the `DUNEOS_IR_TX_PIN 2` line is present for the T-Embed and absent for the CardPuter.
- [ ] AC6 — `sdk/ir/ir_encode.{c,h}` exports encoders turning an `ir_frame_t` into mode2 words for NEC, NEC-ext, RC5, RC5X, SIRC12/15/20, errno per ADR 001 (`-EINVAL` on NULL/too-small buffer). Verify: `tests/host/test_ir_encode.c` builds a table of frames, encodes each, feeds the words back through the shipped `ir_decode()` (sdk/ir/ir_decode.c) and asserts the decoded `ir_frame_t` equals the input (round-trip; the test constructs both sides — LEG-38). Added to `tests/host/Makefile` `TESTS` and passing under `make -C tests/host test`.
- [ ] AC7 — A raw-durations helper converts a Flipper `data:` list (µs, alternating pulse/space, first is pulse) into mode2 tagged words. Verify: a `test_ir_encode.c` / `test_ir_file.c` case asserts tags alternate PULSE/SPACE from a known duration list and values match.
- [ ] AC8 — `sdk/ir/ir_file.{c,h}` parses a Flipper `.ir` text buffer into a record list: header `Filetype: IR signals file`, `#`-separated records each with `name:` and `type:`; `parsed` records carry `protocol:` + space-separated little-endian hex `address:`/`command:`; `raw` records carry `frequency:`, `duty_cycle:`, space-separated `data:`. Unknown/unsupported protocol names are preserved as parsed-but-unsendable, not fatal; malformed input returns `-errno`. Verify: `tests/host/test_ir_file.c` parses a literal `.ir` buffer defined in the test (LEG-38) containing one `parsed` NEC record and one `raw` record and asserts the extracted names, type, protocol, address, command, frequency, duty and data; added to `TESTS` and passing.
- [ ] AC9 — `apps/user/ir_remote/duneos.yaml`: `heap_size` set (spawned mode), `permissions` = GPIO|FS_READ|INPUT|FB, `requires: ir: true`, `capabilities: [display, ir]`, `sources` include `$SDK/display/gfx.c`, `$SDK/input/libinput*.c`, `$SDK/ir/ir_encode.c`, `$SDK/ir/ir_file.c`. Verify: `python tools/dbt.py build` in `apps/user/ir_remote` for the T-Embed produces `ir_remote.dap`; a CardPuter-targeted build capability-skips it (no `.dap`, no error), matching `ir_read`.
- [ ] AC10 — `apps/user/ir_remote/ir_remote.c` is intents-only (no raw `KEY_*`): it lists `.ir` files found on SD, lists the named buttons of the selected file, and on VALIDATE opens `/dev/lirc0` (`DUNEOS_IR_DEV`), sets the record's carrier/duty, and `write()`s the encoded words; BACK exits. Verify: `grep` shows no `KEY_` constants and the dispatch uses `duneos_input_*` intents like `ir_read.c`; `idf`/`dbt` build passes. (Interactive behaviour is AC12, post-merge.)
- [ ] AC11 — Gates green: `make -C tests/host test` passes with AC6/AC7/AC8 tests in `TESTS`; `python -m pytest tools/dbt/tests -q` passes with the AC5 test; `ci.yml` `FLOOR` is raised to the new count of pytest tests that run. `idf.py build` for `lilygo-t-embed-cc1101` completes with no new warning. ROADMAP.md 6bis.4 moves transmit out of "Open" and the ADR 019 rollout table's Infrared row notes TX delivered.
- [ ] AC12 (hardware, post-merge, LEG-37) — On the T-Embed, `ir_remote` transmits a selected NEC button and a reference receiver (a second DuneOS board running `ir_read`, or a real appliance) confirms the expected address/command (the appliance responds). Interactive: BACK exits within 200 ms, list navigation by intents works on the T-Embed knob.
- [ ] AC13 (hardware, post-merge, LEG-37) — The T-Embed boots with the new driver, `ir_remote` loads and runs within the measured `main_task`/app stack margin, and repeated `open()`/`write()`/`close()` of `/dev/lirc0` claims and releases the TX RMT channel with no leak or watchdog reboot across ≥20 cycles.

## Out of scope

- The CardPuter and every board with no `ir:` section (capability-skipped) — no new `ir:` on the CardPuter.
- Any `DUNEOS_ABI_VERSION` bump or change to abi.h (justified above as unnecessary).
- Hand-editing bspgen/boardgen outputs (`board_config.h`, `_board.h`, `sdkconfig.board`) — change the YAML/generators only.
- Carrier *learning* / measurement from received signals, capture-to-file storage, and auto-repeat on button hold (ROADMAP 6bis.6; see Q6).
- Protocols the decoder does not know (Samsung32, RC6, Kaseikyo, Pronto, etc.): parsed and listed but not encodable in this spec (see Q7).
- RISC-V / other arch TX HAL — this spec adds only `arch/xtensa_esp32s3/hal/hal_ir.c`.
- The RX path semantics (timeout, ring, mode2 read) — unchanged.

## Risks

- **RMT TX carrier correctness is hardware-only.** Carrier must modulate the mark (pulse) periods, not spaces; wrong polarity, frequency, or duty leaves an unresponsive appliance that no host test catches (AC12 covers it). The emitter is a raw IR LED driven active per the board's wiring on GPIO2 — confirm active level on hardware.
- **Receiver and emitter are physically separate and face different ways.** The demodulating RX strips the carrier and may not cleanly see the board's own LED, so there is no reliable single-board loopback; AC12 needs a reference decoder/appliance. State this plainly in the PR.
- **RMT channel contention.** RX + TX concurrently consume two RMT channels; the CC1101/WS2812 paths on this board may also want RMT. The ESP32-S3 has enough channels, but allocation failures must surface as `-ENOMEM`/`-EBUSY`, never an abort.
- **Stack / heap on the T-Embed (LEG-37).** `ir_remote` parses `.ir` files into memory in a spawned task; keep parse buffers bounded and inside the measured app stack margin and the ~50-80 KiB heap. The TX channel is claimed on the app/shell task at `open()`, not on `main_task` at registration (matching RX).
- **Write-encoding deviation from Linux.** DuneOS already tags mode2 words on `read()`; accepting the same tagged words on `write()` (Q1) deviates from Linux's bare-`int` TX buffer. Undocumented, it drifts from ADR 019 — it must be named in `lirc_ioctl.h` as the RX deviations already are.
- **Flipper format drift.** Real `.ir` files vary (BOM, blank lines, CRLF, `Version:` values, trailing `#`). The parser must tolerate these and fail soft on unknown fields rather than crash.

## Open questions

- Q1 — `write()` word format: accept the same `LIRC_MODE2`-tagged `uint32_t` words the encoder emits and `read()` returns, or Linux's bare `unsigned int` µs durations (alternating, first = pulse)?
  Default: accept tagged words (symmetric with `read()` and the SDK encoder output), ignore any `TIMEOUT`/`OVERFLOW` tag, and document it as a named deviation in `lirc_ioctl.h`.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Expose `LIRC_SET_SEND_DUTY_CYCLE` as well as `LIRC_SET_SEND_CARRIER` (Flipper `raw` records carry `duty_cycle`)?
  Default: yes — accept both, default duty 33%, validate range (1..99%), apply on next `write()`.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Does `/dev/lirc0` support `O_RDWR` (RX and TX claimed at once), or only `O_RDONLY` (RX) / `O_WRONLY` (TX)?
  Default: support all three; `O_RDWR` claims both the RX and TX RMT channels (they are independent); keep the single-opener `EBUSY` rule.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — How does `ir_remote` know a board can actually transmit (RX-only boards declaring `ir:` with no `tx_pin`)?
  Default: gate `ir_remote` on the existing `ir` capability marker; `write()` returns `ENODEV` at runtime when `tx_pin` is absent; no new capability or boardgen define is introduced for this spec.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Where does `ir_remote` look for `.ir` files?
  Default: scan `/sd/ir/*.ir` then `/sd/*.ir` (case-insensitive extension, per the FAT 8.3 uppercase lesson); a configurable path is future work.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — Button-hold / repeat behaviour (NEC repeat frames while held)?
  Default: one frame per VALIDATE activation, no auto-repeat; note repeat as future work (6bis.6).
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q7 — Which Flipper protocol names map to the shipped encoders?
  Default: map case-insensitively `{NEC, NECext→NEC-ext, RC5, RC5X, SIRC/Sony→SIRC12, SIRC15, SIRC20}`; any other name is parsed and listed but shown as unsendable rather than rejecting the whole file.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).

FLOOR note: AC5 adds at least one test under `tools/dbt/tests` (the `tx_pin` bspgen/boardgen path), so `FLOOR=1095` in `.github/workflows/ci.yml:78` must be raised to the new count of pytest tests that run; the host C tests (AC6/AC7/AC8) are gated by `make -C tests/host test` (ci.yml:22-23), which has no numeric floor — they are enforced by being listed in `tests/host/Makefile` `TESTS`.
