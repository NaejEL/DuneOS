# SPEC — SETTINGS-07: input preferences (encoder invert, long-press duration)

Status: APPROVED
Blocking questions: none
Files scope: sdk/input/libinput.c, sdk/input/libinput_fd.c, sdk/input/include/duneos/input.h, apps/user/settings/settings.c, apps/user/settings/settings_model.c, apps/user/settings/settings_model.h, apps/user/settings/duneos.yaml, apps/user/tvbgone/duneos.yaml, tests/host/test_input_prefs.c, tests/host/test_input_intent.c, tests/host/test_settings_model.c, tests/host/Makefile, tools/dbt/tests/test_input_pref_readers_need_fs_read.py, .github/workflows/ci.yml, docs/adr/042-input-intents-in-the-sdk.md, docs/adr/054-persisted-system-preferences.md, docs/dev/sdk/input-intents.md, docs/dev/the-sdk.md, docs/user/the-launcher.md, ROADMAP.md, CHANGELOG.md, specs/SPEC-settings-07-input-prefs.md
Depends on: SETTINGS-02 (prefs API, ADR 054, merged), SETTINGS-01 (Settings app), INPUT-02/ADR 042 (intent translation, `intent_long`/`long_ms`)
Priority: 6
Delivered when: the board runs are recorded in ROADMAP §6 "Pending board runs" (LEG-37). On the T-Embed: (a) Settings → wheel inverted, then reopen launcher: one detent the other way moves one item in the opposite direction from before, and waves' latched pan flips too; (b) hold time set to 1000 ms: a 700 ms knob hold validates and a ≥1000 ms hold opens the action menu in wifi; set to 400 ms: a 500 ms hold opens the menu; (c) both choices survive a reboot; (d) "board default" restores today's behaviour (600 ms, wiring direction). On the CardPuter: the Input panel offers no editable row, navigation is unchanged in launcher/settings/files, and no new `klog` deny line appears at any libinput app's start.
Verified: factory-run-20261215-055607

## Context

- `sdk/input/libinput.c` is the pure translation core (ADR 042): topology + state + event → intents. No fd, no allocation. It is host-compiled by `tests/host/test_input_intent.c` and `test_game_intents.c`. `sdk/input/libinput_fd.c` `duneos_input_open()` opens `/dev/input/event0`, copies `input_topology_t` through `ioctl(INPUT_GET_TOPOLOGY)`, and is the only reader of the topology. 18 apps plus `sdk/game/libgame.c` (snake, tetris) call it. Its manifest `sources:` list it in 20 apps.
- **Encoder direction today is a board fact.** `boards/*/board.yaml` `encoder.reversed:` is turned into swapped `intent_neg`/`intent_pos` by `tools/dbt/input_map.py:186-194`. bspgen writes the result into `board_config.h`, and the topology reports it. `translate_rel()` (`libinput.c:244`) emits `intent_pos` for a positive delta and `intent_neg` for a negative one. The ALT latch rewrites both to their ALT pair. Nothing at runtime can flip it. The T-Embed leaves `reversed` commented out (`board.yaml:269-273`).
- **`long_ms` already exists, per key, in the topology** (`input_key_map_t.long_ms`, `input_ioctl.h:142`). The T-Embed knob declares `intent_long: MENU`, `long_ms: 600` (`board.yaml:258-259`). `translate_key()` takes the held-key path only when `intent_long != NONE && long_ms > 0` (`libinput.c:223`). `translate_held_key()` compares the hold to `km->long_ms` on REPEAT and on RELEASE. `btn_gpio` injects no REPEAT, so in practice it resolves at release (ADR 042 amendment). The CardPuter declares no `intent_long` and no axis.
- **Prefs API** (SETTINGS-02, ADR 054): `duneos_pref_get(key, out, outsz)` / `duneos_pref_set(key, value)` in libdune (`libdune/src/libdune_prefs.c`), linked by every app. The file `/data/settings/prefs` holds `key: value` lines. Keys are `[a-z0-9_.]{1,31}` and values are ≤63 B. An empty value is accepted by `set` and returned as `""` by `get`. `get` takes one transient 1 KiB heap block and `stat`s `/data` through `duneos_data_path_lookup()`. It returns `-ENODEV` without `/data` and `-ENOENT` for an absent key. Reading needs FS_READ (ADR 047, call-time). A refused `stat`/`open` returns `EACCES` and writes one `klog_w` deny line. Saving needs FS_WRITE, which `tools/dbt/tests/test_pref_writers_need_fs_write.py` gates. ADR 054: "SETTINGS-04, 07 and 08 add keys to the same file". `test_no_app_reaches_the_prefs_file_or_the_theme_pref` forbids any app from naming `/data/settings` directly.
- **Permissions of libinput consumers:** every app listing `$SDK/input/libinput_fd.c` declares FS_READ (bit 32) except `apps/user/tvbgone` (`permissions: 769`, GPIO|INPUT|FB; its comment says "no SD read, so no FS_READ").
- **Settings app** (`apps/user/settings/`): the Input panel (`fill_input`, `settings.c:296`) is read-only: keyboard yes/no, button and wheel counts, and one label per intent. The Theme panel is the model for an editable choice list. It moves with PREV/NEXT, saves with VALIDATE, and reports the result with `sm_save_status()` ("Saved", "Not saved: no /data"). Settings has FS_READ|FS_WRITE and `heap_size: 8192`. ADR 054 keeps its `.bss` at ≤1024 B. Its sizes are recorded in ROADMAP §4sexies.
- No libinput consumer reads `duneos_intent_t.value` today. Only `libinput.c` writes it.

## Scope

1. Two persisted preferences, read through `duneos_pref_get` (ADR 054). Default key names are set in Q1:
   - **encoder invert**: when set, every declared axis drives its intent pair the other way from what the board topology says. Keyboards and buttons are unaffected.
   - **long-press duration**: when set, it replaces `long_ms` for every topology key that already declares an `intent_long` (`intent_long != NONE && long_ms > 0`). It never gives a long intent to a key that has none.
2. **Absent pref = today's behaviour.** An absent pref, an empty value, `-ENODEV` (no `/data`), `-EACCES`, `-ENOMEM` or any malformed or out-of-range value leaves the board topology value in force. No error reaches the app, and `duneos_input_open()`'s return contract is unchanged.
3. The pure core stays pure. Applying the two pref values to a topology is pure, host-testable code in `libinput.c`, declared in `<duneos/input.h>`. Reading the prefs happens in `libinput_fd.c` `duneos_input_open()`, so every app that opens input through libinput (directly or through `sdk/game`) gets the prefs with no source edit.
4. Settings → Input becomes editable on a board that has something to edit. It offers a wheel-direction choice when the topology declares at least one axis, and a hold-time choice when at least one key declares `intent_long`. A save reports its result through the existing status vocabulary. When the board has neither (CardPuter), the panel stays exactly as today.
5. Every app that links `libinput_fd.c` declares FS_READ, enforced by a pytest gate. `tvbgone` gains the bit.
6. Host tests for the translation under both settings, and for Settings' pure half.
7. Docs, ADR amendment, ROADMAP, CHANGELOG and the CI pytest floor, in the same change.

## Acceptance criteria

- [ ] AC1 — **Defaults unchanged.** `tests/host/test_input_intent.c` and `tests/host/test_game_intents.c` pass with no edit to their existing assertions (`git diff main -- tests/host/test_game_intents.c` is empty, and any `test_input_intent.c` diff only adds cases). `make -C tests/host test` exits 0.
- [ ] AC2 — **New host suite** `tests/host/test_input_prefs.c`, listed in `TESTS` of `tests/host/Makefile`, built from the SHIPPED `sdk/input/libinput.c` with the same `-Wall -Wextra -Werror` flags and no fd or libdune source, passes under `make -C tests/host test`. It contains at least the cases of AC3–AC7, each named after its behaviour.
- [ ] AC3 — **Invert, primary axis.** Use a T-Embed-like topology (one REL_WHEEL axis, neg=PREV, pos=NEXT, `counts_per_step` 1) with invert applied. Delta +1 yields exactly one PREV and delta −1 yields exactly one NEXT. With the ALT latch set by a VALIDATE double-click, +1 yields ALT_PREV. Without the pref, the same events give NEXT / PREV / ALT_NEXT.
- [ ] AC4 — **Invert is relative to the board.** On a topology already reversed by the board (neg=NEXT, pos=PREV), invert gives +1 → NEXT. On a keyboard topology (`INPUT_TOPO_KEYBOARD`, `n_axes` 0), invert changes nothing: KEY_UP → PREV and KEY_DOWN → NEXT.
- [ ] AC5 — **Hold duration.** Use a topology whose knob declares intent VALIDATE, intent_long MENU, long_ms 600.
  - With hold = 1000: PRESS t=0 / RELEASE t=700 → VALIDATE. RELEASE t=1000 → MENU. PRESS t=0 / REPEAT t=1000 → MENU, then RELEASE → nothing.
  - With hold = 400: RELEASE t=500 → MENU.
  - The double-click latch rule (ADR 042: a long press neither completes nor anchors a double-click) holds under the new threshold.
  - A key with `intent_long` NONE still fires on press and never yields MENU with the pref set.
- [ ] AC6 — **Rejected values fall back.** Each of these leaves the topology byte-identical to the board's (`memcmp` against an untouched copy):
  - long-press values `""`, `"abc"`, `"-5"`, `"600ms"`, a value below the lower bound and one above the upper bound of Q4;
  - invert values other than the "on" token of Q1.
- [ ] AC7 — **Labels unaffected.** `duneos_input_intent_label()` returns the same strings ("Turn", "Hold", "Press", "Back") for the T-Embed-like topology with and without both prefs applied.
- [ ] AC8 — **Prefs read on open.** `duneos_input_open()` in `sdk/input/libinput_fd.c` calls `duneos_pref_get` for the two keys of Q1 and applies them through the AC3–AC6 code path. Verified by inspection of the shipped file: `grep -n duneos_pref_get sdk/input/libinput_fd.c` shows the two key literals. A non-zero return of `duneos_pref_get` leaves the topology as the ioctl returned it, and `duneos_input_open()` still returns 0. `sdk/input/libinput.c` still contains no `open(`, `read(`, `malloc(` or `duneos_pref_` call (`grep` returns nothing).
- [ ] AC9 — **FS_READ gate.** New `tools/dbt/tests/test_input_pref_readers_need_fs_read.py` reads the git index (never the working tree). It fails for any `apps/**/duneos.yaml` whose `sources:` list `libinput_fd.c` without bit 32 in `permissions`, and it proves it can fail with a `tmp_path` app that lacks the bit. It also asserts the scan saw at least `apps/user/settings` and `apps/user/tvbgone`. `python3 -m pytest tools/dbt/tests/test_input_pref_readers_need_fs_read.py` passes.
- [ ] AC10 — `apps/user/tvbgone/duneos.yaml` declares `permissions: 801` (GPIO|FS_READ|INPUT|FB), and its comment states that the bit is for the input prefs.
- [ ] AC11 — **Settings pure half.** `apps/user/settings/settings_model.{c,h}` provide the hold-time choice list, the invert choice list, the mapping from a stored pref string to a selected row (unknown or empty → "board default" row) and the row text. These are covered by new cases in `tests/host/test_settings_model.c` that pass under `make -C tests/host test`.
- [ ] AC12 — **Settings behaviour**, verifiable by reading `settings.c`:
  - The Input panel offers the wheel-direction choice only when `topo.n_axes > 0`, and the hold-time choice only when a key has `intent_long != INPUT_INTENT_NONE && long_ms > 0`. With neither, the panel content equals today's.
  - A save calls `duneos_pref_set` with the Q1 key and reports through `sm_save_status()`.
  - On success, Settings applies the new value to its own open input session (Q6).
  - The "board default" choice is stored as defined in Q5, and the row shows the board's own `long_ms` value.
  - `tools/dbt/tests/test_pref_writers_need_fs_write.py` still passes (Settings already has FS_WRITE).
- [ ] AC13 — **Build.** `python3 tools/dbt.py buildall` passes on the T-Embed with no new warning, symcheck included. Settings and tvbgone also build for the CardPuter (in-process `build_single()` as in SETTINGS-02, or `buildall` with that board selected) with no warning, tvbgone being skipped there by its `ir` capability. No file under `kernel/`, `arch/`, `main/`, `boards/` or `tools/duneos-bspgen.py` changes, and `DUNEOS_ABI_VERSION`, `input_topology_t` and `INPUT_TOPOLOGY_VERSION` are unchanged (`git diff main -- kernel/ arch/ main/ boards/` is empty).
- [ ] AC14 — **Sizes.** ROADMAP §4sexies SETTINGS-07 records `.text`+`.literal`, `.rodata`, `.data` and `.bss` for `settings` and `launcher` on both boards, using the SETTINGS-02 convention. Settings' `.bss` is ≤ 1024 B.
- [ ] AC15 — **Gates.** `python3 tools/dbt.py test` passes after the Builder's commit, since the tests read the git index.
  - The LEG-17 row of `ROADMAP.md` states the new host-suite count, so `tools/dbt/tests/test_gates_cover.py` passes.
  - `FLOOR` in `.github/workflows/ci.yml` is raised by exactly the number of always-running pytest tests added, with one comment line in the existing style.
- [ ] AC16 — **Docs.** These files name the two keys, their values and the fallback rule:
  - `docs/dev/sdk/input-intents.md`;
  - `docs/dev/the-sdk.md` (Preferences bullet);
  - a dated SETTINGS-07 amendment to `docs/adr/042-input-intents-in-the-sdk.md`, recording invert relative to `reversed`, the long-press override on existing long keys only, and the FS_READ requirement for libinput consumers;
  - `docs/adr/054-persisted-system-preferences.md`, whose Consequences list the keys SETTINGS-07 added;
  - `docs/user/the-launcher.md`, which tells the user where to change wheel direction and hold time in Settings and that apps pick the change up at their next start.

  `CHANGELOG.md` `[Unreleased]` has a SETTINGS-07 entry. ROADMAP §4sexies marks SETTINGS-07 `[~]` (code and host gates done, board runs open), and §6 "Pending board runs" lists the runs of *Delivered when*.

## Out of scope

- Any kernel, HAL, driver, `board.yaml` or bspgen change. `encoder.reversed`, `long_ms` in `board.yaml` and the generated `board_config.h` stay the board defaults. Generated files are never hand-edited.
- `DUNEOS_ABI_VERSION`, `input_topology_t`, `INPUT_TOPOLOGY_VERSION`, the export table.
- Keyboard remapping, key repeat rate, `counts_per_step`/acceleration as prefs, and the double-click window (`INPUT_DOUBLECLICK_MS`).
- Making MENU fire at the threshold instead of release (needs REPEAT from `btn_gpio`, an existing roadmap follow-up).
- Raw readers (`bin/input`, `g_shell`): they bypass libinput by design and do not see the prefs.
- A `duneos_pref_unset`/delete API; any change to `libdune_prefs.c`.
- Live propagation to apps already running (same rule as the theme, ADR 054).

## Risks

- **Heap at open.** Each `duneos_pref_get` takes a transient 1 KiB block. Two reads at `duneos_input_open()` in apps with `heap_size: 4096` (i2cscope, ir_read, nfc_read, subghz_scan, tone, test_requires_psram) may fail with `-ENOMEM` or fragment a small pool if called after other allocations. The fallback (AC8) keeps behaviour, but a silent fallback hides the pref. Q7's skip on keyboard boards reduces exposure on the CardPuter (no PSRAM).
- **Size.** Every libinput app now links `libdune_prefs.o` + `libdune_data.o` (plus the `duneos_fs_info` import). Expect roughly +1 KiB `.text` per app, recorded by AC14 for two of them.
- **Permission deny noise.** Any libinput app lacking FS_READ gets `EACCES` plus a `klog_w` deny line at every start. tvbgone is the only one today, and AC9 prevents a new one.
- **Usability trap.** A very short hold time turns ordinary slow clicks into MENU, so VALIDATE becomes hard to reach on the T-Embed and the user may be unable to navigate back to Settings. The bounds (Q4) and the board-default row are the mitigation, and the low bound must be checked on the board.
- **Semantics confusion.** "Invert" is relative to the board's `reversed` (Q2). Docs must say so, or a board that later sets `reversed: true` silently flips users' saved choice.
- **LEG-37.** A new LittleFS `stat`/`open` path runs at every app's start inside the app's own task stack. It is app-side, not the `main_task` stack, but it adds call depth on a path reaching `lfs_bd_crc`, so the board runs are mandatory before `main` (*Delivered when*).
- **Index-reading tests.** AC9 and `test_gates_cover.py` read the git index. The Builder commits before running the gates.

## Open questions

- Q1 — Key names and value grammar. Options: (a) `input.encoder_invert` with `1`/`0` and `input.long_ms` with decimal ms; (b) `input.invert` / `input.hold_ms`; (c) `yes`/`no` tokens.
  Default: (a). Keys `input.encoder_invert` (exactly `1` = inverted, anything else = board direction) and `input.long_ms` (decimal milliseconds, digits only). They fit ADR 054's `[a-z0-9_.]` grammar and keep the topology's own field name.
  Answer: (a). Keys `input.encoder_invert` (exactly `1` = inverted, anything else = board direction) and `input.long_ms` (decimal milliseconds, digits only). They fit ADR 054's `[a-z0-9_.]` grammar and keep the topology's own field name. (default applied automatically)
- Q2 — Is invert absolute or relative to the board's `reversed`? Options: (a) relative (XOR with the board polarity); (b) absolute ("clockwise = next").
  Default: (a). libinput cannot know physical rotation, only the topology. `reversed` is the board's chosen default, and the pref flips it.
  Answer: (a). libinput cannot know physical rotation, only the topology. `reversed` is the board's chosen default, and the pref flips it. (default applied automatically)
- Q3 — Should invert also negate `duneos_intent_t.value` (the raw delta)?
  Default: no. The header documents `value` as the raw signed delta, a board `reversed: true` does not negate it today, and no consumer reads it.
  Answer: no. The header documents `value` as the raw signed delta, a board `reversed: true` does not negate it today, and no consumer reads it. (default applied automatically)
- Q4 — Accepted range for `input.long_ms` and the choices Settings offers.
  Default: accept 300–2000 ms inclusive and ignore anything else (no clamping, AC6). Settings offers "board default", 400, 600, 800, 1000, 1500 ms. 300 keeps a deliberate click distinguishable, and 2000 stays well under any watchdog concern since the resolution is event-timed.
  Answer: accept 300–2000 ms inclusive and ignore anything else (no clamping, AC6). Settings offers "board default", 400, 600, 800, 1000, 1500 ms. 300 keeps a deliberate click distinguishable, and 2000 stays well under any watchdog concern since the resolution is event-timed. (default applied automatically)
- Q5 — How "board default" is stored, given there is no `duneos_pref_unset`. Options: (a) write an empty value; (b) write the board's current value; (c) add an unset API to libdune.
  Default: (a). `duneos_pref_set(key, "")` is valid today, and an empty value is "absent" per Scope 2. (b) would pin a value that a future board change should move, and (c) widens libdune for one caller.
  Answer: (a). `duneos_pref_set(key, "")` is valid today, and an empty value is "absent" per Scope 2. (b) would pin a value that a future board change should move, and (c) widens libdune for one caller. (default applied automatically)
- Q6 — Does Settings apply a saved input pref to its own session immediately?
  Default: yes. Settings re-applies the value to its open `duneos_input_t` (from the board topology, not cumulatively), so the user feels the change where they made it. Other apps pick it up at their next `duneos_input_open()`, the same as the theme (ADR 054).
  Answer: yes. Settings re-applies the value to its open `duneos_input_t` (from the board topology, not cumulatively), so the user feels the change where they made it. Other apps pick it up at their next `duneos_input_open()`, the same as the theme (ADR 054). (default applied automatically)
- Q7 — Should `duneos_input_open()` skip the pref reads when the topology has nothing they affect (no axis, no long-capable key, e.g. the CardPuter)?
  Default: yes. Each read is skipped when its target is absent, which saves two file reads and two transient 1 KiB blocks per app start on the no-PSRAM board. Behaviour is identical because the pref would have no effect.
  Answer: yes. Each read is skipped when its target is absent, which saves two file reads and two transient 1 KiB blocks per app start on the no-PSRAM board. Behaviour is identical because the pref would have no effect. (default applied automatically)
- Q8 — tvbgone: add FS_READ, or let libinput skip reading prefs for apps without it?
  Default: add FS_READ to tvbgone (AC10) and gate every `libinput_fd.c` consumer with AC9. An app cannot cheaply learn its own permission bits, and a skip would make tvbgone the only app that ignores the user's choice.
  Answer: add FS_READ to tvbgone (AC10) and gate every `libinput_fd.c` consumer with AC9. An app cannot cheaply learn its own permission bits, and a skip would make tvbgone the only app that ignores the user's choice. (default applied automatically)
- Q9 — Should the input prefs apply to every declared axis or only the primary?
  Default: every declared axis (all are `REL_WHEEL` today, and only one board declares any). One switch per board matches "encoder direction" in the need.
  Answer: every declared axis (all are `REL_WHEEL` today, and only one board declares any). One switch per board matches "encoder direction" in the need. (default applied automatically)
- Q10 — Should the T-Embed `board.yaml` comment on `reversed` mention the new pref?
  Default: no. `boards/` is out of scope for this cycle, and the explanation goes in the user and dev docs.
  Answer: no. `boards/` is out of scope for this cycle, and the explanation goes in the user and dev docs. (default applied automatically)
