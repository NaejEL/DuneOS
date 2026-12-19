# ADR 071 — Sub-GHz raw capture: the RMT on GDO2, read as `/dev/lirc1`

**Status:** Proposed · 2026-12-18 — accepted once the headless T-Embed run passes (`specs/SPEC-subghz-03-raw-capture.md`, AC12 and AC13).

## Context

`subghz_replay` could replay a Flipper RAW `.sub` file but not make one. Recording needs the pulse widths of the CC1101's demodulated output at microsecond resolution; a userspace task polling a GPIO cannot keep that timing, and the replay path's bit-banging already shows the jitter ([ADR 009](009-driver-boundary.md), criterion 2: edge timing belongs in the kernel). The T-Embed wires the chip's GDO2 to GPIO38, declared in `board.yaml` and used by nothing, while GDO0 (GPIO3) is the async-TX data line and an ESP32-S3 strapping pin. The kernel already has an RMT receiver and a mode2 sample format for infrared (`/dev/lirc0`, [ADR 019](019-linux-device-interface-semantics.md)).

## Decision

- **The RMT captures GDO2.** A second receiver, on `lora.gdo2_pin`, runs the same one-microsecond-tick capture as the infrared receiver. The chip is configured from userspace (`cc1101_config_rx_async`: IOCFG2 serial data output, async serial, the preset's modulation and filter, SRX); the kernel only measures widths, so the chip protocol stays in userspace.
- **The node is `/dev/lirc1`**, LIRC mode2, receive only: `LIRC_GET_FEATURES` reports `LIRC_CAN_REC_MODE2`, `write()` returns `ENODEV`, `LIRC_SET_REC_TIMEOUT` is accepted. It is a second `lirc<N>`, so [047](047-fs-read-and-device-bits-at-call-time.md)'s `lirc<digits>` row (GPIO) already covers it and no permission bit is added. The two receivers are independent: each has its own channel, ring and single opener, and both can be open at once.
- **The driver exists only where the board wires the pin.** bspgen emits `CONFIG_DUNEOS_DRV_SUBGHZ_RX` and `DUNEOS_RADIO_RX_PIN` when `lora: {type: cc1101}` declares `gdo2_pin`; boardgen gives apps `DUNEOS_RADIO_RX_DEV`. The HAL's second receiver is compiled under the same option, so a board without it keeps the one receiver's static footprint.
- **The ring is allocated at open and freed at close** (256 words, 1 KiB of internal RAM), as is the RMT channel. A board that never records holds no RAM for it; the static cost on the T-Embed is the driver's state and the HAL's second receiver, about 400 bytes.
- **The gap bound is 32767 microseconds.** The RMT idle threshold is a 15-bit tick count, and this node's default receive timeout is that maximum so one burst train is not cut at a pause inside it. A longer silence is reported as one space of that length (the timeout word), so the saved gap between two bursts is a lower bound of the real one: a replay may space them closer than the original. Moving replay transmit onto the RMT is a separate follow-up and does not change this.
- **The converter is pure** (`sdk/radio/sub_capture.c`): pulses positive, spaces and the timeout word negative, runs of one sign merged, a leading space dropped, magnitude clamped at 99999 microseconds, at most 1024 samples (the replay buffer), the overflow word ends the capture. The worst case, 1024 clamped samples, serialises inside `subghz_replay`'s 8192-byte text buffer, so a capture is always replayable.
- **No squelch in the kernel.** Recording starts on the operator's command; the RSSI gate is userspace (see the SUBGHZ-04 amendment).

## Consequences

- ABI stays 10: no exported symbol, no struct change, the existing `lirc_ioctl.h` numbers are untouched. `hal_ir.h` is internal to the kernel and its receive functions now take a receiver id.
- Three of the ESP32-S3's eight RMT channels can be in use (infrared receive, infrared transmit, sub-GHz receive); with no signal an OOK slicer toggles constantly, the ring overruns, and the overflow word ends the capture instead of starving the system.
- The pin mapping (GPIO38 is GDO2) is proved by a headless self-test, not by reading the schematic: `run subghz_replay selftest` forces GDO2 through the chip's IOCFG2 and compares the captured runs with the timestamps of the toggles.
- The file is written after the receiver stops, never during: the CC1101, the SD card and the display share one SPI bus.
- `subghz_replay` gains FS_WRITE (permissions 869) to save a capture.

## Alternatives considered

- **A new `/dev/subghz0`.** A node with its own semantics would need a new permission row, ioctls and documentation for the same sample format; the Linux interface exists ([019](019-linux-device-interface-semantics.md)).
- **GPIO edge interrupts to a userspace task.** Rejected: the same jitter that makes bit-banged replay inexact, on the capture side.
- **Sharing `/dev/lirc0` and returning `EBUSY` while it receives.** Rejected: the ESP32-S3 has four RMT receive channels, and a remote and a capture need not exclude each other.

## Amendment — SUBGHZ-04: a capture that survives noise, and transmit on the RMT

Board reading of the first release: nothing could be recorded. With no carrier the
slicer output is noise and the line never idles, so the frame-end event that woke the
reader never came, a 256-word ring filled in milliseconds, and the "drop until the next
frame end" latch ended the capture on its first overflow, a few hundred noise samples in.

- **The ring wakes its reader mid-frame.** `ir_mode2_wake_due()` fires once when the ring
  holds 128 words, from a new optional `chunk_end` callback of the receive HAL (called after
  each partial RMT chunk). `/dev/lirc0` does not set it and is unchanged.
- **An overflow marks one gap, and capture resumes** once the reader has drained the ring to
  half (`ir_mode2_set_resume`), instead of at the next frame end. The converter counts the
  `LIRC_MODE2_OVERFLOW` word and closes the run with one 99999 us space; it no longer ends the
  capture. The ring is 2048 words (8 KiB of internal RAM, allocated at open as before).
- **A squelch exists, in userspace.** The app polls the chip's RSSI and keeps words only
  while a reading at or above a user threshold is at most a hold time old, plus a short
  pre-roll (`sub_gate`, `sdk/radio/sub_capture.c`). A late or missed poll cannot cut a burst:
  only the hold closes the gate.
- **Capacity.** The converter takes up to 16384 samples (64 KiB, on the app's heap). `.sub`
  files are parsed one character at a time and written through a sink, so no whole-file buffer
  exists on either side.
- **Transmit is the same node.** Opened for writing, `/dev/lirc1` claims a second, carrier-less
  RMT TX channel on `lora.gdo0_pin` (bspgen emits `DUNEOS_RADIO_TX_PIN`), and `LIRC_GET_FEATURES`
  adds `LIRC_CAN_SEND_PULSE`. One `write()` of mode2 words is one transmission, blocking until it
  is on the wire; the words are packed into RMT symbols in the interrupt as the hardware drains
  (`rf_tx_pack.c`, host-tested), so a frame of any length needs no symbol array and a run of
  32768 us or more is split, never clamped. The channel is claimed at open and released at close,
  never at boot; GDO0 idles low. One opener at a time still holds, so a node is receiving or
  transmitting. `cc1101_transmit_raw()` (userspace toggling) stays as the fallback for a
  transport without the node. No exported symbol or ABI struct changes.
- **Presets are the chip's full register sets.** `cc1101_config_rx_async` and
  `cc1101_config_tx_preset` load the whole async register set and PATABLE of each of the four
  presets (the 2-FSK deviation follows the preset), and a `Custom` preset loads exactly the
  register pairs of its file, refused above register 0x2E. The tables are listed as hardware
  facts from the CC1101 data sheet (SWRS061) and the published asynchronous configurations of
  the Flipper Zero presets; no Flipper source is copied (GPL-3.0 against this project's
  LGPL-3.0).
- **No region lock.** Transmit is allowed on every frequency the chip tunes
  (`cc1101_freq_word`); a frequency outside its bands is `-EINVAL` and nothing is sent. Local
  radio rules are the operator's responsibility. The app shows the frequency before it sends.
- **Rolling codes are recognised, not handled.** `sub_is_rolling_code()` labels a KeeLoq-shaped
  frame in a RAW capture. The app then explains the risk (a replay rarely works and can
  desynchronise the original remote) and asks for a second confirmation before sending.
  Nothing is decoded, decrypted, generated or guessed.

## Addendum: the unified `subghz` app and the static protocols (SUBGHZ-04, slices 3 and 4)

`subghz_replay` and `subghz_scan` are superseded by one app, `subghz` (Read, Read RAW, Saved,
Frequency Analyzer, Spectrum, Add Manually, Settings), which owns the radio for its whole life:
a single PSRAM sample buffer (16384 samples) and a single place that opens `/dev/lirc1`. The
headless checks keep their names: `run subghz selftest | noisetest | txtest`. The two old apps still
build and are still listed by the full profile until they are removed with `git rm -r` (an owner
step), so the board checks of earlier runs stay reproducible.

- **Decoders and encoders are userspace and pure** (`sdk/radio/sub_proto.c`): the kernel node is
  unchanged by slices 3 and 4. A frame is pulse-width coded and closed by a one-TE pulse and a long
  gap; the decoder measures TE over the whole frame, matches the nominal TE and bit count of
  Princeton, CAME, Nice FLO, Linear, GateTX and Holtek, and accepts only a frame confirmed by a
  second with the same key, so noise reads as nothing. The nominal values are facts from public
  protocol descriptions (PT2262 datasheet, the rtl_433 and Flipper documentation), re-entered, never
  copied from GPL source. The measured TE goes into the Key file.
- **KeeLoq is recognition only.** `sub_proto_decode()` labels a KeeLoq-shaped capture; the encoder
  returns `-EPERM` for it; the app shows no key, saves no Key file, and replays only a RAW capture
  after the risk sentence and a second confirmation (owner decision, 2026-12-19).
- **Hopping stays in the app.** Read retunes a running receiver (idle, frequency word, receive) with
  the antenna switch following the band, and resets its capture window and RSSI gate at each hop; a
  hop is made only after a dwell with nothing at or above the threshold.
- **No region setting.** The Settings screen holds transmit power and the default preset; the app
  shows and confirms the frequency before every send.
