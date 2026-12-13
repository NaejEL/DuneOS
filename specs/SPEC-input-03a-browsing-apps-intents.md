Status: DELIVERED
Blocking questions: none
Files scope: apps/user/files/**, apps/user/drview/**, apps/user/radar/**, apps/user/g_shell/duneos.yaml, sdk/input/include/duneos/input.h, docs/adr/042-input-intents-in-the-sdk.md, docs/adr/README.md, CLAUDE.md, ROADMAP.md, tools/dbt/tests/test_requires_keyboard.py, specs/SPEC-input-03a-browsing-apps-intents.md, .github/workflows/ci.yml
Depends on: SPEC-input-02-wifi-intents, SPEC-req-02-keyboard-marker
Priority: 2

# SPEC — INPUT-03a: files, drview and radar work with the wheel; g_shell and bin/input stay keyboard-only by ruling

## Context

I read the code from the worktree at 778ad41 (origin/main). The rgkb index describes the stale main checkout, so I did not rely on it. No rgkb note covers input.

**The need is too big for one cycle, so I propose three specs.** This document drafts only the first one.

- **INPUT-03a (this spec):** the three browsing apps whose widgets already take intents. It also records the keyboard-only ruling for g_shell and bin/input, and adds the INPUT-03 entry to ROADMAP.
- **INPUT-03b: i2cscope.** It has four screens (`i2cscope.c`, `scan.c`, `xfer.c`, `sniff.c`, `scenario.c`). Two of them need free hex text: `xfer.c:155` and `scan.c:148` call `ui_input_key`. On a board without a keyboard that means the vkbd through `ui_text_entry`, which costs exec-pool bytes. The `r` rescan in `scan.c:129` and `scenario.c:263,281` also needs a MENU action, as wifi has.
- **INPUT-03c: snake and tetris.** This reverses ADR 042's "2-D control is not expressible" decision (`input.h:34-35`, ADR 042 §Decision). It also covers the `sdk/game/libgame.c` input path, dropping `requires: {keyboard: true}` from both manifests, and the REQ-02 tests that pin the marker (`tools/dbt/tests/test_requires_keyboard.py:180-201`). The PO's proposed mappings clash with `sdk/input/libinput.c` today, and 03c must settle that:
  - **Double-click never reaches an app on a board with an axis.** `validate_toggles_latch` (`libinput.c:166-178`) swallows the second click and flips the ALT latch. After that the wheel emits ALT_PREV/ALT_NEXT. So "double-click = soft drop/pause" cannot be expressed without a libinput change.
  - **"Long press = hard drop" is MENU.** It resolves only on release, after at least 600 ms (`board.yaml:206-207`, `btn_gpio` emits no REPEAT). Every rotate click is release-timed too.
  - **The keyboard arrows and the wheel arrive as the same intents.** Keyboard UP/DOWN and the wheel both come in as PREV/NEXT (`libinput.c:21-22`). Snake's absolute keyboard steering and relative wheel steering, and tetris' "UP = rotate" against "wheel = move", can only differ through the topology (`duneos_input_has_keyboard`).
  - **The games gain new features.** Today snake has no pause and tetris has no hard drop or pause (`snake.c:133-139`, `tetris.c:170-180`).

Facts that anchor this spec:

1. `sdk/input/include/duneos/input.h:16-35` lists six raw readers: bin/input, drview, files, g_shell, i2cscope, radar. The same "six" claim appears at `CLAUDE.md:229`, `docs/adr/042-input-intents-in-the-sdk.md:46,73-76,122` and `docs/adr/README.md:51`.
2. Every widget these three apps use already has an intent entry point: `ui_list_intent` (`sdk/ui/ui.c:271`), `ui_pager_intent` (`sdk/ui/ui_pager.c:63`), `ui_hexview_intent` (`sdk/ui/ui_hexview.c:69`) and `ui_carousel_intent` (`sdk/ui/ui_carousel.c:137`). Each one treats the ALT pair like the primary pair.
3. The T-Embed reaches these intents (`boards/lilygo-t-embed-cc1101/board.yaml:199-226`):
   - the wheel gives PREV/NEXT, or the ALT pair while the latch is set;
   - a knob press gives VALIDATE, resolved on release;
   - a knob hold gives MENU;
   - the side key gives BACK.
   The buttons' derived codes are KEY_ENTER and KEY_ESC. That is why the raw apps already open and quit on the T-Embed but cannot move.
4. The current CardPuter key sets:
   - **files** (`files.c:304-335`). Browse: Up/Down move, Enter enters a directory or opens a file, Right enters a directory only, Left goes to the parent, Esc quits. View: Esc or Left return to browse, and the other keys go to the pager or hex view.
   - **drview** (`drview.c:115-128`). Carousel keys, Enter opens full view, Esc quits. In full view, Esc or Left return to the gallery. With no images, Esc quits.
   - **radar** (`radar.c:566-590`). Esc or `q` quit. `z`, `Z` or Up step the zoom forward. Down steps it back. `d`/`D` toggles demo mode when the sensor fd is open.
5. Hard-coded key names appear in hint strings: `files.c:195,211,219,230,251,254,257` and `drview.c:72,75`.
6. All three apps declare `heap_size`, so they run spawned and caller-owned file-scope input state is legal (wifi precedent, ROADMAP INPUT-02).
7. Other readers:
   - bin/input (`apps/system/bin/input/input.c:47-63`) already prints `INPUT_EV_REL` events and stops on KEY_ESC, which the T-Embed side key produces. So it is usable on the T-Embed today.
   - g_shell (`g_shell.c:233-235`) is free-text command entry with Tab completion and history. It ships on the T-Embed in `profiles/t-embed-default/profile.yaml:41` and has no `requires:`.
8. Three apps outside the six already read intents: settings, subghz_scan and test_requires_psram. Separately, `profiles/t-embed-gfx/profile.yaml:32` says gfx_demo "still reads raw key codes", but `apps/user/gfx_demo/gfx_demo.c` reads no input at all. This spec does not cover that stale comment (see Out of scope).

## Scope

- **files, drview and radar read input only through `<duneos/input.h>` intents.** Their CardPuter behaviour stays as in Context fact 4. The only exception is the one addition settled by Q3.
- **T-Embed behaviour:**
  - files: the wheel moves the selection, or scrolls in view mode. A press does what Enter does. BACK leaves view mode; in browse mode it follows Q2. A hold does nothing.
  - drview: the wheel moves the carousel, a press opens full view, and BACK returns or quits.
  - radar: the wheel steps the zoom, BACK quits, and the demo toggle follows Q3.
- **Status-bar and preview hints** name the board's controls through `duneos_input_intent_label()`.
- **g_shell** declares `requires: {keyboard: true}` and stays a raw reader by ruling. **bin/input** stays a raw reader by ruling, with no marker (Q4).
- **Docs:**
  - `input.h` gets the new list, with each remaining raw reader and the reason it stays.
  - ADR 042 gets an amendment recording the per-app ruling for INPUT-03, the PO override for the games scheduled as INPUT-03c, and i2cscope as INPUT-03b.
  - Every "six apps" claim is corrected.
  - ROADMAP gets an INPUT-03 entry with its 03a/03b/03c items.

## Acceptance criteria

- [ ] AC1 — `grep -nE 'KEY_[A-Z]|/dev/input/event0' apps/user/files/*.c apps/user/drview/*.c apps/user/radar/*.c` returns nothing. Each of the three `duneos.yaml` lists `$SDK/input/libinput.c` and `$SDK/input/libinput_fd.c` under `sources:`. Verified by grep.
- [ ] AC2 — `grep -nE '"[^"]*(Enter|Esc|Left|Right|Up/Down)[ :=]' apps/user/files/files.c apps/user/drview/drview.c` returns nothing. Hint words come from `duneos_input_intent_label()`. A control the board cannot produce is left out of the hint, not named. Verified by grep and inspection.
- [ ] AC3 — No app touches the latch or the topology code. `git diff` shows no change under `sdk/input/`, `sdk/ui/`, `kernel/`, `boards/` or `tools/duneos-bspgen.py`, except the header comment in `sdk/input/include/duneos/input.h`. `DUNEOS_ABI_VERSION` and `INPUT_TOPOLOGY_VERSION` are unchanged. Verified by `git diff --stat` against the base.
- [ ] AC4 — `apps/user/g_shell/duneos.yaml` declares `requires: {keyboard: true}`, and `apps/system/bin/input/duneos.yaml` has no `requires:`. `python3 -m pytest tools/dbt/tests/test_requires_keyboard.py -q` passes, and it asserts the following from the git index:
  - g_shell declares the marker;
  - `requires.unmet()` flags g_shell on `lilygo-t-embed-cc1101` and not on `m5stack-cardputer`;
  - the existing snake/tetris assertions are unchanged.
- [ ] AC5 — Docs:
  - `sdk/input/include/duneos/input.h` lists exactly these remaining direct readers of `/dev/input/event0`, each with its reason: bin/input (raw diagnostic, by design), g_shell (free-text entry, keyboard-only by design, REQ-02 marker), i2cscope (INPUT-03b), and snake/tetris through `sdk/game` (INPUT-03c).
  - `git grep -n -i -E 'six (apps|unmigrated|raw)'` returns no hit in `CLAUDE.md`, `docs/adr/README.md` or `sdk/`. ADR 042's original body may keep its historical wording only if the new amendment states the current list.
  - `docs/adr/042-input-intents-in-the-sdk.md` ends with an amendment dated in this cycle and titled INPUT-03. It records the app-by-app ruling, the Q2/Q3/Q7 decisions, and the PO override of the 2-D decision, scheduled as INPUT-03c.
- [ ] AC6 — `ROADMAP.md` Phase 24.14 has an INPUT-03 bullet after INPUT-02, with sub-items 03a, 03b and 03c. 03a records:
  - the `.text`/`.rodata`/`.data`/`.bss` delta of files, drview and radar against the base commit, from the ELF section headers (`xtensa-esp32s3-elf-size -A`) of a T-Embed build;
  - AC9-AC11 as open post-merge board checks (LEG-37).
- [ ] AC7 — `python tools/dbt.py buildall` builds files, drview, radar and g_shell for `m5stack-cardputer` and `lilygo-t-embed-cc1101` with no new warning. `python tools/dbt.py system check --profile t-embed-default` exits 0 and prints the keyboard warning for g_shell. `--profile cardputer-contest` exits 0 with no keyboard warning. `idf.py build` is unaffected, because nothing in the kernel changes.
- [ ] AC8 — `make -C tests/host test`, `python3 -m pytest tools/dbt/tests -q` and `python3 tools/dbt.py test` all pass after the change is committed. Commit before you measure.
- [ ] AC9 — Post-merge, T-Embed (LEG-37):
  - files: one notch moves the selection by one row. A press enters a directory or opens a file. In view mode the wheel scrolls and BACK returns to the list. BACK in browse mode behaves as Q2 decides.
  - drview: the wheel moves the carousel, a press opens full view, BACK returns, and BACK in the gallery quits.
  - radar: the wheel cycles the zoom and BACK quits. The demo toggle behaves as Q3 decides.
  - In all three apps, after a double-click of the knob (latch toggled), the wheel still does the same thing (Q7), and a hold of 600 ms or more triggers nothing.
  - No reboot, watchdog or stack-watchpoint report.
- [ ] AC10 — Post-merge, CardPuter: every key in Context fact 4 has the same effect as on the base commit, in all three apps. Hints read the same words as before ("Enter", "Esc", "Left", "Up"/"Down"). The only difference allowed is the one addition settled by Q3.
- [ ] AC11 — Post-merge, T-Embed launcher: g_shell shows the REQ-02 marker and the "needs a keyboard" prompt. Confirming still launches it. files and drview show no marker.

## Out of scope

- i2cscope (INPUT-03b). snake, tetris and `sdk/game` (INPUT-03c), including their `requires:` markers and the REQ-02 tests that pin those markers.
- Any change to `sdk/input/libinput.c`: no double-click intent, no latch change, no REPEAT emission from `btn_gpio`.
- Any change to `sdk/ui/*`, the kernel, `abi.h` or `input_ioctl.h`. No board.yaml edits and no bspgen-generated files.
- The stale gfx_demo comment at `profiles/t-embed-gfx/profile.yaml:32`. That file belongs to INPUT-03c; it is noted there.
- A vkbd-driven g_shell.

## Risks

- **CardPuter regression through the intent mapping.** Keyboard LEFT arrives as ALT_PREV, and `ui_list_intent` would treat it as "move up". files' Left = parent and drview's Left = back must be handled before the widget sees the intent, or the CardPuter silently changes. Only AC10 catches this.
- **The ALT latch makes a wheel app look frozen or misbehave.** radar ignoring ALT would freeze its zoom after an accidental double-click. files mapping ALT_PREV/ALT_NEXT to parent/enter would make a latched wheel walk the directory tree. That is why Q7 and AC9 exist.
- **Exec pool.** libinput adds roughly 1.1 KiB per app (launcher and waves numbers in ROADMAP INPUT-02). With `ld -r`, the app pays for `duneos_input_intent_label` even if unused. Three more resident-capable apps share the 64 KiB exec pool, so AC6 records the deltas.
- **Release-timed VALIDATE on the T-Embed.** Opening a file happens when the knob is released, not when it is pressed. This is expected (ADR 042 amendment), but it can read as lag during AC9.
- **LEG-37.** Each app's call depth and link change, and the board runs are after merge by PO waiver. The end-of-stack watchpoint is the safety net.
- **radar's select() loop** has to select on `duneos_input_fd()` and translate there. A blocking `duneos_input_read` call would stall the scope tick.

## Open questions

- Q1 — Split and order: 03a (these browsing apps), then 03b (i2cscope), then 03c (games). The alternative is games first, since they are the PO's headline.
  Default: a → b → c. 03a is lowest risk and sets the doc structure; 03c needs PO answers on the libinput conflicts listed in Context first.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — files BACK on a board without a keyboard. Options:
  - (a) BACK goes to the parent directory, and quits when the current directory is `/`. Applies only when the topology has no keyboard; CardPuter Esc still quits from anywhere.
  - (b) BACK quits everywhere, and the parent directory is reached through a MENU action menu.
  - (c) A ".." row on every board.
  Default: (a). It needs no extra widget, it is the usual pattern on a wheel device, and it leaves the CardPuter alone. (c) would change the CardPuter list.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — radar demo toggle on the T-Embed. Options:
  - (a) VALIDATE toggles on every board. The CardPuter gains Enter as a second key for it, alongside `d`.
  - (b) VALIDATE toggles only without a keyboard.
  - (c) A one-item MENU action menu.
  Default: (a). The change is purely additive (Enter does nothing in radar today) and avoids topology branches and the ~1.4 KiB action menu.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — bin/input marker. Default: no marker. It already works on the T-Embed: it prints wheel events and the side key's KEY_ESC ends it. It is ruled "raw by design" in `input.h` and ADR 042.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — g_shell. Default: keyboard-only with `requires: {keyboard: true}`. Line editing plus Tab completion and history through a vkbd is not a sensible wheel interaction, as the PO's own example says.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — The "t-embed board-session steps" named in the need are not in the tracked tree. I searched; the only reference is a mention in `specs/SPEC-st7789-01-warnings.md:51`.
  Default: AC9-AC11 are recorded in the ROADMAP INPUT-03a item and in the PR body, and the session script outside the repo is updated by whoever owns it.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q7 — The ALT latch in these three apps, none of which has a second axis. Default: in each of them the wheel keeps its primary function whether or not the latch is set. A latched wheel never means parent, enter or back.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
