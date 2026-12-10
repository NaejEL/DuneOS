Status: DELIVERED
Blocking questions: none
Files scope: apps/user/wifi/wifi.c, apps/user/wifi/duneos.yaml, kernel/duneos_kernel/include/duneos/input_ioctl.h, sdk/input/libinput.c, sdk/input/include/duneos/input.h, sdk/ui/ui_*.c, sdk/ui/include/duneos/ui_*.h, tools/duneos-bspgen.py, tools/dbt/input_map.py, tools/dbt/tests/test_input_topology.py, tests/host/Makefile, tests/host/test_input_intent.c, tests/host/test_ui_*.c, docs/adr/042-input-intents-in-the-sdk.md, docs/adr/README.md, boards/lilygo-t-embed-cc1101/board.yaml, CLAUDE.md, ROADMAP.md, specs/SPEC-input-02-wifi-intents.md
Depends on: none
Priority: 2

# SPEC — INPUT-02: every wifi action reachable through intents, with a MENU long-press

## Context

rgkb index fresh at 827530d; no note covers input or wifi.

**Wifi today.** `apps/user/wifi/wifi.c` has no `KEY_*` reference; it reads intents (`:491-523`). The gap:
rescan/disconnect/forget fire only on `INPUT_INTENT_TEXT` letters `r`/`d`/`f` (`:525-530`), which only a
keyboard topology emits (`sdk/input/libinput.c:29`, `:138-141`), and hint strings are hard-coded (`:251`,
`:271`, `:282-283`, `:364`, `:371-372`).

**T-Embed** (`boards/lilygo-t-embed-cc1101/board.yaml:184-192`): knob turn → PREV/NEXT, knob press
(GPIO0) → VALIDATE, side key (GPIO6) → BACK, double-click VALIDATE toggles the ALT latch
(`libinput.c:151-160`). No board declares `intent_long` (ROADMAP.md:405): this cycle is the **first
integration test of long-press**.

**MENU, the tenth intent (PO decision).**
- `intent_long` must name an existing intent (`tools/dbt/input_map.py:107`) and none means "open a
  menu". `INPUT_INTENT_MENU` is appended after `ERASE` (`kernel/duneos_kernel/include/duneos/input_ioctl.h:98-108`);
  existing values do not move.
- `INTENTS` is "append only" (`input_map.py:9-20`), its order asserted against the C enum
  (`tools/dbt/tests/test_input_topology.py:392-401`). `test_no_board_reaches_an_intent_outside_the_vocabulary`
  (`:380-385`) is the gate that "makes adding a tenth intent a visible act" and changes on purpose.
- `INTENT_MACRO` in `tools/duneos-bspgen.py:737-739` is a second hard-coded name copy; it must cover MENU.
- `BUTTON_INTENTS = frozenset(INTENT_TO_KEY)` (`input_map.py:31-41`): a button's injected legacy key code
  derives from its short `intent:`. MENU has no legacy key (`input_ioctl.h:45-61`), so it is valid **only as
  `intent_long`**; `intent: MENU` is rejected by name (Q7).
- Keyboard topologies are credited with the whole vocabulary (`input_map.py:198-199`) but `keyboard_intent`
  never yields MENU: credit everything **except MENU**. The CardPuter's generated reachability comment
  (`duneos-bspgen.py:792-797`) will list MENU — honest; the PO chose no menu on the CardPuter (Q2).
- **No `DUNEOS_ABI_VERSION` bump:** `abi.h` does not include `input_ioctl.h`; topology is an ioctl
  (`drv_input.c:157`), not a `duneos_api_t` entry; `input_topology_t`'s layout is unchanged (intents are
  `uint8_t`). **No `INPUT_TOPOLOGY_VERSION` bump** (stays 1): a bump would make `libinput_fd.c:31` give
  every pre-cycle `.dap` an empty topology (frozen on the T-Embed), while an old `.dap` receiving kind 9
  hits every widget's `default:` (`ui_carousel.c:135`, `ui_wave.c:135`, `ui_vkbd.c:134`,
  `ui_text_entry.c:80,95`) and ignores it.

**Long-press resolution side effects.**
- A key with `intent_long` goes to `translate_held_key` (`libinput.c:88-124`, dispatched `:133-134`):
  nothing on press, the short intent on release. VALIDATE on the T-Embed becomes **release-timed** in the
  launcher, waves, vkbd and wifi; a hold ≥ `long_ms` yields MENU, which launcher/waves/vkbd ignore — a slow
  press no longer launches.
- **The ALT latch would break:** the held-key path returns **before** the double-click block
  (`:151-160`), so declaring `intent_long` on the knob silently disables waves' pan. AC7/AC8 keep it.
- `btn_gpio` injects only PRESS/RELEASE, no REPEAT (`apps/system/btn_gpio/btn_gpio.c:62-70`): MENU
  resolves at release, never at the threshold (`libinput.c:110-117` unreachable here). See Q8.
- Clock: `btn_gpio` injects `time_ms = 0` (`:67`); `drv_input_push_event` stamps it from
  `duneos_hal_monotonic_us()` and `INPUT_INJECT_EVENT` goes through that path (`drv_input.c:152-155`),
  pinned by `test_the_ring_stamps_a_missing_timestamp` (`test_input_topology.py:421-428`).
- GPIO0 is a strap pin only at power-on (recovery uses GPIO6, `board.yaml:218-224`); at runtime `btn_gpio`
  reads it input + pull-up, 0 = pressed (`btn_gpio.c:51-55`, `:63`), like GPIO6.
- `long_ms`: default `DEFAULT_LONG_MS = 600` (`input_map.py:59`), declared explicitly in the YAML.

**Helpers.** Nothing in `sdk/` derives a hint label from the topology; it carries no button names
(`input_ioctl.h:123-153`). `sdk/ui/` has no menu widget; `ui_vkbd.c` is the pure host-tested precedent
(`tests/host/Makefile:70-75`).

**Memory.** wifi runs spawned (`heap_size: 8192`, `apps/user/wifi/duneos.yaml:7`), so its BSS is legal
(`wifi.c:59-62`); a reusable helper must keep no file-scope state (captured adopters later). Phase 24.14
cost wifi +2397 B; app code shares a 64 KiB IRAM exec pool.

**Stale "nine intents"** at `CLAUDE.md:225`, `ROADMAP.md:386`, `docs/adr/042…:17`,
`docs/adr/README.md:51`, `sdk/input/include/duneos/input.h:9`. `input.h:18` and ADR 042:74 call wifi
"migrated" — fully true only after this cycle.

### Action → intent mapping

| # | Action | CardPuter (unchanged) | Code today | T-Embed today | T-Embed target |
|---|---|---|---|---|---|
| 1 | Move in list | Up/Down → PREV/NEXT | `:508-512` | knob | knob |
| 2 | Join selected AP | Enter → VALIDATE | `:513-514`, `select_ap :418` | short press | short press (release-timed) |
| 3 | Passphrase for secured unknown AP | Enter → line editor | `:445`, `open_prompt :383` | vkbd | vkbd; hint derived |
| 4 | Retype passphrase while connecting | Enter on same SSID | `:429-436`, hint `:251` | reachable, wrong hint | short press or MENU entry; hint derived |
| 5 | Rescan | `r` | `:528`, hint `:271` | **unreachable** | MENU → Rescan |
| 6 | Disconnect | `d` | `:529`, hint `:271` | **unreachable** | MENU → Disconnect (link not DOWN) |
| 7 | Forget | `f` | `:530`, `forget_ap :449` | **unreachable** | MENU → Forget (SSID known) |
| 8 | Quit | Esc → BACK | `:516-522`, `:349` | side key | side key |
| 9 | Retry after scan/daemon failure | `r` | `:364`, `:371-372` | **unreachable** | MENU → Rescan from any list state, including empty |
| 10 | Prompt hint | "Enter=ok Esc=cancel" | `:283` | literal "Turn/Press/Side" | derived from topology |

## Scope

1. `INPUT_INTENT_MENU` across the stack: C enum (appended), `INTENTS`, `INTENT_MACRO`, `input_map.py`
   validation (valid as `intent_long`, rejected as `intent`), reachability (keyboard does not reach it),
   tests.
2. libinput: a short click on a long-capable VALIDATE still takes part in the double-click ALT latch.
3. T-Embed `board.yaml`, `buttons:` block only: knob gets `intent_long: MENU`, `long_ms: 600`.
4. Two helpers with host tests: a pure intent hint-label helper in `sdk/input/`; an intent-driven action
   menu in `sdk/ui/` (caller-owned state, no allocation).
5. wifi: rows 1-10 reachable by intents alone; keyboard path byte-identical.
6. Docs: ADR 042 amendment; "nine" corrected everywhere (including the one word in `CLAUDE.md:225`, Q9);
   `input.h` header; ROADMAP INPUT-02 entry, the stale "no board declares `intent_long`" line
   (ROADMAP.md:405) corrected in the same edit, and a follow-up line for firing MENU at the threshold
   (Q8).

## Acceptance criteria

**Vocabulary and tooling (host)**

- [ ] AC1 — The C enum ends with `INPUT_INTENT_MENU` immediately after `INPUT_INTENT_ERASE`, values
  `NONE`…`ERASE` unchanged; `INTENTS` ends with `"MENU"`.
  `test_the_c_enum_matches_the_python_table_in_name_and_order` passes;
  `test_no_board_reaches_an_intent_outside_the_vocabulary` asserts the vocabulary including MENU.
- [ ] AC2 — `INTENT_MACRO` in `tools/duneos-bspgen.py` has an entry for every name in `input_map.INTENTS`,
  asserted by a pytest test in `tools/dbt/tests/test_input_topology.py`.
- [ ] AC3 — Validation, each asserted by pytest: `{"intent": "VALIDATE", "intent_long": "MENU"}` accepted;
  `{"intent": "MENU"}` raises `InputTopologyError` naming MENU; `unreachable_intents` on a keyboard
  topology returns `["MENU"]`; on the tracked T-Embed `board.yaml` it returns `["ALT_NEXT", "ALT_PREV"]`,
  and that topology's VALIDATE key has `intent_long == "MENU"` and `long_ms == 600`.
- [ ] AC4 — `INPUT_TOPOLOGY_VERSION` still `1`, `DUNEOS_ABI_VERSION` still `3`;
  `git diff main...HEAD -- kernel/duneos_kernel/include/duneos/abi.h kernel/duneos_kernel/src/symbols.c`
  empty.
- [ ] AC5 — The `board.yaml` diff touches only the `buttons:` block (~184-192); lines 214-216 (ENC-01) and
  224 (SAFE-01) untouched; no bspgen-generated file tracked or edited.

**libinput (host, `tests/host/test_input_intent.c`)**

- [ ] AC6 — T-Embed-shaped topology (rotary + VALIDATE with `intent_long = MENU`, `long_ms = 600`): press t,
  release t+100 → exactly one VALIDATE, on release; press t, release t+700 → exactly one MENU, no VALIDATE.
- [ ] AC7 — Same topology: two 50 ms clicks with presses 300 ms apart → first yields VALIDATE, second
  nothing, the next wheel step yields ALT_NEXT/ALT_PREV; a second double-click releases the latch.
- [ ] AC8 — Same topology: a long press (≥ 600 ms) followed within 400 ms by a short click does **not**
  toggle the latch. Existing double-click tests (`:493-570`) and
  `test_a_repeat_does_not_double_fire_a_long_press_button` pass unchanged.

**Helpers and wifi (host and build)**

- [ ] AC9 — Hint-label helper, host test: keyboard topology → VALIDATE `Enter`, BACK `Esc`, MENU no label;
  T-Embed-shaped → non-empty labels for PREV/NEXT, VALIDATE, BACK, MENU, the MENU label differs from
  VALIDATE's, none is `Enter`/`Esc`; empty topology → no label, no crash.
- [ ] AC10 — Action-menu core, host test: PREV/NEXT and the ALT pair move with clamping; VALIDATE returns
  the selected id; BACK cancels; TEXT, ERASE, MENU ignored.
- [ ] AC11 — wifi source: `grep -nE '"[^"]*(Enter|Esc|Turn|Press|Side|Hold|r=|d=|f=)' apps/user/wifi/wifi.c`
  returns nothing; the `r`/`d`/`f` `INPUT_INTENT_TEXT` branches remain; an `INPUT_INTENT_MENU` branch opens
  the action menu.
- [ ] AC12 — The helpers' `.o` under `apps/user/wifi/build/` show no `malloc`/`calloc`/`realloc`/`free` and
  no `.bss`/`.data` symbol (`xtensa-esp32s3-elf-nm`); `apps/user/launcher/build/app.elf` contains no
  action-menu symbol.
- [ ] AC13 — `make -C tests/host test`, `python3 -m pytest tools/dbt/tests -q`, `python3 tools/dbt.py test`
  (exit 0), `python3 tools/dbt.py buildall`, and `python3 tools/dbt.py flash kernel --build-only` for both
  `lilygo-t-embed-cc1101` and `m5stack-cardputer` (bspgen re-run, full clean between boards) pass with no
  new warning.
- [ ] AC14 — Docs: `git grep -n -i "nine intents"` returns nothing outside `specs/` (CLAUDE.md edited on
  that word only); ADR 042 has a dated INPUT-02 amendment (MENU long-only and unreached by the keyboard, no
  topology-version bump and why, release-timed VALIDATE on a long-capable key, the AC7/AC8 double-click
  rule); the `input.h` header names wifi as fully migrated and points to the action menu, its six-reader
  list unchanged.
- [ ] AC15 — ROADMAP.md: the INPUT-02 bullet sits in Phase 24.14 before "[~] Board validation"; records the
  `.text`/`.rodata`/`.data`/`.bss` delta of `wifi.dap`, `launcher.dap` and `waves.dap` vs 827530d
  (`xtensa-esp32s3-elf-size -A`), flagged if wifi `.text` exceeds +1 KiB; records AC16-AC18 status; and
  carries an open `[ ]` follow-up: fire MENU at the `long_ms` threshold (needs `btn_gpio` REPEAT
  emission), deferred by the PO on 2026-12-07.

**Board-only, LEG-37 (first on-hardware long-press; kernel + sysbin reflashed, profile `t-embed-gfx`)**

- [ ] AC16 — T-Embed, launcher and waves: the knob moves the carousel; a short press launches; the side key
  returns; a hold ≥ 1 s then release launches nothing and the launcher stays responsive. Waves: a short
  press opens; a double-click toggles zoom ↔ pan and a second toggles back; a hold does nothing harmful.
- [ ] AC17 — T-Embed, wifi: every row 1-10 works with only knob, knob press, hold and side key. Forget
  removes the entry from `/data/wifi/known.yaml` (checked with `cat` from a shell); Disconnect takes the
  header to "Disconnected"; Rescan works with an empty list and after `wifi_daemon` is stopped; in the vkbd
  a short press picks a character and a hold commits nothing; every hint names only controls the board has.
  Throughout AC16-AC17: no reboot, watchdog or stack-watchpoint report.
- [ ] AC18 — CardPuter (may be a separate session; merge waits for it): wifi's Enter, Esc, Up/Down, `r`,
  `d`, `f` behave exactly as on 827530d; hint `Enter=join r=scan d=drop f=forget`; prompt
  `Enter=ok  Esc=cancel`; no menu appears. Launcher and waves unchanged. No reboot or watchpoint report.

## Out of scope

`btn_gpio` (no REPEAT emission). `drv_input.c`. `INPUT_TOPOLOGY_VERSION` and `abi.h`. Any CardPuter menu
key. Long-press on the side key. Migrating the six raw readers, launcher or waves (they only keep working).
`wifi_daemon`, `known_yaml`. Any `board.yaml` line outside the T-Embed `buttons:` block. Any `CLAUDE.md`
line other than the "nine intents" word. Generated files. The encoder HAL (ENC-01) and recovery/flashimg
(SAFE-01).

## Risks

- **First long-press on any board (LEG-37).** VALIDATE becomes release-timed across every T-Embed app (a
  slow press stops launching); the ALT latch dies silently if AC7/AC8 fail; the kernel topology changes, so
  the kernel must be reflashed, not only the sysbin. The watchpoint is armed but only AC16-AC18 catch a
  regression.
- **No feedback at the threshold.** Without REPEAT nothing marks 600 ms; the menu appears on release (Q8).
- **Stale `.dap` on SD** keep running (no version bump) but get release-timed VALIDATE too; they ignore
  kind 9.
- **IRAM pool.** libinput grows in launcher, waves and wifi, which can be resident together (AC15).
- **Captured adopters later.** Helper state caller-owned (AC12).
- **Merge conflicts with the parallel cycles:** `board.yaml` (ENC-01 edits 214-216, SAFE-01 224),
  `ROADMAP.md` (all three add a line; ENC-01 likely edits the last 24.14 bullet), `CLAUDE.md` (SAFE-01 edits
  its Phase 24.7 row). Edit only the lines named.

## Open questions

- Q1 — How does a no-keyboard board open the action menu: (a) VALIDATE on a row, (b) a fixed "Actions…"
  row, (c) long-press?
  Default: (a).
  Answer: (c) long-press via a new generic `INPUT_INTENT_MENU`; on the T-Embed, knob short = VALIDATE,
  knob long = MENU (PO, 2026-12-07, accepted knowing it adds a tenth intent).
- Q2 — Menu also on the CardPuter?
  Default: (a) no.
  Answer: (a) no — the CardPuter keeps `r`/`d`/`f`/Enter exactly.
- Q3 — Hint labels: (a) generic words derived from the topology; (b) a board.yaml label through the ioctl?
  Default: (a).
  Answer: (a).
- Q4 — Size budget: (a) measure only; (b) hard cap?
  Default: (a).
  Answer: (a), flag wifi `.text` over +1 KiB.
- Q5 — ROADMAP placement?
  Default: (a) a bullet in Phase 24.14.
  Answer: (a).
- Q6 — Forget on an unknown SSID: hidden or no-op?
  Default: hidden.
  Answer: hidden.
- Q7 — May MENU be a button's short `intent:`? (a) no, long-only; (b) yes, with a new legacy key code in
  `input_ioctl.h`.
  Default: (a) — nobody needs it, and (b) invents a key code the raw readers would see.
  Answer: (a) long-only.
- Q8 — Should MENU fire at the threshold rather than on release? Needs `btn_gpio` REPEAT: (a) no,
  release-resolved; (b) yes, widening scope to `apps/system/btn_gpio/btn_gpio.c`.
  Default: (a).
  Answer: (a) release-resolved for now; the threshold option stays on the roadmap as an open follow-up
  (AC15).
- Q9 — Correct the `CLAUDE.md:225` "nine intents" wording in this PR?
  Default: yes, that word only.
  Answer: yes, that word only.
