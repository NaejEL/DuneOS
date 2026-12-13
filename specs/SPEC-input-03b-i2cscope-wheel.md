Status: DELIVERED
Blocking questions: none
Files scope: apps/user/i2cscope/*.c, apps/user/i2cscope/i2cscope.h, apps/user/i2cscope/duneos.yaml, sdk/input/include/duneos/input.h, docs/adr/042-input-intents-in-the-sdk.md, docs/adr/README.md, CLAUDE.md, ROADMAP.md, tools/dbt/tests/test_requires_keyboard.py, .github/workflows/ci.yml, specs/SPEC-input-03b-i2cscope-wheel.md
Depends on: SPEC-input-03a-browsing-apps-intents, SPEC-input-03c-games-wheel
Priority: 2

# SPEC — INPUT-03b: every i2cscope screen works with the T-Embed wheel, and the CardPuter keyboard is unchanged
## Context

I read the code from the read-only worktree at `1b62114` (origin/main, INPUT-03a merged). The rgkb index describes the stale main checkout, so I did not rely on it. No rgkb note covers input or i2cscope (`notes` returned 0 results for "i2cscope" and for "input intents").

**i2cscope today is a raw reader.**
- It opens `/dev/input/event0` itself (`apps/user/i2cscope/i2cscope.c:80`) and drops everything that is not an `INPUT_EV_KEY` press (`:121`).
- It passes `uint16_t` key codes to each screen through `<s>_event(uint16_t k)` (`i2cscope.h:55-58`, dispatch at `i2cscope.c:141-147`).
- The main menu uses `ui_list_key` (`i2cscope.c:125`).
- The manifest (`apps/user/i2cscope/duneos.yaml:11-15`) lists only `gfx.c`, `ui.c`, `smbus.c` and `i2c_decode.c`.
- `heap_size: 4096` means it runs spawned, so file-scope input state is legal (the same precedent as wifi, files, drview and radar).

On the T-Embed the knob press and side key already arrive as the derived KEY_ENTER/KEY_ESC. So i2cscope opens and quits, but the wheel's `INPUT_EV_REL` is dropped and nothing moves. `input.h:24` lists it as "not migrated yet: INPUT-03b".

**What each screen does on the CardPuter (the keyboard contract to preserve):**

| Screen | Key → effect today | Source |
|---|---|---|
| Main menu | Up/Down move, Enter opens, Esc quits; hint "Enter=open  Esc=quit" | `i2cscope.c:72,124-138` |
| No-I2C screen | any key press quits; text "any key = quit" | `i2cscope.c:90-99` |
| Scan list | `r`/`R` rescan, Up/Down move, Enter opens the read prompt, Esc goes back; hints "R=rescan  Esc=back", "Enter=read  R=scan  Esc=back" | `scan.c:232,234,286-301` |
| Scan read prompt `reg: ` | `ui_input_key` line editor (printable characters, Backspace, Delete, Left/Right); Enter runs `<reg> [count]` and clears the line; Esc goes back to the list | `scan.c:305-315` |
| Xfer prompt `tx: ` | same line editor; Enter runs `<addr> [bytes] [rN]` and clears; Esc goes back to the menu | `xfer.c:471-479` |
| Sniff | Enter captures, `s`/`S` saves a VCD, Esc restores the I2C mux and goes back. During capture, Esc stops it through a raw `select`/`read` on `g_input` that checks `KEY_ESC`. Hints "Enter = capture", "%d edges  Ent=cap S=save Esc", "Capturing...  Esc=stop" | `sniff.c:48-62,209,214,227-252` |
| Scenario list | `r`/`R` rescans, Up/Down move, Enter runs, Esc goes back; hints "Esc=back", "Enter=run  R=rescan  Esc=back" | `scenario.c:475,477,516-530` |
| Scenario result | `r`/`R` runs again, Esc goes back to the list; hint "R=run  Esc=back" | `scenario.c:501,534-535` |

**The pieces already exist (INPUT-01/02), and this cycle needs no SDK change:**
- `ui_list_intent` (`sdk/ui/ui.c:271`) treats the ALT pair like the primary pair.
- `ui_text_entry` (`sdk/ui/include/duneos/ui_text_entry.h`) gives the line editor on a keyboard and the vkbd when `duneos_input_has_keyboard()` is false and `ui_vkbd_backend()` is passed. That is wifi's pattern (`apps/user/wifi/wifi.c:462-465`).
- The vkbd's glyph set (`sdk/ui/ui_vkbd.c:8-13`) already contains `0-9`, `a-f`, space and `r`. Those are all the characters the two parsers accept (`scan.c:208-224`, `xfer.c:344-374`; `hexnib` is case-insensitive, `i2cscope.h:43-49`).
- `ui_action_menu` (`sdk/ui/include/duneos/ui_action_menu.h`) is opened on `INPUT_INTENT_MENU` (a knob hold of 600 ms or more on the T-Embed, `boards/lilygo-t-embed-cc1101/board.yaml:202-207`). A keyboard never yields MENU, so letter shortcuts stay the keyboard's path (wifi, ROADMAP INPUT-02).
- `duneos_input_intent_label()` (`input.h:133`) gives "Enter"/"Esc" on a keyboard and "Press"/"Back"/"Hold"/"Turn" on the T-Embed. It returns NULL for MENU on a keyboard.

**Hardware facts that shape verification:**
- **The tracked CardPuter `board.yaml` has no `/dev/i2c-0`.** The Grove port is UART1 for the radar (`boards/m5stack-cardputer/board.yaml:91-100`), so on the tracked config the CardPuter only reaches the no-I2C screen. The same comment documents the local swap that brings I2C back (Q1).
- The T-Embed has I2C0 on SDA 8 / SCL 18 (`board.yaml:63-67`) with a BQ25896 (0x6B), a BQ27220 (0x55) and a PN532. That gives a real bus for scan, xfer, scenario (`scenarios/bq27220.scn`) and sniff.
- i2cscope is in no T-Embed profile; it is only in `profiles/cardputer-contest/profile.yaml:79` (Q6).

**Two differences come with the shared line-editor path on a keyboard.** wifi's prompt already has both.
- `ui_input_intent` maps PREV/NEXT (keyboard Up/Down) to cursor Left/Right (`sdk/ui/ui.c:409-412`). Up/Down do nothing in `ui_input_key` today.
- `keyboard_intent` does not map `KEY_DELETE` (0x7f, Fn+Backspace on the CardPuter, `apps/system/kb_iomatrix/kb_iomatrix.c:63`) (`sdk/input/libinput.c:18-31`). So forward-delete, which `ui_input_key` handles at `ui.c:384`, is lost.

Q2 settles both.

## Scope

1. **i2cscope reads input only through `<duneos/input.h>` intents, on all four screens plus the main menu and the no-I2C screen.**
   - The screen interface in `i2cscope.h` stops carrying `uint16_t` key codes.
   - Sniff's mid-capture stop check uses the libinput fd and translation, not a raw `KEY_ESC` read.
2. **Text entry.** Scan's `reg: ` prompt and xfer's `tx: ` prompt go through `ui_text_entry` with `ui_vkbd_backend()`. That gives the line editor on a keyboard and the vkbd without one. After a submit the entry is empty and ready for the next command (Q8). BACK leaves it, as Esc does today.
3. **Letter commands become MENU action-menu entries on a board without a keyboard.** The keyboard letters stay as they are.

   | Screen | Keyboard letter (kept) | MENU entry (no keyboard) |
   |---|---|---|
   | Scan list (including an empty list) | `r`/`R` | Rescan |
   | Sniff (not capturing) | `s`/`S` | Save VCD (with no capture it shows the same "nothing to save" as `s`) |
   | Scenario list (including an empty list) | `r`/`R` | Rescan |
   | Scenario result | `r`/`R` | Run again |

   MENU on a screen with no letter command does nothing (Q5).
4. **T-Embed mapping on every screen:**
   - the wheel moves the list, the action menu or the vkbd focus;
   - a press does what Enter does;
   - BACK (side key) does what Esc does;
   - a hold opens the action menu where row 3 gives one.
   - A latched wheel (after a double-click) keeps its primary function in lists and in the action menu. In the vkbd the ALT pair moves by row, as `ui_vkbd_intent` defines.
5. **Hints** name controls through `duneos_input_intent_label()`. Letter hints ("R=…", "S=…") appear only when the topology has a keyboard; otherwise the MENU label ("Hold") is named. No hint may exceed the screen width.
6. **Docs:**
   - `input.h`: i2cscope moves from the raw-reader list to the migrated list.
   - ADR 042: a new dated INPUT-03b amendment.
   - `CLAUDE.md:229` and `docs/adr/README.md:51`: the claims about i2cscope as pending are corrected.
   - `ROADMAP.md`: the INPUT-03b bullet is updated with its size deltas and open board checks.
7. **One pytest guard**, with the CI count floor raised to match.

## Acceptance criteria

- [ ] AC1 — The tracked sources read no raw input. Verified by grep:
  - `grep -nE 'KEY_[A-Z]|/dev/input/event0|INPUT_EV_|input_event_t|ui_(input|list)_key\(' apps/user/i2cscope/*.c apps/user/i2cscope/*.h` returns nothing.
  - `apps/user/i2cscope/duneos.yaml` `sources:` lists `$SDK/input/libinput.c`, `$SDK/input/libinput_fd.c`, `$SDK/ui/ui_text_entry.c`, `$SDK/ui/ui_vkbd.c`, `$SDK/ui/ui_vkbd_draw.c`, `$SDK/ui/ui_action_menu.c` and `$SDK/ui/ui_action_menu_draw.c`, and keeps its existing four entries, `heap_size`, `opens` and `data`.
- [ ] AC2 — No hard-coded key names in hints. `grep -nE '"[^"]*(Enter|Ent=|Esc|any key)' apps/user/i2cscope/*.c` returns nothing. The literals listed in the Context table are gone or built from `duneos_input_intent_label()`. Verified by grep and by reading every `ui_statusbar`/`ui_message`/`ui_label` call in the five `.c` files.
- [ ] AC3 — Each letter command has both paths. `grep -n 'INPUT_INTENT_MENU' apps/user/i2cscope/scan.c apps/user/i2cscope/sniff.c apps/user/i2cscope/scenario.c` hits each of the three files. The letter paths `r`/`R` in `scan.c` and `scenario.c` and `s`/`S` in `sniff.c` are still present, taken as `INPUT_INTENT_TEXT` characters. Verified by grep.
- [ ] AC4 — Nothing outside the files scope changes. Against `1b62114`, `git diff --stat` shows no change under `sdk/` other than the header comment of `sdk/input/include/duneos/input.h`, and none under `kernel/`, `boards/`, `profiles/`, `tools/duneos-bspgen.py` or `apps/` other than `apps/user/i2cscope/`. `DUNEOS_ABI_VERSION` and `INPUT_TOPOLOGY_VERSION` are unchanged.
- [ ] AC5 — `tools/dbt/tests/test_requires_keyboard.py` gains tests that read the git index. They assert:
  - `apps/user/i2cscope/duneos.yaml` has no `requires:` key;
  - `requires.unmet()` is empty for it on both `lilygo-t-embed-cc1101` and `m5stack-cardputer`;
  - no tracked `apps/user/i2cscope/*.c` or `*.h` contains `KEY_` or `/dev/input/event0`.
  The `FLOOR=` in `.github/workflows/ci.yml` goes up by exactly the number of test cases added, with a comment line "INPUT-03b added N … and raised it by N". `python3 -m pytest tools/dbt/tests/test_requires_keyboard.py -q` passes.
- [ ] AC6 — Docs:
  - The header of `sdk/input/include/duneos/input.h` no longer lists i2cscope among the direct readers, and names it in the "Migrated" paragraph with INPUT-03b.
  - `docs/adr/042-input-intents-in-the-sdk.md` ends with a dated `## Amendment — …, INPUT-03b` section. It records:
    - the letter → MENU table from Scope row 3;
    - hex text through `ui_text_entry` + vkbd;
    - the Q2 keyboard differences (or their absence);
    - the Q5 and Q8 decisions;
    - "no change under `sdk/`, the kernel or the boards".
  - `CLAUDE.md:229` no longer calls i2cscope pending; only that clause is edited.
  - `docs/adr/README.md:51` mentions the INPUT-03b amendment.
  - `git grep -n 'i2cscope' -- sdk/input CLAUDE.md docs/adr/README.md` shows no claim that i2cscope is unmigrated.
- [ ] AC7 — `ROADMAP.md` updates the INPUT-03b bullet: `[ ]` → `[~]`, with a pointer to `specs/SPEC-input-03b-i2cscope-wheel.md`. It records:
  - the `.text`/`.rodata`/`.rodata.str1.1`/`.data`/`.bss` delta of `i2cscope` against `1b62114`, from a T-Embed build's ELF section headers (`xtensa-esp32s3-elf-size -A`), flagged if `.text` exceeds +4 KiB (Q7);
  - AC10–AC12 as open post-merge board checks (LEG-37).
- [ ] AC8 — `python tools/dbt.py buildall` builds i2cscope for `m5stack-cardputer` and `lilygo-t-embed-cc1101` with no new warning in i2cscope's sources. `idf.py build` is unaffected, because the kernel does not change.
- [ ] AC9 — `make -C tests/host test`, `python3 -m pytest tools/dbt/tests -q` and `python3 tools/dbt.py test` all pass, run after the change is committed (commit before you measure).
- [ ] AC10 — Post-merge, T-Embed (LEG-37). i2cscope is deployed to the SD card with `dbt deploy`, including `/sd/i2cscope/*.scn`.
  - **Main menu:** one notch = one row, a press opens, BACK quits.
  - **Scan:** the list shows 0x55 and 0x6B. Hold → Rescan works, including after an empty result. A press on an address opens the `reg: ` vkbd. Typing `0 4` with the wheel and pressing OK pushes a hexdump. The entry is then empty and a second command works. BACK returns to the list, then to the menu.
  - **Xfer:** typing `55 r2` in the vkbd logs one green `+` entry. BACK returns to the menu.
  - **Sniff:** a press captures. BACK during capture stops it. Hold → Save VCD writes `/sd/i2csniff-NNN.vcd`. BACK leaves, and Scan still works afterwards (I2C mux restored).
  - **Scenario:** `bq27220.scn` runs with a press. Hold → Run again refreshes the values. Hold → Rescan in the list works. BACK returns.
  - On every list, after a double-click the wheel still moves by one row.
  - Every hint names only controls the board has, and none is truncated.
  - No reboot, watchdog or stack-watchpoint report.
- [ ] AC11 — Post-merge, CardPuter, both configurations:
  - **(a) Tracked `board.yaml`:** the no-I2C screen shows, and any key that produces an intent quits.
  - **(b) Local, uncommitted I2C swap** described at `boards/m5stack-cardputer/board.yaml:91-100` (Q1): every key in the Context table has the same effect as on `1b62114`, and no action menu ever appears.
  - Hints keep naming the same keys (Enter, Esc, R, S); abbreviations may change only to fit 30 columns.
  - The only differences allowed are the two Q2 settles.
  - No reboot or watchpoint report.
- [ ] AC12 — Post-merge, both boards: the release-timed knob VALIDATE never double-fires a screen transition. One press on a scan address opens the prompt exactly once, and one press in the main menu opens exactly one screen.

## Out of scope

- Any change under `sdk/input/` or `sdk/ui/`. That rules out a hex-only vkbd layout, a `KEY_DELETE` intent and filtering Up/Down inside `ui_input_intent`.
- The kernel, `abi.h`, `input_ioctl.h`, `btn_gpio` (no REPEAT emission), every `board.yaml` and every bspgen-generated file. The CardPuter I2C swap used for AC11(b) is never committed.
- Profiles: adding i2cscope to a T-Embed profile (Q6).
- snake, tetris, `sdk/game` (INPUT-03c) and the stale gfx_demo comment.
- i2cscope features: parser grammar, sniff buffer sizes, the scenario format, the hard-coded value column at `scenario.c:495` (ADR 024 audit) and the CardPuter-specific "Grove port is radar UART" message text.

## Risks

- **Exec pool and app RAM.** i2cscope gains libinput, text entry, the vkbd and the action menu. Measured comparisons: wifi's comparable set cost +2397 B, and the action menu cost wifi +1382 B `.text` (ROADMAP INPUT-02). i2cscope is the biggest multi-file app; it once hit 584 sections (ADR 022). `.bss` grows with the file-scope `duneos_input_t`, `ui_text_entry_t` and `ui_action_menu_t`, on top of the 6 KiB `s_edges` and the `s_tok` arrays. AC7 measures this, and AC10 shows whether it still loads next to resident apps.
- **LEG-37.** Call depth changes on the vkbd draw and the sniff capture paths, and the board runs are post-merge by waiver. The end-of-stack watchpoint is the net.
- **The CardPuter keyboard path cannot be run on the tracked config.** Without Q1's local swap, a keyboard regression in scan, xfer, sniff or scenario would ship unseen.
- **vkbd state after a submit.** `ui_input_clear` does not reset the vkbd's own `len`. A second entry that starts with stale characters, or one that cannot be erased, is only visible on the T-Embed (AC10).
- **Sniff on the T-Embed** repurposes GPIO8/18 while `battery_daemon` polls the BQ27220 on the same bus. Reads fail during capture, and the bus must come back after BACK (`I2C_RESET`, `sniff.c:249`). The CardPuter never exercised this, because its sniff wires are the Grove pins.
- **The double-click latch on lists:** a first click opens a screen and the second is swallowed and toggles the latch. In the vkbd that makes the wheel move by row, which is surprising but harmless (AC10 checks lists keep moving by one row).
- **Release-timed VALIDATE on the T-Embed** makes "press to capture" start on release, and a slow press becomes MENU. On sniff that opens Save VCD instead of capturing.
- **Screen space.** The vkbd needs about 5 rows below the entry line on a 170 px screen, so the scan hexdump and xfer log areas shrink (Q4).

## Open questions

- Q1 — How is the CardPuter keyboard contract checked when the tracked board has no `/dev/i2c-0`? Options:
  - (a) Run only the no-I2C screen.
  - (b) Also run with the local, uncommitted I2C swap documented in `boards/m5stack-cardputer/board.yaml:91-100` (radar unplugged), plus a device on Grove.
  - (c) Waive the CardPuter run.
  Default: (b), plus (a) on the tracked config. The board file itself documents the swap, it is never committed, and it is the only way to exercise four of the five screens with a keyboard.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Two keyboard differences come from the shared line editor. Up/Down in `reg:`/`tx:` would move the cursor (they do nothing today), and Fn+Backspace (`KEY_DELETE`) forward-delete would be lost. Options:
  - (a) Accept both and record them in the ADR amendment.
  - (b) Have the app drop PREV/NEXT in the prompt on a keyboard topology, and accept only the Delete loss.
  - (c) Widen scope to `sdk/input` to map `KEY_DELETE`.
  Default: (b). It keeps Up/Down inert as today at app level, with no SDK change. The Delete loss is already true of wifi's prompt, needs an SDK change to fix, and is recorded as the one allowed CardPuter difference.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Should there be a hex-only vkbd layout (fewer notches to reach 0-9, a-f, space, r)?
  Default: no. The existing layout has every needed glyph, the double-click latch gives row jumps, and an SDK layout change is a separate cycle (note it as a ROADMAP follow-up).
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Layout of the text-entry screens without a keyboard.
  Default: the vkbd grid sits under the entry line, and the result area shrinks to the space above it. At least the 2 newest hexdump lines (scan) and the newest log row (xfer) stay visible while typing. The keyboard layout is unchanged.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — What does MENU do on a screen with no letter command (main menu, xfer, read prompt, sniff mid-capture)?
  Default: ignored. No one-item or empty menu; wifi likewise opens its menu only where it has actions.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — Should i2cscope be added to a T-Embed profile (for example `t-embed-gfx` `apps_flash` or `t-embed-default` `apps_sd`)?
  Default: no profile change in this cycle. The board run deploys it to the SD card with `dbt deploy`, and ROADMAP carries a one-line follow-up. Profiles are outside the files scope and shared with other cycles.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q7 — Size budget.
  Default: measure only, no hard cap. Flag in ROADMAP if i2cscope `.text` grows more than +4 KiB against `1b62114` (libinput ~1 KiB + vkbd/text entry ~1.3 KiB + action menu ~1.4 KiB measured on wifi, plus margin).
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q8 — After a submit in scan or xfer, does the entry stay open?
  Default: yes. It is cleared and focused for the next command on both boards, mirroring today's CardPuter loop. BACK leaves it.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q9 — What quits the no-I2C screen?
  Default: any intent, wheel turn included. That is the portable reading of "any key", and on a keyboard every key that produced a press still quits, except modifiers and Tab, which yield no intent. The hint is reworded without "any key" and without naming a key.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q10 — Stale "i2cscope pending" claims outside the caller's list (`CLAUDE.md:229`, `docs/adr/README.md:51`).
  Default: fix them in the same edit (Hard-Won Lesson "correct a wrong claim everywhere"). In CLAUDE.md, that clause only.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).

---

Notes for the caller:
- Base commit for deltas: `1b62114` (wt-main HEAD).
- I widened Files scope beyond your list with `apps/user/i2cscope/**`, `tools/dbt/tests/test_requires_keyboard.py`, `CLAUDE.md` and `docs/adr/README.md`. The pytest guard is what makes the `ci.yml` FLOOR edit necessary, and the last two carry the stale i2cscope claims (Q10).
- The main thing found while checking the code: the tracked CardPuter `board.yaml` disables I2C, so "keyboard behaviour unchanged" can only be checked on the CardPuter with a local swap (Q1, AC11).
- Two small keyboard differences are inherited from `ui_text_entry`/libinput: Up/Down move the cursor in a text prompt, and Delete is lost (Q2).
