# SPEC — NFC-02: Flipper-level NFC on the PN532 (read, save in the `.nfc` format, saved list, write to magic cards, emulate)

Status: APPROVED (orchestrator under the owner's autonomy mandate, 2026-12-19: every open-question default taken; owner asked for Flipper/Bruce-level apps)
Blocking questions: none
Files scope: libdune/src/libdune_prefs.c, tests/host/test_prefs*.c, sdk/nfc/**, apps/user/nfc/**, apps/user/nfc_read/**, apps/user/nfc_bridge/duneos.yaml, tests/host/test_nfc_*.c, tests/host/test_pn532.c, tests/host/fixtures/nfc/**, tests/host/Makefile, tests/host/.gitignore, tools/dbt/tests/test_nfc_*.py, tools/dbt/libc_pure.yaml, .github/workflows/ci.yml, docs/user/**, docs/nfc-usb-relay.md, ROADMAP.md, specs/SPEC-nfc-02-flipper-level-nfc.md, specs/SPEC-nfc-01-pn532-reader.md
Delivered when: every host and build criterion below passes, and the owner has run AC21 to AC25 on the T-Embed with their own NTAG and MIFARE Classic cards, with the results recorded in `ROADMAP.md` §6bis.2.
Depends on: SPEC-nfc-01-pn532-reader, SPEC-nfc-usb-01-pn532-usb-relay
Priority: 2


## Context

What exists today, checked against the tree (rgkb index fresh, no knowledge note on NFC):

- **`sdk/nfc/libpn532.c` and `sdk/nfc/include/duneos/pn532.h` (NFC-01, DELIVERED).** The library is read-only by construction. `allowed_cmd()` (`libpn532.c:33`, enforced at `:44`) accepts only GetFirmwareVersion `0x02`, SAMConfiguration `0x14` and InListPassiveTarget `0x4A`, plus the ACK frame used as an abort. Everything else returns `-EPERM`, so there is no InDataExchange, no InCommunicateThru, no register access and no target mode. NFC-01 AC3 pins this with a grep over `0x40|0x42|0x8C|…`. Polling is 106 kbps type A only, MaxTg 1. `pn532_target_t` holds the UID (≤ 10 bytes), ATQA and SAK but no ATS. `pn532_card_type()` guesses from the SAK alone. The transport is injected (`pn532_transport_t`). The production transport is `/dev/i2c-N` plus `/dev/gpiochip0` for the reset line. Host tests: `tests/host/test_pn532.c` (485 lines, with a fake transport).
- **`apps/user/nfc_read`** (261 lines, `permissions: 813`, `heap_size: 4096`, `requires: {nfc: pn532}`) shows the firmware version and the UID, ATQA, SAK and SAK guess. It has no block or page read and no file I/O. **Nothing can be saved**, which is what the owner is reporting.
- **`apps/user/nfc_bridge`** plus `sdk/nfc/libpn532_hsu.c` (NFC-USB-01, code-complete) relay PN532 frames verbatim between libnfc on a PC and the chip over USB-CDC. `docs/nfc-usb-relay.md:33-35` and ROADMAP §6bis.2a already say that a known-key `nfc-mfclassic` works over this path but `mfoc` nested recovery is **not reliable**, because of CDC + I2C + polling jitter. ROADMAP §6bis.2b (CCID / PC-SC) is the path recorded for that, and it is not started. The bridge's hardware run is still open.
- **Board.** `boards/lilygo-t-embed-cc1101/board.yaml:228-233` has `rfid: {type: pn532, i2c_id: 0, irq_pin: 17, reset_pin: 45, addr: 0x24}`. I2C0 (`:94-98`, SDA 8, SCL 18) runs at **100 kHz** and is shared with the BQ25896 charger and the BQ27220 gauge, which `battery_daemon` polls. The board has 8 MB of OPI PSRAM (`:6-9`). Input is VALIDATE, BACK, long-press MENU and a rotary encoder, with **no keyboard**. The display is 320×170. No board wires a PN532 over SPI or HSU.
- **CardPuter.** It has no `rfid:`. Its only Grove port (GPIO1/2) is taken by UART1 for the LD2450 radar (`boards/m5stack-cardputer/board.yaml:62-70`), and I2C0 on Grove is commented out (`:98-109`, PO decision 2026-08-09). It has no PSRAM. Hosting a PN532 there needs a board decision; see Q7.
- **Precedents to reuse.** Flipper formats are parsed by pure SDK files listed in the app's `sources:`: `sdk/ir/ir_file.c` (`.ir`, fail-soft parser) and `sdk/radio/sub_file.c` (`.sub`, `sub_serialize`). Their host tests are `tests/host/test_ir_file`, `test_sub_file` and `test_sub_capture`. `apps/user/subghz_replay` is the closest app model: `permissions: 869` with FS_WRITE, `heap_size: 32768`, files in `/sd/subghz`, and a headless `selftest`. `apps/user/ir_remote` scans `/sd/ir`. The UI pieces in `sdk/ui/` are `ui_action_menu`, `ui_pager`, `ui_text_entry` with the `ui_vkbd` backend (needed for rename without a keyboard), and `ui_hexview`.
- **Constraints.**
  - Apps link statically (owner rule: no shared SDK libs), so "shared" here means `sdk/nfc/*.c` files that each app lists in `sources:`.
  - Intents only (ADR 042).
  - Call-time permissions (ADR 046/047): FS_WRITE is needed to save, rename and delete, and FS_READ to list.
  - `printf` is not available, so apps use `dprintf` or `write`.
  - FAT returns 8.3 uppercase names (`strcasecmp` on `.nfc`).
  - LOADER-01 and POSIX-02: a new libc name needs an export or a row in `tools/dbt/libc_pure.yaml`, and `dbt build` refuses an unresolved one.
  - Licences: DuneOS is LGPL-3.0 plus GPL-3.0 (`LICENSE`, `LICENSE.GPL-3.0`, `LICENSES/`). The Flipper firmware and its `mf_classic_dict.nfc` are GPL-3.0 (see Q3).
- **ROADMAP §6bis.2** (`ROADMAP.md:1027-1036`) says block reads and emulation are open, and the hardware runs AC13/AC14 of NFC-01 have not been done.

### Gap analysis against Flipper Zero NFC (what the PN532 can and cannot do)

| Flipper feature | Today | PN532 capability | NFC-02 decision |
| --- | --- | --- | --- |
| Detect ISO14443-3A (UID/ATQA/SAK) | yes | yes | kept |
| NTAG/Ultralight type (GET_VERSION → NTAG213/215/216, UL EV1, UL C, plain UL) | SAK guess only | yes (raw commands through InCommunicateThru) | **in** |
| UL/NTAG full page dump, signature (READ_SIG), counters (READ_CNT) | no | yes | **in** |
| Password-protected UL/NTAG (PWD_AUTH) | no | yes (raw command) | **in**: unprotected pages, then the user-supplied password or `FFFFFFFF`. Derived passwords: Q4 |
| MIFARE Classic Mini/1K/4K detect | SAK guess | yes | **in** |
| Classic read with a key dictionary | no | yes (the PN532 does Crypto1 in `InDataExchange` auth `0x60`/`0x61`, so the host needs no software Crypto1) | **in**: built-in defaults plus `/sd/nfc/assets/mf_classic_dict_user.nfc` plus the optional system dict (Q3) |
| Nested / darkside / hardnested key recovery | no | no on-device timing control. Not reliable over the CDC bridge (`docs/nfc-usb-relay.md:35`) | **out (decided)**: no on-device attack. The documented PC path stays `nfc_bridge` plus libnfc tools, with its honest limit. The real host path is ROADMAP §6bis.2b |
| mfkey32 (nonces captured by emulating to a reader) | no | **cannot**: the PN532 has no Crypto1 in target mode | out, and stated as a PN532 limit |
| ISO14443-4A (ATS) | no | yes (RATS is automatic in InListPassiveTarget, and the ATS comes back in the target data) | **in**: detect, show the ATS, save as `ISO14443-4A` |
| MIFARE DESFire info (version, free memory, application IDs) | no | yes (native commands wrapped in ISO-DEP) | **in**: info only, no key-protected file read. Save form: Q5 |
| ISO14443-3B | no | yes (BrTy `0x03`) | detect and show. Save: Q6 |
| FeliCa (IDm/PMm) | no | yes (BrTy `0x01`/`0x02`, 212/424 kbps) | detect and show. Save: Q6 |
| ISO15693 / NFC-V (SLIX, ST25TB) | no | **cannot**: the PN532 has no vicinity (ISO15693) mode | out, and stated in the UI and docs |
| 125 kHz RFID (EM4100, HID) | no | **cannot** (13.56 MHz only) | out |
| Save to `/sd/nfc/<name>.nfc` in the Flipper format | no | n/a | **in** |
| Saved list: info, rename, delete | no | n/a | **in** |
| NDEF parse and display (URI, Text, Wi-Fi WSC) | no | n/a | **in**. Wi-Fi credentials are shown and never logged |
| Write/clone to magic Gen1a (backdoor `40`/`43`) | no | yes: 7-bit frames through WriteRegister (bit framing, CRC off) plus InCommunicateThru, as libnfc's `nfc-mfsetuid` does | **in** |
| Write/clone to magic Gen2 / CUID (direct block 0 write) | no | yes (normal auth and write) | **in** |
| Gen4 / UMC / UFUID-lock specifics | no | partly | out |
| Write to an ordinary NTAG | no | yes | Q8 |
| Emulate a UID | no | **limited**: TgInitAsTarget takes a 3-byte NFCID1 and the chip forces the first byte to `0x08`, so it gives a 4-byte UID `08 xx xx xx` only. No 7-byte UID, and no arbitrary 4-byte UID | Q9 |
| Emulate MIFARE Classic | no | **cannot** (no Crypto1 target) | out |
| Emulate NTAG / Type 2 byte-exact | no | **not feasible reliably**: target mode is built around ISO14443-4/DEP, and raw Type 2 READ/WRITE handling is undocumented | out. What is feasible is an **NFC Forum Type 4 tag** that serves the saved card's NDEF message over ISO-DEP APDUs (a phone reads the same URL or text) |

## Scope

1. **Shared SDK files** under `sdk/nfc/`, pure C17 with no fd and no generated header, each listed in an app's `sources:`:
   - `.nfc` parse and serialize, Flipper format **Version 4**, for these device types: `NTAG/Ultralight`, `Mifare Classic` (Mini/1K/4K, `??` for unknown bytes, known keys placed in the trailer bytes), `ISO14443-3A` and `ISO14443-4A` (ATS). FeliCa, `ISO14443-3B` and DESFire follow Q5/Q6. Serialization is streamed through a write callback, never built as a whole-file text buffer.
   - The MIFARE Classic dictionary reader for Flipper's format: one 12-hex-digit key per line, `#` comments, blank lines, CRLF and either case accepted.
   - The card model: type identification from SAK/ATQA/ATS and the GET_VERSION bytes, Classic sector/block geometry (Mini 5×4, 1K 16×4, 4K 32×4 + 8×16), sector-trailer access-bit validation, and block 0 BCC validation.
   - An NDEF TLV and record parser: short and long records, URI with its prefix table, Text with language and UTF-8, Wi-Fi WSC (`application/vnd.wfa.wsc`: SSID, auth type, network key), and anything else shown as type plus length.
   - The read state machine (NTAG/UL, Classic dictionary, ISO14443-4/DESFire info), driven one PN532 exchange per step so that the app can poll input between steps.
2. **`libpn532` extended.** The command whitelist grows to exactly what scope items 2-6 need. Examples: InDataExchange `0x40`, InCommunicateThru `0x42`, ReadRegister `0x06`, WriteRegister `0x08`, RFConfiguration `0x32`, InRelease `0x52`, and for item 6 TgInitAsTarget `0x8C`, TgGetData `0x86` and TgSetData `0x8E`. Every other command is still refused. Target parsing gains the ATS and the 14443B/FeliCa target layouts. Transport: I2C as the T-Embed wires it. The transport seam stays injected (SPI/HSU: Q10). Tag-modifying opcodes are reachable only from an explicit write API, never from the read state machine.
3. **App `apps/user/nfc`** (`requires: {nfc: pn532}`, side-loaded, in no profile, intents only), with a menu of Read, Saved, Write to magic card and Emulate NDEF:
   - **Read**: detect, read as much as possible, show the result screen (type, UID, ATQA/SAK/ATS, pages or sectors read, keys found), then Save. The default name follows Q11, and the name can be edited with `ui_text_entry`.
   - **Saved**: list `/sd/nfc/*.nfc`. Info screen: the parsed fields and the NDEF view. Actions: rename (with the vkbd) and delete (after a confirmation).
4. **NDEF view** for a dump that carries NDEF (NTAG user pages, or a Type 4 file when read). Wi-Fi keys are displayed on screen only.
5. **Write/clone** of a saved Classic dump to a Gen1a card (detected by its backdoor) or a Gen2/CUID card (chosen by the user). A confirmation screen shows the source and the target UID first. Inconsistent block 0 data and invalid trailers are refused. NTAG write: Q8.
6. **Emulate NDEF** of a saved file that carries NDEF, as a Type 4 tag, until BACK. A Classic file shows "emulation not supported by the PN532".
7. **Retire `nfc_read`** once `nfc` covers it (Q1). Update `pn532.h`'s "Read only" header text. Add a one-line note to NFC-01's spec that AC3 is superseded by this spec. Update ROADMAP §6bis.2 status. Add a user page under `docs/user/` (product docs, no ticket IDs). Update `docs/nfc-usb-relay.md` for the nested decision.

### Slicing into usable PRs

- **PR1 — SDK core, host only.** Scope 1 except the state machine, with AC1-AC8. No app change. Merges on green.
- **PR2 — Read and save.** Scope 2 (read commands), the state machine, and the `nfc` app's Read and Save. AC9-AC14 and AC18 (partial). Board runs AC21-AC22. After this PR the owner can save a card.
- **PR3 — Saved list and NDEF view.** Scope 3 Saved, scope 4. AC15-AC16. Board run AC23.
- **PR4 — Write to magic Gen1a/Gen2.** Scope 5. AC17. Board run AC24.
- **PR5 — Emulate NDEF, retire `nfc_read`, docs.** Scopes 6-7. AC19-AC20. Board run AC25.

## Acceptance criteria

Host criteria run through `make -C tests/host test` (with the Makefile's `-std=c17 -Wall -Wextra -Werror`). Every new test binary is listed in `TESTS` and in `tests/host/.gitignore`. Fixtures are tracked under `tests/host/fixtures/nfc/`, hand-written from Flipper's published format at a firmware tag named in each fixture's first comment line (LEG-38: no gitignored or generated input).

- [ ] **AC1 — Pure SDK boundary.** The new `sdk/nfc/*.c` files exist. `grep -rE '#include [<"](esp_|freertos/|driver/|duneos/board\.h)' sdk/nfc/` returns nothing, and every new file compiles in a host test.
- [ ] **AC2 — `.nfc` round-trip.** `tests/host/test_nfc_file` parses and re-serializes each of the following, and the output is byte-identical to the fixture:
  - `ntag215.nfc`: 135 pages, signature, version, counters.
  - `ntag213_pwd_partial.nfc`: `Pages read` < `Pages total`.
  - `ultralight.nfc`.
  - `mf_classic_1k.nfc`: some blocks `??`, some trailers with partial `??` keys.
  - `mf_classic_4k.nfc`: 256 blocks.
  - `mf_classic_mini.nfc`.
  - `iso14443_4a.nfc`: with `ATS:`.

  Each output starts with `Filetype: Flipper NFC device` / `Version: 4` and carries `Device type:`, `UID:`, `ATQA:` and `SAK:` in the fixture's order and byte order.
- [ ] **AC3 — `.nfc` parse errors.** In `test_nfc_file`:
  - A missing `Filetype` line, a `Version` other than the ones accepted under Q2, an unknown `Device type`, a `Block` index beyond the declared type, a page line that is not 4 hex bytes, and a UID longer than 10 bytes each return a negative errno and never success.
  - A UTF-8 BOM, CRLF line endings and a trailing blank line are accepted.
  - A truncated buffer at every byte offset of `mf_classic_1k.nfc` never reads out of bounds (run under the Makefile's sanitizer flags when the suite has them, and otherwise with a length check by the test).
- [ ] **AC4 — Streaming serializer.** Serializing `mf_classic_4k` through a write callback never receives a chunk larger than 128 bytes. `sizeof` of the in-memory device model is ≤ 6144 bytes, asserted in `test_nfc_file`.
- [ ] **AC5 — Dictionary.** `tests/host/test_nfc_dict` parses a fixture `mf_classic_dict_user.nfc` with comments, blank lines, CRLF, lower and upper case, a duplicate key, an 11-digit line, a 13-digit line and a non-hex line. It yields exactly the valid keys in file order with duplicates dropped, and reports the count of rejected lines (3). The built-in default key list contains at least `FFFFFFFFFFFF`, `A0A1A2A3A4A5`, `D3F7D3F7D3F7` and `000000000000`.
- [ ] **AC6 — Card model.** `tests/host/test_nfc_card` checks:
  - **Classic geometry**: block-to-sector and first-block/trailer-block functions for Mini/1K/4K, including 4K block 128 (sector 32, first block of a 16-block sector) and block 255 (trailer of sector 39).
  - **Type identification** from SAK/ATQA: `0x08`/`0x0004` → Classic 1K, `0x18`/`0x0002` → 4K, `0x09` → Mini, `0x00`/`0x0044` → NTAG/UL family pending GET_VERSION, and SAK bit `0x20` → ISO14443-4.
  - **GET_VERSION bytes**: `00 04 04 02 01 00 0F 03` → NTAG213, `…11 03` → NTAG215, `…13 03` → NTAG216, `00 04 03 01 01 00 0B 03` → UL EV1 MF0UL11, and a NAK → plain Ultralight or UL C.
- [ ] **AC7 — Write-safety validators.** In `test_nfc_card`:
  - A block 0 whose BCC is not the XOR of the 4 UID bytes is rejected.
  - A trailer whose access bits fail the inverted-copy check (`C1..C3` against `~C1..~C3`) is rejected.
  - The factory trailer `FF FF FF FF FF FF FF 07 80 69 FF FF FF FF FF FF` is accepted.
- [ ] **AC8 — NDEF.** `tests/host/test_nfc_ndef` covers:
  - A URI record with prefix `0x04` and body `example.com` gives `https://example.com`.
  - A Text record with language `en` and UTF-8 `hello` gives language `en` and text `hello`.
  - A Wi-Fi WSC record gives SSID, auth type and network key.
  - A two-record message gives two records.
  - A long (non-SR) record is handled.
  - A chunked record, a payload length overrunning the TLV, a TLV length overrunning the buffer, and a `0xFE` terminator before any record each return a defined error or an empty result, never an out-of-bounds read.

  `grep -nE 'klog|dlog|dprintf|write\(' sdk/nfc/ndef*.c` returns nothing: the parser cannot log.
- [ ] **AC9 — Command whitelist.** In `tests/host/test_pn532`:
  - Every command the extended library emits belongs to the whitelist the spec builder records in `pn532.h`.
  - Encoding a command outside it (`0x00` Diagnose, `0x16` PowerDown and `0x0C` WriteGPIO are tested) returns `-EPERM` and writes nothing.
  - The NFC-01 frames for `0x02`, `0x14` and `0x4A` are unchanged byte for byte. NFC-01's existing test cases still pass, except its AC3 grep, which this criterion replaces.
- [ ] **AC10 — Target parsing.** `pn532_parse_target`, or its successor, extracts the ATS from an InListPassiveTarget response of a type A ISO14443-4 target, and the IDm/PMm from a FeliCa response (BrTy `0x01`). An ATS length overrunning the payload returns `-EBADMSG`.
- [ ] **AC11 — Read state machine on a frame-level fake.** `tests/host/test_nfc_read` drives the read state machine against a fake PN532 transport that frames responses exactly as the chip does (status byte, ACK, D5 frame) and emulates a card model behind InDataExchange/InCommunicateThru:
  - **NTAG215, unprotected**: all 135 pages are read, plus the signature and counters. The resulting model serializes equal to `ntag215.nfc`.
  - **NTAG213 with AUTH0 = 0x10 and no password given**: pages 0-15 are read, `Pages read` = 16, and the state machine tries `PWD_AUTH FFFFFFFF` once.
  - **NTAG213 with AUTH0 = 0x10 and the right user password**: all pages are read, and the PWD/PACK pages are recorded as Flipper does.
  - **Classic 1K**: key A `FFFFFFFFFFFF` opens sectors 0-13, and sectors 14-15 open only with a key present in the user dictionary. All 16 sectors are read. A key found for one sector is tried first on later sectors, which the test sees from the auth order. After every failed authentication the target is re-selected before the next attempt.
  - **Classic 1K, with one sector whose keys are in no dictionary**: that sector's blocks serialize as `??`, and the read still completes.
- [ ] **AC12 — Read never writes a tag.** In `test_nfc_read`, over every scenario of AC11, no InDataExchange or InCommunicateThru payload the fake records starts with a tag-modifying opcode (`0xA0`, `0xA2`, `0xA8`, `0xB0`, `0xC0`, `0xC1`, `0xC2`, the Gen1a `0x40`/`0x43`), and WriteRegister is never issued.
- [ ] **AC13 — Cancel.** In `test_nfc_read`, raising the cancel flag during a Classic dictionary run makes the state machine stop after at most one more PN532 exchange. It then sends the ACK abort and InRelease, and returns a partial model that is still serializable.
- [ ] **AC14 — App build and manifest.** `python3 tools/dbt.py buildall` builds `apps/user/nfc` for `lilygo-t-embed-cc1101` with no unresolved import (symcheck). The app is skipped by capability on `m5stack-cardputer`. Its manifest has:
  - `requires: {nfc: pn532}`;
  - `permissions` equal to GPIO|SPI|I2C|FS_READ|FS_WRITE|INPUT|FB = 877;
  - `heap_size` ≤ 32768;
  - no `psram` requirement.

  A pytest `tools/dbt/tests/test_nfc_app_manifest.py` checks these from the tracked YAML. CI's pytest `FLOOR` goes up by the number of cases added.
- [ ] **AC15 — Saved-list file operations.** `tests/host/test_nfc_names` checks the name sanitizer and file path rules:
  - Only `[A-Za-z0-9_-]` is kept.
  - The length is capped (Q11).
  - An empty name is refused.
  - `.nfc` is matched case-insensitively (`CARD.NFC` is listed).
  - A rename onto an existing name is refused with `-EEXIST`.
- [ ] **AC16 — No secret in logs.** `grep -nE 'klog|dlog|dprintf\(2|duneos_log' apps/user/nfc/*.c` shows no call whose arguments include an NDEF payload, a Wi-Fi key or a dictionary key. The test `tools/dbt/tests/test_nfc_no_secret_log.py` greps for the named fields the builder declares (e.g. `wifi.key`, `network_key`, `key[`) on lines that log.
- [ ] **AC17 — Write paths.** `tests/host/test_nfc_write` runs the write API against the fake:
  - **Gen1a**: the fake answers the 7-bit `0x40` and the `0x43`. The write is issued with bit framing and CRC disabled and then restored (the WriteRegister values are checked). All 64 blocks of a 1K dump are written, block 0 included.
  - **Gen2**: block 0 is written after authentication with the dump's sector 0 key.
  - **Refusals**: a target without the Gen1a backdoor, when Gen1a is selected, gives `-ENOTSUP` with nothing written. A dump with an invalid block 0 (AC7) or an invalid trailer gives `-EINVAL` with nothing written. A dump with `??` bytes in a block to be written gives `-EINVAL` with nothing written.
- [ ] **AC18 — Kernel build.** `python3 tools/dbt.py flash kernel --build-only` passes with no new warning. `git diff --stat main -- kernel/ arch/ kernel/duneos_kernel/include/duneos/abi.h` is empty: NFC-02 is userspace only, and `DUNEOS_ABI_VERSION` is unchanged.
- [ ] **AC19 — Emulation command sequence.** `tests/host/test_nfc_emulate` runs Emulate NDEF of `ntag215_ndef_url.nfc` against a fake initiator:
  - TgInitAsTarget is issued in PICC/ISO14443-4 mode.
  - SELECT of the NDEF application (`D2760000850101`), SELECT of the CC file and of the NDEF file, and READ BINARY return the CC and an NDEF file whose message equals the dump's NDEF bytes.
  - An UPDATE BINARY is answered `6A 82` or `69 82` (read-only tag).
  - An emulation request for a Classic file returns `-ENOTSUP`.
- [x] **AC20 — Retirement and docs.** These checks must each succeed:
  - If Q1 keeps its default, `apps/user/nfc_read/` is gone, and `grep -rn nfc_read --include=*.yaml --include=*.py --include=*.md . | grep -v '^./specs/'` lists nothing stale.
  - `pn532.h` no longer says "Read only".
  - `docs/user/` has an NFC page stating the PN532 limits of the gap table (no ISO15693, no 125 kHz, no Classic or NTAG emulation, 4-byte `08 xx xx xx` UID only), and it passes `tools/dbt/tests/test_wiki_is_product_docs.py`.
  - `ROADMAP.md` §6bis.2 names this spec and its open board runs.

**Board runs on the T-Embed (owner steps; the owner has NTAG and MIFARE Classic cards):**

- [ ] **AC21 — NTAG read and save.** Read a personal NTAG21x. The type, UID and `Pages read = Pages total` are shown. Saving creates `/sd/nfc/<name>.nfc`. The file read back on a PC opens with the Flipper format header, and if the owner has a Flipper (Q12) it opens in the Flipper NFC app. `battery_daemon` keeps reporting during the read.
- [ ] **AC22 — Classic read with the dictionary.** Read a personal Classic 1K with default keys. All sectors are read, and the time is recorded. Add a non-default key of one's own card to `/sd/nfc/assets/mf_classic_dict_user.nfc`, then read again: that sector now opens. BACK during the dictionary run returns to the menu within 1 s, and a second Read works without a reboot.
- [ ] **AC23 — Saved list and NDEF view.** Saved lists the files, Info shows them, rename with the rotary vkbd works, and delete with confirmation works. An NTAG holding a URL shows the URL. A Wi-Fi NDEF tag shows SSID and key on screen, and `klog` afterwards contains neither.
- [ ] **AC24 — Clone to magic cards.** Cloning a personal Classic dump onto a Gen1a card, then onto a Gen2 card (if the owner has them), gives a target whose read result equals the source dump.
- [ ] **AC25 — Emulate NDEF.** Emulating a saved NTAG with a URL makes an NFC phone held on the T-Embed open the same URL. BACK stops the emulation.

## Out of scope

- Any on-device key-recovery attack: nested, darkside, hardnested, mfkey32 or brute force beyond the dictionary. Any reader sniffing, relay attack or reading of third-party cards. The feature targets the user's own cards.
- ISO15693/NFC-V, 125 kHz RFID, MIFARE Plus SL3, DESFire key-protected file reads, Gen4/UMC magic cards, and emulation of MIFARE Classic or byte-exact NTAG. These are PN532 limits or later work.
- Kernel, HAL, `abi.h`, `symbols.c` and bspgen-generated files (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`). Any `board.yaml` change, including the CardPuter Grove port (Q7) and the T-Embed I2C frequency.
- A USB-CCID / PC-SC driver (ROADMAP §6bis.2b). Changes to `libpn532_hsu.c` and to the bridge's frame pump.
- The IRQ line (GPIO17): readiness stays on status-byte polling.
- Shipping Flipper's GPL `mf_classic_dict.nfc` in the repository or the sysbin image (Q3).

## Risks

- **Dictionary run time.** I2C is at 100 kHz, and every failed Classic authentication needs a re-select. A large dictionary times 16-40 sectors can take many minutes. The mitigations are: try keys already found first, read the user dictionary before the system one, run the defaults first, and cancel within 1 s (AC13). AC22 records the real time.
- **Shared I2C bus.** A long dump interleaves with gauge and charger transactions. The bus mutex serialises them, but a stuck PN532 exchange must stay bounded by the existing timeouts so it never stalls `battery_daemon`.
- **Gen2 and Gen1a bricking.** A bad block 0 (BCC, SAK) or bad access bits makes the card or a sector unusable for good. AC7 and AC17 refuse these before any write, and a confirmation screen is required.
- **Format fidelity.** The byte order of `ATQA:`, the field order and the NTAG `Data format version` must match real Flipper output. Hand-written fixtures can encode a misreading. Q12 is the mitigation: an owner-supplied real Flipper file, if available, becomes a fixture.
- **Licence.** Copying the Flipper dictionary or Flipper unit-test assets would bring GPL-3.0 data into an LGPL tree (Q3).
- **RAM.** The 4K model is 4 KiB of data plus masks and keys, which is fine on the T-Embed's PSRAM. The text of a whole 4K file is about 15 KiB, which is why serialization streams (AC4). A dictionary is streamed from the file, never fully loaded. With `heap_size` ≤ 32 KiB and no PSRAM requirement, a future CardPuter PN532 fits its 50-80 KiB kernel heap.
- **Re-opening NFC-01's contract.** NFC-01 AC3 and the "read only" header become stale. Scope 7 corrects every occurrence in the same change ("correct a wrong claim everywhere").
- **FAT long names.** The `/sd/nfc/<name>.nfc` names depend on FatFS LFN support on the SD mount. A name the FAT layer shortens must still list and open (`strcasecmp`).
- **Libc imports.** New string or number helpers (`strtoul`, `strncasecmp`, `rename`) must resolve through existing exports or `libc_pure.yaml` (LOADER-01), or `dbt build` refuses the app.
- **Large app on the loader.** Reading, writing, emulation, the UI and NDEF in one image may make `.rela.text` grow (MEM-01). Watch load-time `alloc failed` logs. The app is side-loaded, not in the boot set.
- **Hardware runs are pending upstream.** NFC-01 AC13/AC14 (PN532 answers and the reset line on GPIO45) were never run on a board. PR2's board run is the first real contact, and it may surface wake or reset problems in the existing library.

## Open questions

- Q1 — New app `apps/user/nfc`, or grow `nfc_read` in place?
  Default: a new `apps/user/nfc` (Flipper's "NFC" app name, menu-driven). `nfc_read` is deleted in PR5, once `nfc` reads at least what it reads. Until then both coexist, side-loaded.
- Q2 — Which `.nfc` `Version` values does the parser accept?
  Default: write Version 4 only. Read Version 4, and also Version 3 and 2 for `NTAG/Ultralight` and `Mifare Classic`, mapped to the v4 model, because old Flipper or Bruce dumps exist. Anything else is refused with a message naming the version.
- Q3 — Ship Flipper's system dictionary?
  Default: no (GPL-3.0 data). The app has a small built-in list of public default keys and reads `/sd/nfc/assets/mf_classic_dict.nfc` if the user copies it there, then `/sd/nfc/assets/mf_classic_dict_user.nfc`. The user doc explains where to get it.
- Q4 — Password-protected Ultralight/NTAG: also try derived passwords (Amiibo and Xiaomi UID-derived, as Flipper does)?
  Default: no. Use the default `FFFFFFFF` plus a password the user enters with the vkbd. Derived algorithms target other vendors' products, which is closer to third-party cards.
- Q5 — How is a DESFire card saved?
  Default: as `ISO14443-4A` (UID, ATQA, SAK, ATS), which Flipper opens. The DESFire info (version, free memory, app IDs) is displayed but not saved. A full `Mifare DESFire` file form is later work.
- Q6 — Are FeliCa and ISO14443-3B saved, or only detected and shown?
  Default: detected and shown (IDm/PMm, PUPI), not saved, with "save not supported for this type" shown. Flipper's FeliCa v4 fields need a system or service read the spec does not cover.
- Q7 — Should the CardPuter host a PN532 on its Grove port? Options: (a) I2C on Grove, losing the radar; (b) HSU on UART1, losing the radar and needing an HSU transport for the reader; (c) not now.
  Default: (c). No `board.yaml` change. The app stays bounded (AC14: `heap_size` ≤ 32 KiB, no PSRAM requirement), so (a) later is a board change plus bspgen run only.
- Q8 — Write user pages to an ordinary NTAG of the same type?
  Default: out of NFC-02, because the need names magic Gen1a/Gen2 only. It can be added later as a follow-on that writes data pages only, never lock, config or OTP pages.
- Q9 — Offer UID-only emulation given the `08 xx xx xx` limit?
  Default: no. A UID that cannot match any real card misleads the user. The UI and docs state the limit, and only Emulate NDEF ships.
- Q10 — PN532 over SPI or HSU for future boards?
  Default: I2C only, as every current board wires it. The injected transport keeps SPI/HSU a transport file plus a capability later. No `rfid.bus` key is added now.
- Q11 — Default save name and length cap?
  Default: `<Type>_<UID hex>` (e.g. `NTAG215_04A1B2C3D4E5F6`), letters, digits, `_` and `-` only, capped at 32 characters. If the name exists, a numeric suffix `_2`, `_3`… is added.
- Q12 — Does the owner have a Flipper Zero, or a real Flipper-generated `.nfc` from their own card, to pin the format?
  Default: if one exists, the owner provides one NTAG and one Classic file of their own cards, and they become fixtures after the UID is checked to be the owner's. If not, the fixtures follow the published format document at a named firmware tag, and AC21 checks the header and fields only.
- Q13 — What does Save do when some sectors or pages were not read?
  Default: allow saving, with `??` for unknown Classic bytes and `Pages read` < `Pages total` for NTAG, exactly as Flipper does. Before saving, the result screen shows "partial: N/M".
