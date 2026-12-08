Status: DELIVERED
Blocking questions: none
Files scope: ROADMAP.md, docs/backlog.md, specs/SPEC-apps-01-app-collection-phase.md
Depends on: none
Priority: 2

# SPEC — APPS-01: a roadmap phase for a multi-board app collection

## Context

- **Part of the need is already on the roadmap.** `ROADMAP.md:1116` §6bis "The pocket multitool — Flipper-class firmware on the T-Embed" lists the chip work in order: 6bis.1 CC1101 (`sdk/radio/libcc1101.c` + a `radio` capability), 6bis.2 PN532, 6bis.3 audio, 6bis.4 IR, 6bis.5 nRF24/BLE, 6bis.6 app layer; hardware table `:1123-1132`; all unchecked. APPS-01 covers what §6bis does not (multi-board infrastructure, app families, first app) and references 6bis.N for chip libs.
- Placement: §6 starts at `ROADMAP.md:1020`, §6bis runs `:1116-1183`, `### Phase 26` at `:1185`. The three open branches edit ROADMAP.md around main lines 383-416, 729-760 and 970-1005: a section after §6bis conflicts with none.
- ID convention: `PREFIX-NN` items with `[ ]`/`[x]` (`PSRAM-01` `:555`, `DUP-01` `:604`, `MAGIC-01..05` `:669-751`, `LAUNCH-01` `:757`); REQ, CTRL, DATA, BLE, APPS unused; SETTINGS-01 reserved.
- Backlog items promoted: `docs/backlog.md:26` (manifest `requires:` + `board.info` + launcher/dbt warning), `:27` ("needs a keyboard" marker — PO: no marker without the launcher half), `:32` (`/data/<app>/` + `duneos_data_path()`), `:33` (daemon control-plane ADR). Positional references: `:16` "(next item)", `:20` "the daemon control-plane pattern above", `:22` "`requires:`/board-hint". Backlog rule `:71`: a promoted item is moved out and its line deleted.
- Exists today: `/data` mounted (`vfs.c:34`), `userdata` partition (`duneos-bspgen.py:819-835`); only `duneos_config_path()` (`libdune_sys.c:154`); manifest has `launchable` and `has_display` (`sdk/app/include/duneos/appmeta.h:23-24`), no `requires`; `optional_capabilities` exists; capability tokens `display`, `input`, `battery`, `charger` (`capabilities.py:83-136`).
- Boards: T-Embed — `wifi`, `spi` id 2 (SD/display/CC1101 shared), `i2c` id 0, `lora: {type: cc1101}` (`:100-108`), `rfid: {type: pn532}` (`:162-168`), ws2812×8, encoder, buttons, 8 MB PSRAM. CardPuter — `wifi`, `keyboard_matrix`, `logic`, `uart` id 1 = Grove (LD2450 radar), I2C disabled, no PSRAM. `lora`/`rfid` not modelled by any generator yet (`duneos-bspgen.py:169-170`). No board declares IR, BLE, GPS or audio; no `CONFIG_BT*` anywhere.
- BLE RAM cost never measured; WiFi+lwIP ≈ 70 KiB (ADR 030); CardPuter ≈ 50-80 KiB heap free.
- Stale claim in 6bis.1 (`:1150-1152`): async RX "needs a GPIO-interrupt path to userspace", but `drv_gpio.c:15` has a line-event edge ring (ADR 019).

## Scope

1. New self-contained section `## 6ter.` in `ROADMAP.md` after §6bis, before `### Phase 26`: dual-use scope line, infrastructure items in dependency order, app-family table, first app.
2. One pointer line on 6bis.6 (Q2).
3. `docs/backlog.md`: remove the four promoted items, point the three positional references at the new IDs.
4. This spec.

Draft (wording open):

```markdown
## 6ter. The app collection — DuneOS as a multi-board multi-tool (APPS-01)

**What makes the collection possible, not the apps themselves.** §6bis brings T-Embed chips under
`board.yaml` one at a time; this section is the cross-board layer that lets an app declare what it
needs, keep its own state, and talk to a daemon the same way on every board. Chip libraries stay
in §6bis and are referenced by their number, not restated.

**Scope line:** the collection is built around receive, analyse, and use on the owner's own
devices; transmit functions aimed at third parties (deauth, jamming, BLE spam) are out of scope.

### Infrastructure, in dependency order

- [ ] **CTRL-01 — Daemon control-plane ADR.** Short verbs over the supervisor mailbox (64-byte
  payload), binary state in `/tmp/state/*` (ADR 027), credentials and config in files.
  Depends on: nothing. Verified by: `docs/adr/044-*.md` Accepted, indexed.
- [ ] **REQ-01 — Manifest `requires:` and an incompatibility warning.** (`psram`, `min_heap`, a
  capability token such as `radio`); `board.info` gains the facts, `libappmeta` exposes them,
  launcher warns before launch, `dbt` warns at deploy. Warn, never hide. Depends on: nothing.
  Verified by: pytest on emission and dbt warning; on hardware a `requires: {psram: true}` app
  warns on the CardPuter, not on the T-Embed.
- [ ] **REQ-02 — "Needs a keyboard" marker, with its launcher rendering.** Checked against
  `ioctl(INPUT_GET_TOPOLOGY)`; listed with a warning icon, still launchable; snake and tetris back
  into `profiles/t-embed-gfx`. Depends on: REQ-01. Verified by: snake listed with the marker on the T-Embed.
- [ ] **DATA-01 — App writable state under `/data/<app>/`.** `duneos_data_path()`. Small state in
  `/data/<app>/`, bulk captures on `/sd`. Depends on: nothing. Verified by: a value survives a reboot on the CardPuter.
- [ ] **BLE-01 — Measure what BLE costs before promising it.** Free internal heap with/without the
  controller and NimBLE, WiFi on/off, CardPuter and T-Embed; an ADR decides "all boards" or
  "PSRAM-gated via REQ-01". Depends on: CTRL-01. Verified by: the figures and the ADR.
- [ ] **SETTINGS-01 — Settings app.** Specified separately. Depends on: DATA-01, CTRL-01.
- Chip libraries: §6bis.1 (CC1101) first, then 6bis.2-6bis.5; each adds its capability token to
  `tools/dbt/capabilities.py`, which REQ-01 checks against.

### App families

| Family | Boards | Board capability (`board.yaml`) | Prerequisite |
|---|---|---|---|
| Sub-GHz receive / analyse / replay own devices | T-Embed | `lora: {type: cc1101}` on `spi` | 6bis.1, REQ-01 |
| NFC/RFID read | T-Embed | `rfid: {type: pn532}` on `i2c` | 6bis.2, REQ-01 |
| WiFi tools (scan, channel analyser) | CardPuter, T-Embed | `wifi` | REQ-01 |
| Bus and hardware tools | CardPuter, T-Embed | `logic`, `i2c`, `uart` | none — exist |
| IR learn / replay | T-Embed (CardPuter to verify) | none declared | 6bis.4 |
| BLE scan, own-device tools | every ESP32-S3 board | none declared | BLE-01, 6bis.5 |
| GPS | CardPuter (Grove) | `uart` id 1, today the radar's | to decide |
| Audio (recorder, tuner) | CardPuter, T-Embed | none declared | 6bis.3 |
| Utilities (files, notes, settings) | every board with `display` | `display` | DATA-01, SETTINGS-01 |
| Games | every board with `display` | `display`, `keyboard_matrix` for some | REQ-02 |

### First app

**`subghz_scan` — a receive-only CC1101 RSSI sweep on the T-Embed.** First consumer of 6bis.1,
register polling only (no GDO interrupt, no transmit), declares `requires: {radio: cc1101}`, so it
is REQ-01's first real case: it warns on the CardPuter.
```

## Acceptance criteria

- [ ] AC1 — Exactly one `^## 6ter\.` heading, after the last line of §6bis and before `^### Phase 26`.
- [ ] AC2 — `git merge-tree --write-tree <this-branch> <branch>` exits 0 for `factory/enc-01-encoder-fast-rotation`, `factory/input-02-wifi-intents`, `factory/safe-01-recovery-console`.
- [ ] AC3 — `git diff main -- ROADMAP.md` changes no line outside the new section except the 6bis.6 pointer.
- [ ] AC4 — One line frames the collection as receive / analyse / own-device use and names deauth, jamming and BLE spam as out of scope.
- [ ] AC5 — Every infrastructure item matches `^- \[ \] \*\*[A-Z]+-[0-9]{2} — `, each ID once as an item heading, each with `Depends on:` and `Verified by:`; every ID in `Depends on:` exists in ROADMAP.md or is SETTINGS-01; no `[x]`.
- [ ] AC6 — Items cover at least: `requires:`, the keyboard marker (depending on it), the control-plane ADR, `/data/<app>/` + `duneos_data_path()`, the BLE measurement.
- [ ] AC7 — SETTINGS-01 referenced by ID only; CC1101 referenced as "6bis.1"; `libcc1101` appears only inside §6bis.
- [ ] AC8 — The BLE item states the cost is unmeasured and names the method; no unattributed RAM figure.
- [ ] AC9 — Family table columns Family / Boards / Board capability / Prerequisite; boards match `boards/` dirs; capability cells name keys in `KNOWN_BOARD_KEYS` (`tools/duneos-bspgen.py:158-173`) present in some `board.yaml`, or "none declared" with an existing item/6bis.N prerequisite; rows cover sub-GHz, NFC/RFID, WiFi, IR, BLE, GPS, utilities.
- [ ] AC10 — One paragraph names the first app, its board, its prerequisites and why it comes first.
- [ ] AC11 — The four promoted backlog entries are gone; `grep -n "next item\|control-plane pattern above" docs/backlog.md` is empty; the SSH, audio and SD-slowness entries name REQ-01 or CTRL-01.
- [ ] AC12 — All new text in English; `git diff --name-only main` lists only Files scope.

## Out of scope

Any code (libraries, manifest fields, launcher, dbt, ADR 044, the app); SETTINGS-01's specification; §6bis contents beyond the 6bis.6 pointer (including the stale GPIO claim, Q5); CLAUDE.md's status table (Q4); board.yaml and bspgen outputs; ABI.

## Risks

- Duplication with §6bis — AC7.
- Merge conflicts with the three open branches — AC2.
- CLAUDE.md's "absent from the table = done" rule misreads §6bis and 6ter until a row exists (Q4).
- BLE may be infeasible on the no-PSRAM CardPuter — not promised before BLE-01.
- GPS competes with the radar for Grove UART1; CardPuter IR may conflict with UART0 on GPIO44.

## Open questions

- Q1 — Thematic IDs (REQ/CTRL/DATA/BLE) or numbered sub-items (APPS-01.1…)?
  Default: thematic `PREFIX-NN`.
  Answer: default — thematic `PREFIX-NN`. (PO, 2026-12-08)
- Q2 — Reconcile §6bis.6: (a) one-line pointer to 6ter, (b) leave it, (c) merge §6bis into 6ter?
  Default: (a).
  Answer: default — (a). (PO, 2026-12-08)
- Q3 — Promoted backlog items: delete, or keep a one-line pointer?
  Default: delete (backlog rule `:71`); constraints that must survive go into the roadmap item.
  Answer: default — delete (backlog rule `:71`); constraints that must survive go into the roadmap item. (PO, 2026-12-08)
- Q4 — Add a "Not started" row for 6ter (and §6bis) to CLAUDE.md's status table?
  Default: not in this cycle (outside Files scope); recorded as a follow-on.
  Answer: default — not in this cycle (outside Files scope); recorded as a follow-on. (PO, 2026-12-08)
- Q5 — Correct the stale GPIO-interrupt sentence in 6bis.1 here?
  Default: no; its own small fix after checking the edge ring is reachable from userspace.
  Answer: default — no; its own small fix after checking the edge ring is reachable from userspace. (PO, 2026-12-08)
- Q6 — First app: (a) `subghz_scan` on the T-Embed, (b) a WiFi channel analyser on both boards, (c) an NFC UID reader?
  Default: (a).
  Answer: default — (a). (PO, 2026-12-08)
- Q7 — Where captures live?
  Default: `/data/<app>/` for small state, `/sd` for bulk captures (one sentence in DATA-01).
  Answer: default — `/data/<app>/` for small state, `/sd` for bulk captures (one sentence in DATA-01). (PO, 2026-12-08)
- Q8 — GPS: (a) reuse Grove UART1 instead of the radar, (b) a `gps:` board key, (c) leave GPS out?
  Default: (a), listed as "to decide" in the table.
  Answer: default — (a), listed as "to decide" in the table. (PO, 2026-12-08)
- Q9 — List the CardPuter for IR before its pin is confirmed?
  Default: "to verify", prerequisite 6bis.4.
  Answer: default — "to verify", prerequisite 6bis.4. (PO, 2026-12-08)
