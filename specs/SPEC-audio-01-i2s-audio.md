Status: DELIVERED
Blocking questions: none
Files scope: docs/adr/049-*.md, docs/adr/README.md, docs/adr/047-fs-read-and-device-bits-at-call-time.md, docs/adr/014-capability-resolution.md, docs/backlog.md, ROADMAP.md, CLAUDE.md, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/include/duneos/soundcard.h, kernel/duneos_kernel/include/duneos/hal_i2s.h, kernel/duneos_kernel/src/drivers/audio/**, kernel/duneos_kernel/src/drivers/drv_uart.c, kernel/duneos_kernel/src/fs_perm.c, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, arch/xtensa_esp32s3/arch.cmake, arch/xtensa_esp32s3/hal/hal_i2s.c, boards/m5stack-cardputer/board.yaml, boards/lilygo-t-embed-cc1101/board.yaml, tools/duneos-bspgen.py, tools/dbt/capability_map.py, tools/dbt/capabilities.py, tools/dbt/boardgen.py, tools/dbt/magic.py, tools/dbt/tests/test_audio_*.py, tools/dbt/tests/test_bspgen_unknown_keys.py, tools/dbt/tests/test_bspgen_uart.py, tools/dbt/tests/test_bspgen_driver_symbols.py, tools/dbt/tests/test_boardgen_charger.py, tests/host/Makefile, tests/host/.gitignore, tests/host/test_pcm_params.c, tests/host/test_tone.c, tests/host/test_fs_perm.c, sdk/audio/**, apps/user/tone/**, specs/SPEC-audio-01-i2s-audio.md, .github/workflows/ci.yml, .knowledge/**
Depends on: SPEC-req-01-manifest-requires, SPEC-perm-03-console-vfs-paths
Priority: 2

# SPEC — AUDIO-01: I2S speaker output as an OSS-shaped `/dev/dsp`, `audio:` board section, `audio` capability, `tone` app
## Context
- **The need.** `ROADMAP.md:1398-1401` (§6bis.3) asks for "a kernel I2S driver (`drv_i2s` → `/dev/pcm`, `/dev/pcm_in`) plus an `audio:` board section, then userspace codecs. Shared with the CardPuter. Resolve the GPIO40 LRCLK/RST conflict here." `:1413` says "6bis.3 to 6bis.6 are not started: no pin, no line of driver code". Phase 30 (`:1830-1835`) lists `/dev/pcm` "ALSA-lite", a mixing daemon and `libwav`/`libsynth`.
- **The boundary is already settled.** ADR 009 (`docs/adr/009-driver-boundary.md:21,44`) puts I2S DMA in the kernel under criterion 2, and codec configuration in userspace (`:45`). ADR 019 says device nodes mirror Linux: copy Linux's structs, ioctl numbers and transfer model, keep ESP-IDF vocabulary in the HAL, and name any deviation in the interface header.
- **The interface is not settled.** `docs/backlog.md:20` says the interface is "ADR work first, code second". It asks for a PCM character-device pair with `open`/`read`/`write`/`close`, a small ioctl set for rate/format/channels, and blocking-until-drained. It leaves two questions to an ADR: (1) kernel mixing or a single opener; (2) the DMA buffer budget on the no-PSRAM CardPuter.
- ADR 014 (`docs/adr/014-capability-resolution.md:44,82`) defers the `audio:i2s_out` token "until concrete drivers exist".
- **Hardware the repo documents.** T-Embed CC1101: speaker MAX98357A over I2S on BCLK 46, LRCLK 40, DIN 7, and a PDM mic on DATA 42, CLK 39 (`ROADMAP.md:1348-1349`).
  - GPIO40 is also `display.rst_pin` (`boards/lilygo-t-embed-cc1101/board.yaml`, `rst_pin: 40`). `ROADMAP.md:1354-1362` prescribes `rst_pin: -1`, as LilyGO's own TFT setup does.
  - Both display paths already handle `-1`: `kernel/duneos_kernel/src/drivers/display/st7789_hw.c:83-88` and `sdk/display/libst7789.c:156-163`. Both also send `ST7789_SWRESET` unconditionally (`st7789_hw.c:90`, `libst7789.c:168`).
- **The CardPuter's audio pins are in no tracked file.** Neither `boards/m5stack-cardputer/board.yaml` nor any doc names them. M5Stack's published pinout for the ESP32-S3FN8 CardPuter is:
  - speaker NS4168: BCLK G41, LRCK G43, DATA G42;
  - mic SPM1423 (PDM): CLK G43, DATA G46.
  - That source is outside the repo, so see Q6.
- **The CardPuter has a GPIO43 conflict.** `board.yaml` declares `uart: id 0, tx_pin 43, rx_pin 44`. `drv_uart.c:36-52,81` registers `uart0` unconditionally and claims those pins at boot. Every board must define `DUNEOS_UART0_*`, because nothing in `drv_uart.c` guards it.
  - CLAUDE.md says UART0 on the CardPuter "has no physical header — inaccessible".
  - The only in-tree users of `/dev/uart0` are `uart_shell` (on kincony-A16 only) and `uart_echo` (T-Embed profiles; it falls back to stdio, `uart_echo.c:9-11`).
- **Precedents to follow.**
  - Device-interface ADR: ADR 021 (PWM).
  - Optional kernel driver: `logic`. It has a Kconfig symbol (`Kconfig:31`), a guarded SRCS entry (`kernel/duneos_kernel/CMakeLists.txt:139`), a HAL SRCS entry guarded the same way (`arch/xtensa_esp32s3/arch.cmake`), and a bspgen emission (`tools/duneos-bspgen.py:1001`).
  - Capability, host test and side-loaded app: NFC-01 / CC1101-01.
- **Gates this work must satisfy.**
  - `test_devfs_rows.py`: every registered node needs a row in `fs_perm.c` `dev_node_perm()` and in `tests/host/test_fs_perm.c`, because devfs is fail-closed (ADR 047).
  - `test_cmake_requires.py`: no REQUIRES entry may sit under a `CONFIG_DUNEOS_*` guard.
  - `test_bspgen_driver_symbols.py`: driver symbols are emitted only when the board declares the peripheral.
  - `test_magic_literals.py`: the lexicon must cover every generated macro segment.
  - The root `conftest.py` (LEG-38): no test may read a gitignored file.
- **Other limits.**
  - Permission bits run up to `DUNEOS_PERM_NET_RAW (1u << 10)` (`abi.h:52-62`), mirrored in `tools/dbt/capability_map.py:24-52`.
  - `DUNEOS_DEV_MAX_DRIVERS` is 16 (`dev_driver.h:30`).
  - The dev `ioctl` callback takes `int cmd` (`dev_driver.h:53`).
  - CI's pytest `FLOOR` is at `.github/workflows/ci.yml:74`.
  - CI's kernel-build matrix is derived from `boards/` (`ci.yml:189-240`), so both boards are built on every PR.
- rgkb has no note on audio or I2S; the index is fresh.

## Scope
1. **ADR 049, the audio PCM device interface** (049, not 048: BLE-01 took 048 on a parallel branch), Accepted and indexed in `docs/adr/README.md`. It settles:
   - the node name and ioctl model (Q1);
   - single opener vs mixing (Q3);
   - the RAM budget (Q4);
   - capture status (Q2);
   - every deviation from Linux, named.
2. **`<duneos/soundcard.h>`**: the OSS ioctl subset with Linux's numeric values (Q1).
3. **A pure, host-compiled kernel unit** at `kernel/duneos_kernel/src/drivers/audio/pcm_params.c`. It does rate/format/channel negotiation with OSS write-back semantics and ioctl dispatch decisions, and has no ESP-IDF include.
4. **The playback driver** `drv_i2s.c`, registering `/dev/dsp` behind `CONFIG_DUNEOS_DRV_I2S`.
   - It has a HAL `hal_i2s.h` / `arch/xtensa_esp32s3/hal/hal_i2s.c`. ESP-IDF `i2s_std` vocabulary stays in the HAL.
   - Channel and DMA allocation happen on `open`; release happens on `close`.
   - It self-registers with `DUNEOS_DRIVER_REGISTER`.
5. **Permissions:**
   - `DUNEOS_PERM_AUDIO = (1u << 11)` in `abi.h`;
   - the same bit in `capability_map.py` `PERM_NAMES` and `PERM_TO_CONFIG` (→ `CONFIG_DUNEOS_DRV_I2S`);
   - a `dsp` row in `fs_perm.c` → AUDIO, mirrored in `test_fs_perm.c` and in ADR 047's table.
6. **The `audio:` board section.**
   - Added to `KNOWN_BOARD_KEYS`.
   - The `speaker` sub-block is modelled: bspgen emits `CONFIG_DUNEOS_DRV_I2S=y` and the `DUNEOS_AUDIO_*` pin defines.
   - The `mic` sub-block is accepted, validated and not modelled (Q2).
   - bspgen refuses an audio pin that collides with any other declared pin (Q11).
   - Declared on both boards. T-Embed `display.rst_pin` becomes `-1` (Q7). The CardPuter's `uart: id 0` entry is removed, and `drv_uart.c` guards `uart0` on `DUNEOS_UART0_TX_PIN` (Q5).
7. **The `audio` capability.** A `CAPABILITY_MAP` entry keyed on the speaker declaration, a `boardgen` block emitting the device path (and the defaults the app needs), and `magic.py` lexicon classification of the new segments.
8. **`sdk/audio/libtone.c` + `include/duneos/tone.h`**: a pure, integer phase-accumulator tone generator (sine and square) that fills S16 buffers.
9. **`apps/user/tone`** (Q10): side-loaded, spawned, `requires: {audio: …}`, intents only.
10. **Tests:**
    - host suites `tests/host/test_pcm_params` and `tests/host/test_tone`;
    - pytest `tools/dbt/tests/test_audio_*.py`;
    - existing bspgen tests updated where the CardPuter-shaped fixtures assumed `uart: id 0`;
    - CI `FLOOR` raised by the number of pytest cases added.
11. **Correct every claim this makes stale**, in the same change:
    - `ROADMAP.md` §6bis inventory rows (`:1348-1349`), the 6bis.3 entry (`:1398-1401`), the "not started" sentence (`:1413`) and Phase 30's `/dev/pcm` line (`:1833`);
    - `docs/backlog.md:20`;
    - ADR 014 `:82`;
    - the `/dev` lists and driver table in `CLAUDE.md`.

## Acceptance criteria
- [ ] AC1 — `docs/adr/049-*.md` exists with `**Status:** Accepted`. It has a row in `docs/adr/README.md`. Its text names: the node path; each ioctl with its numeric value; the second-open errno; the open-time RAM budget in bytes; that capture is not provided; and each deviation from Linux OSS. Verified by reading both files.
- [ ] AC2 — `kernel/duneos_kernel/include/duneos/soundcard.h` defines these values, equal to Linux `<linux/soundcard.h>`:
  - `SNDCTL_DSP_RESET` = `0x00005000`
  - `SNDCTL_DSP_SYNC` = `0x00005001`
  - `SNDCTL_DSP_SPEED` = `0xC0045002`
  - `SNDCTL_DSP_SETFMT` = `0xC0045005`
  - `SNDCTL_DSP_CHANNELS` = `0xC0045006`
  - `AFMT_QUERY` = `0x00000000`
  - `AFMT_S16_LE` = `0x00000010`

  Asserted by `static_assert`s in `tests/host/test_pcm_params.c`.
- [ ] AC3 — `make -C tests/host test` passes, and `test_pcm_params` is in the Makefile `TESTS` list. It asserts at least the following:
  - SPEED: 8000, 22050 and 48000 are accepted and written back unchanged. 4000 writes back 8000 and 96000 writes back 48000.
  - SETFMT: `AFMT_S16_LE` writes back `AFMT_S16_LE`, `AFMT_QUERY` returns the current format, and any other format writes back `AFMT_S16_LE`.
  - CHANNELS: 1 and 2 are accepted; 0 writes back 1; 6 writes back 2.
  - An unknown cmd is rejected with `-ENOTTY`, and a NULL arg for SPEED/SETFMT/CHANNELS with `-EFAULT`.
  - Dispatch works when the ioctl number is passed through an `int` (the `dev_driver.h:53` signature).
- [ ] AC4 — `pcm_params.c` includes no ESP-IDF or FreeRTOS header. Verified because `test_pcm_params` compiles it with host `gcc -std=c17 -Wall -Wextra -Werror` (`tests/host/Makefile` flags).
- [ ] AC5 — `test_tone` (host) asserts the following:
  - A 1 s square wave at f ∈ {440, 1000, 3000} Hz and rate 16000 has 2f ± 1 sign changes.
  - The sine peak |sample| is within 1 % of the requested amplitude.
  - Rendering 2N frames in one call is byte-identical to two consecutive calls of N frames (phase continuity).
  - f = 0, or f > rate/2, is rejected with `-EINVAL`.
- [ ] AC6 — `kernel/duneos_kernel/include/duneos/abi.h` defines `DUNEOS_PERM_AUDIO (1u << 11)` and `DUNEOS_ABI_VERSION` is still `3`. `capability_map.PERM_NAMES[1 << 11] == "DUNEOS_PERM_AUDIO"` and `PERM_TO_CONFIG[1 << 11] == ["CONFIG_DUNEOS_DRV_I2S"]`, asserted in a pytest under `tools/dbt/tests/test_audio_*.py`.
- [ ] AC7 — `duneos_fs_perm_needed()` returns `DUNEOS_PERM_AUDIO` for `open("/dev/dsp")`, whatever the flags. `tests/host/test_fs_perm.c` asserts it, and `tools/dbt/tests/test_devfs_rows.py` passes. ADR 047's device table has a `dsp` → AUDIO row.
- [ ] AC8 — The following pytest passes. It builds every board dict in the test body and reads no generated file (LEG-38):
  - A board with `audio.speaker` makes `generate_sdkconfig_board()` contain `CONFIG_DUNEOS_DRV_I2S=y`, and `generate()` define `DUNEOS_AUDIO_BCLK_PIN`, `DUNEOS_AUDIO_WS_PIN` and `DUNEOS_AUDIO_DOUT_PIN` with the declared values.
  - A board without `audio:` produces neither the symbol nor any `DUNEOS_AUDIO_` define.
  - `audio` is in `KNOWN_BOARD_KEYS`.
- [ ] AC9 — bspgen exits non-zero on a board whose `audio.speaker` pin equals any pin declared in another section. The error names the pin and both owners. Tested with `display.rst_pin: 40` + `ws_pin: 40` and with `uart: [{id: 0, tx_pin: 43, …}]` + `ws_pin: 43`. A `mic` pin that equals a `speaker` pin (CardPuter G43) is accepted.
- [ ] AC10 — `python tools/duneos-bspgen.py boards/<b>/board.yaml` succeeds for every directory under `boards/`. A pytest regenerates the T-Embed and CardPuter outputs into `tmp_path` and checks that:
  - the T-Embed defines `DUNEOS_DISPLAY_RST_PIN -1` and `DUNEOS_AUDIO_WS_PIN 40`;
  - the CardPuter defines no `DUNEOS_UART0_` macro and does define `DUNEOS_UART1_TX_PIN 2`.
- [ ] AC11 — The `audio` capability works across boards:
  - `CAPABILITY_MAP` has an `audio` entry.
  - `boardgen.generate(..., ["audio"])` emits the `/dev/dsp` path macro for a board with a speaker.
  - An app manifest with `requires: {audio: …}` and `capabilities: [audio]` is resolved as buildable on a board with `audio.speaker` and skipped on one without. This is asserted in pytest through `dbt.cli.main()` or the module functions, never the `tools/dbt.py` wrapper.
  - `tools/dbt/tests/test_magic_literals.py` passes.
- [ ] AC12 — `tools/dbt/tests/test_cmake_requires.py` and `test_bspgen_driver_symbols.py` pass, with `esp_driver_i2s` in the unguarded `DUNEOS_KERNEL_REQUIRES` and `hal_i2s.c` in a `CONFIG_DUNEOS_DRV_I2S`-guarded SRCS entry.
- [ ] AC13 — CI's `kernel-build` job is green for every derived board, in particular `m5stack-cardputer`, `lilygo-t-embed-cc1101`, `esp32s3-qemu` and `esp32s3-qemu-psram`. Each `idf.py build` (via `dbt flash kernel --build-only`) adds no new compiler warning. The `qemu-smoke` legs stay green; those boards declare no `audio:`.
- [ ] AC14 — `python tools/dbt.py build` in `apps/user/tone` succeeds for the CardPuter and the T-Embed. `dbt info` shows that the manifest carries `DUNEOS_PERM_AUDIO` and a non-zero `heap_size`. The app appears in no `profiles/*/profile.yaml`.
- [ ] AC15 — `python -m pytest tools/dbt/tests -q` passes, with `FLOOR` in `.github/workflows/ci.yml` raised by exactly the number of pytest cases this change adds.
- [ ] AC16 — Run `grep -rn "/dev/pcm\b\|pcm_in\|6bis.3 to 6bis.6 are not started" ROADMAP.md docs CLAUDE.md`. It returns no line that presents them as the current design. ROADMAP 6bis.3 states "playback code-complete, capture open, hardware run open" and names this spec. The §6bis inventory rows for the speaker and mic say what is now declared.
- [ ] AC17 (post-merge, hardware, LEG-37) — On the CardPuter, run `tone` from the launcher or `run tone`:
  - a tone is audible from the speaker;
  - NAV changes its pitch, and VALIDATE toggles it;
  - BACK returns to the launcher within 1 s;
  - a second launch works without a reboot.
- [ ] AC18 (post-merge, hardware) — On the T-Embed, AC17 holds, using the rotary encoder for NAV. The display also comes up after a cold power-on **and** after the shell `reboot` command, with `rst_pin: -1`.
- [ ] AC19 (post-merge, hardware) — On both boards:
  - three consecutive boots show no stack-canary, end-of-stack watchpoint or `duneos_dev_register` failure in `klog`;
  - `ls /dev` lists `dsp`;
  - on the CardPuter, `free` after boot is not lower than the pre-merge image's figure by more than 512 B (the driver allocates nothing at boot; free may rise, since the dropped `uart0` no longer holds its buffers);
  - `free` after `tone` exits is within 256 B of `free` before launch.
- [ ] AC20 (post-merge, hardware) — The second-open check. While `tone` plays, a second `tone` instance gets `-1` with `errno == EBUSY` from its `open("/dev/dsp")`, and the first one keeps playing. The shell cannot be the second opener: it holds no `DUNEOS_PERM_AUDIO`, so devfs refuses it with `EACCES` before the driver is reached.

## Out of scope
- **Capture and the mic.** No PDM/I2S RX driver, no capture node and no level-meter app; the `mic:` declaration is only validated (Q2). Opening `/dev/dsp` with a read access mode fails with `EINVAL`.
- **Mixing and sound formats.** No mixing daemon and no kernel mixing (Q3). No `libwav`, `libsynth` or codec library. No ES8311 or other I2C-configured codec, so no CardPuter ADV support.
- **Device features.** No `select()`/`poll()` readiness on `/dev/dsp`, no `O_NONBLOCK`, `mmap` or `SNDCTL_DSP_GETOSPACE`, and no hardware volume.
- **Other Phase 30 work.** The `/board.info` audio fields (Phase 30) are not touched.
- **Other boards.** No `audio:` on `esp32s3-devkitc`, the QEMU boards, `esp32c3`, `esp32p4` or `kincony-A16`.
- **Generated files and ABI.** No hand edit of bspgen-generated files (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`). No `DUNEOS_ABI_VERSION` bump and no change to `duneos_api_t` or the manifest struct.
- **Other features.** Phase 26/27 work, IR, nRF24/BLE (6bis.4/6bis.5).

## Risks
- **DRAM on the CardPuter (no PSRAM, ~50-80 KiB free).** I2S DMA buffers must be internal and DMA-capable. Allocating them at boot would permanently cost every app, so allocation is deferred to `open`. A buffer sized for low latency at 48 kHz stereo can exceed the Q4 budget; the driver must refuse such an `open` (`-ENOMEM`) before ESP-IDF's own `ESP_ERROR_CHECK` would abort (Hard-Won Lesson on pre-flighting).
- **LEG-37.** This changes what both boards link (the `esp_driver_i2s` constructors) and the boot driver-init path that runs on `main_task`. AC17-AC19 must run on both boards right after merge. The driver's `init` callback must stay allocation-free and shallow.
- **Driver table capacity.** `DUNEOS_DEV_MAX_DRIVERS` is 16. Removing CardPuter `uart0` frees one slot, but a board with many drivers could overflow, and the failure is silent except for a klog line. AC19 checks it.
- **ioctl numbers above `INT_MAX`.** The OSS values do not fit in a signed `int` (`dev_driver.h:53` takes `int cmd`). If dispatch compares against an unsigned constant without the same cast, an ioctl silently returns `ENOTTY`. AC3 pins this.
- **Blocking writes.** A captured app that blocks in `write()` holds the shell's task, and a long write can starve the task WDT. That is why the app is spawned (`heap_size`), and why ADR 049 should bound a single `write()` to the DMA ring size.
- **Removing CardPuter `uart0`.** This drops `/dev/uart0` on that board. Today the CardPuter's `init.yaml` and profiles have no in-tree consumer of it. `test_bspgen_uart.py` builds its own fixture, so it is unaffected; only tests that assume every board has UART0 would break.
- **Strapping pin.** T-Embed GPIO46 is a strapping pin. As BCLK it is driven only after `open`, but a board that boots with the amp pulling it would misboot. Verify on hardware (AC18).
- **T-Embed display reset.** The `rst_pin: -1` change is relevant beyond audio: if the panel does not come up on SWRESET alone after a warm reboot, the display regresses. AC18 checks both cold and warm boot.
- **Speaker safety.** An open or close without ramping may pop, and a full-scale square wave is loud on a small speaker. The app's fixed amplitude (Q10) bounds that.
- **ESP-IDF VFS slots.** The I2S driver registers no esp_vfs entry, and `/dev/dsp` lives under the existing `/dev` mount, so no `VFS_MAX_COUNT` slot is consumed. A design that mounts audio separately would break this.

## Open questions
- Q1 — Node name and ioctl model. (a) OSS: `/dev/dsp`, Linux `<sys/soundcard.h>` numbers, `write()` of interleaved S16_LE, `SNDCTL_DSP_SYNC` drains, `close` drains. (b) ALSA naming `/dev/snd/pcmC0D0p` with OSS-style ioctls. (c) ROADMAP's `/dev/pcm`, with invented ioctls.
  Default: (a). It is the only Linux PCM interface whose transfer model is plain `write()`, so ADR 019 can be met without the ALSA hw_params machinery and without a named deviation for the data path. The ROADMAP's `/dev/pcm` wording is corrected. The driver file is `drv_i2s.c` and the Kconfig symbol is `CONFIG_DUNEOS_DRV_I2S`, as the ROADMAP names them.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Capture in this spec? (a) Playback only, with `audio.mic` declared and validated but not modelled. (b) PDM RX `/dev/dsp` read on both boards.
  Default: (a). Both mics are PDM, a different I2S mode from the speaker. On the CardPuter the mic clock shares G43 with the speaker's WS, so capture needs mutual exclusion against playback, which is not cheap. Capture becomes AUDIO-02.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Concurrency. (a) Single opener: a second `open` gets `EBUSY`. (b) Kernel mixing of N streams.
  Default: (a). This is OSS behaviour on a non-mixing card, and it is the frugal answer `docs/backlog.md:20` anticipates for the CardPuter. A mixer daemon (ADR 044 control plane) is later Phase 30 work.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — RAM budget.
  Default: zero heap at boot; channel and DMA allocated on `open`, freed on `close`; at most 6144 B internal DRAM held while open (for example 4 descriptors × 240 frames × 2 ch × 2 B = 3840 B plus descriptors and driver state). This keeps `tone` well inside the CardPuter's free heap. ADR 049 records the figure.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — CardPuter GPIO43 is both UART0 TX and speaker LRCK. (a) Remove `uart: id 0` from the CardPuter `board.yaml` and make `uart0` in `drv_uart.c` conditional on `DUNEOS_UART0_TX_PIN`. (b) Keep UART0 and let I2S re-route the pin at `open` through the GPIO matrix.
  Default: (a). CLAUDE.md states the port has no header and is inaccessible, and (b) leaves two peripherals contending for one pin.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — CardPuter pins are not in the repo.
  Default: M5Stack's published pinout for the ESP32-S3FN8 CardPuter, which is the chip `board.yaml` declares: speaker BCLK 41, WS 43, DOUT 42; mic PDM CLK 43, DATA 46. The CardPuter ADV (ES8311 codec over I2C) is a different board and out of scope. AC17 is the verification.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q7 — T-Embed GPIO40.
  Default: `display.rst_pin: -1` and GPIO40 becomes the LRCLK, as `ROADMAP.md:1360` prescribes. Both display paths already send SWRESET, so AC18 should confirm rather than discover.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q8 — Permission bit. (a) A new `DUNEOS_PERM_AUDIO (1u << 11)`. (b) Reuse an existing bit.
  Default: (a). Each device class has its own bit under ADR 047. Adding a bit changes no struct layout or calling convention listed in `abi.h:8-13`, so no ABI bump is needed.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q9 — `audio:` YAML shape.
  Default: `audio: { speaker: { type: i2s, bclk_pin, ws_pin, dout_pin }, mic: { type: pdm, clk_pin, data_pin } }`, with an optional free-text `chip:` comment-key (NS4168, MAX98357A) that is not emitted. The `requires:` token is `audio: i2s`.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q10 — App behaviour.
  Default: `apps/user/tone`, spawned (`heap_size` declared), side-loaded with `dbt deploy`, in no profile. It shows the current frequency on the display. NAV steps the frequency (100-4000 Hz, at least 10 steps). VALIDATE toggles a sine tone; BACK exits. It plays at 16 kHz mono S16 with a fixed amplitude of 25 % of full scale, and writes in chunks small enough to poll input at least every 50 ms.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q11 — Scope of the bspgen pin-collision check. (a) Audio pins against every other declared pin, excluding mic-vs-speaker sharing. (b) A general check across all sections.
  Default: (a). It resolves exactly the two conflicts this work creates. A general check would touch every board and is a separate LEG-style item.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q12 — Sample rates.
  Default: 8000-48000 Hz, with out-of-range requests clamped and written back as OSS does. Format S16_LE only; 1 or 2 channels, mono duplicated to both slots (both amps sum or select L/R in hardware).
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
