Status: DELIVERED
Blocking questions: none
Files scope: sdk/nfc/**, apps/user/nfc_read/**, tools/dbt/capabilities.py, tools/dbt/boardgen.py, tools/dbt/magic.py, tools/dbt/tests/test_nfc_capability.py, tools/dbt/tests/test_bspgen_unknown_keys.py, tools/duneos-bspgen.py, tests/host/Makefile, tests/host/.gitignore, tests/host/test_pn532.c, ROADMAP.md, specs/SPEC-nfc-01-pn532-reader.md, .github/workflows/ci.yml
Depends on: SPEC-req-01-manifest-requires, SPEC-cc1101-01-subghz-scan
Priority: 2

# SPEC — NFC-01: userspace PN532 library over `/dev/i2c-0`, `nfc` capability, read-only `nfc_read` app
## Context
- `ROADMAP.md:1305-1307` (§6bis.2) asks for `sdk/nfc/libpn532.c` and an `nfc` capability. It is unchecked. The inventory row at `ROADMAP.md:1263` reads "`rfid:` declared, no driver", and `:1323` says "6bis.2 to 6bis.6 are not started". In §6ter, the family table row `:1478` "NFC/RFID read" lists `rfid` (`type: pn532`, on `i2c`) and gives 6bis.2 and REQ-01 as prerequisites.
- The board declares the chip at `boards/lilygo-t-embed-cc1101/board.yaml:177-183`: `rfid: {type: pn532, i2c_id: 0, irq_pin: 17, reset_pin: 45, addr: 0x24, pwr_enable_pin: 15}`. I2C0 (`:62-67`, SDA 8, SCL 18, 100 kHz) is shared with the BQ25896 charger (0x6B) and the BQ27220 gauge (0x55). `battery_daemon` polls the gauge from boot (`boards/lilygo-t-embed-cc1101/init.yaml`). `main/main.c:151-155` already drives the GPIO15 power rail high (`DUNEOS_BOARD_PWR_EN_PIN`).
- No generator models `rfid` yet. `tools/duneos-bspgen.py:156` and `:170-171` say so explicitly, and so does the docstring in `tools/dbt/tests/test_bspgen_unknown_keys.py:72`. Nothing in `sdk/`, `apps/` or `tools/dbt/` mentions `pn532` or `nfc`.
- **Kernel I2C contract** (`kernel/duneos_kernel/src/drivers/drv_i2c.c`): `ioctl(I2C_SLAVE)` latches the address on the fd. `write()` and `read()` are each one I2C transaction. `I2C_RDWR` runs combined transfers. Transactions are serialised by `i2c_bus.c`'s mutex. `sdk/sensor/libbq27220.c` is the userspace reference: it opens the device path from `<duneos/board.h>` and latches the address. ADR 009 (`docs/adr/009-driver-boundary.md:40`) places NFC/RFID in userspace.
- **The precedent is CC1101-01** (`specs/SPEC-cc1101-01-subghz-scan.md`, 6bis.1), and this spec reuses its pattern:
  - `sdk/radio/libcc1101.c` keeps framing on an injected transport and supplies a production transport alongside it;
  - the `radio` entry in `CAPABILITY_MAP` (`tools/dbt/capabilities.py:212-220`);
  - `_radio_block` in `CAPABILITY_TO_BLOCKS` (`tools/dbt/boardgen.py:326-402`);
  - the host test `tests/host/test_cc1101.c` (Makefile `:134-140`, `.gitignore:28`) and `tools/dbt/tests/test_radio_capability.py`;
  - the app `apps/user/subghz_scan` (spawned with `heap_size: 4096`, `requires: {radio: cc1101}`, `capabilities: [display, radio]`, built only on a board with the chip);
  - the `XOSC` addition to `tools/dbt/magic.py`'s `LEXICON`.
- `tools/dbt/requires.py:120-129` checks every `requires:` key that has a `CAPABILITY_MAP` entry against `board_key`, so an `nfc` entry is all an `nfc: pn532` token needs.
- `tools/dbt/magic.py` requires that `LEXICON` and `EXCLUDED_SEGMENTS` together cover the harvested generator vocabulary exactly, and it harvests by running `boardgen.generate` (`:386-398`). `RADIO`, `I2C`, `DEV` and `DRIVER` are already classified. `NFC`, `IRQ` and `RESET` are not.
- Input works through intents only (`sdk/input/include/duneos/input.h`, ADR 042). The T-Embed has VALIDATE (pin 0, long press = MENU), BACK (pin 6) and a rotary encoder. The display is 320×170.
- Permission bits are in `kernel/duneos_kernel/include/duneos/abi.h:52-62`.
- Protocol authority: NXP UM0701-02 (PN532 User Manual).
  - Normal information frame: `00 00 FF LEN LCS TFI PD… DCS 00`. LEN counts TFI and the PD bytes, `LEN+LCS ≡ 0 (mod 256)`, and `TFI+ΣPD+DCS ≡ 0 (mod 256)`. TFI is `D4` from host to chip and `D5` from chip to host. A response code is the command code + 1.
  - ACK `00 00 FF 00 FF 00`, NACK `00 00 FF FF 00 00`, application error frame `00 00 FF 01 FF 7F 81 00`.
  - Over I2C, every host read starts with a status byte, and bit 0 = 1 means ready.
- No ROADMAP or CLAUDE.md row exists for §6bis or §6ter in CLAUDE.md's status table (`ROADMAP.md:1498-1499`). That stays a follow-on.

## Scope
1. `sdk/nfc/libpn532.c` and `sdk/nfc/include/duneos/pn532.h`. A pure layer over an injected transport (I2C write, I2C read and delay callbacks): frame encode, frame decode with checksum checks, ACK/NACK/error-frame recognition, I2C status-byte ready polling, and four commands: SAMConfiguration, GetFirmwareVersion, InListPassiveTarget (MaxTg 1, BrTy 0x00 = 106 kbps ISO14443A) and abort by ACK. It also provides target-data parsing (UID, ATQA, SAK) and a SAK-based card-type guess. A production transport opens `DUNEOS_NFC_I2C_DEV` and latches `DUNEOS_NFC_ADDR`, both from `<duneos/board.h>` and passed in by the caller as `libcc1101` does. Errors follow ADR 001.
2. An `nfc` entry in `CAPABILITY_MAP` with `board_key: ["rfid","type"]` and source `{sdk}/nfc/lib{driver}.c`. An `nfc` block in `boardgen.CAPABILITY_TO_BLOCKS` that emits the `DUNEOS_NFC_*` defines from `rfid:`. Classification of the new macro segments in `tools/dbt/magic.py`.
3. `apps/user/nfc_read`:
   - It shows the PN532 firmware version, then polls for an ISO14443A tag and displays the UID, ATQA, SAK and guessed card type.
   - BACK quits.
   - It reads intents only.
   - It is read-only.
   - It is side-loaded (`dbt deploy`) and belongs to no profile.
4. A host test `tests/host/test_pn532` and a pytest `tools/dbt/tests/test_nfc_capability.py`. CI's pytest `FLOOR` goes up by the number of pytest cases added.
5. Correct the claims this work makes stale: the ROADMAP 6bis.2 status, the `:1263` row and the `:1323` sentence; the `rfid` comments in `tools/duneos-bspgen.py:156,170`; and the docstring in `tools/dbt/tests/test_bspgen_unknown_keys.py:72`.

## Acceptance criteria
- [ ] AC1 — `sdk/nfc/libpn532.c` and `sdk/nfc/include/duneos/pn532.h` exist. `grep -rE '#include [<"](esp_|freertos/|driver/)' sdk/nfc/` returns nothing. `make -C tests/host test_pn532` compiles them with the Makefile's `-std=c17 -Wall -Wextra -Werror` flags, production transport included.
- [ ] AC2 — `tests/host/test_pn532.c` exists. It is listed in `TESTS` in `tests/host/Makefile`, and `test_pn532` is listed in `tests/host/.gitignore`. It is compiled against the shipped `sdk/nfc/libpn532.c`, and `make -C tests/host test` passes. It covers the cases below through a fake transport that records the bytes written and replays scripted reads (status byte first).
  - **Encode.** The frames the library writes must be exactly:
    - GetFirmwareVersion: `00 00 FF 02 FE D4 02 2A 00`.
    - SAMConfiguration (normal mode, timeout 0x14, IRQ on): `00 00 FF 05 FB D4 14 01 14 01 02 00`.
    - InListPassiveTarget (MaxTg 1, BrTy 0x00): `00 00 FF 04 FC D4 4A 01 00 E1 00`.
    - For a payload of length 0, the encoder returns an error and writes nothing.
    - For a payload longer than the normal-frame maximum (254 PD bytes), the encoder returns an error and writes nothing.
  - **Decode.**
    - `00 00 FF 06 FA D5 03 32 01 06 07 E8 00` decodes to TFI `D5` and PD `03 32 01 06 07`.
    - Each of these returns a distinct negative errno (`-EBADMSG` or `-EPROTO`) and never success: a frame with a bad LCS, a frame with a bad DCS, a frame whose TFI is `D4`, a frame whose response code is not command+1, a frame truncated before DCS, and a frame with a wrong preamble.
    - The error frame `00 00 FF 01 FF 7F 81 00` is reported as a chip error, distinct from a checksum failure.
  - **ACK.**
    - `00 00 FF 00 FF 00` is recognised as ACK.
    - `00 00 FF FF 00 00` is recognised as NACK.
    - After a command write, any non-ACK makes the command fail without reading a response.
  - **I2C status byte.**
    - A read whose first byte has bit 0 clear is "not ready". The library retries through the delay callback and does not parse the bytes after it.
    - When the scripted reads never become ready within the caller-given timeout, the command returns `-ETIMEDOUT`.
  - **GetFirmwareVersion.** The response above yields IC `0x32`, Ver 1, Rev 6, Support `0x07`. An IC other than `0x32` is returned as read (the app decides; see AC9).
  - **InListPassiveTarget parse.**
    - NbTg = 0 yields "no target" (a distinct non-error return).
    - `D5 4B 01 01 00 04 08 04 DE AD BE EF` (checksummed by the frame rule) yields UID `DE AD BE EF` (length 4), ATQA `0x0004` (first received byte is the MSB) and SAK `0x08`.
    - `D5 4B 01 01 00 44 00 07 04 11 22 33 44 55 66` yields a 7-byte UID, ATQA `0x0044` and SAK `0x00`.
    - A UID length byte greater than 10, or larger than the remaining payload, returns `-EBADMSG`.
  - **Card-type guess.** It returns exactly these strings: SAK `0x00` → `"MIFARE Ultralight/NTAG"`, `0x08` → `"MIFARE Classic 1K"`, `0x09` → `"MIFARE Mini"`, `0x18` → `"MIFARE Classic 4K"`, `0x20` → `"ISO14443-4"`, and any other value, for example `0x01`, → `"Unknown"`.
  - **Abort.** The abort call writes exactly `00 00 FF 00 FF 00`.
- [ ] AC3 (superseded by SPEC-nfc-02 AC9, which replaces the three-command whitelist with the wider one and a tag-opcode guard) — The read-only property is enforced mechanically. Every frame the library can emit has a command byte in {`0x02`, `0x14`, `0x4A`}, and the only other thing it can write is the ACK frame. `grep -nE '0x(40|42|44|46|4E|52|8C|86|88|8A|8E|90)\b' sdk/nfc/libpn532.c` returns nothing (those are the InDataExchange, InCommunicateThru, InDeselect, InRelease, InPSL/InSelect, TgInitAsTarget and the other Tg* codes). The test feeds a command byte outside the allowed set to the public "send command" entry point, if one exists, and it returns `-EPERM`.
- [ ] AC4 — In `tools/dbt/capabilities.py`, `CAPABILITY_MAP["nfc"]` has `board_key == ["rfid","type"]` and resolves on `lilygo-t-embed-cc1101` to `sdk/nfc/libpn532.c`. On `m5stack-cardputer`, which declares no `rfid`, it raises `CapabilityMissing`. Verified by `tools/dbt/tests/test_nfc_capability.py`.
- [ ] AC5 — `boardgen.generate` for an app declaring `capabilities: [nfc]` on the T-Embed board config emits these lines:
  - `DUNEOS_NFC_DRIVER "pn532"`
  - `DUNEOS_NFC_I2C_DEV "/dev/i2c-0"`
  - `DUNEOS_NFC_ADDR 0x24`
  - `DUNEOS_NFC_IRQ_PIN 17`
  - `DUNEOS_NFC_RESET_PIN 45`

  An app declaring only `capabilities: [display]` gets no `DUNEOS_NFC_` line. An `rfid.addr` outside 0x08..0x77 makes boardgen exit with an error that names `rfid.addr`. Verified by pytest cases in `tools/dbt/tests/test_nfc_capability.py`, which build their board config in the test (no gitignored artefact read, per LEG-38).
- [ ] AC6 — `requires.unmet({"requires": {"nfc": "pn532"}}, cfg)` returns `[]` for the T-Embed config. It returns one entry containing `nfc` for a config without `rfid`, and one entry containing `nfc: pn532` for a config whose `rfid.type` is another chip. Verified by pytest cases in `tools/dbt/tests/test_nfc_capability.py`.
- [ ] AC7 — `python -m pytest tools/dbt/tests -q` passes, including the existing `tools/dbt/magic.py` vocabulary-coverage tests now that the `NFC`, `IRQ` and `RESET` segments exist. `FLOOR` in `.github/workflows/ci.yml` is raised in the same change by exactly the number of pytest cases this change adds, with a one-line comment in the existing style ("NFC-01 added N and raised it by N").
- [ ] AC8 — `apps/user/nfc_read/duneos.yaml` declares:
  - `requires: {nfc: pn532}`, `capabilities: [display, nfc]` and a non-zero `heap_size` (spawned mode);
  - `permissions` including `DUNEOS_PERM_I2C`, `DUNEOS_PERM_INPUT` and `DUNEOS_PERM_FB`, plus `DUNEOS_PERM_GPIO` only if the reset line is driven (Q3);
  - `permissions` without `DUNEOS_PERM_NET`, `DUNEOS_PERM_NET_RAW` or `DUNEOS_PERM_FS_WRITE`.

  With `.duneos_board` = `lilygo-t-embed-cc1101`, `python tools/dbt.py buildall` builds `nfc_read` with no warning from its sources. With `m5stack-cardputer`, `buildall` skips it by capability and does not fail.
- [ ] AC9 — Intent-only input is shown by inspection, by grepping `apps/user/nfc_read/`:
  - it includes `duneos/input.h` and reads input only through `duneos_input_read` (or the libinput fd helper `subghz_scan` uses);
  - `grep -nE 'KEY_[A-Z]' apps/user/nfc_read/*.c` returns nothing;
  - BACK (`INPUT_INTENT_BACK`) is handled in both the firmware-version screen and the polling loop, and a polling wait never blocks input for more than the app's poll period (≤ 200 ms between input checks);
  - when BACK arrives while an InListPassiveTarget is outstanding, the app sends the ACK abort before exiting.
- [ ] AC10 — The screen content is specified so that a reviewer can check it in the source and a tester can check it on the board. The first screen shows `PN532 v<Ver>.<Rev>` from GetFirmwareVersion. If the chip does not answer, or the IC is not `0x32`, it shows an error line naming the cause (`no answer` / `IC 0x..`) and stays BACK-quittable. After a tag is read, the screen shows:
  - the UID as colon-separated uppercase hex;
  - the ATQA as `0x%04X`;
  - the SAK as `0x%02X`;
  - the guessed type string from AC2.

  NbTg = 0 or a timeout leaves the last result displayed with a "waiting for tag" status line.
- [ ] AC11 — The stale claims are corrected everywhere they appear:
  - `ROADMAP.md` 6bis.2 carries a status line naming `specs/SPEC-nfc-01-pn532-reader.md`, `tests/host/test_pn532` and the open hardware ACs (AC13, AC14);
  - the 6bis.2 bullet's "then emulate" stays as the open part;
  - the `:1263` row says the userspace library exists;
  - the `:1323` sentence no longer says 6bis.2 is not started;
  - `tools/duneos-bspgen.py:156` and `:170` and `tools/dbt/tests/test_bspgen_unknown_keys.py:72` no longer call `rfid` unmodelled.

  Verified by `grep -n "rfid.*no generator\|rfid. declared, no driver\|6bis.2 to 6bis.6 are not started" ROADMAP.md tools/duneos-bspgen.py tools/dbt/tests/test_bspgen_unknown_keys.py` returning nothing.
- [ ] AC12 — `git diff --stat` touches no file under `kernel/`, `arch/`, `main/`, `lib/` or `boards/`. In particular `abi.h` is untouched and there is no `DUNEOS_ABI_VERSION` bump. `idf.py build` therefore needs no rerun for this change.
- [ ] AC13 — *(hardware, post-merge, LEG-37)* On a T-Embed CC1101 with `nfc_read.dap` deployed, the first screen shows `PN532 v1.6` (or whatever version the chip reports, with IC `0x32`), and `battery_daemon` keeps reporting during the run. Its `/tmp/state` battery value keeps updating, and `klog` shows no I2C error from it.
- [ ] AC14 — *(hardware, post-merge, LEG-37)* On a T-Embed CC1101, an NTAG/Ultralight tag shows a 7-byte UID, ATQA `0x0044`, SAK `0x00` and `MIFARE Ultralight/NTAG`. A MIFARE Classic 1K card shows a 4-byte UID, ATQA `0x0004`, SAK `0x08` and `MIFARE Classic 1K`. BACK returns to the launcher or shell within 1 s, both with and without a tag present. A second launch works without a reboot.

## Out of scope
- Card emulation, writing, cloning, authentication (MIFARE keys), block or page reads (InDataExchange), ISO14443B, FeliCa, Jewel, and any Tg* (target-mode) command. "Read a tag's blocks" and "emulate" in 6bis.2 stay open after this spec.
- The IRQ pin path (GPIO interrupt to userspace) and any kernel driver: polling over the status byte only.
- Kernel, HAL, `main/`, ABI, bspgen-generated files (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`), and `boards/*/board.yaml` (the `rfid:` declaration is used as-is). Also any `init.yaml` or profile entry: the app is side-loaded.
- Capture storage under `/data/<app>/`, launcher categories (6bis.6), and the CLAUDE.md status-table rows for §6bis/§6ter.
- The CardPuter (no PN532), apart from AC8's build skip.

## Risks
- **Shared I2C0 with `battery_daemon`.** Each `read()`/`write()` is one mutex-protected transaction, so frames cannot interleave at byte level. But the PN532 clock-stretches, and a long stretch or a 100 kHz bus held by repeated status polls could time out a gauge or charger read. Mitigations: AC13 checks the daemon during a run, and the poll period is bounded (AC9). A bus left wedged after a PN532 stall would need `I2C_RESET` (`drv_i2c.c:30`). Whether to use it is a Builder decision, reported in the PR.
- **Reset line on GPIO45.** GPIO45 is an ESP32-S3 strapping pin (VDD_SPI). If nothing pulls the PN532 RSTPDN high externally, the chip stays in reset and AC13 fails with "no answer". Driving it from userspace (Q3) must not happen before boot strapping, and that holds because it happens in an app. It must never drive the pin low longer than a reset pulse.
- **PN532 power-on state.** After power-on the chip is in LowVbat mode and needs SAMConfiguration first. Over I2C it may also need a wake-up delay after the first address match. If the first command after boot NACKs or times out, the library should retry once. Q4 sets the timing.
- **InListPassiveTarget blocks inside the chip until a tag appears** (MxRtyPassiveActivation defaults to infinite). Without the ACK abort (AC9), BACK would leave the chip mid-command, and the next launch would read a stale response. AC14's second launch tests this.
- **Memory.** Spawned mode with a small `heap_size` (subghz_scan uses 4096). Frame buffers are bounded by the normal-frame maximum (≤ 262 bytes) and must sit on the stack or in the app heap. A `static` buffer handed to `read()` triggers the EFAULT trap from Hard-Won Lessons.
- **The MAGIC-01 vocabulary gate goes red** as soon as boardgen emits new segments (`NFC`, `IRQ`, `RESET`) without classifying them. AC7 catches it.
- **The CI `FLOOR` drifts** if it is not raised with the new tests. AC7 requires the raise.
- **ATQA byte order is easy to get backwards.** Over the air it is LSB-first, and the PN532 returns it MSB-first. AC2 pins the convention with the 0x0044 and 0x0004 vectors, and AC14 confirms it on hardware.

## Open questions
- Q1 — Should the abort-on-BACK use the ACK frame only, or also an RFConfiguration (0x32, MaxRetries) so that InListPassiveTarget returns on its own?
  Default: the ACK frame only. The need lists ACK and does not list RFConfiguration, and polling the status byte between input checks with an ACK abort on BACK meets AC9 without a fifth command.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Should the card-type guess cover more SAK values (0x10/0x11 MIFARE Plus, 0x28/0x38 SmartMX + Classic, 0x88 Infineon)?
  Default: only the six outcomes in AC2. The rest map to "Unknown" until a later NFC item reads ATS/GetVersion, because SAK alone is ambiguous for those.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Should the library drive `reset_pin` (GPIO45) high through `/dev/gpiochip0`, or rely on the board holding RSTPDN high?
  Default: the production `pn532_open` sets GPIO45 as an output, drives it high and waits 10 ms before the first command. The app then carries `DUNEOS_PERM_GPIO`. This is harmless if the board already pulls it up and essential if it does not. The low reset pulse is not issued.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — What timeouts should commands use?
  Default: wait ≤ 10 ms for the ACK after a command. Wait ≤ 100 ms for the response to GetFirmwareVersion and SAMConfiguration, with one retry of the first command after a NACK or timeout (wake-up). For InListPassiveTarget, poll for the response in ≤ 200 ms slices for as long as the app runs (AC9). Retry with the status byte read every 5 ms.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Should the IRQ pin (GPIO17) be emitted and used?
  Default: emit `DUNEOS_NFC_IRQ_PIN` (AC5) so that a later item can use it, but do not read it. Readiness comes from the I2C status byte only, as CC1101-01 left GDO0/GDO2 unused.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — What should the library do with an extended information frame (`00 00 FF FF FF …`)?
  Default: reject it with `-EBADMSG`. None of the three commands' responses can exceed 255 bytes for one 106 kbps type-A target.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q7 — Should the same tag held still be re-read continuously, or debounced?
  Default: re-issue InListPassiveTarget after each result and redraw only when the UID changes. This avoids flicker and gives a stable display.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
