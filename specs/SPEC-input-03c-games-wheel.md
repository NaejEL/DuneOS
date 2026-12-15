Status: DELIVERED
Blocking questions: none
Files scope: apps/user/snake/**, apps/user/tetris/**, sdk/game/**, sdk/input/libinput.c, sdk/input/include/duneos/input.h, tests/host/Makefile, tests/host/test_input_intent.c, tests/host/test_game_intents.c, tools/dbt/tests/test_requires_keyboard.py, profiles/t-embed-gfx/profile.yaml, docs/adr/042-input-intents-in-the-sdk.md, docs/adr/README.md, CLAUDE.md, ROADMAP.md, specs/SPEC-input-03c-games-wheel.md, .github/workflows/ci.yml
Depends on: SPEC-input-03a-browsing-apps-intents
Priority: 2

# SPEC — INPUT-03c: snake and tetris play on the T-Embed wheel; keyboard play unchanged
## Context

I read the code from the read-only worktree at `1b62114` (INPUT-03a merged). The rgkb index reports itself fresh, but it describes the main checkout, so I did not rely on it. No rgkb note covers input or games.

**Current input path of the games.**
- `sdk/game/libgame.c:19` opens `/dev/input/event0` raw.
- `game_wait` (`libgame.c:42-70`) returns `GAME_KEY` with a raw `uint16_t` code for every key PRESS or REPEAT. It silently drops `INPUT_EV_REL`, so the wheel does nothing today.
- `game_over` (`libgame.c:87-97`) prints `"score %d   any key"` and returns the code of the next key press.
- snake and tetris are the only users of libgame. A grep of the tree finds no other caller of `game_wait`, `game_over` or `<duneos/game.h>`.

**Today's CardPuter bindings**, which must not change:
- snake (`snake.c:131-151`): Up, Down, Left and Right set an absolute heading. A reversal is refused against the *current* heading (`set_dir`, `snake.c:109-113`). Esc quits. On game over, Esc quits and any other key restarts. There is no pause.
- tetris (`tetris.c:168-194`): Left/Right move, Up rotates, Down soft-drops (auto-repeat while held, because `game_wait` passes REPEAT), Esc quits. Game over works as in snake. There is no hard drop and no pause.

**What the T-Embed produces** (`boards/lilygo-t-embed-cc1101/board.yaml:199-226`):
- The wheel is `axis: primary`, one detent = one `REL_WHEEL` of ±1. Positive is clockwise per the HAL (`arch/xtensa_esp32s3/hal/hal_encoder.c:26`), and `reversed` is not set. So clockwise = NEXT and counter-clockwise = PREV, or the ALT pair while the latch is set.
- Knob press = VALIDATE. It resolves on release because the key has `intent_long`.
- Knob hold of 600 ms or more = MENU, emitted on release (`btn_gpio` injects no REPEAT, ROADMAP follow-up).
- Side key = BACK. Its derived code is KEY_ESC, which is why the side key already quits both games today.

**The four libinput conflicts that 03a recorded for this cycle** (ADR 042 INPUT-03 amendment):
1. **The double-click latch.** `validate_toggles_latch` (`sdk/input/libinput.c:154-166`) swallows the second of two VALIDATE presses less than 400 ms apart (press to press) on any board with an axis, and flips `alt_latched`. The first click still emits VALIDATE. A "double-click" action is therefore unreachable. Worse, in tetris two quick rotate clicks would rotate only once and would latch the wheel onto ALT_PREV/ALT_NEXT.
2. **MENU is release-timed.** A hard drop on hold fires when the knob is let go, not at 600 ms.
3. **Keyboard arrows and the wheel arrive as the same intents.** Keyboard Up/Down = PREV/NEXT and Left/Right = ALT_PREV/ALT_NEXT (`libinput.c:21-24`). The wheel = PREV/NEXT. Absolute steering (keyboard) and relative steering (wheel) can only be told apart through `duneos_input_has_keyboard(topo)`.
4. **New features.** snake gains pause; tetris gains hard drop and pause.

**Other anchors.**
- `tools/dbt/tests/test_requires_keyboard.py:180-203` pins `requires: {keyboard: true}` on snake/tetris through `KEYBOARD_APPS` (7 test cases).
- Both manifests carry the marker and its comment (`apps/user/snake/duneos.yaml`, `apps/user/tetris/duneos.yaml`).
- `profiles/t-embed-gfx/profile.yaml:31-36` has a comment with two stale claims: gfx_demo "still reads raw key codes" (its source reads no input; 03a deferred this fix to 03c), and snake/tetris "cannot" be steered by a rotary.
- Stale "pending 03c" wording also sits at `sdk/input/include/duneos/input.h:25-28`, at `CLAUDE.md:229` (the Phase 24.14 row) and at `docs/adr/README.md:51`. ROADMAP line 390 says "`snake`/`tetris` leave the t-embed profile", which contradicts the profile, where both still ship.
- Both games declare `heap_size` (8192 and 20480), so they run spawned and file-scope state is legal (03a fact 6). `duneos_input_t` embeds an `input_topology_t` (12 keys + 2 axes), which is a few hundred bytes of `.bss`.
- CI's pytest count floor is `FLOOR=978` (`.github/workflows/ci.yml:72`).

**The PO override.** ADR 042's Decision says "2-D continuous control (`snake`, `tetris`, `sdk/game`) is not expressible here and keeps raw codes". The PO reverses this for these two games, and ADR 042 is amended.

## Scope

1. **`sdk/game` reads intents through `<duneos/input.h>`** (`libinput.c` + `libinput_fd.c`) instead of `/dev/input/event0`.
   - `game_wait` delivers translated intents, one per call. Intents from one event that did not fit are delivered on the next calls before any new read, so a fast spin of N notches yields N actions (bounded by `INPUT_INTENT_BATCH_MAX`).
   - `game_over` resolves its choice from intents.
   - `game_t` exposes what an app needs to branch: the topology, or `duneos_input_has_keyboard`.
2. **Mappings.** "Keyboard board" means `duneos_input_has_keyboard(topo)` is true. "Wheel board" means it is false.

   | | Keyboard board (CardPuter) | Wheel board (T-Embed) |
   | --- | --- | --- |
   | **tetris** PREV | rotate (Up) | move left |
   | **tetris** NEXT | soft drop (Down, repeats while held) | move right |
   | **tetris** ALT_PREV / ALT_NEXT | move left / right | move left / right (Q4) |
   | **tetris** VALIDATE | rotate (Enter, additive) | rotate |
   | **tetris** MENU | not produced | hard drop: piece falls to its rest row and locks immediately |
   | **tetris** BACK | quit (Esc) | pause (Q3) |
   | **snake** PREV/NEXT/ALT_PREV/ALT_NEXT | absolute Up/Down/Left/Right | relative: NEXT/ALT_NEXT = turn right (clockwise), PREV/ALT_PREV = turn left (Q5) |
   | **snake** VALIDATE | toggle pause (Enter, additive) | toggle pause |
   | **snake** MENU | not produced | toggle pause (Q6) |
   | **snake** BACK | quit (Esc) | pause (Q3) |

3. **Pause state, both games.**
   - The world does not advance and the wheel is ignored.
   - VALIDATE resumes. BACK quits.
   - On a keyboard board, Esc quits from play or from pause, and Enter resumes.
   - A pause overlay names its controls through `duneos_input_intent_label()`.
   - On resume the screen is fully repainted.
4. **Game-over screen.**
   - Keyboard board: text and behaviour as today. Esc quits; any other key that translates to an intent restarts (Q8).
   - Wheel board: VALIDATE or MENU restarts, BACK quits, and the wheel is ignored. The hint names the controls through `duneos_input_intent_label()`, never a hard-coded key name.
5. **Minimal libinput change (Q1).** An app-settable opt-out from the double-click ALT latch, stored in `duneos_input_state_t`.
   - Zero (the default after `duneos_input_open`'s memset) keeps today's behaviour, so every other app is unchanged.
   - When set, every VALIDATE click is emitted and `alt_latched` never toggles.
   - Both games set it.
   - No `INPUT_TOPOLOGY_VERSION` or `DUNEOS_ABI_VERSION` change: the struct is app-owned and compiled per app, with no kernel involvement.
6. **Host-testable mapping.** The intent-to-action decision of each game, and snake's relative turn logic, live in pure code with no fd, ESP-IDF or FreeRTOS. A new `tests/host` target compiles that code with the host CC.
7. **The keyboard marker is dropped.** The `requires:` block and its comment are removed from both manifests, and the REQ-02 tests are updated to pin its absence.
8. **Docs.** `input.h` LIMITATION block, a new ADR 042 amendment, the ADR README row, the CLAUDE.md Phase 24.14 row, the `profiles/t-embed-gfx/profile.yaml` comment (including the stale gfx_demo claim), and the ROADMAP INPUT-03c item plus the stale line 390.

## Acceptance criteria

- [ ] **AC1 — No raw reads.** `grep -nE 'KEY_[A-Z]|/dev/input/event0|input_event_t' apps/user/snake/*.c apps/user/tetris/*.c sdk/game/*.c sdk/game/include/duneos/*.h` returns nothing. Both `duneos.yaml` files list `$SDK/input/libinput.c` and `$SDK/input/libinput_fd.c` under `sources:` and contain no `requires:` key. Verified by grep.
- [ ] **AC2 — No other libgame users.** `git grep -nE 'game_wait|game_over|duneos/game\.h' -- ':!specs'` lists only `sdk/game/**`, `apps/user/snake/**` and `apps/user/tetris/**`, so changing libgame's API breaks no other app. `<duneos/game.h>` documents the intent-based `game_wait`/`game_over` contract, including delivery of a multi-intent batch across successive calls. Verified by grep and inspection.
- [ ] **AC3 — Mapping host test.** `make -C tests/host test` builds and runs a new target `test_game_intents`, compiled `-Wall -Wextra -Werror` with no ESP-IDF include. It asserts every row of the Scope §2 table for a keyboard topology and for a T-Embed-like wheel topology (VALIDATE + `intent_long: MENU` + BACK + one primary axis). It also asserts these cases:
  - Snake, wheel board, heading right: NEXT gives heading down, PREV gives heading up, and four NEXT in a row (one per tick) return to heading right.
  - Snake, wheel board: two turns queued in one tick apply on two consecutive ticks, which is a U-turn (Q5). A third turn in the same tick is dropped.
  - Snake, keyboard board: a reversal against the current heading is refused exactly as `set_dir` does today.
  - In pause, PREV/NEXT/ALT_* produce no action, VALIDATE gives resume, and BACK gives quit.
  - Game over on a wheel board: PREV/NEXT give nothing, VALIDATE and MENU give restart, BACK gives quit.
- [ ] **AC4 — Latch opt-out host test.** `tests/host/test_input_intent.c` gains cases on the existing T-Embed topology:
  - with the opt-out set, two short knob clicks 100 ms apart yield two VALIDATE and `alt_latched` stays false;
  - with the opt-out set, a following wheel notch yields NEXT, not ALT_NEXT;
  - with the opt-out clear (zeroed state), the existing double-click tests pass unmodified.

  All existing `test_input_intent` cases pass unchanged. `git diff` against the base shows no change to `kernel/`, `boards/`, `tools/duneos-bspgen.py`, `sdk/ui/` or `input_ioctl.h`. `DUNEOS_ABI_VERSION` and `INPUT_TOPOLOGY_VERSION` are unchanged.
- [ ] **AC5 — REQ-02 tests.** `python3 -m pytest tools/dbt/tests/test_requires_keyboard.py -q` passes and asserts from the git index that:
  - snake and tetris manifests have no `requires` key;
  - `requires.unmet()` returns `[]` for both on `lilygo-t-embed-cc1101` and on `m5stack-cardputer`;
  - `profiles/t-embed-gfx/profile.yaml` still ships both in `apps_flash`;
  - the g_shell / bin/input assertions are unchanged.

  The collected test count of the file does not drop.
- [ ] **AC6 — Builds.** `python tools/dbt.py buildall` builds snake and tetris for `m5stack-cardputer` and for `lilygo-t-embed-cc1101` with no new warning. `python tools/dbt.py system check --profile t-embed-gfx` exits 0 and prints no keyboard warning for snake or tetris. `python tools/dbt.py system check --profile cardputer-contest` exits 0. No kernel source changes, so `idf.py build` is unaffected.
- [ ] **AC7 — Gates.** After the change is committed ("commit before you measure"), these pass: `make -C tests/host test`, `python3 -m pytest tools/dbt/tests -q` and `python3 tools/dbt.py test`. If the number of pytest tests that run changes, `FLOOR` in `.github/workflows/ci.yml` changes by exactly that net delta, with a one-line INPUT-03c note in the floor comment block.
- [ ] **AC8 — Docs.**
  - `sdk/input/include/duneos/input.h`'s LIMITATION block no longer lists snake/tetris as raw readers. Its "Migrated" line includes them through `sdk/game`, and it documents the latch opt-out next to `alt_latched`.
  - `docs/adr/042-input-intents-in-the-sdk.md` ends with a new amendment dated in this cycle and titled INPUT-03c. It records:
    - that the 2-D sentence of the Decision is superseded for snake/tetris;
    - the Scope §2 table;
    - the resolution of each of the four conflicts (the opt-out, MENU = hard drop accepted release-timed, the `has_keyboard` branch, pause via BACK and VALIDATE);
    - that topology and ABI versions are unchanged.
  - `docs/adr/README.md:51`, `CLAUDE.md`'s Phase 24.14 row and the `profiles/t-embed-gfx/profile.yaml` comment no longer say that snake/tetris need a keyboard or are pending, and the profile comment no longer says gfx_demo reads raw key codes.
  - `git grep -n -E "pending INPUT-03b/03c|snake/tetris pending|leave the t-embed profile"` returns no hit outside `specs/`.
- [ ] **AC9 — ROADMAP.** `ROADMAP.md`'s INPUT-03c item is marked code-done (`[~]`) with a one-paragraph summary and:
  - a table of `.text`/`.rodata`/`.data`/`.bss` deltas for snake and tetris against the base commit, from `xtensa-esp32s3-elf-size -A` on a T-Embed build. Any `.text` delta over +1 KiB is flagged, as done for wifi in INPUT-02;
  - AC10-AC12 as open post-merge board checks (LEG-37).

  `heap_size` is unchanged in both manifests, unless the size table shows the pool must grow, in which case the new value and the reason are recorded there.
- [ ] **AC10 — Post-merge, T-Embed (LEG-37). tetris:**
  - one notch moves the piece one column; clockwise is right;
  - a short knob press rotates, on release;
  - two quick presses rotate twice;
  - a hold of 600 ms or more hard-drops the piece on release;
  - the side key pauses, and in pause the press resumes and the side key quits;
  - after game over, the press restarts and the side key quits.

  **snake:**
  - a clockwise notch turns right relative to the heading, and counter-clockwise turns left;
  - two fast notches make a U-turn over two steps;
  - a press pauses and resumes;
  - the side key pauses, then quits.

  Both games: the launcher shows no keyboard marker for them, and there is no reboot, watchdog or stack-watchpoint report.
- [ ] **AC11 — Post-merge, CardPuter.** Every binding listed in Context ("Today's CardPuter bindings") behaves as on the base commit, including held Down soft-drop and the game-over screen text "any key". The only allowed differences are Enter = rotate in tetris and Enter = pause toggle in snake.
- [ ] **AC12 — Post-merge, T-Embed regression.** launcher, waves (the double-click still toggles zoom/pan) and files behave as before. This shows the latch opt-out did not leak into apps that do not set it.

## Out of scope

- Any change to kernel code, `abi.h`, `input_ioctl.h`, `boards/*/board.yaml`, bspgen or bspgen-generated files, and `btn_gpio`. MENU stays release-timed; the threshold-firing follow-up remains open in ROADMAP.
- Any libinput change beyond the latch opt-out: no double-click intent, no new intent kind, no change to `keyboard_intent()` or to the labels.
- Soft drop on a wheel board (Q2), a keyboard hard-drop key and a keyboard pause key for tetris (Q7).
- i2cscope (INPUT-03b), gfx_demo's code (only its stale profile comment is fixed), `sdk/ui/*`.
- Untracked `profiles/hw-te-*` session profiles.

## Risks

- **CardPuter regression.**
  - Keyboard Left/Right arrive as ALT_*, Up/Down as PREV/NEXT. A mapping that ignores the `has_keyboard` branch would turn Up into "move left" in tetris, or make snake relative on the CardPuter.
  - REPEAT must keep producing intents for held Down; `translate_key` passes REPEAT today.
  - Only AC3 (host) and AC11 (board) catch this.
- **Board with both keyboard and wheel.** The keyboard branch wins, so the wheel steers absolutely up/down in snake. This is acceptable and recorded in the ADR amendment.
- **Wheel direction.** Clockwise = NEXT depends on wiring. If AC10 shows inversion, the fix is the board's `reversed:` flag, not the app, and that flag also flips the launcher carousel. Record the finding rather than special-case it.
- **Release-timed controls.** Rotation and hard drop fire on knob release. A press shorter than 600 ms rotates; a longer one hard-drops and does not rotate. This feels laggier than a keyboard and is accepted.
- **The latch opt-out is a libinput behaviour change.** Every other app must keep zero-default semantics (AC4, AC12). An app that copies `duneos_input_t` without the memset would get undefined behaviour, but `duneos_input_open` already memsets.
- **Memory.** Each game links `libinput.c` + `libinput_fd.c` (about 1.1 KiB `.text` per app per INPUT-02) plus a `duneos_input_t` in `.bss` (topology included). tetris already runs close to its isolated pool (20480 B, launcher comment on the ~31.7 KiB block). The CardPuter has no PSRAM and 50-80 KiB of kernel heap, and app code shares the 64 KiB exec pool. AC9 records the delta.
- **LEG-37.** The call depth in `game_wait` grows by the translation frame, and board runs happen after merge by PO waiver. `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` is the safety net.
- **Batch delivery.** If leftover intents are dropped instead of delivered, a fast spin moves one column instead of N. AC3 / AC10 cover this.

## Open questions

- **Q1 — Double-click latch in the games.** Options:
  - (a) add an app opt-out to `duneos_input_state_t` (minimal, zero-default);
  - (b) no libinput change: the player spaces clicks by more than 400 ms, and the games treat ALT like primary so a latched wheel still plays;
  - (c) a full double-click intent.

  Default: (a). Under (b), a quick 180° rotation in tetris (two clicks) silently rotates once and latches the wheel; that is a core gameplay action, which justifies the one-field change. (c) still emits the first click as VALIDATE, so it would not free the gesture anyway, and it costs a new intent. ALT is still handled like primary (Q4) as a safety net.
- **Q2 — Soft drop on the wheel board.** The PO proposed it on double-click, which is unreachable. Options: (a) none, since gravity plus hard drop on hold cover descent; (b) wheel while latched; (c) MENU = soft drop and no hard drop.

  Default: (a). Keeps one meaning per control and needs no latch.
- **Q3 — Pause on a wheel board, and what BACK does.** Options:
  - (a) BACK in play pauses, BACK in pause quits, VALIDATE resumes, in both games;
  - (b) BACK quits directly as today; tetris has no pause.

  Default: (a). It gives tetris the pause the PO asked for without the double-click, protects against an accidental side-key quit, and is one rule for both games. The keyboard keeps Esc = quit immediately.
- **Q4 — ALT pair on a wheel board.** Default: ALT_PREV/ALT_NEXT have the same meaning as PREV/NEXT (move, or turn), so a wheel latched by another path still plays. With the Q1 opt-out it is not produced at all.
- **Q5 — Snake relative turns between ticks.** Options:
  - (a) a queue of up to 2 turns, each relative to the last queued heading, applied one per tick, with extra turns dropped;
  - (b) only the last turn counts, and a turn that would reverse the current heading is dropped.

  Default: (a). At 50-160 ms per tick, two fast notches must give a U-turn, as the keyboard's two quick arrows do over two ticks. The keyboard path stays (b)-like, exactly as today's `set_dir`.
- **Q6 — Snake MENU (knob held 600 ms or more).** Default: toggles pause, the same as VALIDATE. A slightly slow click should still do what the player meant, not nothing.
- **Q7 — New keyboard bindings** (hard drop, tetris pause). Default: none beyond Enter (tetris rotate, snake pause). "Keyboard play unchanged" rules out new keys, and Enter was unbound in both games, so it is purely additive (the radar Q3 precedent from 03a).
- **Q8 — Game-over "any key" on the keyboard.** Through intents, a key that libinput maps to NONE (a non-printable code outside its table) no longer restarts. Default: accept. Every key a player would press (arrows, Enter, letters, space) still restarts, Esc still quits, and the text stays "any key".
- **Q9 — Location of the pure mapping code.** Default: a pure TU under `sdk/game/` (or one per app, the Builder's choice), compiled into the apps through `sources:` and into `tests/host` by a `test_game_intents` target. The spec only requires it to be pure and host-tested.

## Acceptance record

Moved verbatim from `ROADMAP.md`; the roadmap entry keeps a one-line summary and the link.

- [~] **INPUT-03c — snake, tetris and `sdk/game` read intents** (`specs/SPEC-input-03c-games-wheel.md`, ADR 042 INPUT-03c amendment). `sdk/game` reads `<duneos/input.h>` and hands out one intent per call of its tick-or-input wait, the rest of a fast-spin batch on the next calls; what each intent means is pure code in `sdk/game/game_intents.c`, host-tested by `test_game_intents`. On the T-Embed the wheel moves the tetris piece (clockwise = right) or turns the snake relative to its heading (two fast notches = a U-turn over two steps), a press rotates (tetris) or pauses (snake), a ≥600 ms hold hard-drops on release (tetris), and the side key pauses, then quits from the pause screen. The CardPuter keeps every key, plus Enter = rotate (tetris) and Enter = pause (snake). The double-click latch is resolved by an app-set `alt_latch_off` in `duneos_input_state_t` (zero default, every other app unchanged; no topology or ABI bump). The `requires: {keyboard: true}` marker is dropped from both and the REQ-02 tests pin its absence; the stale gfx_demo comment in `profiles/t-embed-gfx/profile.yaml` is fixed. Code done; board runs open.
