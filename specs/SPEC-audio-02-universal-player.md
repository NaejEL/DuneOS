Status: DELIVERED
Blocking questions: none
Files scope: specs/SPEC-audio-02-universal-player.md, sdk/audio/**, apps/user/audio_player/**, tests/host/test_wav.c, tests/host/test_rtttl.c, tests/host/Makefile, ROADMAP.md, .github/workflows/ci.yml
Depends on: AUDIO-01 / ADR 049 (/dev/dsp), sdk/audio/libtone.c
Priority: 2

# SPEC — AUDIO-02: one universal audio-file player app (WAV + RTTTL this cycle)
## Context
- AUDIO-01 / ADR 049 shipped `/dev/dsp`: an OSS-shaped I2S playback node. `open("/dev/dsp", O_WRONLY)` (EBUSY if held), `ioctl` SNDCTL_DSP_SPEED/SETFMT/CHANNELS negotiate 8000–48000 Hz / S16_LE / 1–2 ch with OSS write-back, `write()` streams interleaved S16 PCM in short counts (≤ one DMA ring, 3840 B), `close()` drains. `<duneos/soundcard.h>` carries the numbers. `DUNEOS_PERM_AUDIO (1u<<11)` gates it; the `audio` capability gives an app `DUNEOS_AUDIO_DEV` in `<duneos/board.h>`. No kernel/ABI change is needed to add a player (`DUNEOS_ABI_VERSION` stays 3).
- `sdk/audio/libtone.c` (+ `include/duneos/tone.h`): pure integer phase-accumulator synth (sine/square), caller-owned `tone_t`, chunk-stable phase, host-tested (`tests/host/test_tone.c`). The note-format decoders reuse it as the oscillator primitive.
- `apps/user/tone` is the existing template for an audio app: spawned (`heap_size`), `category: tools`, `permissions: 2853`, `requires: {audio: i2s}`, `capabilities: [display, audio]`, intents via `libinput`, guards on `#ifndef DUNEOS_AUDIO_DEV`, writes `CHUNK_FRAMES` then polls input.
- There is **no** existing WAV/RTTTL/MIDI/MP3 code anywhere in `sdk/` or `apps/` (grep clean).
- The ADR 026 "open with" file-handoff has **not** landed — `app_main(void)` takes no argv, and `apps/user/waves` (which declares `opens: [".vcd"]`) still runs its own `/sd` file browser. The player follows that same pattern: declare `opens:` for the future resolver, ship an in-app browser now.
- Naming: ROADMAP.md (`:1359`, `:1456`, `:1922`) and ADR 049 (`:56`) already use the label **"AUDIO-02"** for the deferred **capture/mic** follow-on. The PO's directive reuses AUDIO-02 for this player — see Q1.

## Scope
1. A pure, host-testable decoder layer under `sdk/audio/` behind one small interface (`sdk/audio/include/duneos/audio_decode.h`): `probe()` classifies by magic, `open()` fills a `pcm_format_t {rate, channels, fmt=S16_LE}`, `read_pcm()` fills S16 frames on demand, `close()`. State caller-owned; ADR 001 (`int` 0 / -errno); no float, no ESP-IDF, no FreeRTOS, no allocation in the hot path. Input arrives through a caller-supplied read/seek callback pair + `void*` ctx (Q3), so the pure layer holds no fd and host tests feed in-memory buffers (LEG-38).
2. Tier 1 decoders, both reliable this cycle:
   - `sdk/audio/libwav.c` — canonical RIFF/PCM WAV, 8-bit (unsigned→S16) and 16-bit, mono/stereo, stream-decoded chunk by chunk (never the whole file in RAM); a non-PCM / compressed WAV (format tag ≠ 1) is rejected with `-ENOTSUP`.
   - `sdk/audio/librtttl.c` — Nokia/Flipper RTTTL ringtone text: parse the `d`/`o`/`b` defaults and the note list, render monophonic through `libtone` to S16 PCM.
3. `apps/user/audio_player` — one launchable app: an in-app `/sd` browser lists supported files; on select it dispatches on extension then confirms by `probe()`, configures `/dev/dsp` from the decoder's `pcm_format_t`, and pumps PCM in chunks (looping short writes) while polling input every ≤ 50 ms for BACK. `category: utilities` (LAUNCH-01), `requires: {audio: i2s}`, `capabilities: [display, audio]`, `permissions` include `DUNEOS_PERM_AUDIO|FB|INPUT|FS_READ|GPIO|SPI`, `heap_size` declared (spawned — `write()` blocks), `opens: [".wav", ".rtttl", ".txt"]`.
4. Host tests `tests/host/test_wav.c` and `tests/host/test_rtttl.c`, added to the `tests/host/Makefile` `TESTS` list, each **constructing** the byte buffers it asserts against inline (LEG-38 — no gitignored artefact read).
5. ROADMAP.md: add an AUDIO-02 player row, and an AUDIO-03 follow-on row for MP3 + MIDI with the honest reason each is deferred (see Q1/Q2 and the MIDI verdict below). Correct the stale AUDIO-02 (capture) label per Q1.

## Acceptance criteria
- [ ] AC1 — `sdk/audio/include/duneos/audio_decode.h` declares one interface with `probe`, `open`, `read_pcm`, `close`, a caller-owned decoder state and a `pcm_format_t {rate, channels, fmt}`; `read_pcm(st, int16_t *out, size_t max_frames, size_t *got)` returns 0 with `*got>0` while data remains, 0 with `*got==0` at end-of-stream, and `-errno` on error (ADR 001). Verified by reading the header; the header includes no `esp_*`/`freertos` header and no `<math.h>`/float type.
- [ ] AC2 — `make -C tests/host test` passes with `test_wav` and `test_rtttl` in `TESTS`, both compiled with the Makefile's `gcc -std=c17 -Wall -Wextra -Werror` against the pure decoder sources only (no ESP-IDF include path).
- [ ] AC3 — `test_wav` constructs WAV byte buffers inline and asserts: (a) a 16-bit mono PCM buffer with known samples decodes to those exact S16 samples; (b) an 8-bit unsigned mono buffer decodes with each byte `b` mapped to `(int16_t)((b-128)<<8)`; (c) a 16-bit stereo buffer decodes interleaved L/R unchanged and reports `channels==2`; (d) reading the same stream in N-frame chunks is sample-for-sample identical to one full read (streaming continuity); (e) a header whose format tag ≠ 1 (e.g. 0x0011) returns `-ENOTSUP`; (f) a header truncated before `data` returns `-EINVAL` (or `-EIO`), never reads out of the buffer, and never asserts.
- [ ] AC4 — `test_rtttl` constructs RTTTL strings inline and asserts: (a) a header `name:d=4,o=5,b=63:` sets the parsed defaults (duration, octave, bpm) read back from the decoder state; (b) a known tune (e.g. a one-octave scale) yields the expected note count, each note's PCM frame length matching `bpm`/duration within ±1 frame, and a rest/pause note rendering silence (all-zero S16); (c) a dotted note is 1.5× its base duration; (d) the rendered tone frequency for a named note matches the equal-tempered value, checked by the sign-change count of the S16 output (same technique as `test_tone`); (e) reading a tune in N-frame chunks is identical to one full read; (f) a malformed note token returns `-EINVAL` without reading past the string.
- [ ] AC5 — `apps/user/audio_player/duneos.yaml` has `category: utilities` (one of the LAUNCH-01 set), `requires: {audio: i2s}`, `capabilities: [display, audio]`, a `permissions` value whose bits include `DUNEOS_PERM_AUDIO (2048)`, `DUNEOS_PERM_FB`, `DUNEOS_PERM_INPUT` and `DUNEOS_PERM_FS_READ`, a non-zero `heap_size`, and `opens:` listing the Tier-1 extensions. `python -m pytest tools/dbt/tests/test_pure_logic.py -q` stays green (it enforces that every launcher-visible user app declares a valid category).
- [ ] AC6 — `python tools/dbt.py build` in `apps/user/audio_player` succeeds for `m5stack-cardputer` and `lilygo-t-embed-cc1101`, with no new compiler warning; `dbt info` shows `DUNEOS_PERM_AUDIO` in the manifest permissions. The app is in no `profiles/*/profile.yaml` (side-loaded with `dbt deploy`).
- [ ] AC7 — No kernel, HAL or ABI change: `git diff --stat` touches no file under `kernel/`, `arch/`, `tools/duneos-bspgen.py`, `tools/dbt/boardgen.py`, or `abi.h`; `DUNEOS_ABI_VERSION` is unchanged (3). The player opens `/dev/dsp` through the AUDIO-01 interface only.
- [ ] AC8 — The player never loads a whole file into RAM: the read path reads from the source in bounded chunks and holds at most one decode window plus one DMA-ring-sized PCM buffer at a time (verifiable by inspection — no `malloc(file_size)`, no full-file `read`).
- [ ] AC9 — ROADMAP.md has an AUDIO-02 (player) row naming this spec and its Tier-1 scope, and an AUDIO-03 follow-on row covering MP3 and SMF/MIDI with the deferral reason. `grep -n "AUDIO-02\|AUDIO-03" ROADMAP.md` shows the player and capture items carry distinct, unambiguous labels (Q1).
- [ ] AC10 (post-merge, hardware, LEG-37) — On the **CardPuter**, launch `audio_player`: the browser lists a `.wav` and a `.rtttl` placed on `/sd`; selecting the WAV plays audibly and recognizably; selecting the RTTTL plays a recognizable ringtone melody; BACK stops playback and returns to the browser/launcher within 1 s; a second launch works without a reboot.
- [ ] AC11 (post-merge, hardware) — AC10 holds on the **T-Embed CC1101** (navigation via its rotary encoder/keys).
- [ ] AC12 (post-merge, hardware) — On both boards, three consecutive plays show no stack-canary, end-of-stack-watchpoint or allocator-corruption line in `klog`; `free` after the player exits is within 1 KiB of `free` before launch (bounded, no leak).

## Out of scope
- **MP3** — needs a real decoder vendored in `third_party/` (libhelix / esp-audio-codec); real-time decode is tight on the no-PSRAM CardPuter. AUDIO-03.
- **Standard MIDI File (SMF type 0/1)** — deferred to AUDIO-03 (see verdict below); not half-implemented here.
- **Capture/recording, the mic, and `/dev/dsp` read access** — AUDIO-01 already excludes them; the prior capture follow-on is renamed per Q1.
- **Any kernel/HAL/driver/bspgen/boardgen/ABI change**, and any hand-edit of bspgen-generated files.
- **The ADR 026 "open with" resolver / launch-argument handoff** — the app ships its own `/sd` browser; `opens:` is declared only for when the resolver lands.
- **Mixing, volume control, seek/scrub UI, playlists, format conversion beyond S16_LE / 8000–48000 Hz / 1–2 ch** (whatever `/dev/dsp` already accepts).

## Risks
- **No-PSRAM CardPuter (~50–80 KiB free heap).** Decode must stream; a WAV decode window + one PCM chunk + gfx state must stay well inside free heap. AC8/AC12 bound it. A WAV at 44100 Hz stereo is within `/dev/dsp` range but doubles the per-chunk byte rate — the chunk/poll cadence must keep BACK responsive and not starve the task WDT.
- **Short writes.** `/dev/dsp` `write()` returns at most one DMA ring; the player must loop. Missing the loop truncates audio silently.
- **LEG-37.** A pure userspace side-loaded app links nothing new into the kernel, but AC10–AC12 still require on-board runs on both boards post-merge (audible WAV + recognizable RTTTL).
- **RTTTL/WAV edge inputs from SD are untrusted bytes.** The decoders must bound every read against the supplied length and reject malformed input with `-errno` rather than over-read or assert (AC3f, AC4f) — a crash in a captured-vs-spawned context and WDT reboot risk otherwise.
- **AUDIO-02 label collision** with the existing capture follow-on in ROADMAP/ADR 049 (Q1) — leaving both unresolved makes the roadmap ambiguous.

## Open questions
- Q1 — The label "AUDIO-02" already denotes the deferred **capture/mic** follow-on in ROADMAP.md (`:1359`, `:1456`, `:1922`) and ADR 049 (`:56`). (a) Give the player AUDIO-02 (PO directive) and renumber the capture item; (b) give the player a free id (e.g. AUDIO-04) and leave capture as AUDIO-02.
  Default: (a) — the player is AUDIO-02 per the PO; in the same change, relabel the capture references to "AUDIO-04 (capture)" so every id is unique. Non-blocking.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Does SMF/MIDI land this cycle or defer to AUDIO-03?
  Default: defer to AUDIO-03 (feasibility verdict below). Non-blocking.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Decoder input abstraction: (a) a caller-supplied `read`/`seek` callback pair + `void* ctx`; (b) a raw POSIX fd int.
  Default: (a) — keeps the pure layer fd-free and lets host tests feed in-memory buffers (LEG-38); the app wires the callbacks to `read()`/`lseek()` on the SD fd. Non-blocking.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Render rate/amplitude for the note format (RTTTL).
  Default: 22050 Hz mono S16 at ~25 % of full scale (matching the `tone` app's speaker-safety amplitude). Non-blocking.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Does the decoder interface need its own ADR?
  Default: no — it is an SDK-library contract documented in `audio_decode.h`, within ADR 049's audio scope; no new device node or ABI. Non-blocking.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — File selection UX while ADR 026 is unlanded.
  Default: an in-app `/sd` browser filtering on the supported extensions, as `apps/user/waves` does; `opens:` declared for the future resolver. Non-blocking.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).

---

## MIDI feasibility verdict: DEFER to AUDIO-03

Defer. WAV is a genuine streaming binary decoder and RTTTL is a note-list synth — together with the shared decoder interface, the app, the in-app browser and two host suites, that is already a full, reviewable cycle. SMF is materially harder than both combined: type-1 files hold several concurrent tracks that must be merged in delta-time order, which on a no-PSRAM target forces either whole-file buffering (violating the PO's "never load a whole file into RAM" constraint and the ~50–80 KiB heap) or N simultaneous read windows plus running-status/variable-length-quantity/tempo-meta parsing and a fixed-voice polyphonic synth with a documented voice cap and graceful degradation. That is a decoder design in its own right, and squeezing it into this cycle is exactly the "half-doing it" the PO warned against — it would compete for the same review budget and risk a shaky melody approximation. RTTTL already delivers the Flipper note-format flagship the PO cares about, so nothing user-visible is lost by shipping Tier 1 reliably and giving MIDI its own cycle alongside MP3 in AUDIO-03.
