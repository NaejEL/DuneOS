# SPEC — PORT-P4-09: audio on the Guition JC4880P443C (ES8311 codec, NS4150 amp, on-board mic) through `/dev/dsp`

Status: APPROVED (2026-12-19, orchestrator under the owner's autonomy mandate; Q1-Q15 defaults; owner may revisit Q1)
Blocking questions: none
Files scope: boards/guition-jc4880p443c/**, profiles/guition-jc4880p443c-default/**, tools/duneos-bspgen.py, tools/dbt/boardgen.py, tools/dbt/board_facts.py, tools/dbt/capability_map.py, tools/dbt/tests/**, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/src/drivers/audio/**, kernel/duneos_kernel/include/duneos/hal_i2s.h, arch/riscv32/arch.cmake, arch/xtensa_esp32s3/hal/hal_i2s.c, lib/es8311/**, apps/user/test_audio/**, tests/host/**, tests/board/**, docs/adr/049-audio-pcm-device-interface.md, docs/adr/009-driver-boundary.md, docs/adr/README.md, docs/dev/**, docs/user/**, project/port-inventory.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md, .github/workflows/ci.yml, specs/SPEC-port-p4-09-audio.md
Delivered when: the headless Guition run (AC15, USB 3-1) passes; the owner confirms the listening and clap checks of AC16 in one short session. If AC12 finds a differing byte in an Xtensa kernel loadable section or in an Xtensa `.dap` other than the new `test_audio`, the LEG-37 two-board run must also pass. That run is CardPuter (USB 3-2) and T-Embed (USB 3-4): three boots to the launcher each, `test_audio tone` meets AC15 R4's timing bound on both, `run test_crash` returns to the prompt, and no canary, end-of-stack or watchdog report appears.

## Owner constraint 2026-12-19 (overrides the criteria below)

No sound is played on the board during any run, and no pop either: the NS4150 PA (GPIO11) stays low in every board run. The driver has `CONFIG_DUNEOS_AUDIO_PA_HOLD_OFF` (default n, never set by a profile or by bspgen), which makes the PA edges log `pa: would raise/drop (GPIO<n>)` instead of driving the pin. The test kernel is built with it set. AC15 R4/R5 run as DMA-timing tests with the PA held off; the PA edge order is proven by the host test of the pure PA sequencer and by those klog_d lines (R4's "PA read 1" is replaced by the two would-raise/would-drop lines in order). Capture (R6) is silent and runs as specified. AC16 H1-H3 move to owner checks, run later and only with the owner's agreement; H4 (clap) is silent for the speaker and stays.

## Context

**Today on the Guition: nothing.** `boards/guition-jc4880p443c/board.yaml` (origin/main 5ea413c8) declares no `audio:` block. Its "Left undeclared" list reads `audio ES8311 + NS4150 amp: MCLK 13, BCLK 12, LRCK 10, DOUT 9, DIN 48, PA 11`. Bench fact from the PO: the ES8311 answers at 0x18 on i2c 0 (GPIO7/8), and register 0xFD reads 0x83.

**Pins, checked against each source.** "Sheet 3" is the vendor PNG `/tmp/claude-1000/s/911370605756/scratchpad/vendor/3_ESP32-P4.png`, the right-hand net table. "GBSP" is Guition's demo BSP, `/tmp/claude-1000/s/911370605756/scratchpad/vendor/bsp.h` and `bsp.c`; its header still reads "ESP32-P4 Function EV Board" because it is Espressif's BSP with the pins changed. "UMP" is `ultramcu_guition-jc4880p4-bsp_src_board_p4_pins.h` under `/tmp/claude-1000/s/911370605756/scratchpad/src/`.

| Signal | GPIO | Sheet 3 net | GBSP | UMP | Other |
|---|---|---|---|---|---|
| MCLK | 13 | `CODEC_I2S0_MCLK` | `bsp.h:74` `BSP_I2S_MCLK` | `:110` | alexex1993 `board_pins.h` `PIN_I2S_MCLK 13` [S] |
| BCLK | 12 | `CODEC_I2S0_SCLK` | `bsp.h:73` `BSP_I2S_SCLK` | `:113` | same |
| LRCK/WS | 10 | `CODEC_I2S0_LRCK` | `bsp.h:75` `BSP_I2S_LCLK` | `:116` | same |
| DOUT (P4→codec DSDIN) | 9 | `CODEC_I2S0_DSDIN` | `bsp.h:76` | `:119` | same |
| DIN (codec ASDOUT→P4) | 48 | `ES7210_SDOUT` (inherited label, see below) | `bsp.h:77` `BSP_I2S_DSIN` | `:122` | same |
| PA enable (NS4150 STD) | 11 | chip pin 15, net `PA_CTRL` | `bsp.h:78` `BSP_POWER_AMP_IO`; `bsp.c:283-284` `pa_pin`, `pa_reverted = false` (active high) | `:125` `BOARD_P4_AMP_PA_EN` | vendor `1_PWR.png` "SPEAKER": `PA_CTRL` → NS4150 pin 1 `STD`; alexex1993 "active high, R19 10K pull-down" |
| Codec I2C | SDA 7 / SCL 8, addr 0x18 | `ES_I2C_SDA/SCL` → GPIO7/8 | `bsp.c:268` `ES8311_CODEC_DEFAULT_ADDR` | `:41` | alexex1993 `I2C_ADDR_ES8311 0x18`, `ES8311_CHIP_ID1 0x83`, `ID2 0x11` [S][H] |

One source disagrees: `kdmukai_esp-board-common_boards_guition_jc4880p443_board_config.h:197-208` gives DIN 11 and PA 53. That file disables audio and says itself "the codec I2S/PA pins need a trace pass". Sheet 3 contradicts it: GPIO11 carries `PA_CTRL`, and no audio net reaches GPIO53. The five agreeing sources are retained.

**The mic is on the ES8311 ADC, not on a P4 ADC pin.**
- The vendor sheet `7_OTHER.png`, "ADC&AEC", corresponds to ultramcu sheet 05 "MSM381 analog mic (ADC/AEC)" (`ultramcu_guition-jc4880p443c-i-w_README.md:208`). On it MIC1, an MSM381A3729H9CP analog MEMS mic, is powered from `ADC_MICBIAS12`, and its output leaves differentially as `ADC_MIC1_P`/`ADC_MIC1_N` (R14 0R). No net goes to a P4 GPIO.
- Sheet 3 sends nothing analog from the mic to the P4. The only codec-to-P4 data line is GPIO48.
- GBSP builds the mic through the ES8311 (`bsp.c:303-340`): `codec_mode = ESP_CODEC_DEV_WORK_MODE_BOTH`, `digital_mic = false`, `use_mclk = true`, `master_mode = false`. The I2S default is full duplex, mono, 16-bit, 22050 Hz (`bsp.c:79-83`, `:228`).
- alexex1993's netlist trace says "MIC1 → ES8311 MIC1 (differential, MICBIAS)" and "no ES7210", so the `ES7210_SDOUT` name on GPIO48 is an inherited label.
- **Not seen here:** ultramcu sheet 01, the ES8311 itself, is not in the local vendor copy. The MIC1P/N to ES8311 connection therefore rests on the alexex1993 trace and GBSP. The `MICBIAS12` net name is ES7210 vocabulary. `agillis…jc4880p443.yaml:154-158` declares an `es7210` at 0x36, but 0x36 is the camera SCCB address (`board.yaml` i2c comment). AC15 R3 settles the question on the board.
- **Consequence:** capture is ordinary I2S standard-mode RX on the speaker's own BCLK/WS, with data on GPIO48. It is not PDM. One I2S port serves both directions.

**The existing audio architecture (ADR 049, AUDIO-01).**
- `kernel/duneos_kernel/src/drivers/audio/drv_i2s.c` registers `/dev/dsp` (prio 5, `CONFIG_DUNEOS_DRV_I2S`). There is one opener, and a second open gets `EBUSY`. `O_WRONLY` only: other access modes get `EINVAL` (`drv_i2s.c:39`). The ring is allocated on `open()` and freed on `close()`.
- `pcm_params.c` handles OSS negotiation: S16_LE only, rate clamped to 8000..48000, 1 or 2 channels. It is host-tested by `tests/host/test_pcm_params.c`.
- `duneos/hal_i2s.h` and `arch/xtensa_esp32s3/hal/hal_i2s.c` implement TX only, master role, Philips framing, with `.mclk = I2S_GPIO_UNUSED` and `.din = I2S_GPIO_UNUSED` (`hal_i2s.c:91-97`). The open is pre-flighted against `PCM_OPEN_BUDGET_BYTES` = 6144 B of internal DRAM.
- ADR 049 §5 says "Capture is not provided": both Xtensa mics are PDM, and the CardPuter mic clock shares G43 with the speaker WS. Capture is labelled AUDIO-04.
- bspgen `AUDIO_BLOCKS` (`tools/duneos-bspgen.py:284-287`) accepts `speaker: {type: i2s, bclk_pin, ws_pin, dout_pin, chip}` and `mic: {type: pdm, clk_pin, data_pin, chip}`. It emits `DUNEOS_AUDIO_BCLK/WS/DOUT_PIN` (`:1040-1047`) and `CONFIG_DUNEOS_DRV_I2S=y` when a speaker is declared (`:1605`). It refuses an audio pin that another section owns (`:354-366`).
- `boardgen.py:401-414` emits `DUNEOS_AUDIO_DEV "/dev/dsp"` for apps. The capability is `requires: {audio: i2s}`. The permission is `DUNEOS_PERM_AUDIO` (bit 11, `fs_perm.c:101`).
- How the CardPuter is declared: `audio.speaker {type: i2s, chip: NS4168, bclk 41, ws 43, dout 42}` and `audio.mic {type: pdm, chip: SPM1423, clk 43, data 46}`. The T-Embed is the same with a MAX98357A. Neither has an MCLK, a codec or an amp enable pin.
- Apps on `/dev/dsp`: `apps/user/tone` and `apps/user/audio_player`, plus `sdk/audio/libtone.c`, `libwav.c` and `librtttl.c`. Both apps are display+input interactive. The Guition has no input yet, so neither can drive a headless run.
- Neither the SDK nor the kernel has an ES8311 (or any codec) library: no hit for `es8311`/`es8388`/`codec` under `sdk/`, `kernel/`, `arch/`, `lib/`.

**On RISC-V.**
- `arch/riscv32/arch.cmake` does not compile `hal_i2s.c` and does not require `esp_driver_i2s`. The Xtensa module does both (`arch/xtensa_esp32s3/arch.cmake:60-61`, `:100`).
- ESP-IDF 6.0.1 on the P4 routes MCLK out through `esp_clock_output_start` on any GPIO (`esp_driver_i2s/i2s_common.c:945-956`) and supports APLL (`soc_caps.h:327`).

**The ADR 009 boundary.**
- The matrix puts "Audio I2S DMA" in the kernel (criterion 2) and "Audio codec config (PCM5102, ES8388)" in userspace as a one-shot I2C config (`009:44-45`).
- The same ADR's first exception makes a peripheral declared in `board.yaml` a kernel resource.
- Here the codec is board-declared, and its dividers depend on the rate an app negotiates through `SNDCTL_DSP_SPEED`. The PA must follow the I2S clock (pop) and is invisible to an OSS app. A userspace codec library would require every `/dev/dsp` app, `tone` included, to link a board-specific library, open `/dev/i2c-0` and a GPIO, and hold the I2C and GPIO bits. That contradicts ADR 049's "an app written against Linux OSS ports with its sample loop intact". See Q1.

**RAM.** The Guition is a PSRAM board. Kernel-ready free internal RAM is 542127 B (PORT-P4-03 R5). Nothing in this slice may be allocated at boot (ADR 049 §3).

## Scope

1. In `board.yaml`, declare the Guition speaker, codec, PA pin and mic with a `# source:` citation per pin (Q2 schema). bspgen and boardgen validate it and emit the codec facts, but only for a board that declares them.
2. A kernel-side ES8311 bring-up behind `/dev/dsp` (Q1):
   - a probe and chip-ID log at driver registration;
   - register programming on `open()` and on every `SNDCTL_DSP_SPEED`/`CHANNELS` change;
   - PA (GPIO11) sequencing around the running I2S clock;
   - codec powered down and PA low on `close()`.
   The register sequence and coefficient choice form a pure unit with no ESP-IDF include, host-tested (Q6).
3. The HAL gains an MCLK output and an RX direction. Both remain unused on boards that do not declare them. The RISC-V arch module compiles `hal_i2s.c` under `CONFIG_DUNEOS_DRV_I2S`.
4. Capture: `open("/dev/dsp", O_RDONLY)` and `read()` of S16_LE on a board whose mic is behind the codec (Q3). PDM boards keep `EINVAL`, and AUDIO-04 is unchanged for them.
5. A headless test app `apps/user/test_audio` in the Guition default profile (Q10), plus a checked-in board script.
6. Byte identity for the CardPuter and the T-Embed, or the LEG-37 run (Q11).
7. Docs: ADR 049 addendum, ADR 009 matrix amendment, `docs/dev` pages, ROADMAP, CHANGELOG and the port inventory.

## Acceptance criteria

- [ ] AC1 — **Board facts.**
  - `boards/guition-jc4880p443c/board.yaml` declares the audio block of Q2 with speaker BCLK 12, WS 10, DOUT 9, MCLK 13 and PA 11 (active high), mic data-in 48, and codec `es8311` on i2c id 0 at 0x18.
  - Each pin carries a `# source:` line citing sheet 3's net name and at least one of GBSP, UMP or alexex1993. Tags are added to the header legend when new (e.g. `GBSP`, `ALX`). The codec address cites the bench read-out of 0xFD = 0x83 with its date.
  - The "Left undeclared" list no longer lists audio.
  - `tools/dbt/tests/test_board_facts_cited.py` passes.
- [ ] AC2 — **bspgen validation.** Pytests in `tools/dbt/tests/test_audio_bspgen.py` cover the following.
  - Accepted: the Guition block, and the unchanged CardPuter and T-Embed blocks.
  - Refused, each with a message naming the key:
    - a codec on an i2c id the board does not declare;
    - a codec address outside 0x08..0x77;
    - an unknown codec chip;
    - a codec-backed mic without a codec;
    - a codec-backed mic with its own clock pins;
    - `mclk_pin` or `pa_pin` claimed by another section;
    - a PDM mic given `din_pin`.
  - The CardPuter and T-Embed `board_config.h` and `sdkconfig.board`, regenerated into `tmp_path` (the `regenerated_root` fixture), are byte-identical to their merge-base output.
- [ ] AC3 — **Generated facts.** For the Guition, bspgen emits:
  - `CONFIG_DUNEOS_DRV_I2S=y`;
  - the existing `DUNEOS_AUDIO_BCLK/WS/DOUT_PIN` defines;
  - new defines for the MCLK pin, PA pin and polarity, DIN pin, codec chip, codec i2c id and codec address.
  The new defines appear only on a board that declares those keys. A pytest asserts both the presence on the Guition and the absence on the two Xtensa boards.
- [ ] AC4 — **Pure codec unit.**
  - A unit with no ESP-IDF or FreeRTOS include (Q6) produces, for a given rate, channel count and direction (playback, capture), the ordered list of ES8311 register writes, plus the power-down list.
  - `tests/host/test_es8311_seq.c` (run by `make -C tests/host test`) asserts:
    - the chip-ID check (0xFD = 0x83, 0xFE = 0x11 accepted, any other value refused);
    - slave mode with MCLK from the MCLK pin;
    - 16-bit I2S framing on both the serial-in and serial-out ports;
    - DAC path powered for playback, ADC path and mic PGA powered for capture;
    - one sequence per rate in {8000, 11025, 16000, 22050, 32000, 44100, 48000}, compared with a reference table built from the ES8311 datasheet/user guide coefficients, cited in the test;
    - the Q4 handling of a rate outside that set (e.g. 12345 Hz).
- [ ] AC5 — **Negotiation.** `tests/host/test_pcm_params.c` keeps every assertion it has today. It also asserts the access-mode decision of Q3:
  - `O_WRONLY` accepted;
  - `O_RDONLY` accepted only when the board has capture;
  - `O_RDWR` gets `EINVAL`;
  - Q4's rate write-back on a codec board.
- [ ] AC6 — **Kernel builds.** `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `guition-jc4880p443c`, `esp32p4-devkitm`, `m5stack-cardputer` and `lilygo-t-embed-cc1101`. `arch/riscv32/arch.cmake` compiles `hal_i2s.c` only under `CONFIG_DUNEOS_DRV_I2S` and adds `esp_driver_i2s` to the RISC-V requirements. `esp32p4-devkitm`, which declares no audio, links no I2S code: `nm` of its kernel ELF shows no `i2s_new_channel`.
- [ ] AC7 — **Codec probe at boot.** On a board with a codec, driver registration reads 0xFD/0xFE/0xFF once over the kernel I2C bus (`i2c_transfer`, `i2c_bus.h:33`), with no allocation, and logs one `klog_i` line `es8311 on i2c-0 0x18: id 83 11, rev <xx>`. With no answer or a wrong ID it logs one `klog_e` line, `/dev/dsp` is still registered, and `open()` fails with `ENODEV` (Q8). Verified by AC15 R2 and by a host test of the ID decision.
- [ ] AC8 — **Playback path.**
  - `open(O_WRONLY)` programs the codec for the default parameters (S16_LE, mono, 8000 Hz).
  - The ES8311 receives MCLK = 256 × rate on GPIO13 (Q4).
  - Every register the driver writes is read back once after programming. A mismatch outside self-clearing bits fails the open with `EIO` and names the register in `klog_e`.
  - `SNDCTL_DSP_SPEED` and `CHANNELS` reprogram the codec under the existing `PCM_ACT_RECONFIG` path.
  - PA (GPIO11) goes high only after the I2S clock runs and the codec DAC is unmuted, and goes low before the clock stops, on `RESET`, drain-on-`close()` and close alike (Q7). Each edge logs one `klog_d` line naming the GPIO.
  - The `close()` path leaves the codec in its power-down state and the PA low.
- [ ] AC9 — **Capture path** (Q3).
  - On the Guition, `open("/dev/dsp", O_RDONLY)` creates the RX direction on the same port with DIN 48 and programs the ADC path. The PA stays low.
  - `read()` blocks until data is available and returns at most one DMA ring of interleaved S16_LE, with mono by default.
  - A second open of any mode while one is held gets `EBUSY`. `O_RDWR` gets `EINVAL`. `write()` on a capture fd and `read()` on a playback fd get `EBADF`.
  - The CardPuter and T-Embed still answer `O_RDONLY` with `EINVAL`.
  - The open-time internal-DRAM cost of each direction stays within `PCM_OPEN_BUDGET_BYTES`, and the HAL's `open: N B internal held` line reports it.
- [ ] AC10 — **Underrun evidence** (Q9). On close, the HAL reports the count of TX DMA starvation events seen during the stream in its close log line. For capture it reports the count of RX overflows.
- [ ] AC11 — **Test app.** `apps/user/test_audio/duneos.yaml` and its sources build for the Guition with `requires: {audio: i2s}`, `heap_size > 0` (spawned), and AUDIO, I2C, GPIO and FS_READ permissions. Subcommands:
  - `probe`: opens `/dev/i2c-0` and prints registers 0xFD..0xFF of 0x18. It also prints whether any of 0x40..0x43 (ES7210 addresses) ACKs.
  - `regs`: opens `/dev/dsp` at 16000 Hz, dumps ES8311 registers 0x00..0x45 through `/dev/i2c-0`, then closes.
  - `tone <hz> <ms> [rate]`: a sine at quarter scale. It prints bytes written, elapsed ms, the expected ms, and `SNDCTL_DSP_SYNC` time. During playback it reads GPIO11 through `/dev/gpiochip0` and prints the level, or `pa: unreadable (<errno>)`.
  - `sweep`: one 300 ms 1 kHz tone at each rate of AC4, printing each written-back rate and its timing.
  - `rec <ms> [rate]`: prints frames read, elapsed ms, min, max, mean, RMS, peak in dBFS, and the number of distinct sample values.
  - `modes`: the `EBUSY`/`EINVAL`/`EBADF` checks of AC9.
  Each check prints `ok`/`FAIL`, and the app ends with `test_audio: <n> checks, 0 failed` and exit status 0. `profiles/guition-jc4880p443c-default/profile.yaml` lists `test_audio` in `apps_flash`. `dbt system check` and `dbt system size` pass for that profile.
- [ ] AC12 — **Xtensa byte identity (LEG-37).** Build at the merge base and at the branch for `m5stack-cardputer` and `lilygo-t-embed-cc1101`, using the method of PORT-P4-01 AC7(b):
  - every loadable section of the kernel ELF except `.flash.appdesc` has the same SHA-256;
  - every `.dap` produced by `buildall` is byte-identical, except `test_audio`, which is new.
  Any difference is listed by section or file in the ROADMAP row, and it triggers the LEG-37 run in *Delivered when* (Q11).
- [ ] AC13 — **Apps.** `python3 tools/dbt.py buildall` passes with `.duneos_board` = `guition-jc4880p443c`. `tone` and `audio_player` are no longer skipped for want of `audio.speaker`. `tools/dbt/tests/test_audio_capability.py` covers the Guition. `test_devfs_rows.py` and `dbt port-inventory --check` pass, with rows for every new kernel, lib and arch file.
- [ ] AC14 — **Docs.**
  - ADR 049 gains a dated addendum recording:
    - codec-backed boards (MCLK, PA, kernel codec programming);
    - capture through `O_RDONLY` on such boards;
    - the access-mode table, and the rate handling of Q4;
    - why PDM capture remains AUDIO-04.
  - ADR 009 gains an amendment: the matrix row "Audio codec config" names the board-declared exception for a codec behind `/dev/dsp`.
  - `docs/adr/README.md` rows match.
  - `docs/dev/adding-a-board.md` documents the new `audio` keys. `docs/dev/kernel-userspace-boundary.md` states that `DUNEOS_PERM_AUDIO` now covers capture. The `soundcard.h` comment and the Kconfig help no longer say playback-only.
  - ROADMAP has a PORT-P4-09 row and a §6 "Pending board runs" row. CHANGELOG has an entry. CLAUDE.md's driver list mentions the codec.
  - `test_wiki_is_product_docs.py` passes.
- [ ] AC15 — **Headless board run, Guition, USB 3-1, `jtag_shell`, no physical action.** The run is checked in as `tests/board/guition-audio.yaml` and run with `python3 tools/dbt.py shell script tests/board/guition-audio.yaml --usb 3-1`. The transcript goes into ROADMAP §6.
  - R1: `dbt flash kernel` and `dbt system flash` exit 0. The boot reaches the prompt with no panic.
  - R2: `klog` holds the AC7 line with `id 83 11`. It has no panic, canary, end-of-stack, watchdog or `alloc failed` line.
  - R3: `test_audio probe` prints `fd=83 fe=11`, and reports whether 0x40..0x43 ACK. If one does, the mic question is reopened before AC16. `test_audio regs` dumps the map, with the open's readback passing.
  - R4: `test_audio tone 1000 3000 16000` ends `0 failed`:
    - elapsed time within ±3 % of 3000 ms plus one ring (this proves DMA consumes at the programmed rate);
    - no short-write error;
    - the AC10 close line reports 0 TX starvation events;
    - PA read 1 during playback and 0 after close, or, if unreadable, the two `klog_d` PA edges in order around the stream.
  - R5: `test_audio sweep` ends `0 failed`: every rate of AC4 is written back as Q4 says and plays within ±3 % of its expected time.
  - R6: `test_audio rec 2000 16000` ends `0 failed`:
    - exactly 64000 B read;
    - elapsed time within ±3 % of 2000 ms;
    - at least 16 distinct sample values (the line is not stuck);
    - 0 RX overflows.
    The statistics line is recorded as the silence baseline.
  - R7: `test_audio modes` ends `0 failed`.
  - R8 RAM: record `free` INTERNAL at kernel ready against 542127 B, and the `open: N B internal held` lines for playback and capture, each at most 6144. INTERNAL free after 10 open/close cycles of each direction must be within 1 KiB of the value before. Record the kernel image size against the merge base. Update `boards/guition-jc4880p443c/ram_budget.yaml`; `dbt system size` passes.
  - R9: three `reboot`s reach the prompt, each with the AC7 line and no `previous reset` line.
- [ ] AC16 — **Owner checks, one short session (batched, about 3 minutes, speaker on CN1):**
  - H1: `test_audio tone 1000 3000 16000` is heard as a clean steady tone: no crackle, no distortion, no dropout.
  - H2: no pop at start or end louder than the tone itself.
  - H3: in `test_audio sweep`, every step is the same pitch.
  - H4: `test_audio rec 3000 16000`, run once in silence and once while the owner claps near the board. The clap run's peak is at least 12 dB above the silence run's peak (Q12). Both statistics lines are recorded.
- [ ] AC17 — **Gates.** After committing, `python3 tools/dbt.py test` passes, `make -C tests/host test` passes, and the CI count floor in `.github/workflows/ci.yml` is raised by the number of tests added.

## Out of scope

- A mixer device (`/dev/mixer`), volume or gain ioctls, `O_NONBLOCK`, `select`/`poll` on `/dev/dsp`, `mmap`, and kernel mixing (ADR 049 stands).
- Full-duplex `O_RDWR` (Q3), and acoustic echo cancellation.
- PDM capture on the CardPuter and the T-Embed (AUDIO-04).
- Touch, the C6 WiFi, the camera, the battery, USB OTG and every other Guition slice.
- `DUNEOS_ABI_VERSION`: no exported symbol or struct changes. `read()` and the existing ioctls carry capture.
- `soundcard.h` ioctl values.
- bspgen-generated files: regenerate them, never hand-edit.
- The vendor's `esp_codec_dev` managed component as a kernel dependency (Q6).
- The AUDIO-01 board runs AC17-AC20 on the Xtensa boards, unless AC12 triggers LEG-37.
- Making `tone` or `audio_player` usable on the Guition: they need the touch slice.

## Risks

- **Xtensa regression.** `drv_i2s.c`, `pcm_params.c` and `hal_i2s.c` are compiled into both Xtensa kernels. A new HAL config field initialised to 0 would mean GPIO0, not "unused". Any non-gated change alters Xtensa bytes, which triggers LEG-37. The CardPuter `tone` itself has never been heard on the board (AUDIO-01 AC19 partial).
- **Mic routing uncertainty.** The ES8311 sheet was not seen locally, and `MICBIAS12`/`ES7210_SDOUT` are ES7210-style names. If the mic runs to an unpopulated ES7210 footprint, capture returns a constant line. R3's scan of 0x40..0x43 and R6's distinct-values check detect this. Capture would then move out of scope by amendment.
- **Rate accuracy.** MCLK at 256 × fs from the default clock source may not divide exactly at 44100 Hz. R4 and R5's ±3 % timing catches gross errors only. Q13 covers APLL.
- **Pops and loudness.** The NS4150 is a 3 W class-D amp. A wrong PA sequence produces a pop, and an excessive default DAC volume can damage a small speaker. H1 and H2 judge both. The default volume is conservative (Q5).
- **Shared I2C bus.** The codec shares i2c 0 with the future GT911 touch, the camera SCCB, CN3 and JP1. Codec programming holds the bus mutex for one transaction at a time; a long sequence delays other users. Userspace can write 0x18 through `/dev/i2c-0` while the kernel owns it (Q15).
- **PA pin ownership.** GPIO11 is reachable through `/dev/gpiochip0`. An app could drive it, and the test app's read of it may be refused.
- **Boot path.** The probe adds I2C traffic and stack depth to driver registration on the Guition. Its boot-stack margin was measured at 1892 B free (`board.yaml` `main_task_stack` note). R9 watches for this.
- **RAM.** Each direction's ring is internal DMA memory taken on open. On this PSRAM board that is negligible. The budget pre-flight must cover the RX channel too.

## Open questions

- Q1 — Where does the ES8311 bring-up live? (a) in the kernel, behind `/dev/dsp`, under ADR 009's board-declared exception; (b) a userspace `sdk/audio/libes8311.c` pulled in by the capability resolver into every `/dev/dsp` app; (c) a userspace codec daemon started from `init.yaml`.
  Default: (a). The codec is declared in `board.yaml`, its dividers follow the rate an app negotiates through OSS, and the PA must track the kernel-owned I2S clock. (b) would make every OSS app board-specific and require the I2C and GPIO permission bits. (c) cannot follow `SNDCTL_DSP_SPEED` without a new kernel-to-daemon path. Recorded as an ADR 009 amendment.
- Q2 — The `board.yaml` schema. (a) `audio: {speaker: {type: i2s, chip, bclk_pin, ws_pin, dout_pin, mclk_pin, pa_pin, pa_active: high}, mic: {type: codec, chip, din_pin}, codec: {chip: es8311, i2c_id: 0, addr: 0x18}}`; (b) the codec nested inside `speaker`; (c) a separate top-level `codec:` section.
  Default: (a). `mclk_pin` and `pa_pin` are optional on the speaker. A `type: codec` mic inherits the speaker's clocks. The codec block is the only place the chip is named. Existing boards need no edit.
- Q3 — Capture scope and access modes. (a) `O_RDONLY` capture on codec-mic boards, `O_RDWR` `EINVAL`, one opener overall; (b) also full-duplex `O_RDWR`; (c) no capture in this slice.
  Default: (a). The hardware is standard I2S RX on the same port, so capture is cheap. It keeps ADR 049's one-opener rule. Duplex can come later with a mixer and echo use case.
- Q4 — Arbitrary rates. `pcm_params` accepts any rate in 8000..48000, but the ES8311 coefficient table is per rate. (a) if the datasheet's MCLK = 256 × fs settings are the same for every rate, accept every rate; (b) otherwise snap to the nearest supported rate and write it back, as OSS allows.
  Default: (a) when the datasheet confirms it, else (b). The CardPuter and T-Embed keep today's clamp unchanged.
- Q5 — DAC volume and ADC/PGA gain with no mixer. Default: fixed values in the codec unit, chosen from the datasheet so that a full-scale sample stays below the NS4150's clipping point at 5 V (the GBSP `hw_gain` gives `pa_voltage` 5.0 and `codec_dac_voltage` 3.3). The ADC PGA is set to the gain that gives the R6 silence baseline at least 16 distinct values. Both values are recorded in the ADR addendum, and H1 and H4 judge them.
- Q6 — Source of the register sequence. (a) a DuneOS pure unit written from the ES8311 datasheet/user guide, cross-checked against Espressif's `esp_codec_dev` es8311 driver; (b) link `esp_codec_dev` as a managed component.
  Default: (a), placed in `lib/es8311/` like `lib/st7789`/`lib/st7701`. That keeps the kernel free of a non-IDF dependency and host-testable. Any copied coefficient table cites its source and licence.
- Q7 — PA timing. Default: raise the PA after the first `write()` has enabled the channel and the DAC is unmuted, and drop it before the channel is disabled (RESET, drain, close). The PA stays low for capture. This is the alexex1993 recommendation against the reported pops.
- Q8 — Codec absent or wrong ID at boot. (a) register `/dev/dsp` anyway and fail `open()` with `ENODEV`; (b) do not register the node.
  Default: (a). The node set then depends only on `board.yaml`, as `test_devfs_rows` assumes, and the failure is visible to the app.
- Q9 — How "no underrun" is shown. Default: count ESP-IDF's TX send-queue-overflow and RX receive-queue-overflow events in the HAL and report them in the close log line, plus R4 and R5's timing bound. If the counter cannot be gated without changing Xtensa bytes, keep it anyway and accept the LEG-37 run.
- Q10 — The headless vehicle. Default: a new `apps/user/test_audio` in the Guition `apps_flash`, the way `test_float` sits there, plus a checked-in `tests/board/guition-audio.yaml`. A `bin/` command is rejected because it would ship to every profile.
- Q11 — Byte identity. Default: the Builder gates every Guition-only path behind the new board macros so that the Xtensa kernels and `.dap`s stay byte-identical. Where it cannot (AC12 lists the difference), the LEG-37 run in *Delivered when* applies, using `test_audio tone` headless on both boards.
- Q12 — The clap threshold. Default: clap peak at least 12 dB above the silence peak over 3 s at 16 kHz. If the first session shows the margin is wider or narrower, the measured figures replace the threshold in the ROADMAP row, without a spec change.
- Q13 — I2S clock source on the P4. Default: the HAL default source. If R5 shows any rate off by more than 1 %, switch the codec-board path to APLL (`SOC_I2S_SUPPORTS_APLL`) and record the before and after figures.
- Q14 — A new ADR or addenda. Default: a dated addendum to ADR 049 and an amendment to ADR 009's matrix. The interface (`/dev/dsp`, OSS) does not change; only its reach does.
- Q15 — Userspace access to 0x18 while the kernel owns the codec. Linux i2c-dev refuses `I2C_SLAVE` on a bound address with `EBUSY`. Default: keep it allowed, since no claim mechanism exists and `test_audio` reads through it. The deviation is recorded in the ADR 049 addendum and as a risk.

