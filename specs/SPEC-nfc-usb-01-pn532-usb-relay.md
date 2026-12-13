Status: DELIVERED
Blocking questions: none
Files scope: apps/user/nfc_bridge/**, sdk/nfc/libpn532_hsu.c, sdk/nfc/include/duneos/pn532_hsu.h, tests/host/test_pn532_hsu.c, tests/host/Makefile, docs/nfc-usb-relay.md, boards/lilygo-t-embed-cc1101/board.yaml, tools/dbt/boardgen.py, .github/workflows/ci.yml, ROADMAP.md, specs/SPEC-nfc-usb-01-pn532-usb-relay.md
Depends on: SPEC-nfc-01-pn532-reader
Priority: 2

# SPEC — NFC-USB-01: PN532 USB-CDC relay (Proxmark-style) for host-driven NFC
## Context

Legitimacy: this relays an NFC reader the operator physically holds, over a wired USB link, to the operator's own PC. It is not covert, not mass-scale, and does not target third parties — it exposes the operator's own PN532 to desktop tooling (libnfc) on the operator's own multitool board (Bruce/Flipper class), for pentest/research the operator is authorised to run. No new capability to scan, track, or emulate beyond what the physically-present reader already does.

NFC-01 is already merged and sets the ground:
- `sdk/nfc/libpn532.c` + `sdk/nfc/include/duneos/pn532.h` — PN532 over `/dev/i2c-N` + `/dev/gpiochip0` reset, userspace, ADR 001 errno. It is **deliberately read-only**: `allowed_cmd()` (`libpn532.c:33`) permits exactly `GetFirmwareVersion (0x02)`, `SAMConfiguration (0x14)`, `InListPassiveTarget (0x4A)`; `pn532_frame_encode()` (`libpn532.c:44`) returns `-EPERM` for any other command byte "before it reaches the bus: no InDataExchange, no InCommunicateThru, no target mode" (`pn532.h:21-24`). mfoc/mfcuk need `InDataExchange (0x40)` and `InCommunicateThru (0x42)` — so **a relay cannot go through this encoder; it must carry its own raw-frame passthrough path.**
- Normal information-frame framing lives at `libpn532.c:52-60` (host: `00 00 FF LEN LCS TFI=D4 PD… DCS 00`) / decode `libpn532.c:64-88` (chip TFI `D5`). The **I2C** transport prepends a status byte on every read (`PN532_I2C_READY` bit0, `pn532.h:49`; `read_ready()` `libpn532.c:148`); **HSU/UART** frames carry no status byte. The HSU↔I2C difference the bridge must absorb is exactly: strip the I2C status byte on chip→host, forward the information frame verbatim, and translate the HSU wake preamble.
- The `nfc` capability resolver: `tools/dbt/capabilities.py:236`, board defines emitted by `tools/dbt/boardgen.py:381` `_nfc_block`. App gating by `requires: nfc: pn532` (see `apps/user/nfc_read/duneos.yaml`).

USB CDC pieces (kernel, ADR 009 placement):
- `kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc.c` exposes `/dev/ttyUSB0`. TX is a single-mutex queue+flush (`s_write_mutex`, `cdc_write` `:149-158`) — the "concurrent `tinyusb_cdcacm_write_flush` → Flush failed" lesson. RX is a plain circular buffer + counting semaphore (`:54-92`, `cdc_read` `:119-147`), deliberately **not** `RINGBUF_TYPE_BYTEBUF` and **not** `xStreamBufferReceive` — the "bytes after the first in a multi-byte packet silently dropped" lesson, spelled out in the file header `:11-17`.
- **Single CDC-ACM interface only** (`TINYUSB_CDC_ACM_0`, `drv_usb_cdc.c:72/154`; `drv_usb.c:216`). `usb_shell` opens that same node (`apps/system/usb_shell/usb_shell.c:17` `shell_open_above_stdio("/dev/ttyUSB0", …)`) and is declared `restart: always` in init. CLAUDE.md lesson: "Two tasks reading the same `/dev/ttyUSB0` fd steal alternating bytes." So **the relay and usb_shell are mutually exclusive on the one CDC node.**
- ADR 009 ("Kernel/userspace boundary for drivers") makes CDC and I2C kernel devices and relay logic userspace. No kernel change is needed if the two existing devices suffice.

**Decisive board reality (verified, central to this spec):**
- Only `boards/lilygo-t-embed-cc1101/board.yaml:195` declares `nfc: type: pn532` (I2C0, IRQ 17, RST 45, `:218`). **CardPuter has no NFC hardware.**
- Only `boards/m5stack-cardputer/board.yaml:181` declares a `usb:` section → `/dev/ttyUSB0` exists **only on CardPuter**. The T-Embed uses `console: usb_jtag` (`board.yaml:33`) and declares **no `usb:` section** (confirmed: of all eight boards, only cardputer has `usb:`), so drv_usb_cdc never creates the CDC node there (t-embed profiles say exactly this, e.g. `profiles/t-embed-gfx/profile.yaml:7-8`).
- Therefore **no single board today has both a PN532 and a USB-CDC node.** The one board that has the reader (T-Embed) is the one board that cannot currently expose CDC; the one board with CDC (CardPuter) has no reader. This gates the end-to-end hardware deliverable (see Q1 / Risks).

Host-side reality for the relay target:
- libnfc's `pn532_uart` transport opens a host serial port and speaks HSU information frames; it is the realistic target via the host's `/dev/ttyACM*`. `acr122_usb` is a USB-CCID protocol and is **not** targetable by a CDC serial bridge.
- mfoc/mfcuk nested/darkside attacks are timing-sensitive on the host→reader→card loop. This bridge adds USB-CDC latency + I2C @ 100 kHz + status-byte polling (`PN532_POLL_MS=5u`, `pn532.h:52`). See Risks for the honest limit.

Host test + CI anchors: `tests/host/Makefile` `TESTS` list (`:9-17`, already has `test_pn532`), run by `.github/workflows/ci.yml:23` `make -C tests/host test`; pytest count floor `FLOOR=1095` (`ci.yml:78`). FLOOR note: a new C host unit is added to the Makefile `TESTS` list and runs under the existing `make … test` step — it does not touch the pytest 1095 floor (that floor counts Python tests only); do not lower it.

## Scope

1. A pure, host-compilable HSU↔I2C PN532 frame-translation unit (new `sdk/nfc/libpn532_hsu.c` + header), separate from NFC-01's read-only `pn532_frame_encode`/`allowed_cmd`: it transports **arbitrary** PN532 information frames verbatim (preamble, LEN, LCS, TFI, PD, DCS, postamble), strips/validates the I2C status byte, and recognises/absorbs the HSU wake preamble. No command whitelist — this is a transport, and the whitelist stays confined to the NFC-01 read library.
2. A userspace relay app `apps/user/nfc_bridge` that opens the CDC node and `/dev/i2c-N` (+ reset GPIO) and pumps frames host↔PN532 using (1). Spawned mode (own task), gated `requires: nfc: pn532`. No kernel change.
3. A host procedure doc `docs/nfc-usb-relay.md`: wiring, the libnfc `pn532_uart` device string / `libnfc.conf`, running `nfc-list`, and an explicit table of which operations work vs are timing-bound.
4. Host unit test `tests/host/test_pn532_hsu.c` wired into the Makefile + CI.
5. ROADMAP.md entry (under §6bis.2 / §6ter) recording the item and its honest limits.

## Acceptance criteria

- [ ] AC1 — `sdk/nfc/libpn532_hsu.c` exists with a pure (no-fd) API that, given a raw host HSU information frame, yields the exact I2C bytes to write, and given raw I2C read bytes (status byte first), yields the HSU frame to return to the host, verbatim for the PD. Verified by `tests/host/test_pn532_hsu.c`.
- [ ] AC2 — The translation unit round-trips at least: `GetFirmwareVersion`, `SAMConfiguration`, `InListPassiveTarget`, **and** `InDataExchange (0x40)` / `InCommunicateThru (0x42)` frames (the mfoc/mfcuk command bytes NFC-01 refuses), proving the relay path carries them. Verified by named assertions in `tests/host/test_pn532_hsu.c`.
- [ ] AC3 — The unit correctly handles the I2C status byte (ready bit0) and rejects a not-ready read, and absorbs/recognises the HSU wake preamble (`55 55 00…`), with explicit test vectors. Verified by `tests/host/test_pn532_hsu.c`.
- [ ] AC4 — ACK/NACK frames (`00 00 FF 00 FF 00` / `00 00 FF FF 00 00`) and the application error frame are relayed/recognised, with test vectors. Verified by `tests/host/test_pn532_hsu.c`.
- [ ] AC5 — `tests/host/test_pn532_hsu` is added to the `TESTS` list in `tests/host/Makefile` and builds + passes under `make -C tests/host test` with `-Wall -Wextra -Werror` (the harness default); the pytest `FLOOR=1095` in `.github/workflows/ci.yml` is left unchanged and still met.
- [ ] AC6 — `apps/user/nfc_bridge/duneos.yaml` declares `requires: nfc: pn532`, `capabilities: [nfc]`, `heap_size: >0` (spawned mode), a permission bitmask covering I2C + GPIO + the CDC node, and `category: nfc`. Verified by reading the file and by `python -m pytest tools/dbt/tests -q` capability/manifest tests staying green.
- [ ] AC7 — `python tools/dbt.py buildall` (PowerShell on Windows) builds `nfc_bridge.dap` for a board that declares `nfc: pn532`, and the app is skipped by capability on a board that does not — no new warning. Verified by the buildall log.
- [ ] AC8 — The relay uses ADR 001 errno throughout (`int`, 0/-errno), introduces no `duneos_status_t`, and requires **no** `DUNEOS_ABI_VERSION` bump (userspace app over existing kernel devices; justify in the PR if any bump is claimed). Verified by diff review + a clean `idf.py build`.
- [ ] AC9 — `docs/nfc-usb-relay.md` exists and contains: the exact libnfc `pn532_uart` device string against the host CDC port, the `nfc-list` invocation, and an honest operations table marking UID enumeration / `InDataExchange` with a known key as supported and mfoc/mfcuk nested/darkside as not-reliable over this bridge (cross-referencing Risk R1). Verified by reading the file.
- [ ] AC10 — `nfc_bridge` and `usb_shell` are not both active on `/dev/ttyUSB0` at once: the app's doc/manifest states the operator must stop usb_shell (or the relay refuses when the node is already claimed), so the byte-steal lesson cannot trigger. Verified by reading the app + doc.
- [ ] AC11 (post-merge, hardware, LEG-37) — On a board that physically has both a PN532 and a USB-CDC node (per Q1), with usb_shell stopped, a host runs `nfc-list` through libnfc `pn532_uart` over the CDC port and reads the firmware version + a present tag's UID. Recorded in the PR as a hardware run, not gating CI.
- [ ] AC12 (post-merge, hardware, LEG-37) — On the same board, an `InDataExchange` read of a MIFARE Classic block with a known key succeeds through the relay (proving the raw passthrough works end-to-end for the operations the honest scope claims). Recorded as a hardware run.

## Out of scope

- bspgen-generated files (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`) — never hand-edited; only `board.yaml` + `boardgen.py`/`bspgen.py` if a board needs a new `usb:`/`nfc:` combination.
- Any change to NFC-01's read-only `libpn532.c` whitelist — the relay carries its own transport path; the read library stays read-only.
- Card emulation / PN532 target mode; the IRQ-driven read path (NFC-01 kept it polled).
- A new kernel passthrough driver or a second CDC-ACM interface (only if Q2's default is overturned).
- Making mfoc/mfcuk nested/darkside attacks work over the bridge (see R1).
- Frozen phases; the OSAL/VFS migrations (Phases 26/27).

## Risks

- R1 — **mfoc/mfcuk timing is almost certainly not achievable over this bridge.** The nested attack exploits tight host→reader→card nonce timing; USB-CDC latency + I2C @ 100 kHz + 5 ms status-byte polling (`pn532.h:52`) inject jitter the attack cannot tolerate. Honest conclusion: scope the deliverable to what a CDC relay *can* do — firmware read, UID enumeration (`nfc-list`), and `InDataExchange`/`InCommunicateThru` read/write of blocks with **known** keys / APDU relay. The doc (AC9) must say so plainly; the app is scoped to the achievable set, not advertised as a Proxmark nested-attack platform.
- R2 — **No board today has both a PN532 and a CDC node** (see Context). The end-to-end hardware ACs (AC11/12) cannot be exercised until Q1 is resolved; the software + host-test + doc deliverables (AC1-10) do not depend on it and can land first.
- R3 — CDC TX/RX contention: the relay must funnel all CDC writes through the existing single `s_write_mutex` path (`drv_usb_cdc.c:153`) and tolerate `cdc_read`'s 100 ms timeout returning 0 (`:129-130`); a tight pump loop must treat 0 as idle, not EOF.
- R4 — Single CDC node shared with usb_shell: byte-steal if both read it (AC10). Also only one of {console log redirect, relay} should own CDC TX at a time, or interleaving corrupts frames.
- R5 — VFS slots: the relay adds no new mount (it uses existing `/dev` nodes), so the `CONFIG_VFS_MAX_COUNT=12` budget is untouched; confirm no board-specific mount was added.
- R6 — Memory: no PSRAM on CardPuter (~50-80 KiB kernel heap); the relay runs spawned with its own `heap_size`. Frame buffers must stay bounded to `PN532_FRAME_MAX` (`pn532.h:42`, 262 B) per direction.

## Open questions

- Q1 — Which board carries both the PN532 and the USB-CDC path the relay needs? Options: (a) add a `usb:` CDC section to `boards/lilygo-t-embed-cc1101/board.yaml` and confirm the S3 USB-OTG CDC peripheral coexists with its `console: usb_jtag` and that the T-Embed's USB-C is wired to USB-OTG D+/D-; (b) wait for a future board declaring both; (c) use USB-Serial-JTAG as the host transport instead of TinyUSB CDC on the T-Embed.
  Default: (a) — ship AC1-10 now gated behind `requires: nfc: pn532` plus a CDC node, and target the T-Embed with a new `usb:` section added via board.yaml + bspgen; the hardware ACs (AC11/12) stay deferred/post-merge until the USB-OTG-vs-usb_jtag coexistence is confirmed on-device. This keeps construction unblocked without inventing hardware.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Reuse the single `/dev/ttyUSB0` CDC node (operator stops usb_shell) or add a dedicated second CDC-ACM interface for the relay? Options: single node + mutual exclusion; or a kernel change adding `TINYUSB_CDC_ACM_1`.
  Default: single node + mutual exclusion (AC10) — no kernel change, honours ADR 009 "no kernel change if existing devices suffice"; a second interface is a later optimisation only if operators need the shell and relay simultaneously.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Target libnfc's stock `pn532_uart` transport, or ship a thin custom host helper? Options: stock `pn532_uart` via `libnfc.conf`; custom Python/C helper documenting the serial protocol.
  Default: stock `pn532_uart` documented in `docs/nfc-usb-relay.md` (AC9); no custom host binary shipped — the bridge is transparent, so libnfc drives it directly. `acr122_usb` is explicitly ruled out (CCID, not serial).
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Where does the HSU translation code live — a new `sdk/nfc/libpn532_hsu.c`, or inside the app? Options: shared SDK unit (host-testable in isolation, LEG-38); app-local.
  Default: a new `sdk/nfc/libpn532_hsu.c` + header, pure and fd-free like NFC-01's framing layer, so the host test (AC1-4) exercises it directly without a fake fd.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Permission bitmask for `nfc_bridge`? nfc_read uses `813` (GPIO|SPI|I2C|FS_READ|INPUT|FB); the relay needs I2C + GPIO (reset) + the CDC device node, not SPI/FB/INPUT.
  Default: the minimal set covering I2C + GPIO + device-node access for `/dev/ttyUSB0`; the Builder resolves the exact bits against `abi.h` permission flags, and the `tools/dbt/tests` manifest tests must stay green.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).

Notes to the caller: the two load-bearing facts the caller should weigh before approving — (1) no current board has both a PN532 and a CDC node (Q1/R2), so end-to-end hardware validation is blocked on a board-config/hardware decision even though all software + host-test + doc work can land; (2) mfoc/mfcuk nested attacks are honestly out of reach over this bridge (R1), so the app is scoped to firmware/UID/`nfc-list`/known-key `InDataExchange`/APDU relay. Both are reflected in the ACs and Risks above. Relevant files: /tmp/claude-1000/s/321556320967/scratchpad/wt-main/sdk/nfc/libpn532.c, /tmp/claude-1000/s/321556320967/scratchpad/wt-main/sdk/nfc/include/duneos/pn532.h, /tmp/claude-1000/s/321556320967/scratchpad/wt-main/kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc.c, /tmp/claude-1000/s/321556320967/scratchpad/wt-main/apps/system/usb_shell/usb_shell.c, /tmp/claude-1000/s/321556320967/scratchpad/wt-main/boards/lilygo-t-embed-cc1101/board.yaml, /tmp/claude-1000/s/321556320967/scratchpad/wt-main/boards/m5stack-cardputer/board.yaml, /tmp/claude-1000/s/321556320967/scratchpad/wt-main/tests/host/Makefile, /tmp/claude-1000/s/321556320967/scratchpad/wt-main/.github/workflows/ci.yml, /tmp/claude-1000/s/321556320967/scratchpad/wt-main/docs/adr/009-kernel-userspace-driver-boundary.md, /tmp/claude-1000/s/321556320967/scratchpad/wt-main/ROADMAP.md.
