# SPEC — SUBGHZ-03: record a sub-GHz RAW capture to a Flipper `.sub` file (CC1101, T-Embed)

Status: APPROVED (owner, 2026-12-18) — every open-question default taken
Blocking questions: none
Files scope: specs/SPEC-subghz-03-raw-capture.md, sdk/radio/**, apps/user/subghz_replay/**, kernel/duneos_kernel/src/drivers/ir/**, kernel/duneos_kernel/include/duneos/hal_ir.h, kernel/duneos_kernel/include/duneos/lirc_ioctl.h, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, arch/xtensa_esp32s3/hal/hal_ir.c, arch/xtensa_esp32s3/arch.cmake, tools/duneos-bspgen.py, tools/dbt/boardgen.py, tools/dbt/tests/**, tests/host/**, docs/adr/071-*.md, docs/adr/047-fs-read-and-device-bits-at-call-time.md, docs/adr/README.md, docs/dev/**, docs/user/**, ROADMAP.md, CHANGELOG.md, .github/workflows/ci.yml
Depends on: SUBGHZ-02 (delivered: TX path, `sub_file.c`, `subghz_replay`), IR-01/IR-02 (delivered: `hal_ir` RMT receiver, `ir_mode2`, `lirc_ioctl.h`), SD-CC1101-01 (merged #217: CC1101 and SD share one SPI bus in polling mode)
Delivered when: the host and build gates pass, and the headless T-Embed board run (AC12, AC13) passes before merge. A kernel and HAL change on a physical board falls under LEG-37. AC14 needs a person with a remote; it is recorded as a pending board run in ROADMAP §6 and does not gate delivery.

## Context

- ROADMAP §6bis.1 lists "RX capture-to-file" as the open part of the sub-GHz centrepiece. It assumed a GDO interrupt path (Phase 31). SUBGHZ-02 Q2 deferred capture and shipped `sub_serialize()` (`sdk/radio/include/duneos/sub_file.h`) "so the later capture app reuses it".
- T-Embed wiring (`boards/lilygo-t-embed-cc1101/board.yaml`, `lora:`): `gdo0_pin: 3` is the async-TX data line that libcc1101 drives (`cc1101.h:24-27`), and it is also an ESP32-S3 strapping pin. `gdo2_pin: 38` is declared, used by nothing, and no other section claims GPIO38. The CardPuter has no `lora:` section.
- The kernel already has an RMT pulse-capture path: `hal_ir.h` (`duneos_hal_ir_rx_start`, 1 MHz resolution, receive timeout capped at 32767 µs by `LIRC_DUNEOS_TIMEOUT_MAX_US`) and `drivers/ir/ir_mode2.c`. Its sample format is LIRC mode2 (`lirc_ioctl.h`, which already documents `/dev/lircN`). `fs_perm.c` maps any `lirc<N>` node to `DUNEOS_PERM_GPIO`. Today the HAL holds a single receiver ("One receiver and one transmitter exist at a time").
- `apps/user/subghz_replay`: `permissions: 805` (GPIO|SPI|FS_READ|INPUT|FB), `heap_size: 32768`, no `stack_size` (so `DUNEOS_APP_DEFAULT_STACK` 8192), static `s_samples[1024]` (`SUB_MAX_SAMPLES`) and `s_text[8192]` (`SUB_TEXT_MAX`). A build from 2026-12-12, before RAM-GC-01 and SDK-SLIM-01, measured `.text` 12490 B and `.bss` 16652 B; the largest stack frame is `app_main` at 688 B.
- Constraints: ADR 001 (`int`, 0 / -errno), ADR 009 (chip protocol stays in userspace; pin timing capture is hardware and belongs in the kernel), ADR 019 (Linux device semantics), ADR 047 + CLAUDE.md "Adding a new kernel driver" step 6 (every `/dev` node gets an `fs_perm` row, an ADR 047 table row and a `test_dev_nodes` row), `DUNEOS_ABI_VERSION` is 10.

## Scope

1. **Kernel, T-Embed only.** A second LIRC mode2 receive node, `/dev/lirc1`, fed by the RMT on the board's `lora.gdo2_pin`. It is receive only: `LIRC_GET_FEATURES` reports `LIRC_CAN_REC_MODE2` and `write()` returns `ENODEV`. It accepts `LIRC_SET_REC_TIMEOUT` and can be open at the same time as `/dev/lirc0`. bspgen emits the pin and the driver option only when `lora: {type: cc1101}` declares `gdo2_pin`.
2. **SDK, pure parts host-tested.** These live in `sdk/radio/`:
   - a libcc1101 function that configures async-serial RX with the demodulated data on GDO2, for the presets `sub_file` knows;
   - a GDO2 level-forcing helper for the self-test;
   - a pure mode2 → Flipper RAW sample converter, bounded at the replay limit;
   - a pure picker for the next free capture file name.
3. **App.** `subghz_replay` gains a record mode:
   - pick band and preset, VALIDATE starts recording, VALIDATE again stops and saves `/sd/subghz/raw_NNN.sub`, BACK discards;
   - the new file appears in the existing browser and can be replayed with the existing replay path;
   - a headless `selftest` argument.
4. ADR 071, docs, ROADMAP 6bis.1, CHANGELOG.

The app runs on the **T-Embed CC1101 only**. On the CardPuter the build is skipped by capability (`requires: {radio: cc1101}`), and the kernel image is unchanged there.

## Acceptance criteria

- [ ] AC1 — The host suite `tests/host/test_sub_capture` (in the `tests/host/Makefile` `TESTS` list and in CI) passes under `make -C tests/host test`. It asserts that the converter:
  - turns pulse words into positive µs and space words into negative µs;
  - merges two consecutive runs of the same sign;
  - drops a leading space, so a capture starts positive;
  - turns a `LIRC_MODE2_TIMEOUT` word into one space of its value;
  - stops on `LIRC_MODE2_OVERFLOW` and reports overflow;
  - stops at exactly 1024 samples (the `subghz_replay` replay bound) and reports full;
  - writes nothing past the caller's array.
- [ ] AC2 — The same suite checks the worst case. 1024 samples of the largest magnitude the converter can emit are serialised by `sub_serialize()` into at most 8192 bytes (`SUB_TEXT_MAX`). `sub_parse()` of that text returns 0, `is_raw` and `replayable` true, and the identical sample array.
- [ ] AC3 — The same suite checks the name picker. With `raw_000.sub` and `raw_002.sub` present, the next name is `raw_001.sub`. With all 1000 names taken, the picker returns `-ENOSPC`.
- [ ] AC4 — `tests/host/test_cc1101` gains fake-transport cases. The RX-async config for a 433.92 MHz OOK preset:
  - writes IOCFG2 = 0x0D (serial data output);
  - writes PKTCTRL0 with PKT_FORMAT (bits 5:4) = 3 (async serial);
  - writes MDMCFG2 with the OOK MOD_FORMAT;
  - writes FREQ2/1/0 equal to `cc1101_freq_word(433920000, xosc)`;
  - ends with an SRX strobe.
  An FSK preset selects 2-FSK. An unsupported preset returns `-EINVAL` with no register written. The GDO2 forcing helper writes only IOCFG2, with 0x2F (low) or 0x6F (high).
- [ ] AC5 — `tests/host/test_ir_mode2` gains a case running two converter instances on interleaved input: neither instance's output is affected by the other.
- [ ] AC6 — A new pytest under `tools/dbt/tests/` regenerates both boards into `tmp_path` with the `regenerated_root` fixture (LEG-38: no gitignored file is read).
  - T-Embed: the regenerated `board_config.h` defines the GDO2 receive pin as 38, and `sdkconfig.board` enables the new driver option.
  - CardPuter: neither appears.
  - A board yaml whose `lora:` has no `gdo2_pin` gets no driver option.
- [ ] AC7 — `lirc1` has three rows: the GPIO bit in `test_dev_nodes` (`tests/host/test_fs_perm.c`), a row in ADR 047's table, and a row in the devfs list that `tools/dbt/tests/test_devfs_rows.py` checks. Both tests pass.
- [ ] AC8 — `python3 tools/dbt.py flash kernel --build-only` passes for `lilygo-t-embed-cc1101` and `m5stack-cardputer` with no new warning.
  - `xtensa-esp32s3-elf-size -A` on the kernel ELF: on the T-Embed, `.data` + `.bss` grow by at most 1536 B against the origin/main base; on the CardPuter, `.data` + `.bss` are byte-identical to the base.
  - `DUNEOS_ABI_VERSION` stays 10.
  - `kernel/duneos_kernel/src/symbols.c` is unchanged.
  - The existing ioctl numbers in `lirc_ioctl.h` are unchanged.
- [ ] AC9 — `apps/user/subghz_replay/duneos.yaml` changes as follows:
  - `permissions: 869` (805 plus FS_WRITE 64);
  - `requires: {radio: cc1101}` and `category: radio` are kept;
  - `heap_size` is not increased (≤ 32768);
  - no `stack_size` is added.
  `python3 tools/dbt.py build` in the app succeeds for the T-Embed with no new warning, and the symbol check (`symcheck`) passes. For the CardPuter the build is skipped by capability. `tools/dbt/tests/test_pure_logic.py` and `test_bin_args_need_fs_read.py` pass.
- [ ] AC10 — RAM ceilings, T-Embed, read from the `launch mem: 'subghz_replay' …` klog line during AC12:
  - **exec ≤ 20480 B**;
  - **data ≤ 18432 B** (the capture reuses the existing `s_samples`/`s_text` buffers);
  - **stack ≤ 8192 B**, the stack `dbt build` computes (amended 2026-12-18: the board run measured 6880 B, and smaller is better; the 8192 B default was never the target);
  - **heap ≤ 32768 B**.
  In the T-Embed build's `.su` files, no function of the app or of the new SDK code uses more than 1024 B of stack.
- [ ] AC11 — The app reads the capture node and its configuration from `<duneos/board.h>` (generated by boardgen), not from literals. `python3 -m pytest tools/dbt/tests -q` stays green, including the magic-literal gate.
- [ ] AC12 — **Headless board run, T-Embed.** Use the release profile with `subghz_replay` deployed with `dbt deploy`, driven over `usb_shell` by a script, with no human present. `run subghz_replay selftest`:
  - configures RX at 433.92 MHz;
  - forces GDO2 to toggle 20 times at a half-period between 2 and 20 ms through IOCFG2, recording a monotonic timestamp at each toggle;
  - with `/dev/lirc0` also opened for reading at the same time, checks that both opens succeed;
  - writes `/sd/subghz/selftest.sub`, re-reads it with `sub_parse()`;
  - prints `selftest: ok runs=<n> matched=<m> file=/sd/subghz/selftest.sub` and exits 0.
  Pass condition: `matched ≥ 18` of 20, where a run matches when it lies within ±1000 µs of the matching timestamp difference. `cat /sd/subghz/selftest.sub` shows `Filetype: Flipper SubGhz RAW File`, `Frequency: 433920000` and at least one `RAW_Data:` line. Any failure prints `selftest: FAIL <reason>` and exits non-zero.
- [ ] AC13 — **Headless board run, T-Embed, stability (LEG-37).** Ten consecutive AC12 runs all print `ok`. `free` taken after the tenth is within 1 KiB of `free` taken before the first. `klog` shows no stack-canary, end-of-stack-watchpoint, `alloc failed` or task-watchdog line. The UI record path started and stopped once each way (VALIDATE/VALIDATE saves, VALIDATE/BACK discards) produces exactly one new `raw_NNN.sub`, and that file `sub_parse()`s with `replayable` true (checked by the selftest's parse helper or by `cat`).
- [ ] AC14 — *(Human, post-merge, not gating.)* On the T-Embed, record the operator's own 433.92 MHz remote, then replay the saved file from the browser: the original receiver responds once.
- [ ] AC15 — Documentation:
  - `docs/adr/071-*.md` exists with status Proposed and is indexed in `docs/adr/README.md`. It records the RMT-on-GDO2 decision, the node naming and the 32767 µs gap bound.
  - ROADMAP 6bis.1 records SUBGHZ-03 and its pending AC14 without marking the hardware item done.
  - `CHANGELOG.md` has an entry.
  - `docs/dev/` documents `/dev/lirc1`; `docs/user/` documents recording.
  - `tools/dbt/tests/test_wiki_is_product_docs.py` passes.
- [ ] AC16 — `python3 tools/dbt.py test` exits 0.

## Out of scope

- Moving replay TX from GPIO bit-banging to the RMT (a fidelity follow-up, see Q8).
- Decoding protocols (Princeton, CAME and others) into Key files.
- Squelch or RSSI-gated recording.
- Frequency analyser or auto-detect.
- Capture on any board other than the T-Embed.
- Jamming, continuous TX, brute force (SUBGHZ-02 framing kept).
- Any change to `DUNEOS_ABI_VERSION`, `symbols.c`, or bspgen-generated files by hand.
- `boards/*/board.yaml` (the pins are already declared).
- The NFC, audio-capture and IR-learning items.

## Risks

- **Interrupt load from noise.** With no signal, an OOK slicer toggles constantly: the RMT fills chunks and the 256-word ring overflows. The overflow word ends the capture and keeps it bounded (AC1). AC13 watches the task watchdog.
- **Shared SPI bus.** The CC1101 shares the bus with the SD card and display. SD-CC1101-01 makes its tenants poll the bus. The file is written after RX stops, never while recording. AC12 writes to SD on purpose.
- **Unverified pin.** GPIO38 = GDO2 has never been exercised. AC12 proves the pin mapping, not only the code.
- **LEG-37.** A kernel and HAL change on a physical board, plus new RMT channels: three of the ESP32-S3's eight (IR RX, IR TX, sub-GHz RX). It must run on the T-Embed before merge.
- **Gap fidelity.** Silences longer than 32767 µs become one 32767 µs space: replay timing between bursts is lower-bounded, not exact. ADR 071 states this.
- **Gates.** The magic-literal gate (MAGIC-01) may flag the new register values, as it did for IR-02. The new host suite must be added to the CI test-count floor.
- **RAM.** On the T-Embed the static kernel ring is about 1 KiB of internal RAM (AC8 bounds it). The CardPuter is untouched.

## Decided questions (owner took every default, 2026-12-18)

- Q1 — Node for the capture: `/dev/lirc1` (LIRC mode2, existing ioctls, existing `lirc<N>` → GPIO permission), or a new `/dev/subghz0` with its own semantics?
  Default: `/dev/lirc1`. It is the same pulse-length format, needs no new permission bit, and ADR 019 favours an existing Linux interface.
- Q2 — Extend `subghz_replay`, add a separate `subghz_read` app, or rename to `subghz`?
  Default: extend `subghz_replay` and keep its name. It reuses `s_samples`/`s_text`, so there is no new data RAM and no second SD binary; a rename is cheap later.
- Q3 — Gate recording on carrier sense or RSSI?
  Default: no squelch. Recording starts on VALIDATE, as Flipper RAW does, and records noise too.
- Q4 — Bands and presets offered?
  Default: the four `rf_switch` bands (315, 433.92, 868.35, 915 MHz) × the presets `sub_file` can replay. Initial selection is 433.92 MHz with Flipper `FuriHalSubGhzPresetOok650Async`.
- Q5 — Gaps longer than the RMT bound?
  Default: the receive timeout is set to 32767 µs, and a longer silence is recorded as one space of that length (documented in ADR 071).
- Q6 — Independent receivers, or `/dev/lirc1` returning `EBUSY` while `/dev/lirc0` receives?
  Default: independent receivers. The ESP32-S3 has four RMT RX channels, and AC12 opens both at once.
- Q7 — Capture length?
  Default: 1024 samples, the replay bound, so every capture is replayable without raising any buffer.
- Q8 — Move replay TX onto the RMT unmodulated output in the same cycle?
  Default: no. It is a separate follow-up that leaves this spec's RAM and risk unchanged.
- Q9 — Self-test as an app argument, or a separate `test_subghz_rx` app?
  Default: the app argument `selftest`. It needs no extra binary and tests the shipped app's own path.
- Q10 — Capture file naming?
  Default: `raw_NNN.sub`, the lowest free number from 000 to 999. The wall clock may be unset, so no timestamp names.
