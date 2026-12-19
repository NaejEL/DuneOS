# SPEC — IR-03: Flipper-level infrared (learn, saved remotes, universal remotes, IRDB)

Status: APPROVED (orchestrator under the owner's autonomy mandate, 2026-12-19: every open-question default taken; owner asked for Flipper/Bruce-level apps)
Blocking questions: none
Files scope: specs/SPEC-ir-03-flipper-parity.md, sdk/ir/**, apps/user/infrared/**, apps/user/ir_read/**, apps/user/ir_remote/**, apps/user/tvbgone/**, tests/host/**, tests/board/**, kernel/duneos_kernel/src/drivers/ir/drv_ir.c, kernel/duneos_kernel/src/drivers/ir/ir_mode2.*, kernel/duneos_kernel/include/duneos/lirc_ioctl.h, kernel/duneos_kernel/include/duneos/hal_ir.h, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, arch/xtensa_esp32s3/hal/hal_ir.c, boards/m5stack-cardputer/board.yaml, tools/duneos-bspgen.py, tools/dbt/boardgen.py, tools/dbt/capabilities.py, tools/dbt/cli.py, tools/dbt/irlib*.py, tools/dbt/irlib_pin.*, tools/dbt/tests/**, docs/adr/019-linux-device-interface-semantics.md, docs/adr/README.md, docs/adr/0NN-infrared-*.md, docs/dev/**, docs/user/**, ROADMAP.md, CHANGELOG.md, .github/workflows/ci.yml
Delivered when: the verifier approves, and also the board runs AC27 to AC31 pass (T-Embed learn and send against the owner's TV, CardPuter send, cross-board capture, stability), and the opt-in Flipper-IRDB corpus run (AC14) has been run once at a named commit with its result recorded in the PR.

## Context

The owner says today's IR apps are not even proofs of concept, because nothing can be recorded. This is what the repository holds today (read on 2026-12-19, rgkb index fresh, no rgkb note on infrared):

**Kernel and HAL (code-complete, no board run yet)**
- `/dev/lirc0` is in `kernel/duneos_kernel/src/drivers/ir/drv_ir.c`. It speaks LIRC mode2 (ADR 019) and sits on `arch/xtensa_esp32s3/hal/hal_ir.c` through `hal_ir.h`.
- Receive (IR-01):
  - The RMT samples at 1 µs, and a frame ends after an idle timeout: 12 ms by default, 32 767 µs at most (`lirc_ioctl.h`).
  - The kernel ring holds `IR_RING_WORDS 256` (drv_ir.c:36). The reader's semaphore is only given in `ir_isr_frame_end` (drv_ir.c:79-93), so the reader is woken at frame end only.
  - Result: any frame longer than about 255 runs always ends in `LIRC_MODE2_OVERFLOW`. Many air-conditioner frames are that long, so they cannot be captured today.
- Transmit (IR-02, `specs/SPEC-ir-02-infrared-transmit.md`, DELIVERED):
  - `write()` takes mode2 words, at most `IR_TX_MAX_WORDS 1024`.
  - `LIRC_SET_SEND_CARRIER` and `LIRC_SET_SEND_DUTY_CYCLE` accept 20–60 kHz and 1–99 %.
  - The HAL packs at most 512 symbols and clamps every run to 32 767 µs (`hal_ir.c:180`, `build_symbols`). A longer inter-frame gap from a raw record is shortened when sent.
- The permission for `lirc*` is `DUNEOS_PERM_GPIO` (`fs_perm.c:84`).
- `/dev/lirc1` (SUBGHZ-03, ADR 071) shares `hal_ir.c` and `drv_ir/`.

**Boards**
- `boards/lilygo-t-embed-cc1101/board.yaml:239` declares `ir: { rx_pin: 1, tx_pin: 2 }`. The VCC3V3 rail that feeds the IR LED and receiver is switched by GPIO15 (board.yaml comment).
- `boards/m5stack-cardputer/board.yaml` declares no `ir:` section. GPIO1/2 carry the radar's UART1. GPIO44 appears nowhere: UART0 was dropped by AUDIO-01.
  - M5Stack's published pinout gives the CardPuter an IR emitter on G44 and no IR receiver. This is not verified in the repo (ROADMAP.md:1114 says "to verify").
- `tools/duneos-bspgen.py:919-936` requires `ir.rx_pin`, so a board with a transmitter only cannot be declared.
- The `ir` capability (`tools/dbt/capabilities.py:266`) is one marker described as "Infrared receiver". It cannot tell receive apart from transmit.

**SDK (`sdk/ir/`, pure C, statically linked into each app)**
- `ir_decode.c` and `ir_encode.c` support only NEC, NEC-ext, RC5, RC5X, SIRC12, SIRC15 and SIRC20.
  - `ir_frame_t.address` is `uint16_t`, which is too narrow for Kaseikyo.
  - `ir_proto_name()` returns `"NEC-ext"` and `"SIRC12"`, which are not Flipper's spellings.
- `ir_file.c` is a parser only:
  - It needs the whole file in memory, accepts `Filetype: IR signals file` only, and has no serializer and no editing.
  - It decodes raw `data:` on demand from a slice of the buffer.
- Host tests: `test_ir_mode2`, `test_ir_decode`, `test_ir_encode`, `test_ir_file`, `test_tvbgone`.

**Apps (all side-loaded, `heap_size` 4–8 KiB, permissions 801 = GPIO|FS_READ|INPUT|FB, none has FS_WRITE)**
- `apps/user/ir_read` shows the last decoded frame and saves nothing.
- `apps/user/ir_remote`:
  - It scans `/sd/ir` then `/sd`, at most `MAX_FILES 48` files.
  - It loads one file into an 8 KiB `FILE_BUF` and reads at most `MAX_RECORDS 48` buttons.
  - It sends the selected button and cannot edit anything.
- `apps/user/tvbgone` uses a built-in table of about 40 codes and reuses `ir_frame_t` and `ir_proto_t`.

**Gap analysis against Flipper Zero infrared**

| Flipper / Bruce feature | DuneOS today | Gap |
| --- | --- | --- |
| Learn New Remote: capture, decode to a parsed protocol, else raw | `ir_read` decodes 3 families and shows the result only | No capture-to-record path, 7 protocols missing (NEC42, NEC42ext, Samsung32, RC6, Kaseikyo, RCA, Pioneer), frames over 255 runs overflow the ring, no raw record built |
| Name the button, keep learning into one remote | none | No text entry in any IR app (`sdk/ui/ui_text_entry.c` exists), no remote model |
| Save to `/sd/infrared/<name>.ir`, exact Flipper format | none | No serializer, no FS_WRITE, wrong directory (`/sd/ir`) |
| Saved Remotes: send | `ir_remote` sends | Capped at 48 files, 48 buttons and an 8 KiB file; no folders |
| Saved Remotes: edit, rename, delete buttons, rename and delete the remote | none | No editing primitives at all |
| Universal Remotes (TV/AC/Audio/Projector), brute force with progress | none | `Filetype: IR library file` refused, no streaming over a large file, no sweep UI |
| Raw carrier and duty | Parsed from file and applied on send | Learned raw must write Flipper's defaults. A demodulating receiver cannot measure the carrier, and Flipper writes `frequency: 38000` and `duty_cycle: 0.330000` too |
| Flipper-IRDB files load and send unchanged | Partial (small files, 7 protocols) | Size, protocols, `IR library file`, gaps over 32 767 µs |
| Bruce TV-B-Gone | `tvbgone` (code complete, board run open) | Kept as is |
| CardPuter | Excluded (no `ir:`) | TX-only board not declarable |

**Licensing (checked on 2026-12-19 through the GitHub API)**
- Flipper-IRDB (`Lucaslhm/Flipper-IRDB`) is CC0-1.0, and its repository is about 41 MB.
- `flipperdevices/flipperzero-firmware`, which holds the universal `tv.ir`, `ac.ir`, `audio.ir` and `projector.ir` assets, is GPL-3.0.
- DuneOS is LGPL-3.0 (`LICENSE`). Neither set is vendored. The user fetches them onto their own card.

## Scope

Five PRs, each usable on its own, in this order:

1. **S1 — Protocols (SDK, host only).**
   - Decoders and encoders for all 14 Flipper protocols: NEC, NECext, NEC42, NEC42ext, Samsung32, RC5, RC5X, RC6, SIRC, SIRC15, SIRC20, Kaseikyo, RCA, Pioneer.
   - Address and command use Flipper's semantics, and `ir_frame_t` is widened as needed.
   - Flipper protocol names are used in both directions.
   - `tvbgone` is adapted so it keeps its behaviour.
2. **S2 — `.ir` format (SDK, host only).**
   - A streaming reader with a fixed buffer, accepting both `IR signals file` and `IR library file`.
   - An exact Flipper serializer.
   - Remote editing primitives: append, rename and delete a button; rename and delete the remote. They are crash-safe and keep unknown records verbatim.
   - Hand-written fixtures under `tests/host/fixtures/ir/`.
   - An opt-in corpus check against a Flipper-IRDB checkout.
3. **S3 — Kernel and boards.**
   - `/dev/lirc0` delivers a frame of up to the raw bound without overflow.
   - Transmit honours spaces longer than 32 767 µs.
   - bspgen accepts an `ir:` with `tx_pin` only.
   - The CardPuter declares its IR emitter.
   - The capability tells receive apart from transmit.
4. **S4 — The `infrared` app (Learn, Saved Remotes).**
   - Flipper's main menu, the learn flow with naming, Saved Remotes browse, send and edit.
   - Intents only, so it works on keyboard and rotary boards.
   - FS_WRITE, a bounded heap.
   - `ir_read` and `ir_remote` are superseded (Q2); their deletion is an owner step (AC35).
5. **S5 — Universal Remotes and the library.**
   - TV/AC/Audio/Projector sweeps with progress and abort.
   - A `dbt` command that puts Flipper-IRDB (and, opt-in, Flipper's universal assets) on the SD target.
   - User and developer docs, ROADMAP, CHANGELOG.

## Acceptance criteria

All host criteria are checked by `make -C tests/host test` and `python3 tools/dbt.py test`. All build criteria are checked by `python3 tools/dbt.py flash kernel --build-only` and `python3 tools/dbt.py buildall` on `m5stack-cardputer` and `lilygo-t-embed-cc1101`.

**S1 — Protocols**

- [ ] AC1 — `sdk/ir/include/duneos/ir_decode.h` enumerates the 14 protocols NEC, NECext, NEC42, NEC42ext, Samsung32, RC5, RC5X, RC6, SIRC, SIRC15, SIRC20, Kaseikyo, RCA and Pioneer.
  - The protocol-name function returns exactly these Flipper spellings. A host test asserts each of the 14 strings.
  - The name-to-protocol mapping accepts each of them case-sensitively as Flipper writes them, and keeps the aliases `ir_file.c` already accepts.
- [ ] AC2 — For every protocol, `tests/host/test_ir_encode` encodes at least 3 frames (including the minimum and maximum address and command the protocol carries) and decodes them back to the same protocol, address and command.
  - The same holds with every mark and space scaled by 0.8 and by 1.2.
  - The test fails if any one of the 14 protocols is absent from its table.
- [ ] AC3 — Each protocol has at least one reference vector in `tests/host/test_ir_decode`: a hand-built mode2 waveform whose bit sequence comes from a public source cited in a comment next to it.
  - Decoding the waveform yields the Flipper `address:` and `command:` bytes.
  - It includes at least Samsung32 `address: 07 00 00 00` / `command: 02 00 00 00`, which is the 32-bit code 0xE0E040BF, and NEC `address: 04 00 00 00` / `command: 08 00 00 00`, which is 0x20DF10EF.
- [ ] AC4 — Each protocol's encoded frames decode as that protocol and no other. NEC versus NECext is decided by the inverted-address check, and NEC42 versus NEC by length.
  - An empty buffer, a half frame and a buffer of 64 random-length runs return `IR_DECODE_UNKNOWN` or -errno, never a protocol. Both checks are asserted in `test_ir_decode`.
- [ ] AC5 — `tests/host/test_tvbgone` passes unchanged in its assertions, and `apps/user/tvbgone` builds on the T-Embed.

**S2 — `.ir` format**

- [ ] AC6 — The reader accepts files that each of these hand-written fixtures exercises:
  - `Filetype: IR signals file` and `Filetype: IR library file` with `Version: 1`;
  - `#` lines with or without text (for example `# Model: X`);
  - CRLF, a UTF-8 BOM, trailing spaces and blank lines.

  Each fixture's record count, names, types, protocols, address and command bytes, frequency, duty and data length are asserted in `tests/host/test_ir_file`.
- [ ] AC7 — The reader streams.
  - It parses from a read callback or fd with a caller-supplied buffer of at most 2048 bytes.
  - It correctly parses a raw `data:` line of 1024 durations (longer than the buffer) and a library file of at least 300 KiB that the test generates in a temporary directory at run time (nothing checked in).
  - It allocates nothing: the host test links it against a `malloc`/`calloc`/`realloc` stub that fails the test when called.
- [ ] AC8 — The serializer writes Flipper's exact text:
  - the `Filetype:` and `Version: 1` header;
  - a `#` separator line before each record;
  - keys in the order `name`, `type`, then `protocol`, `address`, `command`, or `frequency`, `duty_cycle`, `data`;
  - `address` and `command` as 4 space-separated two-digit uppercase hex bytes, little-endian;
  - `frequency` as an integer, `duty_cycle` with 6 decimals (`0.330000`), and `data` as space-separated decimal integers.

  For every canonical fixture, parse then serialize yields byte-identical output (`memcmp` in `test_ir_file`).
- [ ] AC9 — Record round-trip:
  - For each of the 14 protocols, a record goes through serialize then parse and comes back equal field by field.
  - A raw record of 1024 durations at 36 000 Hz / 0.250000 does the same.
  - A record with a protocol none of the encoders knows is preserved verbatim through parse then serialize.
- [ ] AC10 — Editing on a host directory, asserted in `tests/host/test_ir_file` or a sibling test:
  - Each of append button, rename button, delete button, rename remote and delete remote leaves the expected file bytes.
  - With the write failing part-way (fault-injecting writer), the original file is still present and byte-identical, or is recovered at the next open (Q11).
  - Records of unknown protocols and raw records are kept byte-identical by every edit.
- [ ] AC11 — The new or changed host tests are listed in `tests/host/Makefile` `TESTS` and run in CI. Any CI host-test list is updated in the same PR (`.github/workflows/ci.yml`).

**S3 — Kernel and boards**

- [ ] AC12 — Receive can deliver a frame of up to 1024 runs (the raw bound, Q5) to an app that drains `/dev/lirc0`, with no `LIRC_MODE2_OVERFLOW`.
  - Host-tested at the mode2 layer in `tests/host/test_ir_mode2`, using the ring size the driver compiles with.
  - Proven on the board by AC29.
- [ ] AC13 — A mode2 space longer than 32 767 µs is emitted as at least its full length of idle, not clamped.
  - A host test of the mode2-to-RMT-symbol packing asserts that a 50 000 µs space yields symbols of level 0 totalling 50 000 µs ± 1 µs.
  - The 1024-word transmit bound still holds for the words an app writes.
- [ ] AC14 — Opt-in, not a CI gate: `IRDB_DIR=<Flipper-IRDB checkout> make -C tests/host irdb-corpus` (or an equivalent named in `docs/testing.md`) runs every `.ir` file of the checkout through the reader.
  - It prints `files=<n> structural_errors=0` and a per-protocol count of records that cannot be sent.
  - The test is skipped, and never failed, when `IRDB_DIR` is unset.
- [ ] AC15 — `tools/duneos-bspgen.py` accepts an `ir:` with `tx_pin` only, an `rx_pin` only, or both.
  - With `tx_pin` only, it emits `DUNEOS_IR_TX_PIN` and no `DUNEOS_IR_RX_PIN`.
  - It still refuses `rx_pin == tx_pin` and an `ir:` with neither pin.
  - Asserted by a pytest under `tools/dbt/tests/` that regenerates into `tmp_path` (no gitignored artefact read).
- [ ] AC16 — `boards/m5stack-cardputer/board.yaml` declares `ir: { tx_pin: 44 }` (Q3), with a comment citing the pinout source.
  - On a TX-only board, `/dev/lirc0` reports `LIRC_CAN_SEND_PULSE` and not `LIRC_CAN_REC_MODE2` through `LIRC_GET_FEATURES`.
  - An `open()` asking for read access fails with `ENODEV`, and a write-only open succeeds. This is checked on the board in AC30.
- [ ] AC17 — The capability model tells receive apart from transmit (Q4). A pytest calling `capabilities.unavailable()` on regenerated board configs shows:
  - an app requiring receive is skipped on the CardPuter and built on the T-Embed;
  - an app requiring transmit is built on both;
  - `tvbgone` builds on both boards.
- [ ] AC18 — Both boards build the kernel with no new warning, and `DUNEOS_ABI_VERSION` in `abi.h` is unchanged.
  - If an ioctl or exported-symbol change turns out to be required, the bump and its docs are in the same PR and the verifier is told why.
- [ ] AC19 — Static RAM. Measured with the size report of the board's `build-<board>/` before and after, both figures quoted in the PR:
  - DRAM `.bss` + `.data` grows by at most 4 KiB on `m5stack-cardputer` and by at most 4 KiB on `lilygo-t-embed-cc1101` (Q15).
  - `python3 tools/dbt.py system size` stays within `boards/m5stack-cardputer/ram_budget.yaml` for the CardPuter profile.

**S4 — The `infrared` app**

- [ ] AC20 — The manifest `apps/user/infrared/duneos.yaml` is in place and correct:
  - It has `name: infrared`, `category: radio`, `requires: {ir: …}` for transmit, and receive as optional.
  - `permissions` includes GPIO, FS_READ, FS_WRITE, INPUT and FB.
  - `heap_size` is at most 16384 (Q14).
  - It builds on both boards with `dbt buildall`, and `dbt build`'s import and permission checks pass.
- [ ] AC21 — `grep -n 'KEY_' apps/user/infrared/*.c` finds nothing. Every action is reached through `duneos_input_*` intents, and hint labels come from `duneos_input_intent_label()`.
- [ ] AC22 — The main menu shows `Learn New Remote`, `Saved Remotes` and `Universal Remotes`, in Flipper's order.
  - On a board without a receiver, `Learn New Remote` is absent or shows a "no IR receiver" message without opening `/dev/lirc0` for reading.
  - Checked on the CardPuter in AC30.
- [ ] AC23 — The learn flow behaves as follows:
  - A received frame shows its protocol, address and command, or `RAW` with its duration count.
  - It offers Retry, Send and Save.
  - Save asks for a button name through `ui_text_entry` (on-screen keyboard on the rotary board, keys on the CardPuter), then offers to learn the next button into the same remote.
  - Finishing asks for the remote name and writes `/sd/infrared/<name>.ir`.
  - An unrecognised signal is saved as `type: raw` with `frequency: 38000` and `duty_cycle: 0.330000`.
  - A capture longer than the raw bound is refused with a message, never truncated silently (Q5).
- [ ] AC24 — Saved Remotes browses `/sd/infrared` with its sub-folders, as Flipper does. Every file of a folder holding 300 `.ir` files can be reached, and a remote of 300 buttons can be browsed and sent in full, within `heap_size`. No fixed 48-entry cap is left anywhere. Board run on the T-Embed with files generated on the PC.
- [ ] AC25 — In Saved Remotes, a button can be sent, added (learn into the existing remote), renamed and deleted, and the remote can be renamed and deleted (with a confirmation).
  - After each operation, `cat /sd/infrared/<name>.ir` in the shell shows the expected text.
  - The file re-parses with the SDK reader (the board-run script includes a parse step or a `cat`-and-compare against an expected file).
- [ ] AC26 — Sending uses the record's protocol encoder, or for raw records its frequency and duty through `LIRC_SET_SEND_CARRIER` and `LIRC_SET_SEND_DUTY_CYCLE`, with the protocol minimum repeat of Q7.
  - A raw record whose frequency lies outside 20–60 kHz is shown as not sendable instead of failing silently.

**Board runs (S3–S5)**

- [ ] AC27 — T-Embed, owner's TV remote: Learn captures the TV's Power, Volume up and Mute buttons into a remote named `tv_test`, saves it and exits.
  - `cat /sd/infrared/tv_test.ir` shows the Flipper header and 3 records.
  - From Saved Remotes, sending Power toggles the TV and Volume up raises the volume.
- [ ] AC28 — T-Embed with Flipper-IRDB on the SD (via AC32): the IRDB file for the owner's TV brand, copied unchanged, toggles the TV from Saved Remotes. Universal Remotes → TV → Power, using Flipper's `tv.ir` at `/sd/infrared/assets/tv.ir`:
  - The display shows a `k/N` progress counter.
  - The TV toggles before the sweep ends.
  - BACK stops the sweep within 300 ms after the frame in flight.
  - A missing assets file shows its expected path and how to obtain it.
- [ ] AC29 — Cross-board, headless where possible:
  - The CardPuter sends a canned raw fixture of at least 600 durations and a canned parsed record for each protocol in AC1. The T-Embed is in Learn, 30–100 cm away.
  - The T-Embed saves the parsed records with the same protocol, address and command.
  - It saves the raw fixture with no overflow, a duration count within ±2 % of the fixture, and every duration within ±10 %.
- [ ] AC30 — CardPuter:
  - The first run confirms GPIO44 emits: the T-Embed in Learn, or a phone camera, sees it (Q3).
  - Sending a saved Power and the Universal TV Power toggles the owner's TV.
  - AC16's `ENODEV` on a read-access open holds.
  - The CardPuter boots and runs the cardputer profile's services with `ir:` declared, three cold boots, with no stack-canary, end-of-stack-watchpoint, `alloc failed` or task-watchdog line in `klog` (LEG-37).
- [ ] AC31 — Stability, per board:
  - 20 learn-and-save cycles on the T-Embed, and 20 aborted Universal sweeps on each board.
  - `free` after the run is within 1 KiB of `free` before.
  - `klog` shows no `alloc failed`, canary, watchpoint or task-watchdog line.

**S5 — Library and docs**

- [ ] AC32 — A `dbt` command (name per Q8) puts the library on the SD target through `tools/dbt/sdtarget` (a directory or MTP):
  - It downloads Flipper-IRDB at a commit pinned in a tracked file (overridable by `--ref`), checks the archive's SHA-256 when pinned, and lays it out under `<sd>/infrared/irdb/`, keeping the upstream tree.
  - With an explicit opt-in flag, it fetches Flipper's universal assets at a pinned firmware tag into `<sd>/infrared/assets/`, after printing that they are GPL-3.0 and fetched for the user's own card.
  - Neither set is ever added to `dbt release`, `dbt system build` or a sysbin image.
  - pytest covers it with a tarball built in `tmp_path` behind a download seam, with no network and no call to `tools/dbt.py`.
- [ ] AC33 — `git ls-files` lists no file taken from Flipper-IRDB or flipperzero-firmware. Every IR fixture is hand-written and states so in its first comment line.
- [ ] AC34 — Documentation:
  - A user page under `docs/user/` covers learning, saved remotes, universal remotes and getting the library, with the two licences named.
  - `docs/dev/the-sdk.md` covers the IR SDK: protocols, reader, serializer and editing.
  - ADR 019 records the TX-only node and long spaces, plus a new ADR if Q4 or Q5 settles a design decision.
  - ROADMAP 6bis.4, the 6bis.6 capture storage and browse/replay lines, and the inventory rows at ROADMAP.md:973 and :1342 are updated, and `CHANGELOG.md` has an entry.
  - `tools/dbt/tests/test_wiki_is_product_docs.py` passes.
- [ ] AC35 — DEFERRED to the owner: `git rm -r apps/user/ir_read apps/user/ir_remote` (the harness cannot delete files). Until then both stay buildable and listed in `profiles/t-embed-full`.
  - After the removal, `git grep -n -E 'ir_read|ir_remote'` outside `CHANGELOG.md`, `specs/` and `docs/adr/` returns nothing.
  - `dbt buildall` passes.

## Out of scope

- bspgen-generated files (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`): only `board.yaml` and bspgen change.
- The kernel function table and `abi.h`, unless AC18's escape applies.
- `/dev/lirc1` and the sub-GHz capture (SUBGHZ-03): their behaviour must not change, even though they share `hal_ir.c` and `drv_ir/`.
- Measuring the carrier on receive: impossible with a demodulating receiver, and Flipper does not do it either.
- Changes to `tvbgone`'s code table or UI. A second TV-B-Gone, or Bruce features other than TV-B-Gone (Q13).
- Vendoring Flipper-IRDB, Flipper assets or any third-party IR data.
- Adding IR apps to a flash profile: they stay side-loaded.
- Sending while a button is held and hardware repeat timers, beyond Q7's default.
- Boards other than the CardPuter and the T-Embed.

## Risks

- **RAM on the CardPuter (no PSRAM).**
  - It never built `drv_ir`. The existing transmit buffers alone (`s_tx_words` 4 KiB in drv_ir.c and `s_tx_syms` 2 KiB in hal_ir.c) would exceed AC19's 4 KiB if linked as they are.
  - The app shares the 64 KiB exec pool and app arena with the running services. Fourteen codecs, the UI, text entry and the reader increase `.text`.
  - Streaming the file and a bounded raw buffer (1024 × 4 B) are mandatory.
- **LEG-37.** Linking a new driver on the CardPuter changes its boot-time link, so the cold-boot run in AC30 is required before merge, per CLAUDE.md.
- **Receive wake-up versus interrupt load.** Waking the reader mid-frame so it can drain long frames raises wake-ups. A noisy receiver toggles constantly (the ADR 071 precedent), so the overflow-ends-frame guard must stay.
- **Protocol ambiguity.** NEC, NECext, Pioneer and RCA share NEC-like timings at different carriers, and RC5 and RC6 differ in a few half-bits. A misidentified frame would be saved as a wrong parsed record. AC4 and AC29 cover this, but only real remotes prove it.
- **Flipper bit semantics.**
  - Round-trip symmetry alone does not prove the address and command bytes match Flipper's. Without the reference vectors in AC3, saved files would be internally consistent but incompatible with IRDB.
  - The reference sources for Kaseikyo, RCA and Pioneer must be chosen with care.
- **Sending long raw records.**
  - At 1024 words a frame can approach `rmt_tx_wait_all_done`'s 1000 ms bound (hal_ir.c).
  - Long spaces split into extra symbols (AC13) could exceed the 512-symbol budget.
- **FAT durability.** FatFS `rename` does not overwrite an existing file. A write-to-temp, then unlink, then rename sequence leaves a window with no file at the original name (AC10, Q11).
- **IRDB scale.**
  - Thousands of files and about 41 MB make an MTP copy slow, and FAT directory listing of 300 or more entries is slow on the board.
  - The 8.3-uppercase lesson (CLAUDE.md) applies to `.ir` filtering: use `strcasecmp`.
- **Shared files with SUBGHZ-03** (`drv_ir/`, `hal_ir.c`, `lirc_ioctl.h`): concurrent PRs will conflict. Sequence S3 after any open SUBGHZ-03 work.
- **T-Embed IR power rail (GPIO15).** If the rail is off, the receiver and LED are dead, and the symptom looks like a codec failure. Confirm it is on during the board runs.
- **RMT channels.** IR receive, IR transmit and sub-GHz receive are three channels opened at once (ADR 071). Nothing here may add a fourth.
- **Licences.** Flipper's universal assets are GPL-3.0. A fetch that silently ends up in a release image or a test fixture would be a licensing incident (AC32, AC33).

## Open questions

- Q1 — The ID "IR-02" is already used by the delivered `specs/SPEC-ir-02-infrared-transmit.md` (ROADMAP 6bis.4). Options: (a) rename this spec to IR-03; (b) keep IR-02 and rename the old one.
  Default: (a) IR-03, file `specs/SPEC-ir-03-flipper-parity.md`. Delivered history stays untouched.
- Q2 — One Flipper-style app, or keep three? Options: (a) one `infrared` app, with `ir_read` and `ir_remote` deleted and `tvbgone` kept; (b) the new app alongside the old two; (c) also fold TV-B-Gone into the menu.
  Default: (a). Flipper has one Infrared app, the two old ones are subsumed, and `tvbgone` is a separate Bruce-style tool with open board validation of its own.
- Q3 — The CardPuter's IR emitter pin. The repo has no source.
  Default: GPIO44 (M5Stack's published CardPuter pinout, free since AUDIO-01 dropped UART0), confirmed by the first run of AC30. If it does not emit, the `ir:` section is removed and the CardPuter half of AC30 is dropped.
- Q4 — How apps express receive versus transmit. Options: (a) new markers `ir_rx` (keyed on `ir.rx_pin`) and `ir_tx` (keyed on `ir.tx_pin`), with `ir` kept as "any IR"; (b) a sub-key under `requires: {ir: {rx: true}}`; (c) a runtime-only `LIRC_GET_FEATURES` check.
  Default: (a). It matches the existing marker model in `capabilities.py` and lets `ir_rx` be declared optional.
- Q5 — The raw capture bound and what happens beyond it.
  Default: 1024 durations, the existing transmit bound and the SUBGHZ-03 precedent. Above it the capture is refused with a message, so every saved raw record can be sent.
- Q6 — What one learned signal spans. The RMT ends a frame after at most 32.767 ms of silence, while many air-conditioner and Sony remotes send frames separated by longer gaps.
  Default: during Learn the receive timeout is set to its maximum. The first complete frame is decoded. If no parser matches, frames arriving within 150 ms of each other are concatenated into one raw record, with each gap recorded as its time measured by the app, rounded to whole µs.
- Q7 — Repeats on send. Flipper repeats while the button is held, and Sony devices commonly need the frame three times.
  Default: one press sends the frame the protocol's minimum number of times (SIRC, SIRC15 and SIRC20 three times, every other protocol once). Sending while held is deferred.
- Q8 — How users get the library. Options: (a) `dbt ir library fetch [--ref R] [--with-flipper-universal] [--sd TARGET]`; (b) documentation only (download the zip, unpack to `/sd/infrared/`); (c) both.
  Default: (c). The `dbt` command uses a pinned IRDB commit, the docs give the manual path for people without `dbt`.
- Q9 — The source of the Universal Remotes data. Options: (a) Flipper's GPL-3.0 `tv/ac/audio/projector.ir`, fetched by the user; (b) files generated by `dbt` from IRDB (CC0) records with the standard button names; (c) both.
  Default: (a), opt-in fetch only. It is the exact format and coverage Flipper users expect. (b) can follow later as a shippable CC0 set.
- Q10 — Legacy `/sd/ir`, which `ir_remote` scanned today.
  Default: Saved Remotes reads `/sd/infrared` only, for Flipper parity. The user page says to move files. No automatic migration.
- Q11 — Crash safety for edits on FAT.
  Default: write `<name>.ir.tmp`, `fsync`, unlink the original, rename. When the app opens a remote whose `.ir` is missing but `.ir.tmp` is present, it completes the rename. That is AC10's "recovered at the next open".
- Q12 — Test fixtures.
  Default: hand-written only (the owner's request). IRDB is covered by the opt-in corpus run in AC14, even though CC0 would allow vendoring a few files.
- Q13 — Bruce extras beyond TV-B-Gone.
  Default: none in this spec. TV-B-Gone stays the separate `tvbgone` app, and further Bruce items get their own spec once named.
- Q14 — The app's memory budget.
  Default: `heap_size: 16384`, a 4 KiB raw buffer inside it, and a reader buffer of at most 2 KiB. The app's `.text`, `.data` and `.bss` from `dbt info` are recorded in the PR, and it must load on the CardPuter with its profile's services running (AC30).
- Q15 — The kernel static-RAM ceiling for IR on the CardPuter (transmit only).
  Default: at most 4 KiB of DRAM `.bss` + `.data` per board (AC19). A TX-only build links no receive ring.
- Q16 — Name rules for new remotes and buttons.
  Default: `[A-Za-z0-9_-]`, spaces turned into `_`, at most 31 characters (`IR_FILE_NAME_MAX` − 1). A name already present in a file is accepted and kept as written.
- Q17 — Proving the T-Embed's transmitter without a TV, by its own receiver seeing its own LED.
  Default: not relied on. AC29's cross-board run is the headless proof, and the owner's TV runs in AC27 and AC28 are the final check.
