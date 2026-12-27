# ADR 049 — Audio PCM device interface (`/dev/dsp`, OSS playback)

**Status:** Accepted · 2026-12-11

## Context

Both physical boards carry an I2S speaker amplifier — the CardPuter an NS4168,
the T-Embed a MAX98357A — and a PDM microphone. [ADR 009](009-driver-boundary.md)
already places I2S DMA in the kernel and codec configuration in userspace;
[ADR 019](019-linux-device-interface-semantics.md) says the node an app opens
copies Linux's structs, ioctl numbers and transfer model, and names every
deviation. What was left open (`docs/backlog.md`, PCM entry) was the interface
itself, whether the kernel mixes, and what the DMA ring may cost on the
no-PSRAM CardPuter. The ROADMAP's working name `/dev/pcm` had no Linux
counterpart.

## Decision

**Playback is the OSS `/dev/dsp` character device.** OSS is the only Linux PCM
interface whose data path is a plain `write()` of interleaved samples, so it
needs no ALSA `hw_params` machinery and no deviation for the transfer model.
Driver `drv_i2s.c`, Kconfig `CONFIG_DUNEOS_DRV_I2S`, emitted by bspgen when
`board.yaml` declares `audio.speaker`. The I2S block's vocabulary stays in
`arch/<arch>/hal/hal_i2s.c`, written on the register headers ([ADR 085](085-hardware-layer-on-ll-headers.md)).

1. **ioctls** (`<duneos/soundcard.h>`, Linux `<linux/soundcard.h>` values,
   including Linux's `(int)` cast):

   | ioctl | value | semantics |
   |---|---|---|
   | `SNDCTL_DSP_RESET` | `0x00005000` | stop now, discard what is queued |
   | `SNDCTL_DSP_SYNC` | `0x00005001` | block until what is queued has played |
   | `SNDCTL_DSP_SPEED` | `0xC0045002` | rate in Hz, clamped to 8000..48000, written back |
   | `SNDCTL_DSP_SETFMT` | `0xC0045005` | `AFMT_QUERY` (`0x00000000`) reads; anything else is written back as `AFMT_S16_LE` (`0x00000010`) |
   | `SNDCTL_DSP_CHANNELS` | `0xC0045006` | 1 or 2, clamped, written back; mono reaches both I2S slots |

   Any other command is `ENOTTY`; a NULL argument for the three value ioctls is
   `EFAULT`. The negotiation is a pure unit (`drivers/audio/pcm_params.c`)
   host-tested by `tests/host/test_pcm_params.c`, which pins every value above.
2. **One opener.** A second `open()` while the device is held fails with
   **`EBUSY`**; the stream playing is not disturbed. That is OSS on a card
   without hardware mixing. No kernel mixer: a mixing daemon is later Phase 30
   work on the [ADR 044](044-daemon-control-plane.md) control plane.
3. **RAM budget.** Nothing is allocated at boot. `open()` allocates the I2S
   channel and a DMA ring of **4 descriptors × 240 frames** (1920 B mono,
   3840 B stereo at S16), `close()` frees them. The open-time budget is
   **6144 B** of internal DRAM, ring and ESP-IDF driver state together; the
   HAL refuses an `open()` with `ENOMEM` when less is free, before ESP-IDF
   allocates anything, and logs what an open actually took to `klog`.
4. **Blocking.** `write()` blocks until DMA buffers free up; `close()` drains
   first. No `O_NONBLOCK`, `select()`/`poll()` readiness, `mmap` or
   `SNDCTL_DSP_GETOSPACE`.
5. **Capture is not provided.** Both microphones are PDM, a different I2S mode,
   and on the CardPuter the mic clock shares G43 with the speaker's word
   select, so capture needs exclusion against playback. `audio.mic` is declared
   and validated in `board.yaml` but generates nothing. Capture is AUDIO-04 (capture).

**Deviations from Linux OSS**, each a consequence of the hardware or the budget:

- The format after `open()` is `AFMT_S16_LE`, not `AFMT_U8`, and it is the only
  format.
- One `write()` takes at most one DMA ring (at most 3840 B) and returns that
  short count; the caller loops, as the libc's stdio already does. This bounds
  how long one call can hold the writer's task.
- An access mode that reads (`O_RDONLY`, `O_RDWR`) is refused with `EINVAL`.

**Permission.** `open("/dev/dsp")` needs the new `DUNEOS_PERM_AUDIO` (bit 11)
whatever the flags ([ADR 047](047-fs-read-and-device-bits-at-call-time.md)
table); `capability_map.py` maps it to `CONFIG_DUNEOS_DRV_I2S`. A new bit
changes no struct layout or calling convention: no ABI bump.

**Board and build.** `audio: { speaker: { type: i2s, bclk_pin, ws_pin,
dout_pin }, mic: { type: pdm, clk_pin, data_pin } }`, `chip:` a free-text note.
bspgen refuses an audio pin any other section declares, naming both owners;
mic and speaker may share one. The `audio` capability (`requires: {audio:
i2s}`) is keyed on the speaker's bus and links nothing; boardgen gives the app
`DUNEOS_AUDIO_DEV`.

## Consequences

- An app written against Linux OSS ports with its sample loop intact; the one
  `int`-sized ioctl argument and the short write are the porting cost.
- The CardPuter loses `/dev/uart0`: GPIO43 is the speaker's word select, and
  that UART had no header. The T-Embed's panel reset moves to SWRESET only
  (`display.rst_pin: -1`), freeing GPIO40 for LRCLK.
- `hal_i2s.c` is
  compiled only under `CONFIG_DUNEOS_DRV_I2S`, so a board without a speaker
  links none of it.
- Every board that declares a speaker must run the tone app after merge
  (LEG-37): this changes what those boards link and their boot driver path.

## Alternatives

- **ALSA naming (`/dev/snd/pcmC0D0p`) with OSS ioctls** — the ALSA name
  promises the ALSA ioctl set; mixing the two is a deviation with no payoff.
- **`/dev/pcm` with invented ioctls** — the ROADMAP's working name; nothing on
  Linux reads it, against ADR 019.
- **Kernel mixing of N streams** — buffers per stream on a 50-80 KiB heap, for
  a use (two sounds at once) nothing in the tree has.
- **Allocating the ring at boot** — the budget would be paid by every app on
  every boot, whether or not anything plays.

## Addendum 2026-12-19: boards with a codec behind the port (PORT-P4-09)

The Guition JC4880P443C has no bare I2S amplifier: an ES8311 codec sits on the
port, an NS4150 class-D amplifier behind its DAC, and the on-board microphone
feeds the codec's ADC. `/dev/dsp` stays the one interface; its reach grows.

- **Declared in `board.yaml`.** `audio.speaker` gains `mclk_pin` and `pa_pin`
  (`pa_active: high|low`), `audio.mic` may be `type: codec` with a `din_pin`
  (it takes the speaker's clocks), and `audio.codec` names the chip
  (`es8311`), its `i2c_id` (the kernel I2C stack is single-bus: 0) and its
  7-bit `addr`. bspgen refuses a codec on a bus the board does not declare,
  an address outside 0x08..0x77, an unknown chip, a codec-backed mic without a
  codec or with clock pins of its own, a PDM mic with `din_pin`, an `mclk_pin`
  or `pa_pin` without a codec, and any of these pins another section owns. It
  emits the MCLK, PA (and polarity), DIN, codec chip, bus and address defines
  and `CONFIG_DUNEOS_DRV_I2S_CODEC=y` only for a board that declares them; the
  two Xtensa boards' generated files do not change by one byte.
- **The kernel programs the codec.** Register sequences are a pure unit
  (`lib/es8311`), written from Espressif's esp_codec_dev ES8311 driver (the
  `coeff_div` rows with MCLK = 256 x rate, slave mode, MCLK from the pin,
  16-bit I2S on both serial ports) and held to it by a host test. `open()`
  programs the path for the direction, reads every register back (a mismatch
  fails the open with `EIO` and names the register) and `SNDCTL_DSP_SPEED`
  reprograms the dividers. At registration the driver reads 0xFD/0xFE/0xFF once
  over the kernel I2C bus and logs `es8311 on i2c-0 0x18: id 83 11, rev xx`;
  with no answer the node is still registered and `open()` returns `ENODEV`.
  Nothing is allocated at boot.
- **Rates (Q4).** With MCLK = 256 x rate every rate of 8000..48000 uses the same
  dividers; only the DAC oversampling changes (0x20 up to 16 kHz, 0x10 above).
  Every rate is therefore accepted as asked and written back unchanged, as on
  the other boards.
- **The power amplifier** (`pa_pin`) follows the clock: low at registration and
  after every stream, high only after the first `write()` of a stream (the
  clock runs and the DAC is unmuted), low before a reset, a rate change or a
  close stops the clock. Capture never raises it. The sequencing is a pure
  state machine (`pcm_codec.c`), host-tested. `CONFIG_DUNEOS_AUDIO_PA_HOLD_OFF`
  (default n, set by no profile and by no bspgen output) keeps the line low and
  logs `pa: would raise` / `pa: would drop` instead, for bench runs that must
  make no sound.
- **Capture.** On a board whose mic is behind the codec `open(O_RDONLY)` creates
  the RX direction on the same port (DIN from `mic.din_pin`, BCLK, WS and MCLK
  from the speaker's pins) and programs the ADC path; `read()` blocks and
  returns at most one DMA ring of S16_LE. Access modes:

  | Mode | Codec board | PDM or no-mic board |
  | --- | --- | --- |
  | `O_WRONLY` | playback | playback |
  | `O_RDONLY` | capture | `EINVAL` |
  | `O_RDWR` | `EINVAL` | `EINVAL` |

  One opener at a time still holds: a second `open()` of any mode gets `EBUSY`;
  `write()` on a capture fd and `read()` on a playback fd get `EBADF`.
  `DUNEOS_PERM_AUDIO` now covers capture. Full-duplex waits for a mixer and an
  echo-cancelling use.
- **Evidence.** On close the HAL logs the TX starvation count of a playback
  stream or the RX overflow count of a capture stream.
- **Gains.** There is no mixer, so the codec unit fixes them: DAC volume
  register 0xA8 (-11.5 dB; 0xBF is 0 dB), ADC volume 0xBF (0 dB), PGA 30 dB and
  ADC scale 24 dB, the values esp_codec_dev leaves after open, judged on the
  board.
- **Why PDM capture stays out.** The CardPuter and T-Embed microphones are PDM
  and the CardPuter's mic clock shares G43 with the speaker's word select; their
  capture remains the open item named in the first part of this ADR.
- **Deviation.** Userspace can still reach the codec's address through
  `/dev/i2c-0` while the kernel owns it: no claim mechanism exists, and the
  headless test app reads the registers that way.
