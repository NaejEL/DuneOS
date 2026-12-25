# Roadmap — the pocket multitool and the app collection

Sections 6bis and 6ter (app layer) of the former single-file `ROADMAP.md`, moved verbatim by ROADMAP-SPLIT-01. The front page [`ROADMAP.md`](../../ROADMAP.md) links here.

## 6bis. The pocket multitool — Flipper-class firmware on the T-Embed 🟣 MILESTONE

**A goal spanning several phases, not one of them.** The T-Embed CC1101 carries far more
hardware than `board.yaml` declares, and the full inventory — taken from LilyGO's own
`docs/pinmap_cn.md`, which cross-checks the schematic against `examples/factory_test/
utilities.h` — is the backlog:

| Hardware | Real pins | Declared today |
| --- | --- | --- |
| CC1101 sub-GHz | SPI shared, CS 12, GDO0 3, GDO2 38, SW1 47, SW0 48 | `lora:` declared; userspace `sdk/radio/libcc1101.c` (receive, register polling) |
| PN532 NFC | I2C shared, IRQ 17, RST 45 | `rfid:` declared; userspace `sdk/nfc/libpn532.c` (UID read, status-byte polling) |
| IR | TX/EN GPIO2, RX GPIO1 | `ir:` (RX, GPIO1) declared; kernel `/dev/lirc0` (RMT, LIRC mode2) + userspace `sdk/ir/ir_decode.c`. TX/EN GPIO2 not declared (IR-02) |
| Digital mic (PDM) | DATA 42, CLK 39 | `audio.mic` declared and validated; no capture driver yet (AUDIO-04 (capture)) |
| Speaker (MAX98357A, I2S) | BCLK 46, LRCLK 40, DIN 7 | `audio.speaker` declared; kernel `/dev/dsp` (ADR 049), `tone` app |
| nRF24 (2nd 2.4 GHz radio, header) | SPI shared, CE 43, CS 44 | nothing |
| WS2812 ×8 | DATA 14 | `leds:` declared; kernel `/dev/ledstrip0` (RMT, ADR 077, LED-01) + `sdk/led`. Pin and count still to verify on the strip (owner's visual checks) |
| BLE 5.0 | ESP32-S3 radio | only `wifi: true` |

**One conflict the audio work had to resolve** (resolved by AUDIO-01, hardware run open): the
speaker's I2S LRCLK is GPIO40, which `board.yaml` assigned to the display RST. It is a documented board
quirk, not our mistake — and LilyGO's own answer is instructive: their TFT setup
(`Setup214_LilyGo_T_Embed_PN532.h`) declares `TFT_RST -1`, i.e. no software display reset at
all; the panel resets off the power rail / EN button, leaving GPIO40 free for the audio
LRCLK. AUDIO-01 moved the display RST to `-1` and made GPIO40 the LRCLK, and bspgen now
refuses an audio pin any other section declares. Still to verify on hardware (AC18 of
`specs/SPEC-audio-01-i2s-audio.md`): the panel, which used to reset on a GPIO pulse, must
come up on SWRESET alone after a cold power-on and after a shell `reboot`.

**LED-01 (code landed; AC27 and AC28 open, see "Pending board runs").** The strip row above is
served by a kernel node, `/dev/ledstrip<N>` ([ADR 077](../../docs/adr/077-addressable-led-strip-node.md)), and
the colour-maths SDK `sdk/led` (`sdk/led/README.md`), with the `leds` demo and the `ledbench` measurements
on the `*-full` profiles. **LED-02 (code landed; board runs open, see "Pending board runs"):** the M5Bala's SK6812 bars on the
M5Stack Core show the balancing robot's state (`bala_led.c`, ADR 077 addendum) and the plain-ESP32 benchmark numbers
fill the M5Stack Core columns of `sdk/led/README.md`.
**LED-RING-01 (code landed; board runs open, see "Pending board runs").** The T-Embed's strip rings the
encoder: a kernel trigger ([ADR 081](../../docs/adr/081-led-triggers-input-ring.md)) animates it from input
events in five modes, with theme palettes and a Settings page.

The ambition is the developer experience of a Flipper Zero or a Bruce build: a handheld
that reads and replays sub-GHz, reads and emulates NFC, speaks IR, records and plays audio,
and scans WiFi — each an ordinary `.dap` a user installs, not a kernel feature. The battery
work (PR #20) was the warm-up: two chips nobody had configured, brought under `board.yaml` +
a userspace driver, and it is the pattern every item below repeats. **Most of this is not
T-Embed-specific** — the CardPuter has an I2S mic and speaker too, so the audio stack serves
both, and `optional_capabilities` (shipped in PR #20) is exactly what lets an audio app
build on a board that has only one of the two.

The order is deliberate: each step reuses a bus the one before it proved.

- [ ] **6bis.1 — CC1101 sub-GHz, the centrepiece.** The SPI bus is already there
  (`/dev/spi-1`), so this is a userspace `sdk/radio/libcc1101.c` + a `radio` capability,
  same shape as the battery backend. Receive → store a capture → replay. The `gdo0`/`gdo2`
  interrupt pins are declared but unused; async RX needs a GPIO-interrupt path to userspace
  (overlaps Phase 31's input-ISR work). **The single most valuable app for the Flipper
  comparison, so it goes first.**
  Status: **receive by register polling is code-complete** (CC1101-01,
  `specs/SPEC-cc1101-01-subghz-scan.md`): `sdk/radio/libcc1101.c` over `/dev/spi-1`, the
  `radio` capability, `lora.xosc_hz` and the `lora.rf_switch` table (copied from LilyGO's
  `cc1101_recv_irq` example) in `board.yaml`, host-tested by `tests/host/test_cc1101`.
  **Transmit + replay are code-complete** (SUBGHZ-02,
  `specs/SPEC-subghz-02-transmit-and-sub-files.md`): the library gained an OOK / 2-FSK async
  raw-timing TX path (STX/SFTX strobes, PATABLE and TX-FIFO writes, `cc1101_config_tx` /
  `cc1101_transmit_raw` over the same injected transport, host-tested in `test_cc1101`); a
  pure Flipper `.sub` reader/writer `sdk/radio/sub_file.c` (parse, serialise, round-trip,
  host-tested in `tests/host/test_sub_file`); and the side-loaded `apps/user/subghz_replay`
  that browses `.sub` files under `/sd/subghz` and replays a RAW capture once. No kernel
  change, no ABI bump (ADR 009, userspace-linked).
  **RX capture-to-file is code-complete** (SUBGHZ-03, ADR 071,
  `specs/SPEC-subghz-03-raw-capture.md`): RMT on GDO2 read as `/dev/lirc1`; `subghz_replay`
  records `raw_NNN.sub`; headless `selftest`. Its AC12/AC13 board runs gate merge; AC14 (own
  remote recorded, replayed) is pending.
  **Recording and replay at Flipper level, slices 1 and 2 are code-complete** (SUBGHZ-04,
  `specs/SPEC-subghz-04-flipper-parity.md`, ADR 071 amendment): `/dev/lirc1` wakes its reader mid-frame
  and resumes after an overflow, the app gates on RSSI, captures hold 16384 samples, `.sub` reads and
  writes in chunks (Key files, `Custom` presets), transmit is `write()` on `/dev/lirc1` through a
  carrier-less RMT channel on GDO0, the four presets load their full register sets, a KeeLoq-shaped
  capture is flagged and sent only after a warning. No region lock (owner decision). **Slices 3 and 4
  are code-complete** (host and build gates; no kernel change): the unified `apps/user/subghz` app (Read
  with hopping, Read RAW, Saved with Send/Info/Rename/Delete, Frequency Analyzer with "use in Read /
  Read RAW", Spectrum over a selectable span, Add Manually, Settings with TX power and default preset;
  names typed with `ui_text_entry`), and the static-protocol decoders and encoders of `sdk/radio`
  (Princeton, CAME, Nice FLO, Linear, GateTX, Holtek; KeeLoq recognition only, its encoder is `-EPERM`).
  The old `subghz_replay` and `subghz_scan` are removed (2026-12-19), with their profile lines and
  `tools/iconproto/NOTICE` rows.
  **Open:** the hardware runs. CC1101-01 AC12 (PARTNUM `0x00` / VERSION `0x14` read on the T-Embed) and
  AC13 (a 433.92 MHz remote peaks the `subghz_scan` sweep; rotary cursor; BACK exits), and
  SUBGHZ-02 AC11 (replaying an operator-captured RAW triggers the original receiver, once per
  activation, on the frequency shown) have not been run on a board.
- [ ] **6bis.2 — PN532 NFC over I2C.** The I2C bus and the `rfid` declaration exist;
  `irq_pin`/`reset_pin` are declared. `sdk/nfc/libpn532.c` + an `nfc` capability: read a
  tag's UID and blocks, then emulate. Reuses the I2C groundwork the gauge and charger laid.
  Status: **UID read by status-byte polling is code-complete** (NFC-01,
  `specs/SPEC-nfc-01-pn532-reader.md`): `sdk/nfc/libpn532.c` over `/dev/i2c-0`, the `nfc`
  capability (`rfid:` in `board.yaml`), and the side-loaded `nfc_read` app (UID, ATQA, SAK,
  card-type guess), host-tested by `tests/host/test_pn532`. **Open:** the IRQ path; and the
  hardware run — AC13 (`PN532 v1.6` on the T-Embed with `battery_daemon` still reporting) and
  AC14 (NTAG and MIFARE Classic 1K read; BACK within 1 s; second launch without a reboot) have
  not been run on a board.
  **NFC-02** ([spec](../../specs/SPEC-nfc-02-flipper-level-nfc.md)) takes it to Flipper level in
  five slices. Delivered on the host and build gates (PR1 + PR2: AC1-AC14 and AC18, plus the
  saved list and NDEF view of AC15-AC16): the pure `sdk/nfc` core (`.nfc` Version 4, key
  dictionary, card model, NDEF parser, names, the read state machine), `libpn532` widened to
  the data-exchange, register, release and target-mode commands behind a tag-opcode guard, and
  the side-loaded `apps/user/nfc` (Read, Save, Saved with info, rename, delete and the NDEF
  view). Host suites `test_nfc_file`, `test_nfc_dict`, `test_nfc_card`, `test_nfc_ndef`,
  `test_nfc_names`, `test_nfc_read`. PR4 and PR5 (AC17, AC19, AC20, delivered on the host and
  build gates): `nfc_write` (clone a saved Classic dump to a Gen1a card by its 7-bit backdoor
  or to a Gen2/CUID card, behind the block 0 and access-bit validators and a confirmation
  screen), `nfc_emulate` (an NDEF message served as a Type 4 tag, until BACK), the headless
  `run nfc probe`, and `pn532.h` no longer read-only; host suites `test_nfc_write`,
  `test_nfc_emulate`, `test_nfc_probe`. The retirement of `nfc_read` is done (2026-12-19, AC20).
  **Open:** the owner's password entry for a locked NTAG (Q4), and the board
  runs AC21-AC25 (§6 "Pending board runs"). PN532 limits
  stated in the user page: no ISO15693, no 125 kHz, no Classic or NTAG emulation, `08 xx xx xx`
  UIDs only.
- [ ] **6bis.2a — USB-CDC NFC relay (Proxmark-style, host-driven).** A userspace bridge
  (NFC-USB-01, `specs/SPEC-nfc-usb-01-pn532-usb-relay.md`) exposes the PN532 to a host PC
  over USB-CDC so libnfc (`pn532_uart`) drives it: `nfc-list`, firmware/UID, and known-key
  `InDataExchange`/APDU relay. **Honest limit:** `mfoc`/`mfcuk` nested/darkside attacks are
  **not** reliable over this path — USB-CDC latency + I2C @ 100 kHz + status-byte polling
  inject jitter the nonce-timing loop cannot tolerate. The bottleneck is the transport, not
  the ESP32 CPU.
  Status: **code-complete**: `sdk/nfc/libpn532_hsu.c` carries arbitrary PN532 information
  frames host↔chip verbatim (HSU↔I2C — strips the I2C status byte, absorbs the HSU wake
  preamble, **no** command whitelist so `InDataExchange`/`InCommunicateThru` pass where
  NFC-01's read library refuses them), host-tested by `tests/host/test_pn532_hsu`; the
  side-loaded `nfc_bridge` app pumps frames between `/dev/ttyGS0` and `/dev/i2c-N`
  (`docs/nfc-usb-relay.md`). **Open** (spec R2/Q1): no current board has both a PN532 and a
  CDC node, so hardware AC11/AC12 were deferred until the T-Embed got a `usb:` CDC section.
  USB-04 gave it one (OTG, `console: none`, safe-mode shell `usb_shell`); the hardware run
  is still open.
- [ ] **6bis.2b — CCID / PC-SC reader driver (the real `mfoc`/`mfcuk` path).** For
  Proxmark-grade host-driven NFC, enumerate the device as a USB-CCID (PC-SC) smart-card
  reader, or drive the PN532 from a reader firmware with tight on-device timing, instead of
  the 6bis.2a serial relay. This is what lets desktop `mfoc`/`mfcuk` run their nested/darkside
  attacks without the CDC jitter ceiling. Needs: a USB-CCID interface descriptor set (a
  second TinyUSB interface alongside CDC, or a CCID-only build), the PC-SC `XfrBlock`/APDU
  transport mapped onto PN532 `InDataExchange`/`InCommunicateThru`, and the on-device timing
  budget measured against what the nested attack needs. Larger than a userspace app — likely
  a kernel USB-CCID driver (ADR 009 criterion: USB endpoint/timing is hardware) plus an ABI
  review. Not started; no pin or descriptor work exists. Prerequisite for closing the
  Proxmark comparison that 6bis.2a deliberately leaves open.
- [ ] **6bis.3 — Audio: mic + speaker over I2S.** A kernel I2S driver (`drv_i2s` → `/dev/dsp`,
  OSS-shaped, [ADR 049](../../docs/adr/049-audio-pcm-device-interface.md)) plus an `audio:` board
  section, then userspace codecs. **Shared with the CardPuter** — the point where "declared
  hardware, shared driver" pays off across boards. Overlaps Phase 30.
  Status: **playback code-complete, capture open, hardware run open (AC19 partial 2026-12-14, tone needs a human)** (AUDIO-01,
  `specs/SPEC-audio-01-i2s-audio.md`): `/dev/dsp` behind `CONFIG_DUNEOS_DRV_I2S` (single
  opener, ring allocated on `open`), `DUNEOS_PERM_AUDIO`, `audio:` declared on both boards
  (the CardPuter drops its header-less UART0 for G43, the T-Embed's display RST becomes
  `-1`), the `audio` capability, `sdk/audio/libtone.c` and the side-loaded `tone` app,
  host-tested by `tests/host/test_pcm_params` and `test_tone`. **Open:** PDM capture
  (AUDIO-04 (capture)); the hardware runs AC17-AC20 (audible tone, NAV/VALIDATE/BACK, second launch,
  display after cold and warm boot on the T-Embed, `free` deltas, `EBUSY` on a second open).
- [ ] **AUDIO-02 — one universal audio-file player (WAV + RTTTL).**
  [`specs/SPEC-audio-02-universal-player.md`](../../specs/SPEC-audio-02-universal-player.md). A pure,
  host-testable decoder layer under `sdk/audio/` behind `duneos/audio_decode.h`
  (probe/open/read_pcm/close, caller-owned state, S16_LE only, no float/ESP-IDF/allocation in
  the hot path, bytes via a read/seek callback pair). Tier 1 both reliable this cycle:
  `sdk/audio/libwav.c` (RIFF/PCM, 8/16-bit, mono/stereo, stream-decoded, `-ENOTSUP` on non-PCM)
  and `sdk/audio/librtttl.c` (Nokia/Flipper RTTTL rendered monophonic through `libtone`,
  22050 Hz mono S16). The side-loaded `apps/user/audio_player` app browses `/sd`, dispatches on
  extension confirmed by `probe()`, configures `/dev/dsp` from the decoder's `pcm_format_t` and
  pumps PCM in chunks while polling BACK; host-tested by `tests/host/test_wav` and `test_rtttl`.
  No kernel/HAL/ABI change (`DUNEOS_ABI_VERSION` stays 3). **Open:** the hardware runs
  AC10-AC12 (audible WAV, recognizable RTTTL, BACK within 1 s, bounded `free` delta) on both boards.
- [ ] **AUDIO-03 — MP3 and SMF/MIDI (follow-on to AUDIO-02).** Deferred from AUDIO-02 for honest
  reasons, not half-done. **MP3** needs a real decoder vendored in `third_party/` (libhelix /
  esp-audio-codec) and real-time decode is tight on the no-PSRAM CardPuter. **SMF/MIDI** (type 0/1)
  is materially harder than WAV and RTTTL combined: concurrent tracks merged in delta-time order
  force either whole-file buffering (against the "never load a whole file" constraint and the
  ~50-80 KiB heap) or N read windows plus running-status/VLQ/tempo-meta parsing and a fixed-voice
  polyphonic synth with a documented voice cap — a decoder design in its own right.
- [ ] **6bis.4 — Infrared.** A kernel `drv_ir` on the ESP32 RMT before any userspace codec,
  then learn a remote's carrier + timing and replay it. The device follows ADR 019: it is
  `/dev/lirc0` with LIRC mode2 samples, not the `/dev/ir0` first sketched here.
  Status: **receive is code-complete** (IR-01, `specs/SPEC-ir-01-infrared-receive.md`):
  `ir:` (`rx_pin`, optional `active_low`) in `board.yaml` and `KNOWN_BOARD_KEYS`, the kernel
  `/dev/lirc0` (`drv_ir.c` over `hal_ir.h`, RMT claimed at `open()`, gated on
  `CONFIG_DUNEOS_DRV_IR`) whose run-to-mode2 conversion is host-tested by
  `tests/host/test_ir_mode2`, the `ir` capability, the userspace NEC / RC5 / SIRC decoders in
  `sdk/ir/ir_decode.c` host-tested by `tests/host/test_ir_decode`, and the side-loaded
  receive app (since replaced by `infrared`). **Transmit is code-complete too** (IR-02,
  `specs/SPEC-ir-02-infrared-transmit.md`): `/dev/lirc0` gains a `.write` of mode2 words plus
  `LIRC_SET_SEND_CARRIER`/`DUTY_CYCLE` over a new RMT-TX HAL entry
  (`duneos_hal_ir_tx_claim`/`_release`/`_send`, carrier default 38 kHz), `ir: { tx_pin: 2 }` on
  the T-Embed (GPIO2, bspgen `DUNEOS_IR_TX_PIN`), the pure userspace encoder `sdk/ir/ir_encode.c`
  round-trip host-tested through the shipped decoder (`tests/host/test_ir_encode`) and the Flipper
  `.ir` parser `sdk/ir/ir_file.c` (`tests/host/test_ir_file`), and the side-loaded remote
  app (since replaced by `infrared`). **Open:** carrier learning and capture storage (6bis.6), and the hardware runs — IR-01
  AC16/AC17 (receive) and IR-02 AC12/AC13 (transmit: a reference receiver confirms a sent NEC
  button, the TX RMT channel claims/releases across ≥20 cycles with no leak) have not been run on
  a board. The CardPuter's emitter is declared on GPIO44 (IR-03, M5Stack's pinout, unverified
  until the first run); it has no receiver.
  **tvbgone** (TV-B-Gone) is **code complete, hardware validation open** (`specs/SPEC-tvbgone.md`):
  a T-Embed-only side-loaded app that sweeps a built-in ~40-entry const table of NEC/RC5/SIRC
  consumer power-toggle codes out `/dev/lirc0` (no SD file, unlike `infrared`), its table and
  sweep cursor host-tested in `tests/host/test_tvbgone` (AC4/AC5/AC6); AC8 — a nearby TV powering
  off on the T-Embed — is the open hardware run.
  **IR-03** (`specs/SPEC-ir-03-flipper-parity.md`) is **delivered on the host and build gates**: fourteen
  Flipper protocols, the streaming `.ir` reader, exact serializer and crash-safe edits
  (`tests/host/test_ir_decode`, `test_ir_encode`, `test_ir_file`, opt-in `irdb-corpus`), and the
  `infrared` app (learn, name, save to `/sd/infrared`, browse, send, edit) which supersedes the two earlier IR apps
  (receive and replay; removed 2026-12-19, AC35). S3 and S5 are code-complete on the host and build gates: `/dev/lirc0` delivers a 1024-run frame (mid-frame wake, 256-word ring), a space over 32 767 us is split not clamped, `ir:` takes `tx_pin` only, the CardPuter declares `ir: { tx_pin: 44 }` (M5Stack's published pinout; the first board run confirms it emits), the capabilities `ir_rx`/`ir_tx` tell the sides apart, `infrared` has Universal Remotes (k/N sweep, BACK stops) and `run infrared send|learn`, and `dbt ir library fetch [--with-flipper-universal]` puts Flipper-IRDB (CC0) and, opt-in, Flipper's GPL-3.0 universal files on the SD card. Board run open (§6 "Pending board runs").
- [ ] **6bis.5 — nRF24 and BLE.** Lower priority. The nRF24 is a header accessory, not
  on-board; BLE is the ESP32-S3 radio DuneOS does not yet bring up. Both after the four above.
- [ ] **6bis.6 — The app layer that makes it a multitool.** A launcher category, per-tool
  capture storage on SD, and the UI to browse and replay captures. The `launchable` flag it
  once waited on is done (§4quinquies).
  - **Launcher categories — code complete, board runs open** (LAUNCH-01 (categories),
    [spec](../../specs/SPEC-launch-01-launcher-categories.md)). Manifest `category:` (radio, nfc,
    wifi, tools, games, utilities, system; untagged → Other), checked by dbt, read by
    libappmeta; the launcher opens on a category screen and each category on its carousel.
    Open: the CardPuter and T-Embed runs (criteria 11 and 12).
  - Per-tool capture storage on SD: open (infrared remotes are stored under `/sd/infrared`, IR-03; the sub-GHz captures under SUBGHZ-04).
  - The capture browse/replay UI: open (`infrared` browses and sends its remotes; the generic multitool browser is not built).
  The cross-board half (manifest `requires:`, `/data/<app>/`, the daemon control plane) is §6ter.

**6bis.5 is not started, nor 6bis.6 past its launcher categories: no pin, no line of driver
code for any of them**; 6bis.3 has its playback half (AUDIO-01) and 6bis.4 both halves, receive
(IR-01) and transmit (IR-02), both above. The other existing assets are the WiFi stack (`drv_wifi.c`,
`drv_raw80211.c`, the `wifi` app), the bus declarations, the battery/charger backends, the
CC1101 receive library of 6bis.1 and the PN532 UID-read library of 6bis.2. Each sub-item is
sized when it is picked up, against
the board.

---

## 6ter. The app collection — DuneOS as a multi-board multi-tool (APPS-01)

**What makes the collection possible, not the apps themselves.** §6bis brings T-Embed chips under
`board.yaml` one at a time; this section is the cross-board layer that lets an app declare what it
needs, keep its own state, and talk to a daemon the same way on every board. Chip libraries stay in
§6bis and are referenced by number.

**Scope line:** the collection is built to receive, analyse and use the owner's own devices;
transmit functions aimed at third parties (deauth, jamming, BLE spam) are out of scope.

### Infrastructure, in dependency order

- [~] **APP-DATA-01 — One data directory per app, in flash or on the SD, looked up SD first.**
  ([spec](../../specs/SPEC-app-data-01-app-data-in-flash-or-sd.md), [ADR 080](../../docs/adr/080-per-app-data-directories.md)),
  ABI unchanged. `data:` in `duneos.yaml` installs an app's files under `share/<app>/`: in the sysbin for an
  `apps_flash` app (the only place on a card-less board), on the SD for an `apps_sd` app or a flash app in the
  profile's new `data_on_sd`. libdune's `duneos_share_path()`/`duneos_share_dir()` (and the `DUNEOS_SHARE_*`
  macros, with the app name `dbt build` defines) look a file up SD first, then flash. The sysbin size gate counts
  the data, the deploy manifest records which app owns each file and removes what a redeploy stops shipping, and a
  test refuses assets compiled into an app. `i2cscope` is migrated (`/sd/i2cscope/` becomes
  `/sd/share/i2cscope/`); BALA-02 ships its page through `data:`. Delivered on the host, dbt and build gates; board
  runs open (§6 "Pending board runs").
- [x] **CTRL-01 — Daemon control-plane ADR** ([ADR 044](../../docs/adr/044-daemon-control-plane.md)). [detail](../roadmap-archive.md#r-021)
- [ ] **REQ-01 — Manifest `requires:` and an incompatibility warning.** ADR-worthy; it rests on
  [ADR 006](../../docs/adr/006-manifest-extensibility.md) (unknown manifest fields are ignored, so older
  loaders skip it). The manifest gains an extensible `requires:` block (`psram`, `min_heap`, a
  capability token from `tools/dbt/capabilities.py` such as the `radio` token 6bis.1 adds).
  `board.info` is the vendor-neutral descriptor the check reads, not `CONFIG_SPIRAM`: the kernel
  writes it at boot (`write_board_info` in `vfs.c`) on every board, display or not, with `psram`
  (MB, from the `DUNEOS_PSRAM_SIZE_MB` fact bspgen emits into `board_config.h`) and `heap` (free
  8-bit heap measured at boot, a runtime value with no static source). `libappmeta` exposes the
  fields; the launcher warns before launch ("needs PSRAM — run anyway?") and `dbt` warns at
  `deploy`/`flashimg`. Warn, never hide; each app declares, no central compatibility table. First
  consumers: MicroPython ([ADR 035](../../docs/adr/035-micropython-app.md)) and an SSH shell, both
  `psram: true`. Depends on: nothing. Verified by: pytest on bspgen's `board_config.h` emission of
  the PSRAM fact and on the `dbt` warning; on hardware, `/board.info` carries them on both boards,
  and a `requires: {psram: true}` app warns on the CardPuter and not on the T-Embed.
  Status: code-complete ([ADR 045](../../docs/adr/045-manifest-requires.md),
  `specs/SPEC-req-01-manifest-requires.md`); the hardware run (AC9, `test_requires_psram`) is open.
- [ ] **REQ-02 — "Needs a keyboard" marker, with its launcher rendering.** PO decision 3 of
  `specs/SPEC-input-portability.md`. `requires: {keyboard: true}`, checked against the board's
  `ioctl(INPUT_GET_TOPOLOGY)` answer, not a compile-time define. The launcher already filters on
  the manifest's `has_display` (`launcher.c:130`), so the rendering hook exists. The app stays
  listed with a warning icon and stays launchable; `snake` and `tetris` go back into
  `profiles/t-embed-gfx`. No marker without the launcher half. Depends on: REQ-01. Verified by:
  snake listed with the marker on the T-Embed and launchable from it.
  Status: code-complete (`specs/SPEC-req-02-keyboard-marker.md`, key row in
  [ADR 045](../../docs/adr/045-manifest-requires.md)); the hardware run (AC10, both boards) is open.
- [ ] **DATA-01 — App writable state under `/data/<app>/`.** A libdune `duneos_data_path()`
  mirroring `duneos_config_path()` (`libdune_sys.c:154`), on the `/data` mount (`vfs.c:34`).
  Small state goes in `/data/<app>/`, bulk captures on `/sd`. Depends on: nothing. Verified by: a
  value an app writes survives a reboot on the CardPuter.
  Code: `libdune/src/libdune_data.c`, host suite `tests/host/test_data_path.c`, probe
  `apps/user/test_data` ([spec](../../specs/SPEC-data-01-app-data-path.md)). Open: the reboot run on
  the CardPuter.
- [ ] **DATA-02 — Move the hand-built `/data` paths onto `duneos_data_path()`.** `wifi_daemon.c:41`
  and `apps/user/wifi/wifi.c:141` build `/data/wifi/…` and `mkdir` it themselves. Depends on:
  DATA-01. Verified by: neither file spells `/data/` any more, and a saved network survives a
  reboot.
  Code: the one `duneos_data_path("wifi", "known.yaml", …)` call is
  `known_yaml_store_locate()` (`sdk/net/known_yaml.c:113`, the call at `:115`); the pure
  write and read-order decisions are `known_yaml_store_write()`/`known_yaml_store_read()`
  (`:118-132`), and `known_yaml_store_load()` (`:134`) loads the first file that exists. Callers:
  `wifi_daemon.c:74` `load_known`, `apps/user/wifi/wifi.c:136` `load_known` and `:151`
  `save_known` (a refused save shows in the bottom bar, `:319` `note_save`), `iw.c:150`
  `update_known`. Without `/data` reads see the `/etc/wifi/known.yaml` seed only and writes are
  refused with the helper's errno — nothing is written to sysbin. Host suite
  `tests/host/test_known_yaml.c` (`test_store_*`) ([spec](../../specs/SPEC-data-02-wifi-data-path.md)).
  Open: the reboot runs on the CardPuter (wifi app join, then `iw join`).
  Follow-up for SETTINGS-01, done at merge: `settings.c` `known_count()` walks
  `known_yaml_store_read()` into its heap scratch (`known_yaml_store_load()` would put the
  3.6 KiB read buffer on its stack). Since PERM-01 it and `wifi_daemon.c` `load_known` locate
  the store with `known_yaml_store_lookup()`, which creates nothing; only the writers (`wifi`,
  `iw`) keep `known_yaml_store_locate()` and its `mkdir`.
- [ ] **PERM-01 — FS_WRITE enforced at call time** ([ADR 046](../../docs/adr/046-fs-write-at-call-time.md)).
  libdune defines `open`/`unlink`/`rename`/`mkdir`/`rmdir` inside the app, so the load-time
  `required_perm` check never saw a mutation: Settings (no FS_WRITE) created `/data/wifi`. The
  API-table wrappers (`api.c`) and the legacy `duneos_open` (`symbols.c`) now apply the pure
  `duneos_fs_perm_check()` (`kernel/duneos_kernel/src/fs_perm.c`, host suite
  `tests/host/test_fs_perm.c`) through `duneos_supervisor_fs_permit()`, which attributes
  permissions per task (captured app on its own task, slot, thread creator; none otherwise).
  `duneos_data_path_lookup()` and `known_yaml_store_lookup()` find `/data/wifi/known.yaml`
  without creating it. `test_hardening` gained FS_WRITE
  ([spec](../../specs/SPEC-perm-01-fs-write-enforcement.md)). Open: the post-merge CardPuter runs (AC10).
  Follow-up PERM-02: FS_READ and device-node bits at call time, below.
- [ ] **PERM-02 — FS_READ and device-node bits at call time** ([ADR 047](../../docs/adr/047-fs-read-and-device-bits-at-call-time.md)).
  `duneos_fs_perm_needed()` (`fs_perm.c`, `tests/host/test_fs_perm.c`) now also asks FS_READ of
  a reading `open`, `stat` and `opendir`, and the node's own bit of a `/dev` open (GPIO, I2C, SPI,
  UART, FB, INPUT, BATTERY, NET, NET_RAW); `stat`/`opendir` under `/dev` stay free and an
  unattributed task reads nothing. `api.c` and `symbols.c` wrap `stat` and `opendir`. No
  caller-holds-callee check on launch (ADR 047 §7). Every manifest under `apps/` audited: display
  apps gain GPIO|SPI|FB, the bins that read `/tmp/.exec_args` gain FS_READ, the serial shells
  gain UART ([spec](../../specs/SPEC-perm-02-read-and-device-bits.md)). Open: the post-merge CardPuter
  run (AC12).
- [ ] **PERM-03 — the ESP-IDF console VFS paths need UART; unmapped `/dev` names are refused**
  ([ADR 047](../../docs/adr/047-fs-read-and-device-bits-at-call-time.md)). `open` of `/dev/console`,
  `/dev/uart` and anything below it, `/dev/secondary` and `/dev/cdcacm` now needs UART; a `/dev`
  name no row of the table lists is refused to every app, all bits included, with the deny line
  `… denied, unmapped device`. Every in-tree devfs node has a row in `tests/host/test_fs_perm.c`;
  every `/dev` path opened under `apps/`, `sdk/` and `libdune/` was audited for every board: no
  manifest change. Kernel and ESP-IDF stdio opens stay raw
  ([spec](../../specs/SPEC-perm-03-console-vfs-paths.md)). Open: the post-merge T-Embed run (AC13:
  `jtag_shell` prompt, `cat /dev/console` refused at once with
  `app 'cat': open /dev/console denied, no UART`, `ls /dev` intact) and, if a board is at hand,
  `uart_shell` on the kincony-A16 (AC14).
- [ ] **SVC-01 — `stop` / `start` for supervised services** ([spec](../../specs/SPEC-svc-01-stop-start.md)).
  `stop <name>` tears a service down without relaunching it whatever its policy; `start <name>`
  relaunches it from its RAM-only stopped record; `services` lists stopped rows. Open: the
  post-merge CardPuter run (AC10). Its follow-ups are SUP-02, below.
- [ ] **EXIT-01 — "Captured" decided per task** ([ADR 016](../../docs/adr/016-captured-app-exit.md)
  addendum). `duneos_exit` longjmped and `pthread_create` refused `EPERM` whenever *any* task
  was captured, so a spawned app exiting while a shell ran a bin jumped onto the shell's stack.
  The captured run is now a record in `supervisor.c` over the pure
  `kernel/duneos_kernel/src/captured_state.c` (host suite `tests/host/test_captured_state.c`):
  only the task inside the app body unwinds or is refused threads; a second shell gets
  `ESP_ERR_TIMEOUT` ("busy"), a nested run `ESP_ERR_INVALID_STATE`; the exit code is kept per
  task; reaping a crashed host drops the run, its checkpoint and its code instead of leaking a
  mutex held by a deleted task ([spec](../../specs/SPEC-exit-01-per-task-captured.md)). Frames of both
  runners and `duneos_exit` unchanged (208/128/32 B). Open: the post-merge `cardputer-net`
  run (AC11). Its follow-ups are SUP-02, below.
- [ ] **SUP-02 — Supervisor hardening follow-ups** ([spec](../../specs/SPEC-sup-02-supervisor-hardening.md)).
  `restart_by_name` refuses before any side effect and returns -errno (`-EINVAL`, `-ENOENT`,
  `-EAGAIN` for a slot still loading) through the pure `duneos_supervisor_target_check()` it
  shares with `stop_by_name`; the `restart` bin prints each case. Each slot carries a generation
  advanced on every launch and copied into every exit message, so a stale stop, restart or
  self-exit can no longer kill the instance relaunched into the same slot
  (`duneos_supervisor_exit_current()`, host suite `tests/host/test_svc_policy.c`). The buffered
  `duneos_loader_run_captured` gained the `CAPTURED_MIN_STACK` guard (LEG-37), and the guard
  itself, inert on every board until now (it measured only under `configUSE_TRACE_FACILITY`,
  never enabled), reads `xTaskGetStackStart()`. The software WDT decides and snapshots a slot
  against one generation and skips a slot still loading (`duneos_supervisor_wdt_fires()`). Only
  an active slot's task may acquire the captured run; a thread gets `ESP_ERR_NOT_ALLOWED`, so no
  task the reap cannot see can die holding it ([ADR 016](../../docs/adr/016-captured-app-exit.md) addendum).
  Open: the post-merge CardPuter run (AC12).
- [x] **SUP-03 — A clean exit no longer trips the restart circuit breaker** ([spec](../../specs/SPEC-sup-03-breaker-clean-exit.md)). [detail](../roadmap-archive.md#r-022)
- [x] **SUP-03b — A restarted service lands back in the app arena**
  ([spec](../../specs/SPEC-sup-03-restart-keeps-arena.md)). Board run 4: after the first `exit` of
  `usb_shell` (`restart: always`) free internal RAM fell from ~55.8 KB to 33.2 KB and `/tmp` was
  full. Reasoned from the code, not measured (no board in the cycle): the restart path freed the
  slot's 20 KiB stack, then relaunched; the new image's data pool took the span the old instance
  left, and the remainder was stack-sized but too small for a 16-aligned `multi_heap_aligned_alloc`
  (alignment gap plus header), so `duneos_supervisor_arena_aligned_alloc()` silently fell back to the
  kernel heap (arena free 6412 -> 26896 B, largest 20480 B: the unused block). Fix: the supervisor
  keeps the stack across the relaunch, passed explicitly to the restart's launch only (`stack_stash.c`, host suite `tests/host/test_stack_stash.c`,
  10 simulated restarts) and `launch` takes it back when the size matches; any arena fallback of
  4 KiB or more logs one `klog_w` with the size. Each launch allocation (data pool, heap pool, stack)
  logs size and arena/heap at debug level. Board run 2026-12-14 (main `fc8c2e7`): 5 shell restarts on the
  CardPuter, free RAM within 8 B of boot; 3 on the T-Embed.
- [x] **SUP-03c — ~2.1 KB of internal RAM lost after a series of SD app runs** ([spec](../../specs/SPEC-sup-03-restart-keeps-arena.md)). [detail](../roadmap-archive.md#r-023)
- [ ] **Board-run follow-ups (2026-12-14, main `fc8c2e7`)**, all small:
  - `splash`'s 16 KiB heap pool and 6 KiB stack do not fit the CardPuter app arena at boot, so the
    SUP-03 fallback warning fires on every boot (transient app, harmless, noisy).
  - The loader's exec pool reclaims only from its top (`loader.c` ~453-462): a restarted service
    leaves a ~13 KB hole once (22.6 -> 35.8 KB used of 64 KB on the CardPuter), stable afterwards.
  - klog keeps D-level lines out of the ring (`klog.c:95`), so the SUP-03 launch-allocation debug
    logs cannot be read on the board.
  - After a Kconfig default change, existing build trees kept the old value until `sdkconfig` was
    regenerated; DBT-SDKCONFIG-02 addresses it (`specs/`).
- [x] **TMPFS-03 — `ls /tmp` lists every file, `run` finds `/bin` commands** ([spec](../../specs/SPEC-tmpfs-03-readdir-and-run-path.md)). [detail](../roadmap-archive.md#r-024)
- [ ] **USB-02 — bin apps that read arguments must declare FS_READ**
  ([spec](../../specs/SPEC-usb-02-bin-arg-permission.md)). Follow-up to USB-01 (`SPEC-usb-01-mode-switch`,
  #75), found on the CardPuter 2026-12-12: `usbmode jtag` printed usage and `reboot download`
  degraded to a plain reboot. Both manifests declared `permissions: 0`, but both call
  `duneos_bin_args()`, which `open()`s `/tmp/.exec_args` — gated on FS_READ (bit 32); with no bit
  the open fails, `argc` is 0 and the argument is never seen. The mode-switch logic was correct.
  Fix: `permissions: 32` on `apps/system/bin/usbmode` and `apps/system/bin/reboot`. Regression guard:
  `tools/dbt/tests/test_bin_args_need_fs_read.py` scans every app manifest from the git index and
  requires FS_READ on any app whose C source calls `duneos_bin_args(`. ABI-neutral (no `abi.h`
  change). Open, board-only (AC7): `usbmode jtag` brings the next boot up in mode B, `usbmode otg` /
  cold cycle return to mode A, and `reboot download` enters ROM download without the BOOT button.
- [~] **DBT-FLASH-01 — flash through whatever port the board enumerates as**
  ([spec](../../specs/SPEC-dbt-flash-01-rom-port.md)). Found on the CardPuter 2026-12-13: `system flash`
  resolved its port apart from `flash kernel` and queried the ROM class per esptool call, so after
  `reboot download` the write ran with no `--before/--after` and exited 2. One pure resolver
  (`tools/dbt/serial_ports.py`) now serves both commands, the staleness read included. Board run 2026-12-14: ROM-mode flash 6/6, the T-Embed flashes normally.
- [~] **DBT-FLASH-02 — never flash the wrong board, survive ROM re-enumeration**
  ([spec](../../specs/SPEC-dbt-flash-02-port-safety.md)). A listed running-DuneOS configured port is
  refused instead of swapped for a JTAG board; `system flash` waits for the ROM port to return
  between the read and the write. Board run 2026-12-14: a running DuneOS board is refused when another is attached.
- [~] **DBT-BUILDDIR-01 — one kernel build directory per board** ([spec](../../specs/SPEC-dbt-builddir-01.md)). `dbt` builds in `build-<board>/` with its own sdkconfig, so switching boards needs no clean. Open: the four-run check on real ESP-IDF.
- [ ] **BLE-01 — Measure what BLE costs before promising it.** The cost has never been measured;
  the only radio figure on record is WiFi + lwIP at ~70 KiB
  ([ADR 030](../../docs/adr/030-wifi-frugal-memory.md)). Method: free internal heap
  (`heap_caps_get_free_size(MALLOC_CAP_INTERNAL)`) with and without the controller and NimBLE,
  WiFi on and off, on the CardPuter and the T-Embed. An ADR then decides "every board" or
  "PSRAM-gated via REQ-01". Depends on: CTRL-01. Verified by: the measured figures and that ADR.
  Spec: [specs/SPEC-ble-01-measure-ble-cost.md](../../specs/SPEC-ble-01-measure-ble-cost.md). The
  opt-in measurement build (`DUNEOS_BLE_PROBE=1`, `sdkconfig.ble-probe`), its probe and the
  static-image figures were delivered, and KCONFIG-TIDY-01 removed the build from the tree (last commit holding it: `61dfe079fbd4`; a board run needs a checkout of that commit); the record is
  [docs/audit-ble-cost-2026-12.md](../../docs/audit-ble-cost-2026-12.md) and the decision rule is
  [ADR 048](../../docs/adr/048-ble-board-scope.md) (Proposed). Open: the board runs (AC9) — the
  16 heap cells on a CardPuter and a T-Embed, then ADR 048 to Accepted and the "BLE scan"
  App-families row to the outcome its rule produces.
- [ ] **SETTINGS-01 — Settings app.** Specified separately. Depends on: DATA-01, CTRL-01.
  Verified by: the acceptance criteria of its own spec.

Chip libraries come from §6bis: 6bis.1 (CC1101) first, then 6bis.2 to 6bis.5. Each adds its
capability token to `tools/dbt/capabilities.py`, which REQ-01 checks against.

### Robots

- [ ] **bala** (M5Stack Core + M5Bala base): the balancing app (BALA-01, delivered), the status bars (LED-02, delivered, the owner's visual check open), the web remote (BALA-02, verified, PR open).
- [ ] **Spider robot** (owner, 2026-12-20): an 8-servo quadruped that came on a NodeMCU ESP8266. The owner chose to move it to an ESP32-S3 DevKitC on an adapter PCB of their own, not to port DuneOS to the ESP8266. The ESP8266 is a poor target: call0 ABI, about 80 KB of DRAM, DRAM not executable, about 32 KB of IRAM. No spec yet. In order:
  1. A PWM HAL written on the LEDC low-level layer (`ledc_ll`), not on the ESP-IDF driver (Phase 35). Today's `hal_pwm.h` has one channel, for the backlight.
  2. A `/dev/pwm` node, eight or more channels, with a duty and period ioctl.
  3. A servo library in the SDK (pulse width to angle, per-servo trim and limits).
  4. A gait library in the SDK (leg kinematics, walk, turn, stand).
  5. Its `board.yaml` once the owner's PCB pinout exists.

### Acquisition and instruments (owner, 2026-12-21)

The kernel and SDK should serve many kinds of projects, measurement included. Today the only instrument is i2cscope, on `/dev/logic0` ([ADR 020](../../docs/adr/020-logic-capture-device.md)). waves opens `.vcd` (the `opens:` association of [ADR 026](../../docs/adr/026-file-type-associations.md)). No spec yet. In order:

1. **ADC acquisition done properly.** A sampled `/dev/adc*` node, with a sample rate, a channel list, buffered DMA capture through the HAL on the LL layer (Phase 35), timestamps and calibration in volts. An app can then log or display an analog channel. Today the ADC only serves the battery reading.
2. **A real logic analyser.** `/dev/logic0` grows from i2cscope's sniffer into a general capture node: several channels, sample-rate selection, triggers (edge, pattern), a pre-trigger buffer, and capture through the LL peripherals (RMT/PARLIO/I2S/DMA, depending on the chip). The SDK gets protocol decoders: I2C (already in `sdk/proto`), SPI, UART, 1-Wire, CAN.
3. **Recordings in sigrok's `.sr` format.** A zip of the metadata and the logic and analog sample chunks, written by the capture apps on the SD, so PulseView opens them. waves opens `.sr` beside `.vcd`.
4. **The board as a USB instrument**, once DuneOS owns its USB stack (Phase 35). An app makes the board enumerate as a logic analyser that sigrok drives (a fx2lafw- or SUMP-compatible protocol), or as a CAN adapter in the socketCAN/candleLight (gs_usb) or Cyphal/canard style.
   - On the Espressif boards this is a nice-to-have.
   - It matters on the Atmel/SAM and STM32 boards of the later ports, where the chip has the USB device and CAN peripherals and no radio.

### App families

| Family | Boards | Board capability (`board.yaml`) | Prerequisite |
| --- | --- | --- | --- |
| Sub-GHz receive / analyse / replay own devices | `lilygo-t-embed-cc1101` | `lora` (`type: cc1101`, on `spi`) | 6bis.1, REQ-01 |
| NFC/RFID read | `lilygo-t-embed-cc1101` | `rfid` (`type: pn532`, on `i2c`) | 6bis.2, REQ-01 |
| WiFi tools (scan, channel analyser) — see [WIFISCAN-01](#wifiscan-01) | `m5stack-cardputer`, `lilygo-t-embed-cc1101` | `wifi` | REQ-01 |
| Bus and hardware tools | `m5stack-cardputer`, `lilygo-t-embed-cc1101` | `logic`, `i2c`, `uart` | none, the buses exist |
| IR receive (delivered, IR-01) / transmit and replay own devices (code-complete, IR-02, IR-03) | `lilygo-t-embed-cc1101` (receive and transmit); `m5stack-cardputer` (transmit only, `tx_pin: 44`, to confirm on the board) | `ir` (`rx_pin`, `tx_pin`; capabilities `ir_rx`, `ir_tx`) | 6bis.4 receive delivered (IR-01); transmit code-complete (IR-02), hardware run open |
| BLE scan, own-device tools | `m5stack-cardputer`, `lilygo-t-embed-cc1101` | none declared | BLE-01, 6bis.5 |
| GPS | `m5stack-cardputer` (Grove) | `uart` id 1, today the radar's | to decide |
| Audio (recorder, tuner) | `m5stack-cardputer`, `lilygo-t-embed-cc1101` | `audio.speaker` (`type: i2s`) on both boards; capture not declared yet | 6bis.3 |
| Utilities (files, notes, settings) | every board declaring `display` | `display` | DATA-01, SETTINGS-01 |
| Games | every board declaring `display` | `display`, `keyboard_matrix` for some | REQ-02 |

### First app

**`subghz_scan` — a receive-only CC1101 RSSI sweep on the T-Embed.** It comes first because it is
the first consumer of 6bis.1 and needs nothing more than register polling: no GDO interrupt, no
transmit. It declares `requires: {radio: cc1101}` (the token 6bis.1 adds), which makes it REQ-01's
first real capability token. On the CardPuter it is not warned about: it also declares
`capabilities: [radio]`, so dbt build-skips it by capability there (REQ-01 Q3). Prerequisites:
6bis.1, REQ-01.

**Code-complete, hardware run open** (CC1101-01: AC12/AC13 not yet run on a T-Embed);
side-loaded with `dbt deploy`, in no profile. CLAUDE.md's status table has no row for this section or for §6bis yet; adding
them is a follow-on.

### WIFISCAN-01

**`wifiscan` — a read-only WiFi scanner and 2.4 GHz channel analyser**
([spec](../../specs/SPEC-wifiscan-01-wifi-analyser-app.md)). One row per BSSID, hidden SSIDs included,
sortable by RSSI, SSID or channel; a channel view (AP count and strongest RSSI on channels 1-13);
a detail view; auto-refresh and active/passive scan, all reachable by intents through the action
menu. It never touches the radio: it starts `wifi_daemon` on demand and sends it the new
`SURVEY [PASSIVE]` verb, which publishes `/tmp/state/wifi_survey` (ADR 044), so it holds no NET
permission. The daemon calls the new kernel export `duneos_wifi_survey()` (per-BSSID records with a
DuneOS-owned auth enum, legacy table only, no ABI bump); `duneos_wifi_scan`, `SCAN`, `wifi` and
`iw` are unchanged. It declares `capabilities: [display, wifi]` and `requires: {wifi: true}` (the
new `wifi` marker token). Ships in `cardputer-full` (SD) and `t-embed-gfx` (flash).
Prerequisites: CTRL-01, REQ-01, INPUT-02. Verification: `test_wifiscan_model` (host),
`test_wifi_capability.py` (pytest), `idf.py build` and `dbt buildall` on both boards.

**Code-complete, hardware run open (AC12-AC15)**: the launch-and-navigate runs on the CardPuter
and the T-Embed, the 2-minute auto-refresh run while associated, and the `wifi_daemon` stack
figure after 10 `SURVEY` cycles.

---

