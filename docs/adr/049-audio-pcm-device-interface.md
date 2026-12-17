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
`board.yaml` declares `audio.speaker`. The ESP-IDF `i2s_std` vocabulary stays in
`arch/<arch>/hal/hal_i2s.c`.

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
- `esp_driver_i2s` is a REQUIRES of every Xtensa kernel, but `hal_i2s.c` is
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
