# SPEC — SUBGHZ-04: Sub-GHz at Flipper / Bruce level on the T-Embed CC1101 (Read, Read RAW, Saved, Analyzer, Add Manually)

Status: APPROVED (orchestrator under the owner's autonomy mandate, 2026-12-19: every open-question default taken, except Q2 and Q3, which the owner answered the same day: no region lock, and a rolling-code RAW is sent after a warning and a confirmation)
Blocking questions: none
Files scope: specs/SPEC-subghz-04-*.md, sdk/radio/**, apps/user/subghz/**, apps/user/subghz_replay/**, apps/user/subghz_scan/**, profiles/t-embed-full/profile.yaml, kernel/duneos_kernel/src/drivers/ir/**, kernel/duneos_kernel/include/duneos/hal_ir.h, kernel/duneos_kernel/include/duneos/lirc_ioctl.h, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/src/fs_perm.c, arch/xtensa_esp32s3/hal/hal_ir.c, tools/duneos-bspgen.py, tools/dbt/boardgen.py, tools/dbt/libc_pure.yaml, tools/dbt/tests/**, tests/host/**, docs/adr/071-subghz-raw-capture.md, docs/adr/0NN-subghz-*.md, docs/adr/README.md, docs/adr/047-fs-read-and-device-bits-at-call-time.md, docs/dev/**, docs/user/**, sdk/input/include/duneos/input.h, kernel/duneos_kernel/src/supervisor_policy.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/include/duneos/supervisor_policy.h, ROADMAP.md, CHANGELOG.md, .github/workflows/ci.yml
Delivered when: the host and build gates pass for every slice, the headless T-Embed board checks of each slice (marked [board, headless]) pass before that slice merges (LEG-37: kernel/HAL change on a physical board), and the owner's bench session (BR1–BR8, one scripted session, see the board-run list) is recorded in ROADMAP §6. Slices 1–2 are usable alone, without the later slices.

## Context

Owner's verdict, 2026-12-19: today's apps "are not even proofs of concept — nothing can be recorded".

The rgkb index is up to date (not stale). There are no rgkb notes on this subject.

**What exists (main, `16e4ef32`)**
- `sdk/radio/libcc1101.c` / `cc1101.h`, the userspace chip driver (ADR 009).
  - Register access, reset, IDs, RSSI and frequency word.
  - `cc1101_config_rssi_scan`, `cc1101_measure`.
  - TX: `cc1101_config_tx(mod, power)` and `cc1101_transmit_raw()`.
  - RX: `cc1101_config_rx_async(preset, hz)` (demodulated data on GDO2) and `cc1101_force_gdo2`.
  - Host-tested by `tests/host/test_cc1101`.
- `sdk/radio/sub_file.c`, a Flipper `.sub` parser/serialiser.
  - RAW and Key headers.
  - Four presets mapped by name (`FuriHalSubGhzPresetOok270Async`, `…Ook650Async`, `…2FSKDev238Async`, `…2FSKDev476Async`).
  - `Bit:` and `Key:` are kept verbatim; `TE:` and `Version:` are ignored.
  - Serialises RAW only, 32 values per `RAW_Data` line. Host test `test_sub_file`.
- `sdk/radio/sub_capture.c`, which turns LIRC mode2 words into RAW samples.
  - Capped at `SUB_CAPTURE_MAX_SAMPLES` = 1024, magnitude clamped at 99999 µs.
  - Picks `raw_NNN.sub` names. Host test `test_sub_capture`.
- Kernel `/dev/lirc1` (`drivers/ir/drv_subghz_rx.c`, ADR 071).
  - An RMT receiver on `lora.gdo2_pin` (GPIO38), 1 µs ticks, receive only (`write()` gives `ENODEV`).
  - 256-word ring allocated at open.
  - A gap is bounded at 32767 µs.
- `apps/user/subghz_scan` (240 lines): RSSI bar sweep of 433.05–434.79 MHz only, cursor readout, BACK exits.
- `apps/user/subghz_replay` (771 lines).
  - Browses `/sd/subghz/*.sub` and shows frequency, preset and protocol.
  - Replays a RAW file once.
  - Records on 4 fixed frequencies (315 / 433.92 / 868.35 / 915) with 4 presets to `raw_NNN.sub`.
  - `selftest` argument.
  - Manifest: `permissions: 869`, `heap_size: 32768`.
- Board: `boards/lilygo-t-embed-cc1101/board.yaml:151-174` `lora:` block.
  - `spi_id: 2`, `cs_pin: 12`.
  - `gdo0_pin: 3`: the async-TX data line, also an ESP32-S3 strapping pin.
  - `gdo2_pin: 38`, `sw1_pin: 47`, `sw2_pin: 48`, `xosc_hz: 26000000`.
  - `rf_switch` levels for 315/433/868/915.
  - The board has 8 MB OPI PSRAM, and app data, heap and stack already live in PSRAM there (`docs/dev/psram-app-exec.md:15`).
  - It is the only in-tree board with a CC1101. The CardPuter is skipped by the `radio` capability.
- Board-run state (ROADMAP §6 row SUBGHZ-03, `ROADMAP.md:1765`).
  - SUBGHZ-03 AC12 headless passed: ten selftests `ok runs=20 matched=19`. AC10 (data ceiling) failed, then was addressed by `6b930ab0`.
  - Never run by a person: SUBGHZ-03 AC13 (UI record) and AC14 (own remote), SUBGHZ-02 AC11 (replay triggers the receiver), CC1101-01 AC12/AC13.

**Gap analysis: why nothing can be recorded, and what is broken.** Everything below is reasoned from the code and still to be confirmed on the board.

1. **The capture dies in noise before the remote is pressed.** With no carrier, the CC1101's async OOK output is slicer noise.
   - `drv_subghz_rx.c` signals readiness (semaphore, `select` notify) only in `rx_isr_frame_end`, which RMT calls after 32 ms of idle. That never happens in continuous noise.
   - So the app's `select` wakes only on its 200 ms timeout (`POLL_SLICE_MS`).
   - The 256-word ring (`CAPTURE_RING_WORDS`) fills in a few ms of noise.
   - `ir_mode2.c` `push()` then latches `dropping` until the next frame end, which never comes in noise.
   - `sub_cap_feed` ends the capture at the first `LIRC_MODE2_OVERFLOW`.
   - Result: "(overrun)" with a few hundred noise samples, saved before any real signal.
   - The headless selftest could not see this: it forces GDO2 slowly through IOCFG2 (20 toggles, 2–20 ms halves), not from RF.
2. **No squelch or RSSI threshold** (ADR 071, "No squelch"). Even a capture without overrun is mostly noise.
3. **The capacity is far below a real recording.**
   - 1024 samples and an 8192-byte text buffer (`SUB_TEXT_MAX`).
   - Flipper RAW files of one remote press commonly hold several thousand values. `sub_parse` returns `-E2BIG`, or `read_path` rejects the file, so most real `.sub` files show "unreadable".
4. **TX timing comes from a userspace task.** `cc1101_transmit_raw` toggles GDO0 with one `/dev/gpiochip0` ioctl per edge, then `usleep()`.
   - `duneos_usleep` → `clock_wait` (`symbols.c:203-263`) loops over ESP-IDF `usleep`, which uses `vTaskDelay` ticks (1 ms at `CONFIG_FREERTOS_HZ=1000`) for waits of 1 ms or more.
   - Long gaps therefore round to ticks, every edge pays the syscall overhead, and preemption adds jitter.
   - ADR 071 already names "replay transmit onto the RMT" as a follow-up.
5. **2-FSK TX uses the wrong deviation for 2FSK238.** `cc1101_config_tx` takes a modulation, not a preset, and always writes `DEVIATN 0x47` (47.6 kHz) for 2-FSK.
6. **The presets are not Flipper's register sets.**
   - `cc1101_config_rx_async` writes 8–11 registers of its own choosing (for example `PKTCTRL0 0x30`, a ~5 kBaud DRATE).
   - It does not load the full preset tables Flipper uses on the same chip.
   - `Preset: FuriHalSubGhzPresetCustom` with `Custom_preset_data` is refused (`-ENOTSUP`), although those are CC1101 register pairs this chip can load.
7. **No protocol decoding.** Read (decode) and Key-file transmit are both absent. Key files are display-only (SUBGHZ-02 Q1).
8. **No region limit.** Transmit is allowed on any frequency the chip reaches (`cc1101_freq_word` bands only), 915 MHz included. Recording offers 4 fixed frequencies and no free entry.
9. **The Saved list is minimal.** No rename, delete or info, no sort, at most 64 entries (`MAX_FILES`). There is also a real bug: names of 48 characters or more are truncated by `snprintf(s_names[i], NAME_LEN, …)`, so opening them opens a different path and fails.
10. **The analyzer covers one band only.** `subghz_scan` sweeps 433.05–434.79 MHz with a ~58 kHz filter. There is no strongest-frequency analyzer over a frequency list, no hopping, and no way to hand the found frequency to Read.
11. **The file write path looks correct.** `/sd/subghz` is created, FS_WRITE is in `permissions: 869`, and FatFS long file names are on (`sdkconfig.defaults:38-40`). Writing happens after RX stops (ADR 071), and the owner's failure is upstream of it (points 1–2).

**Constraints**
- ADR 001 (`int` 0 / -errno), ADR 009, ADR 019, ADR 047.
- CLAUDE.md driver recipe: an `fs_perm` row, an ADR 047 row, a `test_dev_nodes` row.
- `DUNEOS_ABI_VERSION` is unchanged unless an exported symbol or ABI struct changes.
- Apps stay statically linked (no shared SDK libraries).
- LEG-38: tests read only tracked files.
- LICENSE is LGPL-3.0: Flipper firmware is GPL-3.0, so register tables and timings are re-entered as hardware facts, never as copied code.

## Scope

1. **Reliable capture (kernel + SDK).**
   - `/dev/lirc1` wakes readers while a frame is still in progress, not only at its end.
   - It keeps capturing through ring pressure: an overflow marks a gap and capture resumes once the reader drains, rather than latching until silence.
   - The ring is sized so a reader draining every ≤ 20 ms loses nothing in board noise.
   - `/dev/lirc0` behaviour is unchanged.
2. **RMT transmit.** Sub-GHz transmit runs on an RMT TX channel on `lora.gdo0_pin`, with no carrier, 1 µs ticks, and sample arrays longer than one RMT buffer. Through which node is Q5; the default is `write()` on `/dev/lirc1`. `cc1101_transmit_raw`'s userspace toggling is removed or kept only as a fallback (Q5).
3. **Flipper presets.**
   - The four presets load the full CC1101 register sets and PATABLE Flipper documents for its async presets, RX and TX alike.
   - The 2-FSK deviation follows the preset.
   - `FuriHalSubGhzPresetCustom` files load their `Custom_preset_data` register pairs, restricted to configuration registers 0x00–0x2E, followed by 8 PATABLE bytes.
4. **Full `.sub` format (`sub_file`).**
   - RAW and Key files are parsed and serialised in Flipper's documented format: `Filetype`, `Version: 1`, `Frequency`, `Preset`, optional `Custom_preset_module`/`Custom_preset_data`, `Protocol`, then either `Bit`/`Key`/`TE` or `RAW_Data` lines of at most 512 non-zero interleaved values.
   - Sample count is bounded by the caller's buffer, not by 1024.
   - Parsing works on a file larger than any fixed text buffer (line-oriented or chunked reading).
5. **Decoders and encoders (`sdk/radio`, pure C, host-tested).**
   - Decoders for the static protocols Princeton, CAME, Nice FLO, Linear, GateTX and Holtek (with their usual bit lengths). Each produces protocol, bit count, key and TE.
   - Encoders for the same set produce timing arrays from a Key file.
   - KeeLoq is **recognition only**: a frame is labelled "KeeLoq (rolling code)" and shown with no decryption, no encoder and no transmit.
   - The decoders operate on the same signed-µs sample arrays as RAW.
6. **RSSI threshold for Read RAW.** Recording keeps samples only while measured RSSI is at or above a user threshold, plus a hold time. A pure gating function decides from an RSSI timeline and the sample durations.
7. **No region lock (owner decision, Q2).** Transmit is allowed on every frequency the CC1101 can tune (the chip bands of `cc1101_freq_word`); compliance with local radio rules is the user's responsibility, stated once in the user documentation. A frequency outside the chip bands is `-EINVAL` and nothing is sent. The app shows the frequency before it sends. There is no region table, no "choose a region first" rule and no region Settings item.
8. **Frequency handling.** A frequency list (Flipper's default list as the shipped default), free frequency entry in kHz steps inside the chip bands, and a hopper list for Read.
9. **App(s)** (Q6, default: one app `subghz` replacing `subghz_replay` and `subghz_scan`). Intents only (rotary + buttons, ADR 042). Menu:
   - **Read**: decode live, with optional hopping; Save a decoded key as a Key file.
   - **Read RAW**: frequency, preset, RSSI threshold, a live RSSI and sample counter; REC / stop / Save / discard.
   - **Saved**: sorted list; Send (frequency shown before sending), Rename, Delete (with confirm), Info (all fields, sample count, duration).
   - **Frequency Analyzer**: the strongest frequency over the list, with RSSI and a hold time; "use in Read / Read RAW".
   - **Spectrum** (Bruce-style): the existing RSSI sweep over a selectable span.
   - **Add Manually**: static protocols only; pick protocol, frequency and key value, then save a Key file.
   - **Settings**: TX power, default preset.
   - Save names are edited with `sdk/ui/ui_text_entry.c` + `ui_vkbd.c`. Default name: `<Protocol>_<NNN>` or `RAW_<NNN>`. Characters `[A-Za-z0-9_-]`, at most 40, saved as `/sd/subghz/<name>.sub`. A name in use is refused, never overwritten silently.
10. **Docs**: an ADR (the capture and TX amendment to ADR 071), `docs/user/` page "Sub-GHz", `docs/dev/the-sdk.md` radio section, ROADMAP 6bis.1, CHANGELOG.

## Acceptance criteria

Host gates: `make -C tests/host test` and `python3 tools/dbt.py test` pass, and each new suite is in the `tests/host/Makefile` `TESTS` list with the CI `FLOOR` raised to match. Build gates: `python3 tools/dbt.py flash kernel --build-only` passes with no new warning on `lilygo-t-embed-cc1101` and `m5stack-cardputer`, and `python3 tools/dbt.py buildall` passes.

**Format (`tests/host/test_sub_file`, fixtures under `tests/host/fixtures/subghz/`, tracked, hand-written from Flipper's public `.sub` format documentation)**
- [ ] AC1 — The fixtures cover RAW OOK650, RAW 2FSK476, a RAW file of more than 4000 samples spread over lines of 512 values, a Custom-preset RAW, and a Key file (Princeton 24-bit with `TE`). For each, `sub_parse` returns 0 with field-by-field expected values (frequency, preset or custom register bytes, protocol, bit, key bytes, TE, sample count, first and last 8 samples).
- [ ] AC2 — Round trip: for each fixture, parse → serialise → parse gives an identical structure. Serialising the canonical fixtures (RAW OOK650, Key Princeton) reproduces their bytes exactly (LF endings, Flipper field order, at most 512 values per `RAW_Data` line).
- [ ] AC3 — Errors:
  - missing Filetype, a zero value, or a non-integer token → `-EINVAL`;
  - more samples than the buffer → `-E2BIG`;
  - a custom register address above 0x2E → `-EINVAL`;
  - an unknown preset name → `-ENOTSUP`.
  - Asserted table-driven.
- [ ] AC4 — A file larger than 64 KiB parses through the chunked reader with a working buffer of at most 2 KiB. The test asserts the sample count and that no read goes past the buffer.

**Presets (`tests/host/test_cc1101`)**
- [ ] AC5 — For each of the four presets, RX config and TX config write, through the fake transport, the register/value pairs and PATABLE of the corresponding Flipper async preset. The expected tables are in the test with a comment citing their source.
- [ ] AC6 — TX with 2FSK238 writes the 2FSK238 deviation and TX with 2FSK476 writes the 2FSK476 one. A Custom preset writes exactly its pairs and its PATABLE.

**Decoders and encoders (`tests/host/test_sub_decode`, `tests/host/test_sub_encode`)**
- [ ] AC7 — For each static protocol in Scope 5, a hand-made RAW fixture of at least 3 repeated frames decodes to the expected protocol, bit count and key. This also holds with ±20% timing jitter and with 200 random noise samples before and after.
- [ ] AC8 — Encode → decode round trip for each static protocol, for at least 3 key values per bit length, returns the same key and bit count.
- [ ] AC9 — A KeeLoq-shaped fixture is labelled rolling code, and a RAW capture in which it is found carries `rolling_code = true`, which the app uses to show one sentence of risk (a replay usually does nothing and can desynchronise the original remote from its receiver) and to ask for a confirmation before sending. Transmit is allowed (Q3, owner decision). Slice 2 delivers the recogniser (`sub_is_rolling_code`) and the warning; there is no encoder in slices 1-2 (it is slice 4), so nothing returns `-EPERM`.
- [ ] AC10 — A pure-noise fixture (2000 random samples) decodes to nothing (no false positive).

**Capture policy and gating (`tests/host/test_ir_mode2`, `tests/host/test_sub_capture`)**
- [ ] AC11 — The `/dev/lirc1` ring policy, host-tested, has three properties:
  - an overflow inserts one gap marker and samples resume once the reader frees space, with no frame end needed;
  - a "data available" event is raised once the ring holds at least the wake threshold, mid-frame;
  - the existing `/dev/lirc0` cases of `test_ir_mode2` pass unchanged.
- [ ] AC12 — Through the RSSI gate, with a synthetic RSSI timeline (below / above / below) and a sample stream, only the samples inside "above + hold" are kept and the result starts with a positive value.
- [ ] AC13 — The capture converter accepts a caller buffer of at least 16384 samples, and that cap is reported as full rather than overrun.

**Frequency, names (`tests/host/test_cc1101`, `tests/host/test_sub_region`)**
- [ ] AC14 — A frequency outside the chip bands (300-348, 387-464, 779-928 MHz) returns `-EINVAL` and writes nothing; the edges of each band are tested (`test_cc1101`). There is no region table.
- [ ] AC15 — Name validation accepts `[A-Za-z0-9_-]{1,40}`, rejects anything else and a name already in use, and the default-name picker returns the lowest free `<Proto>_NNN`.

**Kernel / build**
- [ ] AC16 — If a new node or a TX mode is added, its `fs_perm` row, ADR 047 table row and `test_dev_nodes` row exist (`tools/dbt/tests/test_devfs_rows.py` passes). `DUNEOS_ABI_VERSION` is unchanged (`git diff` of `abi.h` is empty) unless the ADR justifies a bump.
- [ ] AC17 — Host-tested RMT TX symbol packing: N samples (N greater than one RMT buffer) produce the full sequence, in order, with durations ≥ 32768 µs split rather than clamped.
- [ ] AC18 — The CardPuter kernel image does not contain the sub-GHz driver: no `drv_subghz` symbol in its ELF (`nm`). The `subghz` app is skipped there by capability.
- [ ] AC19 — `dbt system size` passes `boards/lilygo-t-embed-cc1101/ram_budget.yaml`. `launch mem` of `subghz` reports its data, heap and stack in PSRAM, and internal RAM drops by at most the ring size during capture.

**[board, headless] on the T-Embed over `usb_shell`, no person needed**
- [ ] AC20 — `run subghz selftest` (the SUBGHZ-03 GDO2 check, ported) prints `ok` ten times.
- [ ] AC21 — `run subghz noisetest`: 10 s of RX at 433.92 MHz OOK650, no signal, the app draining. It reports `overflows=0` and an edge rate. `free` returns to within 1 KiB of its value before, with no watchdog, canary or `alloc failed` line.
- [ ] AC22 — `run subghz txtest`: a blocking transmit of 5000 samples (sum S µs), at the lowest PATABLE power and on an allowed frequency, finishes in S ± 1%. A transmit on a frequency outside the chip bands returns `-EINVAL` with nothing sent.

**Board-run list (owner, one scripted bench session, 433.92 MHz remote)**
- [ ] BR1 — Read RAW, threshold at default: press the remote → the saved file holds the bursts with no long noise tail. Its `RAW_Data` starts positive.
- [ ] BR2 — Read: the remote is decoded (protocol, bits, key) if it uses a supported static protocol. A rolling-code remote shows "rolling code" with no Send.
- [ ] BR3 — The BR1 capture, replayed from Saved, triggers the remote's own receiver (static-code remote only).
- [ ] BR4 — The BR2 Key file, sent from Saved, triggers the same receiver.
- [ ] BR5 — Frequency Analyzer shows a frequency within ±100 kHz of 433.92 MHz while the remote is held.
- [ ] BR6 — Rename, Delete and Info on a saved file. The file then opens on a PC from the SD card with the new name.
- [ ] BR7 — A file produced on a Flipper Zero, or downloaded from a public `.sub` collection, opens and shows its fields. If it is static and inside the region's bands, it sends.
- [ ] BR8 — The BR1 capture is committed as `tests/host/fixtures/subghz/owner_remote.sub` and decoded by `test_sub_decode` (only if BR2 found a static protocol).

## Out of scope

- Jamming, continuous or looping transmit, brute-force or code sweeping.
- Any rolling-code generation, decryption, emulation or attack, KeeLoq included. (Replaying a captured rolling-code RAW is allowed after a warning, Q3.)
- Any feature built to defeat a named security product.
- Region locks or any other limit on transmit frequency beyond the chip's own bands (Q2, owner decision).
- LoRa / Meshtastic (the CC1101 cannot do them; `lora:` is a historical key name).
- New boards: no `board.yaml` is added for an external CC1101 on the CardPuter (Q7).
- bspgen-generated files (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`) are never edited by hand.
- Shared or dynamically linked SDK libraries.
- The `/dev/lirc0` infrared contract.
- Streaming capture to the SD card while recording (Q8 default: in-memory, in PSRAM).
- Weather-station and other sensor protocols, and decoders beyond the list in Scope 5: these are follow-ups.

## Risks

- **LEG-37.** Kernel and HAL changes (RMT TX channel, ISR wake policy) on the T-Embed must run on that board before merge. Watch the boot stack and ISR load in noise (one interrupt per RMT half-buffer).
- **RMT channels.** The ESP32-S3 has 4 TX and 4 RX channels. IR RX, IR TX, sub-GHz RX and sub-GHz TX fit, but the TX instance must be claimed at open/write, never at boot.
- **GPIO3 is a strapping pin.** RMT TX must leave it low or high-Z when idle, and the board must keep booting (3 cold boots in the slice-2 run).
- **Internal RAM.** The kernel ring and RMT symbol buffers are internal (DMA-free RMT memory plus the ring). Bound them and keep the app buffers in PSRAM (no-PSRAM boards are not targeted; CardPuter is skipped).
- **Shared SPI bus.** CC1101, SD and panel share one bus. RSSI polling during RX competes with screen redraws; the gate (AC12) must tolerate missed RSSI polls.
- **Licence.** Flipper is GPL-3.0 and DuneOS is LGPL-3.0. Preset tables and protocol timings are re-entered as facts with a cited source; no Flipper source is copied.
- **False decodes in noise** (AC10), and Flipper-file compatibility drift (AC1/AC2 pin the format).
- **Legal.** TX power and band rules vary by country; there is no region lock (owner decision). The operator stays responsible, the documentation says so, and the app shows the frequency before sending.
- **The owner's remote may be rolling-code.** BR3/BR4/BR8 then cannot pass, and need a static-code remote with its receiver (Q9).
- **Retiring `subghz_replay` / `subghz_scan`.** References are in `profiles/t-embed-full/profile.yaml`, `tools/dbt/tests/test_gfx_apps_flush.py`, `sdk/input/include/duneos/input.h:32`, docs and icons. Fix every one in the same change (CLAUDE.md, "correct a wrong claim everywhere").

## Slicing (each slice merges and is usable on its own)

1. **S1 — Recording works.** Kernel wake and overflow policy plus ring size (AC11, AC21), RSSI gate (AC12), larger capture buffer (AC13), chunked parser and full format (AC1–AC4). `subghz_replay` gets a threshold and a free frequency. Outcome: the owner records his remote (BR1).
2. **S2 — Faithful replay.** RMT TX node (AC17, AC22), Flipper presets and Custom (AC5, AC6), the chip-band check (AC14), the rolling-code warning. Outcome: BR3, BR7.
3. **S3 — The unified `subghz` app.** Menu, Saved (rename / delete / info, name entry, AC15), Frequency Analyzer, Spectrum, hopping. Retires the two apps. Outcome: BR5, BR6.
4. **S4 — Read and Add Manually.** Decoders and encoders (AC7–AC10), Key-file send, KeeLoq recognition. Outcome: BR2, BR4, BR8.

## Open questions

- Q1 — The ID: the PO asked for SUBGHZ-02, but it is taken (DELIVERED spec), and SUBGHZ-03 is taken too. Options: SUBGHZ-04, or rename the old ones.
  Default: SUBGHZ-04, `specs/SPEC-subghz-04-flipper-parity.md`. History stays intact.
- Q2 — Region: **answered by the owner, 2026-12-19: no region lock.** Transmit is allowed on every frequency the chip tunes; compliance is the user's responsibility. (Replaces the region table, the first-run region question and the Settings item.)
- Q3 — Rolling-code RAW: **answered by the owner, 2026-12-19: not refused.** A capture in which a rolling-code protocol is recognised is flagged; before sending it the app shows one sentence explaining the risk and asks for confirmation. Recognition label only: no decryption, no encoder, no Key file, no code generation or guessing.
- Q4 — How much is shown for KeeLoq: a label only, or the fixed part as well?
  Default: label "KeeLoq (rolling code)", bit count and duration only. Nothing is saved as a Key file.
- Q5 — TX interface. Options: (a) `write()` on `/dev/lirc1` with carrier 0, `LIRC_CAN_SEND_PULSE` added (an ADR 071 amendment); (b) a new `/dev/lirc2` node, TX only; (c) keep userspace toggling.
  Default: (a). It is the same pin family, the existing LIRC write semantics and the existing `lirc<N>` permission row. `cc1101_transmit_raw` keeps the userspace path only for a transport without the node.
- Q6 — One app or several.
  Default: one app `subghz`, which mirrors Flipper's single Sub-GHz app and keeps a single PSRAM buffer and a single radio owner. `subghz_replay` and `subghz_scan` are removed in S3; until then S1/S2 land in `subghz_replay`.
- Q7 — Other CC1101 boards (for example an external module on the CardPuter, as Bruce supports).
  Default: the code stays board-agnostic (capability `radio: cc1101` plus `gdo0_pin`/`gdo2_pin`), but only the T-Embed is validated. A new board is its own spec. No-PSRAM boards are not targeted.
- Q8 — Capture storage: an in-memory buffer or streaming to SD.
  Default: in memory, in PSRAM, 16384 samples (64 KiB, with `heap_size` raised to match). The file is written after stop, as in ADR 071 (shared SPI bus).
- Q9 — The bench: is the owner's 433 MHz remote a static-code one, and is its receiver available to prove replay?
  Default: assume a cheap static-code remote with its receiver (socket, doorbell, relay). If it turns out to be rolling-code, BR3/BR4/BR8 are marked not applicable and a static-code remote is sourced.
- Q10 — Frequency list and hopper list contents.
  Default: Flipper's published default lists, filtered to the chip bands and stored as a tracked text table in the SDK. The user cannot edit them in this spec.
- Q11 — Transmit repeats: Flipper sends repeatedly while the button is held.
  Default: one press = one transmission of the file (RAW) or 5 frame repeats (Key file). Holding the button does not loop (no continuous transmit, see Out of scope).
