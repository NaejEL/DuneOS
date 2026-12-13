Status: DELIVERED
Blocking questions: none
Files scope: apps/user/tvbgone/**, tests/host/test_tvbgone.c, tests/host/Makefile, specs/SPEC-tvbgone.md, .github/workflows/ci.yml, ROADMAP.md
Depends on: 
Priority: 2

# SPEC — tvbgone: universal IR power-off (TV-B-Gone)
## Context
The T-Embed-CC1101 has an IR transmitter on GPIO2 exposed as `/dev/lirc0` (`DUNEOS_IR_DEV`); `ir_remote` already drives it to replay user `.ir` files (`SPEC-ir-02`). No app ships a *built-in* database of consumer power codes, the signature Flipper/Bruce "TV-B-Gone" feature: sweep a curated set of TV/monitor power-toggle codes to switch nearby displays off without any SD file. The IR encoders (`sdk/ir/ir_encode.c`: `ir_encode`, `ir_encode_raw`, `IR_ENCODE_MAX_WORDS 128`) and the TX write path already exist; this app is a new userspace consumer of them, with no kernel or new-SDK dependency. The CardPuter has no IR hardware, so the app is T-Embed-only and gated exactly as `ir_remote` is (`#ifndef DUNEOS_IR_DEV #error`).

## Scope
A new userspace app `apps/user/tvbgone/` that: holds a built-in, versioned table of consumer-device power codes (NEC/RC5/SIRC parsed frames and/or raw timing lists); on VALIDATE sweeps the whole table once, encoding each entry and `write()`ing it to `DUNEOS_IR_DEV` with an inter-code gap; shows sweep progress on the ST7789 via `libgfx`; is fully driven by input intents (BACK aborts the sweep / exits). The code table and the sweep-cursor sequencing live in a pure, fd-free, gfx-free model unit so they are host-compiled and host-tested like `tests/host/test_ir_encode` and `test_wifiscan_model`. Side-loaded with `dbt deploy`; in no profile unless a PO says otherwise.

## Acceptance criteria
- [ ] AC1 — The app source exists at `apps/user/tvbgone/tvbgone.c` with `apps/user/tvbgone/duneos.yaml` declaring `requires: { ir: true }`, `capabilities: [display, ir]`, and (mirroring `ir_remote`) `heap_size > 0` so it runs spawned. Verified by file presence and a YAML parse.
- [ ] AC2 — The app is gated to IR boards: the source contains `#ifndef DUNEOS_IR_DEV` / `#error`. Verified: `python tools/dbt.py buildall` builds it for `lilygo-t-embed-cc1101` (IR declared) and the build is skipped/errored-by-design on `m5stack-cardputer` (no IR). The gate pattern matches `ir_remote.c`.
- [ ] AC3 — A pure model unit (no fd/gfx/libdune/ESP-IDF, C17+libc) exposes the built-in code table and the sweep cursor, and is host-compiled into a new `tests/host/test_tvbgone` via a `tests/host/Makefile` target, following the `test_wifiscan_model` pattern (the root `conftest.py`/host harness must not read any gitignored artefact — LEG-38).
- [ ] AC4 — Host test: every entry in the built-in table encodes to a valid mode2 word run — `ir_encode()` (or `ir_encode_raw()`) returns a count in `1..IR_ENCODE_MAX_WORDS` with no `-errno`, for all entries. Table is non-empty.
- [ ] AC5 — Host test: for every entry whose protocol is NEC/RC5/SIRC, `ir_decode(ir_encode(entry))` round-trips to the same `proto`/`address`/`command` (the `ir_encode`↔`ir_decode` invariant stated in `sdk/ir/include/duneos/ir_encode.h:6-9`; same technique as `test_enc_replay`).
- [ ] AC6 — Host test: the sweep sequencer visits each table entry exactly once in order and then reports completion; BACK/abort at index k leaves the cursor at k and does not advance; a resumed/new sweep restarts from 0. Asserted on the pure cursor, no I/O.
- [ ] AC7 — The app is portable-input-only: `grep -n "KEY_" apps/user/tvbgone/*.c` returns nothing; all control flows through `duneos_input_read()` intents and `INPUT_INTENT_*`/the action menu (per `sdk/input/include/duneos/input.h`). On-screen hints use `duneos_input_intent_label()`, never hard-coded key names.
- [ ] AC8 — Board behaviour (hardware, verified on T-Embed, reported separately — cannot be gated in CI): launching the app and selecting "start" transmits the full sweep on `/dev/lirc0` with visible per-code progress on the panel; BACK during the sweep stops transmission and returns; a nearby IR-controlled TV/monitor using a code in the set powers off. Not DONE until hardware-tested (consistent with the IR-01/IR-02 "hardware validation open" convention in `CLAUDE.md`).

## Out of scope
- Any kernel change, new driver, or ABI/`DUNEOS_ABI_VERSION` change (none needed; `/dev/lirc0` + encoders exist).
- Reading/writing SD `.ir` files (that is `ir_remote`); no new `.ir` serializer in `sdk/ir`.
- The CardPuter (no IR hardware) and any audio path.
- bspgen-generated files, `board.yaml`, profiles/init.yaml wiring (side-load only unless a PO adds it).

## Risks
- **Single-board**: only runs on T-Embed; CardPuter users get nothing. Acceptable — it is the only board with an IR TX, and the caller allowed a clearly-stated single-board target.
- **Data/heap**: the code table is `const` (flash), per-code transient encode buffer is ≤128 `uint32_t` (512 B) on an 8 KiB+ spawned pool — safe; but keep the table modest and avoid large raw waveforms (LEG-37 stack/heap lessons; `ir_file.h` already defers raw decode for this reason).
- **Overlap perception**: must stay distinct from `ir_remote` (built-in DB + auto-sweep, no file picker), or it looks redundant.
- **Legitimacy/framing**: positioned as a power-*off* convenience/analyzer tool, not a disruptor; no jamming, no continuous spam loop by default.
- **Hardware-only final gate**: AC8 cannot be proven in CI (QEMU bench excludes the CardPuter/peripherals, ADR 039); honest status stays "code complete, hardware validation open" until a T-Embed run.

## Open questions
- Q1 — Which power-code set, and how many entries? Options: (a) a curated ~30-50 NEC/RC5/SIRC TV+monitor power-toggle codes; (b) a larger imported public TV-B-Gone region set; (c) parsed-only vs include raw waveforms.
  Default: (a) a curated, hand-reviewed ~40-entry parsed-protocol table (NEC/RC5/SIRC only, no raw) — bounded heap, fully host-testable via AC4/AC5, smallest legitimacy surface.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Region split (NA vs EU/Asia carrier/code differences)?
  Default: single combined list, no region selector in v1; add later if asked.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — App/dir name and category.
  Default: name `tvbgone`, `category: radio` (same bucket as `ir_remote`).
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Permission bitmask value.
  Default: mirror `ir_remote` minus FS_READ (GPIO|INPUT|FB) since no SD read is needed; exact value is the Builder's to compute and must match only the capabilities used.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).


---

All paths above are relative to the read-only checkout root `/tmp/claude-1000/s/321556320967/scratchpad/wt-main/`. Primary anchors: `sdk/ir/include/duneos/ir_encode.h:6-33`, `sdk/ir/include/duneos/ir_decode.h:19-55`, `apps/user/ir_remote/ir_remote.c:1-30` + `apps/user/ir_remote/duneos.yaml`, `boards/lilygo-t-embed-cc1101/board.yaml` (`ir:` section), `kernel/duneos_kernel/include/duneos/lirc_ioctl.h:14-37`, `apps/user/wifiscan/wifiscan.c:1-12` (why the WiFi analyzer is already taken), `tests/host/test_enc_replay.c`/`test_ir_encode.c`/`test_wifiscan_model.c` (host-test pattern to follow).
