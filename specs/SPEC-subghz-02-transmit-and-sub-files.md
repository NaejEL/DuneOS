Status: DELIVERED
Blocking questions: none
Files scope: sdk/radio/libcc1101.c, sdk/radio/include/duneos/cc1101.h, sdk/radio/sub_file.c, sdk/radio/include/duneos/sub_file.h, apps/user/subghz_replay/**, tests/host/test_sub_file.c, tests/host/test_cc1101.c, tests/host/Makefile, .github/workflows/ci.yml, ROADMAP.md, specs/SPEC-subghz-02-transmit-and-sub-files.md
Depends on: SPEC-cc1101-01-subghz-scan
Priority: 2

# SPEC — SUBGHZ-02: sub-GHz transmit and Flipper `.sub` capture/replay (CC1101, T-Embed)
## Context

CC1101-01 shipped a **receive-only** sub-GHz stack on the LilyGO T-Embed CC1101; SUBGHZ-02 builds strictly on it and must not duplicate it. What exists today in the fresh `origin/main` worktree:

- **Userspace CC1101 library** `sdk/radio/libcc1101.c` + `sdk/radio/include/duneos/cc1101.h`. Two layers over an injected `cc1101_transport_t` (host-testable) and a production transport (`cc1101_open`, `/dev/spi-N` + `/dev/gpiochip0`). It is **receive-only by construction**: header lines 21-22 ("Receive only. There is no transmit strobe, no TX FIFO access and no GDO interrupt path"); `libcc1101.c:31` notes PATABLE (0x3E) and TX FIFO (0x3F) are deliberately not written; the strobe whitelist (`cc1101.h:46-52`, `cc1101_strobe` at `cc1101.h:117`, `libcc1101.c:77`) **refuses the transmit strobe**. Provides: register/burst/status access, `cc1101_reset`, `cc1101_read_ids`, RSSI with errata sync, `cc1101_freq_word` with the chip band check (300-348 / 387-464 / 779-928 MHz, `cc1101.h:137`), `cc1101_set_freq`, `cc1101_config_rssi_scan`, `cc1101_measure`. IOCFG0/GDO0 is left at reset and flagged as "an ESP32-S3 strapping pin on the T-Embed" (`cc1101.h:150-151`).
- **App** `apps/user/subghz_scan/` — register-polling RSSI sweep of the 433 MHz ISM band, "No GDO interrupt, no capture, nothing ever transmitted" (`subghz_scan.c:1-8`). `duneos.yaml`: `permissions: 805`, `heap_size: 4096` (spawned), `requires: {radio: cc1101}`, `capabilities: [display, radio]`, `category: radio`, intents-only input.
- **Capability** `radio` in `tools/dbt/capabilities.py:212` — `board_key: ["lora","type"]`, links `{sdk}/radio/lib{driver}.c`. A board with no `lora:` section (the CardPuter — ESP32-S3FN8, no CC1101) is skipped at build time.
- **Board wiring** `boards/lilygo-t-embed-cc1101/board.yaml:117-140` `lora:` → `type: cc1101`, `spi_id: 2`, `cs_pin: 12`, `gdo0_pin: 3`, `gdo2_pin: 38`, `sw1_pin: 47`, `sw2_pin: 48`, `pwr_enable_pin: 15`, `xosc_hz: 26000000`, and the per-band `rf_switch` table (315/433/868/915).
- **Host test** `tests/host/test_cc1101.c` (Makefile:179), driven through a fake transport.
- **ROADMAP 6bis.1** (`ROADMAP.md:1386-1398`) names the remaining work: "capture storage, replay, the GDO interrupt path, and the hardware run". The GDO async path "overlaps Phase 31's input-ISR work".

**Honesty note (belongs in the app and in Out of scope):** the CC1101 is an **OOK / 2-FSK / GFSK** transceiver over the chip's 300-928 MHz region. It is **not a LoRa radio and not Meshtastic-capable** — the `board.yaml` section is called `lora:` for historical reasons only (`capabilities.py:213`). SUBGHZ-02 adds OOK/2-FSK raw transmit; it adds no LoRa and no mesh.

**Legitimacy framing:** this is the user's own Flipper/Bruce-class multitool OS. Scope is **general one-shot capture/replay of a signal the operator themselves captured**. No specialization toward defeating a named security product, no jamming, no continuous/looping transmit. Region and frequency legality is the operator's responsibility; the app surfaces the frequency it will transmit on and leaves authorisation to the user.

## Scope

1. Extend `sdk/radio/libcc1101.c` / `cc1101.h` with a **transmit path** reusing the existing transport split: widen the strobe whitelist to the TX subset (STX/SFTX/SIDLE), add TX-FIFO and PATABLE writes, add an OOK/2-FSK **async raw-timing transmit** that plays an array of signed microsecond durations by driving the modulator input, and a TX register-config function. All framing/encoding logic stays over `cc1101_transport_t` so it is host-tested the way RX already is. The default production mechanism is CC1101 **async TX mode** with the MCU toggling the data line via `/dev/gpiochip0` and a microsecond busy-wait (see Q3).
2. A **pure, host-testable `.sub` reader/writer** (`sdk/radio/sub_file.c` + `include/duneos/sub_file.h`, C17 + libc only, ADR 001 errno) for the Flipper SubGhz format: parse `Filetype: Flipper SubGhz RAW File` / `Flipper SubGhz Key File`, `Version:`, `Frequency:`, `Preset:` (OOK650/2FSK presets), `Protocol:`, and one-or-more `RAW_Data:` lines of signed durations into a timing-sample array; serialize a timing array + metadata back to canonical `.sub` text (round-trippable). Host tests construct the text they assert against in-memory (LEG-38 — no reading of fixtures, no gitignored artefacts).
3. A new app **`apps/user/subghz_replay/`** (PO-preferred clean separate app, not an extension of `subghz_scan`): browse `.sub` files on the SD card, show frequency / preset / protocol for the selection, and **replay the selected RAW capture once**. Spawned, intents-only, side-loaded (in no profile), reusing libgfx / libui / libinput like `subghz_scan` and `ir_read` do. Build-gated on the `radio` capability (skipped on the CardPuter).
4. Register the new host test in `tests/host/Makefile` (`TESTS`) and raise the CI count floor.

## Acceptance criteria

- [ ] AC1 — `sdk/radio/include/duneos/sub_file.h` and `sdk/radio/sub_file.c` exist, C17 + libc only (no ESP-IDF, no FreeRTOS, no fd). Verified: `tests/host/test_sub_file.c` compiles and links against `sub_file.c` alone under the host Makefile with the same `-Werror` flags as the other `sdk/` host tests.
- [ ] AC2 — Parsing a well-formed `Flipper SubGhz RAW File` text (constructed in the test) yields: the `Frequency` value in Hz, a preset identifier, `Protocol: RAW`, and the exact ordered sequence of signed durations from all `RAW_Data:` lines concatenated. Verified by `test_sub_file.c` asserting field-by-field and sample-by-sample.
- [ ] AC3 — Round-trip: serializing a timing array + metadata and re-parsing the result returns an equal structure (same frequency, preset, protocol, and identical sample sequence). Verified in `test_sub_file.c`.
- [ ] AC4 — Malformed inputs return `-errno`, never crash or return success: missing/unknown `Filetype` → `-EINVAL`; frequency outside the CC1101 bands (checked via the existing `cc1101_freq_word`) → `-EINVAL`; unknown `Preset` → `-ENOTSUP`; a `RAW_Data` token that is not a signed integer → `-EINVAL`. Verified by table-driven cases in `test_sub_file.c`.
- [ ] AC5 — A `Flipper SubGhz Key File` header (static protocol, e.g. `Protocol: Princeton` + `Bit:` + `Key:`) parses to its metadata with a flag reporting it is not replayable by this spec (see Q1); the parser does not error on it. Verified in `test_sub_file.c`.
- [ ] AC6 — `cc1101_strobe()` now accepts the TX strobes (STX, SFTX) in addition to the RX subset and still refuses everything else. Verified by extending `tests/host/test_cc1101.c` with a fake transport asserting accepted vs `-EINVAL` strobes.
- [ ] AC7 — The new TX config + raw-transmit functions, driven through the fake `cc1101_transport_t`, emit the expected register writes (OOK/2-FSK async mode, PATABLE power byte) and the expected modulator toggle sequence / FIFO bytes for a given input timing array. Verified at transport level in `test_cc1101.c` (no hardware).
- [ ] AC8 — `cc1101.h` documents that the library remains ADR-009 userspace and that transmit adds no kernel symbol and no ABI struct; `abi.h` `DUNEOS_ABI_VERSION` is unchanged (see Q5). Verified: `git diff` touches no file under `kernel/` and does not change `DUNEOS_ABI_VERSION`.
- [ ] AC9 — `apps/user/subghz_replay/duneos.yaml` declares `requires: {radio: cc1101}`, `category: radio`, intents-only, spawned (`heap_size` set), side-loaded in no profile. Verified: `python tools/dbt.py build` of `subghz_replay` succeeds for `lilygo-t-embed-cc1101`, and the app is absent from a CardPuter build because the `radio` capability is unmet (capability-skip, same mechanism as `subghz_scan`).
- [ ] AC10 — Launched on the T-Embed image, the app lists `.sub` files found under the configured SD directory and displays the selected file's frequency / preset / protocol; BACK exits. Verified by the host-side model portion (file-list + metadata-format logic factored into `sub_file.c` and asserted in `test_sub_file.c`); the on-screen behaviour itself is AC11.
- [ ] AC11 — [post-merge, hardware, LEG-37] On the T-Embed: selecting a RAW `.sub` captured from the operator's own remote and pressing the transmit intent reproduces the signal once (the original receiver responds), on the frequency shown; the app transmits exactly once per activation and returns to the browser. Explicitly not run in CI.
- [ ] AC12 — `tests/host/test_sub_file.c` is listed in `tests/host/Makefile` `TESTS`, and `.github/workflows/ci.yml` `FLOOR` is raised to match the new post-change `ran` count (currently `FLOOR=1095`, `ci.yml:78`). Verified: `make -C tests/host test` runs it and the CI floor step passes.
- [ ] AC13 — `ROADMAP.md` 6bis.1 is updated to record SUBGHZ-02 (replay + `.sub` reader/writer + TX library shipped; capture and hardware AC11 state) without marking the hardware item done.

## Out of scope

- LoRa and Meshtastic — the CC1101 cannot do them; the `lora:` YAML key is historical naming only.
- Jamming, continuous/looping transmit, brute-force/de-Bruijn code sweeping, and any feature framed around defeating a specific security system. One-shot replay of an operator-captured signal only.
- Transmitting decoded **static-protocol Key files** (Princeton/CAME/NICE encoders) — parsed and displayed, not keyed out (see Q1).
- **Capture-to-file on hardware** via a GDO interrupt path — that path is unbuilt (ROADMAP 6bis.1, "overlaps Phase 31's input-ISR work"); the `.sub` *writer* is delivered and round-trip tested so a later capture app can use it, but no RX capture mechanism is added here (see Q2).
- Any kernel driver change, bspgen-generated file edit, or `board.yaml` rewiring — the TX library reuses the existing `/dev/spi-1` and `/dev/gpiochip0` and the already-declared `gdo0_pin`/`pwr_enable_pin`/`rf_switch`.
- The CardPuter — no CC1101, capability-skipped.

## Risks

- **GDO0 is GPIO3, an ESP32-S3 strapping pin** (`cc1101.h:150`, `board.yaml:121`). Driving it as the async TX data line is fine at runtime but must not perturb boot; verify no regression to boot/strapping on the T-Embed (AC11 window).
- **Timing jitter on OOK replay**: toggling a GPIO from a FreeRTOS userspace task with `duneos_hal_delay_us` busy-wait is a hardware busy-wait with no OS yield (CLAUDE.md Hard-Won Lesson) and is subject to preemption; sub-remote-tolerance timing accuracy is the chief hardware unknown and only AC11 can settle it.
- **LEG-37**: TX changes what the T-Embed links and does; it must be run on that board before/soon after merge, and merge proceeds on green host CI with the board run waived then fixed (user autonomy policy).
- **CI count-floor (LEG-38 family)**: a new host test that is collected but never runs, or silently skipped, would pass green while proving nothing; AC12's floor bump and the Makefile registration are what keep it honest.
- **Memory**: the app is spawned with its own heap; the RAW timing array for a long capture must be bounded — a multi-kilobyte `.sub` is plausible. Size the parse buffer and app heap for the largest realistic capture and reject oversize files with `-errno` rather than overflowing (no PSRAM, ~50-80 KiB kernel heap).
- **Preset/modulation fidelity**: OOK650 vs 2FSK presets imply different CC1101 register sets; a wrong mapping transmits on the wrong modulation and silently fails to trigger the target. AC7 pins the register writes in host tests.

## Open questions

- Q1 — Static-protocol **Key file** transmit (Princeton/CAME/NICE/…): encode to timings and key them out, or parse+display only?
  Default: parse and display Key-file metadata, mark non-replayable, and replay **RAW files only** this spec. Encoders are a well-bounded follow-up and keep the TX surface to one path.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — **Capture-to-file**: include a best-effort capture now, or defer?
  Default: defer RX capture (needs the unbuilt GDO interrupt path, ROADMAP 6bis.1 / Phase 31). Ship the `.sub` *writer* and round-trip test it so the later capture app reuses it; the writer is also exercised by AC3.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Async TX mechanism: MCU toggles the CC1101 data line via `/dev/gpiochip0` (GDO0, `gdo0_pin: 3`) in async-serial mode, or packetised TX-FIFO mode?
  Default: GDO0 async-serial OOK driven from the app with microsecond busy-wait — it is the only mechanism that reproduces arbitrary RAW timings; FIFO packet mode cannot replay raw captures. Accept the jitter risk (AC11).
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — SD directory the app browses for `.sub` files.
  Default: `/sd/subghz` (mirrors Flipper's `/ext/subghz`); created on first use, no profile/image change.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Does TX require an ABI bump?
  Default: no. The CC1101 library is userspace-linked into the `.dap` (ADR 009), adds no exported kernel symbol and no ABI struct; `DUNEOS_ABI_VERSION` stays. Revisit only if a future capture path adds a kernel GPIO-ISR symbol.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — App name.
  Default: `apps/user/subghz_replay` (PO preference; leaves `subghz_scan` untouched as the RX-RSSI tool).
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).

---

Investigation notes for the caller: I read the actual CC1101-01 deliverables in the worktree (`sdk/radio/{libcc1101.c,include/duneos/cc1101.h}`, `apps/user/subghz_scan/`, `tools/dbt/capabilities.py:212`, `boards/lilygo-t-embed-cc1101/board.yaml:117-140`, `tests/host/test_cc1101.c`, `ROADMAP.md:1386-1398`). Confirmed: the library is RX-only (TX strobe/FIFO/GDO path all explicitly absent), no capture exists (RSSI register-polling only), no `.sub`/Flipper/SubGhz code exists anywhere in the tree (the `enc`/`re` host tests are rotary-encoder and regex, unrelated). rgkb index is in sync; it has no notes on CC1101/subghz. CI floor is `FLOOR=1095` at `.github/workflows/ci.yml:78`; host tests register in `tests/host/Makefile` `TESTS` (lines 9-17).
