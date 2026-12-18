# ADR 071 — Sub-GHz raw capture: the RMT on GDO2, read as `/dev/lirc1`

**Status:** Proposed · 2026-12-18 — accepted once the headless T-Embed run passes (`specs/SPEC-subghz-03-raw-capture.md`, AC12 and AC13).

## Context

`subghz_replay` could replay a Flipper RAW `.sub` file but not make one. Recording needs the pulse widths of the CC1101's demodulated output at microsecond resolution; a userspace task polling a GPIO cannot keep that timing, and the replay path's bit-banging already shows the jitter ([ADR 009](009-driver-boundary.md), criterion 2: edge timing belongs in the kernel). The T-Embed wires the chip's GDO2 to GPIO38, declared in `board.yaml` and used by nothing, while GDO0 (GPIO3) is the async-TX data line and an ESP32-S3 strapping pin. The kernel already has an RMT receiver and a mode2 sample format for infrared (`/dev/lirc0`, [ADR 019](019-linux-device-interface-semantics.md)).

## Decision

- **The RMT captures GDO2.** A second receiver, on `lora.gdo2_pin`, runs the same one-microsecond-tick capture as the infrared receiver. The chip is configured from userspace (`cc1101_config_rx_async`: IOCFG2 serial data output, async serial, the preset's modulation and filter, SRX); the kernel only measures widths, so the chip protocol stays in userspace.
- **The node is `/dev/lirc1`**, LIRC mode2, receive only: `LIRC_GET_FEATURES` reports `LIRC_CAN_REC_MODE2`, `write()` returns `ENODEV`, `LIRC_SET_REC_TIMEOUT` is accepted. It is a second `lirc<N>`, so [047](047-fs-read-and-device-bits-at-call-time.md)'s `lirc<digits>` row (GPIO) already covers it and no permission bit is added. The two receivers are independent: each has its own channel, ring and single opener, and both can be open at once.
- **The driver exists only where the board wires the pin.** bspgen emits `CONFIG_DUNEOS_DRV_SUBGHZ_RX` and `DUNEOS_SUBGHZ_RX_PIN` when `lora: {type: cc1101}` declares `gdo2_pin`; boardgen gives apps `DUNEOS_RADIO_CAPTURE_DEV`. The HAL's second receiver is compiled under the same option, so a board without it keeps the one receiver's static footprint.
- **The ring is allocated at open and freed at close** (256 words, 1 KiB of internal RAM), as is the RMT channel. A board that never records holds no RAM for it; the static cost on the T-Embed is the driver's state and the HAL's second receiver, about 400 bytes.
- **The gap bound is 32767 microseconds.** The RMT idle threshold is a 15-bit tick count, and this node's default receive timeout is that maximum so one burst train is not cut at a pause inside it. A longer silence is reported as one space of that length (the timeout word), so the saved gap between two bursts is a lower bound of the real one: a replay may space them closer than the original. Moving replay transmit onto the RMT is a separate follow-up and does not change this.
- **The converter is pure** (`sdk/radio/sub_capture.c`): pulses positive, spaces and the timeout word negative, runs of one sign merged, a leading space dropped, magnitude clamped at 99999 microseconds, at most 1024 samples (the replay buffer), the overflow word ends the capture. The worst case, 1024 clamped samples, serialises inside `subghz_replay`'s 8192-byte text buffer, so a capture is always replayable.
- **No squelch.** Recording starts on the operator's command and keeps noise; there is no RSSI gate.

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
