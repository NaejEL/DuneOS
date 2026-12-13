Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/drivers/ir/**, kernel/duneos_kernel/include/duneos/hal_ir.h, kernel/duneos_kernel/include/duneos/lirc_ioctl.h, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/src/fs_perm.c, arch/xtensa_esp32s3/hal/hal_ir.c, arch/xtensa_esp32s3/arch.cmake, sdk/ir/**, apps/user/ir_read/**, boards/lilygo-t-embed-cc1101/board.yaml, tools/duneos-bspgen.py, tools/dbt/capabilities.py, tools/dbt/boardgen.py, tools/dbt/magic.py, tools/dbt/tests/test_ir_capability.py, tools/dbt/tests/test_bspgen_ir.py, tools/dbt/tests/test_bspgen_unknown_keys.py, tools/dbt/tests/test_bspgen_driver_symbols.py, tests/host/Makefile, tests/host/.gitignore, tests/host/test_ir_decode.c, tests/host/test_ir_mode2.c, tests/host/test_fs_perm.c, docs/adr/019-linux-device-interface-semantics.md, ROADMAP.md, specs/SPEC-ir-01-infrared-receive.md, .github/workflows/ci.yml, tools/dbt/tests/test_boardgen_charger.py, .knowledge/**
Depends on: SPEC-req-01-manifest-requires, SPEC-nfc-01-pn532-reader
Priority: 2

# SPEC — IR-01: infrared receive on the T-Embed (RMT capture device, `ir:` board key, NEC/RC5/SIRC decoders, `ir_read` app)
## Context
- **ROADMAP §6bis.4** (`ROADMAP.md:1402-1405`) is unchecked. It says "no pin is declared and the ESP32 RMT peripheral has no DuneOS driver. Needs a kernel `drv_ir` (RMT TX/RX → `/dev/ir0`) before any userspace codec." The inventory row at `ROADMAP.md:1347` reads `| IR | TX/EN GPIO2, RX GPIO1 | nothing |`. Three other places will be stale after this work:
  - `:1413` says "6bis.3 to 6bis.6 are not started".
  - The §6ter family row at `:1582` ("IR learn / replay", `m5stack-cardputer` "to verify", "none declared", prerequisite 6bis.4).
  - 6bis.4's own wording about the "declared but not modelled" list in `KNOWN_BOARD_KEYS`.
- **The board.** `boards/lilygo-t-embed-cc1101/board.yaml` declares no `ir:` today, and nothing else on that board uses GPIO1 or GPIO2. The encoder is on 4/5, the buttons on 0/6, UART0 on 43/44.
- **The CardPuter.** `boards/m5stack-cardputer/board.yaml:58-62` assigns GPIO1/GPIO2 to UART1 (the LD2450 radar on the Grove port) and GPIO44 to UART0 RX. I found nothing in the repo (board.yaml, docs, ROADMAP) that documents an IR LED or an IR receiver on the CardPuter. ROADMAP's own family row marks it "to verify".
- **No RMT code exists anywhere.** `grep -rl "rmt_\|esp_driver_rmt" kernel arch sdk apps main tools` returns nothing. `arch/xtensa_esp32s3/arch.cmake` lists no `esp_driver_rmt` in `DUNEOS_KERNEL_REQUIRES`.
- **Kernel driver recipe** (CLAUDE.md "Adding a new kernel driver"):
  - `DUNEOS_DRIVER_REGISTER(prio, fn)` in the driver file;
  - a `config DUNEOS_DRV_<NAME>` in `kernel/duneos_kernel/Kconfig`;
  - a guarded `list(APPEND DUNEOS_KERNEL_SRCS …)` in `kernel/duneos_kernel/CMakeLists.txt`;
  - bspgen emits `CONFIG_DUNEOS_DRV_<NAME>=y` when the YAML section is present.

  The closest precedent is `/dev/logic0`: `kernel/duneos_kernel/src/drivers/logic/drv_logic.c` sits over the pure-C `kernel/duneos_kernel/include/duneos/hal_logic.h`, implemented in `arch/xtensa_esp32s3/hal/hal_logic.c`. Kconfig `DUNEOS_DRV_LOGIC` is `default n`, `CMakeLists.txt:139`, `arch.cmake:43` gates the HAL source, and `tools/duneos-bspgen.py:1001` emits the symbol on presence of `logic:`. The event-driven precedent (ISR → ring → blocking `read()` + `readable()` for `select()`) is `kernel/duneos_kernel/src/drivers/input/drv_input.c`. Its pure, host-tested piece is `enc_decode.c` (`tests/host/test_enc_decode.c`).
- **ADR 009** (`docs/adr/009-driver-boundary.md`): a kernel driver must cite one of four criteria. IR capture needs µs edge timing from a hardware peripheral and its ISR, which is criterion 2 (hard real-time). Per-protocol logic has no such need and therefore stays userspace (`sdk/`). This matches the 6bis.4 split, "kernel `drv_ir` before any userspace codec".
- **ADR 019** (`docs/adr/019-linux-device-interface-semantics.md`): device interfaces mirror Linux semantics and naming, and deviations are named in the interface header. The Linux equivalent for raw IR receive is LIRC `mode2`: `/dev/lircN`, one `u32` per sample, with type in the top byte (`LIRC_MODE2_SPACE 0x00000000`, `PULSE 0x01000000`, `TIMEOUT 0x03000000`, `OVERFLOW 0x04000000`) and µs in `LIRC_VALUE_MASK 0x00FFFFFF`.
- **Device permissions are fail-closed.** `kernel/duneos_kernel/src/fs_perm.c` `dev_node_perm()` returns `DUNEOS_FS_PERM_UNMAPPED` (→ `-EACCES`) for any node without a row (ADR 047). `tools/dbt/tests/test_devfs_rows.py` fails if a registered node has no row there and no case in `tests/host/test_fs_perm.c`.
- **Other existing gates the change will meet:**
  - `tools/dbt/tests/test_cmake_requires.py`: every `DUNEOS_KERNEL_REQUIRES` entry is unguarded and carries a `# file.c:line` consumer comment.
  - `tools/dbt/tests/test_bspgen_driver_symbols.py`: driver symbols are presence-tested.
  - `tools/dbt/tests/test_bspgen_unknown_keys.py`: `KNOWN_BOARD_KEYS` at `tools/duneos-bspgen.py:157-174`.
  - `tools/dbt/magic.py`: the vocabulary partition (note n-a5a32ab81333; method note n-c048e7178e0e).
  - CI pytest `FLOOR` (`.github/workflows/ci.yml:74`, currently 1004).
  - Host tests run by `make -C tests/host test` (`TESTS` in `tests/host/Makefile:9-13`).
- **Capability pattern** (`tools/dbt/capabilities.py`): `wifi` is a marker with `board_key: ["wifi"]` and `sources: []`. `nfc` and `radio` dispatch a chip lib. `tools/dbt/requires.py:120-129` checks a `requires:` key against the capability's `board_key`. `tools/dbt/boardgen.py` `CAPABILITY_TO_BLOCKS` emits the app-side `_board.h` defines (for example `DUNEOS_NFC_I2C_DEV`).
- **Receive-only app precedents:**
  - `apps/user/nfc_read` (spawned, `heap_size: 4096`, `requires`, `capabilities: [display, nfc]`, `select()` on the input fd with a bounded timeout, side-loaded, in no profile);
  - `apps/user/subghz_scan`.
- `DUNEOS_DEV_MAX_DRIVERS` is 16 (`kernel/duneos_kernel/include/duneos/dev_driver.h`), and 16 driver files already call `DUNEOS_DRIVER_REGISTER`.
- **Captured/spawned rules and LEG-37 apply.** This change alters what a physical board links, so it must run on the T-Embed before it is called done. The T-Embed's `main_task_stack` margin is 1380 B (`board.yaml` comment).
- **`DUNEOS_ABI_VERSION` is 3** (`kernel/duneos_kernel/include/duneos/abi.h:23`). A new device node and ioctl header does not change the function table (ADR 019 "Consequences").

## Scope
1. **Board declaration.** `boards/lilygo-t-embed-cc1101/board.yaml` gains `ir: { rx_pin: 1 }`, with a comment naming GPIO2 as the IR LED reserved for IR-02 (Q3). `tools/duneos-bspgen.py`:
   - adds `ir` to `KNOWN_BOARD_KEYS` and to the docstring schema;
   - validates `ir.rx_pin` (and `ir.active_low`, Q4);
   - emits `CONFIG_DUNEOS_DRV_IR=y` into `sdkconfig.board` and `DUNEOS_HAVE_IR` / `DUNEOS_IR_RX_PIN` (and the polarity fact) into `board_config.h`, only when `ir:` is present.
2. **Kernel capture device** `/dev/lirc0` (Q1):
   - `kernel/duneos_kernel/src/drivers/ir/drv_ir.c` over a pure-C `kernel/duneos_kernel/include/duneos/hal_ir.h`, implemented with ESP-IDF RMT RX in `arch/xtensa_esp32s3/hal/hal_ir.c`;
   - Kconfig `DUNEOS_DRV_IR` (`default n`), with guarded SRCS in both CMake files and `esp_driver_rmt` added to REQUIRES;
   - `read()` delivers LIRC mode2 `uint32_t` samples (pulse/space µs, timeout marker at end of frame, overflow marker on ring overrun). It is blocking, honours `O_NONBLOCK` (`EAGAIN`), and implements `readable()` for `select()`;
   - a minimal LIRC ioctl set: `LIRC_GET_FEATURES`, `LIRC_GET_REC_MODE`, `LIRC_SET_REC_TIMEOUT` (Q6), in `kernel/duneos_kernel/include/duneos/lirc_ioctl.h`;
   - the conversion from captured RMT level/duration pairs to mode2 words (polarity, merging of same-level runs, timeout/overflow markers) is a pure C unit with no ESP-IDF include, host-tested (Q7).
3. **Permission row.** `fs_perm.c` maps `lirc<N>` to `DUNEOS_PERM_GPIO` (Q2), and `tests/host/test_fs_perm.c` gains the case.
4. **Pure decoders** in `sdk/ir/` (header `sdk/ir/include/duneos/ir_decode.h`): NEC (including extended-address and repeat frames), Philips RC5 (including the toggle bit and the RC5X 7th command bit), and Sony SIRC 12/15/20-bit. Input is a buffer of mode2 words for one frame. Output is protocol, address, command, bit count and a repeat/toggle flag; a frame no decoder recognises is reported as unknown. C17 + libc only, ADR 001 error convention.
5. **dbt.**
   - An `ir` capability in `CAPABILITY_MAP`: a marker with `board_key: ["ir"]` and no sources, on the `wifi` precedent.
   - An `ir` block in `boardgen.CAPABILITY_TO_BLOCKS` emitting `DUNEOS_IR_DEV "/dev/lirc0"`.
   - The new macro segments classified in `tools/dbt/magic.py`.
6. **App** `apps/user/ir_read`:
   - It shows protocol name, address, command, bit count and repeat/toggle of the last decoded frame, plus a running count. An unknown frame shows `unknown (<n> samples)`.
   - It reads intents only: BACK quits, VALIDATE clears (Q8).
   - It is spawned (non-zero `heap_size`), side-loaded with `dbt deploy`, and in no profile.
7. **Tests and CI.** `tests/host/test_ir_decode.c` and `tests/host/test_ir_mode2.c` are added to the Makefile `TESTS` and to `.gitignore`. Two pytest files are added, and `FLOOR` is raised by the exact count of added pytest cases.
8. **Docs.**
   - ROADMAP 6bis.4 gets a status line. The inventory row, the `:1413` sentence and the `:1582` family row are corrected.
   - ADR 019's rollout table gains a LIRC row.
   - `KNOWN_BOARD_KEYS` comments are updated.

## Acceptance criteria
- [ ] AC1 — **bspgen emits the IR symbols on presence of `ir:`.** `tools/dbt/tests/test_bspgen_ir.py` builds its board dicts in the test and regenerates into `tmp_path` (no read of a gitignored artefact, LEG-38). It asserts:
  - (a) a board with `ir: {rx_pin: 1}` yields `CONFIG_DUNEOS_DRV_IR=y` in the sdkconfig fragment and `DUNEOS_HAVE_IR 1` and `DUNEOS_IR_RX_PIN 1` in `board_config.h`;
  - (b) a board without `ir:` yields none of these three strings;
  - (c) `rx_pin` absent, non-integer, negative or > 48 makes bspgen exit non-zero with a message containing `ir.rx_pin`;
  - (d) `test_bspgen_unknown_keys.py::test_every_key_used_by_every_board_in_the_tree_is_known` and `test_all_eight_boards_still_validate` pass with the T-Embed's new `ir:` key;
  - (e) `test_bspgen_driver_symbols.py` pins `CONFIG_DUNEOS_DRV_IR` as presence-tested: it is absent from `UNCONDITIONAL` and absent for a board without `ir:`.
- [ ] AC2 — **The T-Embed declares the receiver.** `boards/lilygo-t-embed-cc1101/board.yaml` contains an `ir:` mapping with `rx_pin: 1`. `grep -n "rx_pin: 1" boards/lilygo-t-embed-cc1101/board.yaml` hits inside that block. `boards/m5stack-cardputer/board.yaml` has no `ir:` key. No bspgen-generated file (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`) appears in `git diff --stat`.
- [ ] AC3 — **Kernel wiring follows the recipe.** All of the following hold:
  - `kernel/duneos_kernel/Kconfig` has `config DUNEOS_DRV_IR` with `default n`.
  - `kernel/duneos_kernel/CMakeLists.txt` appends `src/drivers/ir/drv_ir.c` (and the pure conversion unit) only under `if(CONFIG_DUNEOS_DRV_IR)`.
  - `arch/xtensa_esp32s3/arch.cmake` appends `hal/hal_ir.c` only under `if(CONFIG_DUNEOS_DRV_IR)`, and adds `esp_driver_rmt` to `DUNEOS_KERNEL_REQUIRES`, unguarded, with a `# hal/hal_ir.c:<line>` consumer comment.
  - `python -m pytest tools/dbt/tests/test_cmake_requires.py -q` passes.
  - `drv_ir.c` contains exactly one `DUNEOS_DRIVER_REGISTER(` line.
  - `grep -nE '#include [<"](esp_|driver/|freertos/|hal/|soc/)' kernel/duneos_kernel/include/duneos/hal_ir.h kernel/duneos_kernel/include/duneos/lirc_ioctl.h` returns nothing.
  - The PR description cites ADR 009 criterion 2.
- [ ] AC4 — **The kernel builds cleanly on both boards.**
  - With `.duneos_board` = `lilygo-t-embed-cc1101`, `idf.py build` passes with no new warning, and `build/compile_commands.json` lists `drv_ir.c` and `hal_ir.c`.
  - With `.duneos_board` = `m5stack-cardputer` (after the Full Clean CLAUDE.md requires), `idf.py build` passes and `compile_commands.json` lists neither file.
- [ ] AC5 — **`lirc_ioctl.h` mirrors LIRC.** It defines `LIRC_MODE2_SPACE 0x00000000`, `LIRC_MODE2_PULSE 0x01000000`, `LIRC_MODE2_TIMEOUT 0x03000000`, `LIRC_MODE2_OVERFLOW 0x04000000`, `LIRC_MODE2_MASK 0xFF000000` and `LIRC_VALUE_MASK 0x00FFFFFF`, which are the Linux `<linux/lirc.h>` values. It also defines `LIRC_GET_FEATURES`, `LIRC_GET_REC_MODE` and `LIRC_SET_REC_TIMEOUT`, and a comment block names every deviation from Linux, for example ioctl number encoding (ADR 019 "Deviations are allowed, but named").
- [ ] AC6 — **The mode2 conversion is pure and host-tested.** `tests/host/test_ir_mode2.c` is listed in `TESTS` and in `tests/host/.gitignore`. It compiles the shipped conversion unit from `kernel/duneos_kernel/src/drivers/ir/` with the Makefile's `-std=c17 -Wall -Wextra -Werror`, and `make -C tests/host test` passes. It asserts:
  - (a) with active-low polarity, a captured low level of 9000 µs becomes `LIRC_MODE2_PULSE | 9000` and a high level of 4500 µs becomes `LIRC_MODE2_SPACE | 4500`;
  - (b) with active-high polarity the mapping inverts;
  - (c) two consecutive same-level entries merge into one word whose duration is the sum;
  - (d) the end of a capture emits exactly one `LIRC_MODE2_TIMEOUT` word;
  - (e) a duration above `0x00FFFFFF` is clamped to `0x00FFFFFF`, never wrapped;
  - (f) writing into a full output ring yields one `LIRC_MODE2_OVERFLOW` word and does not overwrite unread samples.
- [ ] AC7 — **The decoders are host-tested.** `sdk/ir/ir_decode.c` and its header exist, and `grep -rnE '#include [<"](esp_|freertos/|driver/|duneos/(hal_|dev_driver))' sdk/ir/` returns nothing. `tests/host/test_ir_decode.c` is listed in `TESTS` and in `.gitignore`, compiled against the shipped `sdk/ir/ir_decode.c`, and passes in `make -C tests/host test`. Frames are built in the test as mode2 words from nominal timings; test-local helpers are allowed.
  - **NEC**
    - Header 9000 pulse / 4500 space, 32 bits LSB-first (562 pulse + 562 space = 0, 562 + 1687 = 1), stop pulse 562.
    - Bytes `04 FB 08 F7` decode to protocol NEC, address `0x04`, command `0x08`, 32 bits, not a repeat.
    - Bytes `04 12 08 F7` (address not inverted) decode as extended NEC with 16-bit address `0x1204`.
    - Bytes whose command complement is wrong (`04 FB 08 F6`) are rejected with a negative errno, never success.
    - `9000 / 2250 / 562` decodes as an NEC repeat.
  - **RC5**
    - 14 bits, Manchester, half-bit 889 µs, MSB-first: S1=1, S2, toggle, 5 address bits, 6 command bits; a logical 1 is space-then-pulse.
    - Address `0x05`, command `0x35`, toggle 0 decodes exactly. The same frame with toggle 1 decodes with the toggle flag set.
    - A frame with S2 = 0 decodes as command `0x35 + 64` (RC5X).
    - A frame truncated by one half-bit is rejected.
  - **Sony SIRC**
    - Header 2400 pulse / 600 space, bits 1200 pulse = 1 and 600 pulse = 0, each followed by 600 space, LSB-first.
    - 12-bit command `0x15` / address `0x01` decodes as SIRC-12.
    - 15-bit command `0x15` / address `0x8A` decodes as SIRC-15.
    - 20-bit command `0x15` / address `0x01` / extended `0x5A` decodes as SIRC-20, with the extended byte reported.
  - **Tolerance (Q5)**
    - Each valid vector above still decodes when every duration is scaled by 0.8 and by 1.2.
    - The NEC vector scaled by 1.5 is not decoded as NEC.
  - **Dispatch**
    - The single entry point that tries every protocol returns the correct protocol for each vector above.
    - It returns "unknown" (a distinct non-error result) for 10 pulse/space pairs of 300 µs.
    - It returns a negative errno for an empty buffer and for a NULL output pointer.
- [ ] AC8 — **The permission row exists.** `kernel/duneos_kernel/src/fs_perm.c` maps `numbered(node, len, "lirc")` to `DUNEOS_PERM_GPIO`. `tests/host/test_fs_perm.c` asserts:
  - `open("/dev/lirc0")` needs `DUNEOS_PERM_GPIO`;
  - `/dev/lirc` (no digit) is `DUNEOS_FS_PERM_UNMAPPED`.

  `python -m pytest tools/dbt/tests/test_devfs_rows.py -q` passes.
- [ ] AC9 — **The `ir` capability resolves correctly.** `tools/dbt/tests/test_ir_capability.py` builds its board configs in the test and asserts:
  - (a) `CAPABILITY_MAP["ir"]` resolves to `[]` sources on a config with `ir: {rx_pin: 1}`;
  - (b) it raises `CapabilityMissing` on a config without `ir:`;
  - (c) `requires.unmet({"requires": {"ir": True}}, cfg)` is `[]` with `ir:` and has one entry containing `ir` without it;
  - (d) `boardgen.generate` for `capabilities: [ir]` emits `DUNEOS_IR_DEV "/dev/lirc0"`, and for `capabilities: [display]` emits no `DUNEOS_IR_` line.
- [ ] AC10 — **The Python gates pass and the floor moves with them.** `python -m pytest tools/dbt/tests -q` passes, including `test_magic_literals.py`, with the new `IR` segments classified in `tools/dbt/magic.py`. `FLOOR` in `.github/workflows/ci.yml` is raised in the same change by exactly the number of pytest cases added, with a one-line comment in the existing style ("IR-01 added N and raised it by N").
- [ ] AC11 — **The app manifest is correct and the app builds where it should.** `apps/user/ir_read/duneos.yaml` declares:
  - `requires: {ir: true}`, `capabilities: [display, ir]` and a non-zero `heap_size`;
  - `permissions` that include `DUNEOS_PERM_GPIO`, `DUNEOS_PERM_INPUT` and `DUNEOS_PERM_FB`, and exclude `DUNEOS_PERM_NET`, `DUNEOS_PERM_NET_RAW` and `DUNEOS_PERM_FS_WRITE`;
  - `$SDK/ir/ir_decode.c` among its `sources`.

  With `.duneos_board` = `lilygo-t-embed-cc1101`, `python tools/dbt.py buildall` builds `ir_read` with no warning from its sources. With `m5stack-cardputer`, it skips `ir_read` by capability and does not fail. No file under `profiles/` and no `boards/*/init.yaml` mentions `ir_read`.
- [ ] AC12 — **Input is intents only, checked by inspection of `apps/user/ir_read/`:**
  - it includes `duneos/input.h` and reads input only through `duneos_input_read` or the libinput fd helper `nfc_read` uses;
  - `grep -nE 'KEY_[A-Z]' apps/user/ir_read/*.c` returns nothing;
  - it waits on the input fd and the IR fd together (`select()`), with a timeout ≤ 200 ms, so BACK is honoured within 200 ms whether or not IR traffic is present;
  - it opens the IR device through `DUNEOS_IR_DEV`. `grep -n '"/dev/lirc' apps/user/ir_read/*.c` returns nothing.
- [ ] AC13 — **Screen content can be checked in the source.**
  - A decoded frame shows the protocol name (`NEC`, `NEC-ext`, `RC5`, `RC5X`, `SIRC12`, `SIRC15`, `SIRC20`), address as `0x%02X` (`0x%04X` for NEC-ext), command as `0x%02X`, bit count, and `REPEAT` (NEC repeat) or `T=0/1` (RC5 toggle).
  - An unknown frame shows `unknown (<n> samples)`.
  - A failed `open` of the IR device shows an error line with the errno name and stays BACK-quittable.
  - A received-frames counter is displayed; VALIDATE resets it and clears the last result.
- [ ] AC14 — **ABI and out-of-scope files are untouched.**
  - `kernel/duneos_kernel/include/duneos/abi.h` is untouched, and there is no `DUNEOS_ABI_VERSION` bump.
  - `git diff --stat` touches no file under `main/` or `lib/`.
  - It touches no `boards/*` file other than `boards/lilygo-t-embed-cc1101/board.yaml`.
- [ ] AC15 — **Stale claims are corrected everywhere they appear.**
  - `ROADMAP.md` 6bis.4 carries a status line naming `specs/SPEC-ir-01-infrared-receive.md`, `tests/host/test_ir_decode`, `/dev/lirc0`, and the open hardware ACs (AC16, AC17). Transmit/replay and carrier learning stay listed as open.
  - The `:1347` inventory row says `ir:` (RX) is declared.
  - The `:1413` sentence no longer counts 6bis.4 as not started.
  - The `:1582` family row names 6bis.4 receive (IR-01) as delivered and transmit as IR-02.
  - ADR 019's rollout table has a LIRC mode2 row.

  Verified by `grep -n "| IR | TX/EN GPIO2, RX GPIO1 | nothing |\|6bis.3 to 6bis.6 are not started" ROADMAP.md` returning nothing.
- [ ] AC16 — *(hardware, post-merge, LEG-37)* On a T-Embed CC1101 flashed with this kernel:
  - it boots to the shell with no stack-canary or watchpoint panic;
  - `ls /dev` lists `lirc0` alongside every node listed before the change;
  - the `battery_daemon` state in `/tmp/state` keeps updating.
- [ ] AC17 — *(hardware, post-merge, LEG-37)* On a T-Embed CC1101 with `ir_read.dap` deployed:
  - an NEC remote shows `NEC`, a stable address/command per key, and `REPEAT` while a key is held;
  - an RC5 remote, if available, shows `T=` flipping between presses;
  - a Sony remote, if available, shows `SIRC12/15/20`;
  - BACK returns to the launcher or shell within 1 s with and without IR traffic;
  - a second launch works without a reboot;
  - after the app exits, `klog` shows no RMT error.

  Any protocol not tested for lack of a remote is recorded as open in ROADMAP.

## Out of scope
- IR transmit or replay of any kind, carrier generation, driving GPIO2 (IR LED) and capture storage. These belong to IR-02 (own devices only) and 6bis.6.
- Carrier-frequency measurement and learning (`LIRC_MODE2_FREQUENCY`). The demodulating receiver does not expose the carrier.
- Protocols other than NEC, RC5/RC5X and SIRC (RC6, Samsung, Panasonic/Kaseikyo, JVC, raw "learn" playback), and LIRC `scancode` mode / rc-core keymaps.
- The CardPuter. No `ir:` is added, and its IR hardware question stays in ROADMAP (Q3).
- Bumping the ABI, new `DUNEOS_PERM_*` bits, `main/`, `lib/`, other boards, bspgen-generated files, profiles and `init.yaml`.
- The WS2812 LED driver. It is the other likely RMT user and is not touched here.
- CLAUDE.md status-table rows for §6bis/§6ter (still a follow-on, per ROADMAP).

## Risks
- **Boot stack (LEG-37).** Driver registration runs on `main_task`, and the T-Embed's measured margin is 1380 B. Allocating the RMT channel and installing the ISR at registration would add call depth and DRAM on every boot. Default (Q6): only register the node at boot, and allocate the RMT channel on first `open()` and release it on last `close()`. AC16 is the real check.
- **Driver table capacity.** `DUNEOS_DEV_MAX_DRIVERS` is 16 and 16 driver files already register. On the T-Embed, `duneos_dev_register` could fail and `/dev/lirc0` would silently not appear. AC16 checks this on the board. If the table is full, raising the constant is a kernel-internal change, not an ABI change, and the Builder reports it in the PR.
- **Kernel DRAM.** The sample ring and RMT symbol buffer cost internal RAM only on boards with `ir:` (Kconfig-gated). Default ring size is 256 words (1 KiB) plus the RMT receive buffer. The ESP32-S3 RMT RX block without DMA is 48 symbols. A NEC frame (≈34 symbols) fits, and longer captures need buffer chaining or the frame is cut. The Builder must not allocate in the ISR.
- **RMT duration range.** At 1 MHz resolution one RMT symbol half holds ≤ 32767 ticks, and the idle threshold that ends a capture is bounded by the same field. The receive timeout (Q6) must stay below that bound, and `LIRC_SET_REC_TIMEOUT` must reject values above it with `-EINVAL`.
- **Receiver polarity.** If the T-Embed receiver is active-high, rather than the usual active-low demodulator output, every pulse/space is inverted and decoding fails on hardware. Host tests cannot catch this. The board key (Q4) makes it a YAML fix, and AC17 detects it.
- **ISR → `select()` wakeup.** This must use `duneos_dev_select_notify_isr`, or the app's `select()` sleeps through traffic. The pattern is drv_input/drv_gpio.
- **MAGIC-01 vocabulary gate.** New macro segments (`IR`, `RX`, `HAVE`, polarity word) redden `test_magic_literals.py` until they are classified (AC10).
- **ADR 001 vs ESP-IDF.** RMT calls return `esp_err_t`. `hal_ir.c` must translate to 0 / -errno at the HAL boundary, and no `ESP_ERROR_CHECK` may abort the system on a busy or absent channel (Hard-Won Lessons: pre-flight what IDF would check).
- **Device ABI drift.** The LIRC ioctl numbers are `_IOR`/`_IOW` encodings above `INT_MAX` in Linux, and the devfs `ioctl` callback takes `int cmd`. The header must name whatever deviation the Builder chooses (AC5) so that IR-02 does not reinvent it.

## Open questions
- Q1 — Device node name: `/dev/lirc0` (ADR 019, Linux LIRC naming) or `/dev/ir0` (the "e.g." in the need and ROADMAP 6bis.4)?
  Default: `/dev/lirc0` with LIRC mode2 samples. ADR 019 is the standing rule that device interfaces mirror Linux naming and semantics, and the need gives `/dev/ir0` only as an example. ROADMAP 6bis.4 is updated to say `/dev/lirc0` (AC15).
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Which permission bit gates opening the IR device: `DUNEOS_PERM_GPIO`, none (like `logic0`), or a new `DUNEOS_PERM_IR`?
  Default: `DUNEOS_PERM_GPIO`. It is a GPIO-pin input capture, no ABI change is needed, and `fs_perm.c` is fail-closed so some row is mandatory. A dedicated bit is left to IR-02, where transmit makes the case.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Should `board.yaml` also declare the IR LED (GPIO2, "TX/EN" in the inventory) now? And does the CardPuter have IR hardware?
  Default: declare `rx_pin` only. GPIO2 goes in a YAML comment reserved for IR-02, so that no key exists that no generator reads. The kernel never configures GPIO2. The CardPuter gets no `ir:`, and its ROADMAP row keeps "to verify" with a note that the repo documents no IR part on it.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Receiver output polarity: should it be hard-coded or declared?
  Default: optional `ir.active_low` (boolean, default `true`, which matches demodulating TSOP-style receivers whose output idles high). bspgen validates it as a boolean and emits it into `board_config.h`. The T-Embed omits it, which means `true`. AC17 confirms it.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Decoder timing tolerance?
  Default: ±25 % around nominal for every mark/space (AC7 pins 0.8× and 1.2× as accepted and 1.5× as rejected for NEC). This is the usual window of IR decoders and leaves margin for receiver pulse stretching.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — Capture lifecycle, receive timeout, and the ioctl set?
  Default:
  - One opener at a time; a second `open` returns `-EBUSY`.
  - The RMT channel is allocated at `open` and freed at last `close`.
  - Receive timeout (idle gap that ends a frame and emits `LIRC_MODE2_TIMEOUT`) is 12 ms. The RMT ends a capture on a run of either level, so it must exceed NEC's 9 ms leading mark (11.25 ms at +25 %); 12 ms is also below the 15 ms minimum gap between SIRC15 repeats. SIRC20 repeats can follow each other by 6.6 ms, which no timeout above 9 ms separates: the decoders cut a capture at the first space above 6 ms (NEC's 4.5 ms header space at +25 % is 5.6 ms), so a capture holding several SIRC20 frames decodes as its first. (Fix round 1: lowered from 15 ms, which equals the SIRC15 minimum gap.)
  - The hardware glitch filter drops pulses shorter than the RMT filter maximum (≈3 µs).
  - Ioctls are `LIRC_GET_FEATURES` (reports receive-mode2 only), `LIRC_GET_REC_MODE` (returns mode2) and `LIRC_SET_REC_TIMEOUT` (range checked, `-EINVAL` outside it). Anything else is `-ENOTTY`.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q7 — Where does the pure mode2 conversion live, and does it need its own host test?
  Default: yes. It is a separate C file under `kernel/duneos_kernel/src/drivers/ir/` with no ESP-IDF include, host-tested by `tests/host/test_ir_mode2.c`, on the `enc_decode.c` precedent. This is the only part of the kernel path that can be verified off-board.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q8 — App interaction beyond BACK?
  Default: BACK quits, VALIDATE clears the last result and the counter, and MENU is unused. The screen shows only the last decoded frame plus a counter, with no scrolling history, which keeps the app within a small spawned heap (4096 B, the `nfc_read` figure).
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q9 — Should the `ir` capability pull `sdk/ir/ir_decode.c` automatically?
  Default: no. `ir` is a marker (`board_key: ["ir"]`, `sources: []`, the `wifi` precedent), and the app lists `$SDK/ir/ir_decode.c` in its own `sources`, as consumers do for `libinput.c`. The capability then gates only the board and the `_board.h` block.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).

---

Notes for the caller:
- The scratch checkout was already at `origin/main` `0c22be1` (no fetch needed), and the rgkb index is fresh. None of the four rgkb notes is about IR. The spec cites n-a5a32ab81333 and n-c048e7178e0e for the MAGIC-01 gate.
- Two choices depart from the literal wording of the need and are flagged as defaults. Q1 picks `/dev/lirc0` over `/dev/ir0`, because ADR 019 says device interfaces copy Linux naming. Q2 gates the device on `DUNEOS_PERM_GPIO` rather than adding a new permission bit.
- The CardPuter IR LED could not be confirmed from anything in the repo. Its `board.yaml` uses GPIO44 as UART0 RX and GPIO1/2 for the radar's UART1, so the spec leaves the CardPuter alone (Q3).
