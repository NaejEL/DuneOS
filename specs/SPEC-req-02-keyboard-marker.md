Status: DELIVERED
Blocking questions: none
Files scope: sdk/app/libappmeta.c, sdk/app/include/duneos/appmeta.h, apps/user/launcher/**, sdk/ui/ui_carousel.c, sdk/ui/include/duneos/ui_carousel.h, apps/user/drview/**, apps/user/snake/duneos.yaml, apps/user/tetris/duneos.yaml, profiles/t-embed-gfx/profile.yaml, tools/dbt/requires.py, tools/dbt/tests/**, tests/host/**, docs/adr/045-manifest-requires.md, ROADMAP.md, specs/SPEC-req-02-keyboard-marker.md
Depends on: SPEC-req-01-manifest-requires
Priority: 2

# SPEC — REQ-02: "Needs a keyboard" marker, with its launcher rendering
## Context
- The need is set out in `ROADMAP.md:1221-1227` (REQ-02) and in PO decision 3 of `specs/SPEC-input-portability.md:43-48`: an app that needs a keyboard stays visible, carries a warning icon and stays launchable.
- `profiles/t-embed-gfx/profile.yaml:32-35` dropped `snake` and `tetris` until this marker exists.
- ADR 045 (`docs/adr/045-manifest-requires.md`) sets the rules this spec follows:
  - It defines `requires:` with the keys `psram`, `min_heap` and capability tokens.
  - Warn, never hide: exit codes do not change, and the launcher asks "run anyway?".
  - A fact the board does not report is never an incompatibility.
  - The kernel never parses `requires`, so there is no ABI bump.
- libappmeta today:
  - `appmeta_t` carries `req_psram` and `req_min_heap` (`sdk/app/include/duneos/appmeta.h:22-30`).
  - The verdict bits are `APPMETA_UNMET_PSRAM`, `APPMETA_UNMET_HEAP`, `APPMETA_FACT_UNKNOWN` and `APPMETA_UNMET_MASK` (`appmeta.h:52-57`).
  - The parser reads only the top-level `requires` object and commits its fields only when the object closes cleanly (`sdk/app/libappmeta.c:189-222`).
  - The check is in `libappmeta.c:243-261`.
  - The host tests are in `tests/host/test_appmeta.c:464-502` and run through `make -C tests/host test` (CI step at `.github/workflows/ci.yml:23`).
- Launcher (`apps/user/launcher/launcher.c`):
  - It opens input, which fills `in.topo`, before `scan_apps()` (`:338-346`).
  - The scan filter is at `:130-131`. Per-app arrays are sized `MAX_APPS` = 32 (`:48-56`).
  - The REQ-01 prompt is `confirm_requires` → `ask_run_anyway` (`:265-304`). The prompt body today names only PSRAM or heap (`:270-274`). Its frames are `noinline` because the stack is computed (ADR 029).
- Carousel: `ui_carousel_t` and `ui_carousel_draw` (`sdk/ui/include/duneos/ui_carousel.h:39-53`, `sdk/ui/ui_carousel.c:69-101`) have no per-item badge. `apps/user/drview` also links the carousel.
- Topology:
  - The kernel answers `INPUT_TOPO_KEYBOARD` (`kernel/duneos_kernel/include/duneos/input_ioctl.h:121`) from `DUNEOS_INPUT_HAS_KEYBOARD` (`drv_input.c:114-126`).
  - bspgen emits that define (`tools/duneos-bspgen.py:769`) from `input_map.topology()`: `has_keyboard = keyboard_matrix or keyboard` (`tools/dbt/input_map.py:125-133`).
  - The SDK predicate is `duneos_input_has_keyboard()` (`sdk/input/libinput.c:83-86`).
  - A failed or mismatched query zeroes the topology, so `version == 0` (`sdk/input/libinput_fd.c:27-32`).
  - The CardPuter declares `keyboard_matrix` (`boards/m5stack-cardputer/board.yaml:130`). The T-Embed has `buttons:` (VALIDATE, BACK→`KEY_ESC`) and `encoder:` (`boards/lilygo-t-embed-cc1101/board.yaml:184-200`).
  - snake and tetris exit on `KEY_ESC` (`snake.c:138`, `tetris.c:179`).
- dbt:
  - `tools/dbt/requires.py:25` has `_BUILTIN_KEYS = ("psram", "min_heap")`. Unknown keys warn (`:47-61`), and `unmet()` checks psram and tokens (`:86-107`).
  - `keyboard` is not a `CAPABILITY_MAP` token (`tools/dbt/capabilities.py:83-136`).
  - `t-embed-gfx` is a CI `check_profiles` entry (`tools/dbt/tests/test_ci_matrix.py:28-31`).
- Icon pipeline:
  - `assets/icons/*.png` → `/share/icons/*.dr` at a fixed 48×48 (`tools/dbt/flashimg.py:452-474`, `builder.py:70` `ICON_SIZE`).
  - Lookup is `<dap_dir>/<name>.dr` → `/share/icons/<icon>.dr` → `application.dr` (`ui_carousel.c:150-166`).
  - Only `application.png` exists in `assets/icons/`.
- Budget: REQ-01 took the launcher's `.text+.literal` from 13968 B to 15352 B (+1384 B against a 2048 B budget). The stack is sized by dbt from `-fstack-usage` (`tools/dbt/stackusage.py:107-146`; `dbt build` prints `[stack] own-code worst-case`).

## Scope
1. **Manifest field.** `requires: {keyboard: true}` is parsed by libappmeta and by dbt. Absent or `false` means "not required".
2. **Device-side verdict.** At runtime the launcher computes, from the board's `INPUT_GET_TOPOLOGY` answer (not from a compile-time define), whether the keyboard need is met. This is a distinct verdict bit inside `APPMETA_UNMET_MASK`.
3. **Launcher grid marker.** An app whose keyboard need is unmet stays listed, carries a warning marker on its carousel item, and stays launchable through REQ-01's "Run anyway?" prompt, whose body names the keyboard.
4. **dbt check.** `keyboard` becomes a built-in `requires` key checked against board.yaml through `input_map.topology()` (the same derivation bspgen uses). It warns at deploy, system check and flashimg staging, and no exit code changes.
5. **Manifests and profile.** `snake` and `tetris` declare `requires: {keyboard: true}` and return to `profiles/t-embed-gfx`.
6. **Documentation.** ADR 045's key table gains the `keyboard` row, and the ROADMAP REQ-02 status is updated.

## Acceptance criteria
- [ ] AC1 — **libappmeta parse.** `appmeta_read` exposes the keyboard requirement. The host suite (`tests/host/test_appmeta.c` or a new suite wired into the `test` target of `tests/host/Makefile`) asserts:
  - `{"requires":{"keyboard":true}}` → required;
  - `false`, absent, or a non-`true` value → not required;
  - a `keyboard` nested outside the top-level `requires` (e.g. under `data`) → not required;
  - a malformed `requires` object → every requires field at its default, including `psram` and `min_heap`;
  - the existing psram and min_heap cases are unchanged.

  Verified by `make -C tests/host test` passing (`-Wall -Wextra -Werror`).
- [ ] AC2 — **Topology verdict.** A pure function with no ESP-IDF dependency takes the manifest fields and an `input_topology_t`. The host test asserts:
  - required + `flags & INPUT_TOPO_KEYBOARD` → no unmet bit;
  - required + version 1, no keyboard flag (the T-Embed shape: keys and an axis) → the keyboard unmet bit set, and that bit is inside `APPMETA_UNMET_MASK`;
  - required + an all-zero topology (`version == 0`) → `APPMETA_FACT_UNKNOWN` only, no unmet bit;
  - not required → 0 for all three topologies;
  - the psram and heap results of `appmeta_requires_check` are unchanged for the existing cases.

  Verified by `make -C tests/host test`.
- [ ] AC3 — **Launcher marker.** At scan time the launcher records the keyboard verdict per listed app from `in.topo`. It does this with no extra file I/O beyond REQ-01's existing `appmeta_read` and `/board.info` reads.
  - The focused carousel item of a flagged app shows the warning marker.
  - An unflagged app shows none.
  - A flagged app is never filtered out of `s_count`.

  Verified by code inspection of `scan_dir` (the only filters remain `has_display` and `launchable`) and by AC10.
- [ ] AC4 — **Prompt interaction.** Selecting a flagged app goes through `confirm_requires`. The prompt body reads `<name> needs a keyboard` when keyboard is the only unmet need. When several needs are unmet, the body names the first in the order PSRAM, heap, keyboard. Confirm launches; cancel returns to the grid. A `FACT_UNKNOWN`-only verdict launches with no prompt and a `DLOGW`. Verified by inspection and by AC10.
- [ ] AC5 — **dbt.**
  - `validate_requires` accepts `keyboard: true|false`, rejects a non-bool with `sys.exit`, and no longer reports `keyboard` as an unknown key.
  - `unmet()` reports `keyboard (board has none)` for a board.yaml with neither `keyboard_matrix` nor `keyboard`, and nothing when either is present. The board-side verdict comes from `input_map.topology()`, with no second derivation.
  - `keyboard` is not added to `CAPABILITY_MAP`.

  The pytest builds its board.yaml in `tmp_path` and enters through module functions or `dbt.cli.main()`, never `tools/dbt.py`. It also asserts that `deploy`, `system check` and flashimg staging emit the line and keep their exit codes. Verified by `python -m pytest tools/dbt/tests -q` passing, run after `git add`/commit.
- [ ] AC6 — **Manifests and profile.**
  - `apps/user/snake/duneos.yaml` and `apps/user/tetris/duneos.yaml` declare `requires: {keyboard: true}`.
  - `profiles/t-embed-gfx/profile.yaml` lists `snake` and `tetris` under `apps_flash`, and the comment at `:32-35` is rewritten to state why.

  A pytest reads the tracked profile and manifests and asserts all three facts. Running the requires check on the tracked `boards/lilygo-t-embed-cc1101/board.yaml` must flag both apps, and on `boards/m5stack-cardputer/board.yaml` must flag neither. Verified by pytest.
- [ ] AC7 — **Same change.** The manifest declarations (AC6) and the launcher marker (AC3) land in the same PR. No commit on the branch adds `keyboard: true` to a manifest without the launcher half present. Verified by `git log -p` on the PR.
- [ ] AC8 — **Launcher budget on the CardPuter.** Rule: each REQ-series change to the launcher has its own budget, measured from the previous merged figure. For REQ-02 that figure is the launcher built at the branch base commit (measured: 15184 B; the 15352 B recorded for REQ-01 was not reproducible from its committed code), board `m5stack-cardputer`, same toolchain.
  - `.text+.literal` (from `dbt info` in `apps/user/launcher`) grows by no more than 1024 B.
  - `.bss` grows by no more than 64 B (one bit or byte per `MAX_APPS` entry is enough).
  - The `[stack] own-code worst-case` printed by `dbt build` grows by no more than 64 B.
  - `heap_size` in `launcher/duneos.yaml` is unchanged.

  The PR records the before and after figures for the launcher, and for `apps/user/drview` if the carousel changes. Verified by those recorded figures plus a re-run of `dbt info` by the reviewer.
- [ ] AC9 — **Builds.** `python tools/dbt.py buildall` builds launcher, drview, snake and tetris with no new warning for `m5stack-cardputer` and `lilygo-t-embed-cc1101`. `dbt system check --profile t-embed-gfx` and `--profile cardputer-contest` exit 0, and the T-Embed run prints the keyboard warning for snake and tetris. `idf.py build` is not affected (no kernel change).
- [ ] AC10 — **Hardware (LEG-37, before merge, postponed).**
  - On the T-Embed (`t-embed-gfx`): snake and tetris are listed with the marker. Selecting snake shows the keyboard prompt; confirm launches it, and BACK exits to the launcher.
  - On the CardPuter (`cardputer-contest`): snake and tetris show no marker and launch with no prompt.
  - On both boards: the launcher `stack_used` from `ps` is recorded, and boot completes with no stack-overflow or watchpoint report.

## Out of scope
- Kernel, loader, `drv_input.c`, `input_ioctl.h` and `DUNEOS_ABI_VERSION`. The kernel never parses `requires` (ADR 045).
- bspgen and every bspgen-generated file (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`). Never hand-edit them.
- A grid marker for unmet PSRAM or heap; it stays prompt-only as in REQ-01.
- Marking other keyboard-only raw readers (gfx_demo and the others enumerated in `sdk/input/include/duneos/input.h`).
- Making snake or tetris rotary-playable, and `sdk/game/`.
- A `capabilities: [keyboard]` token, and any change to `CapabilityMissing` behaviour.
- The launcher scan order and its SD-first fallback.

## Risks
- **CardPuter launcher RAM and stack (no PSRAM, 8 KiB pool, computed stack).** Drawing the marker inside the carousel path sits under every redraw, so a fat frame raises the computed stack reservation. The 1024 B left over from REQ-01's 2048 B budget is consumed only if the marker is drawn from primitives. AC8 measures this.
- **LEG-37.** This changes what the CardPuter launcher links and how deep its draw path goes. It must run on the board before reaching `main` (AC10).
- **Carousel API change hits drview.** `ui_carousel_t` is linked per app, not ABI, but drview must still build and render unchanged (AC9).
- **Topology "unknown" vs "no keyboard".** A version-0 topology must not mark every app on an old kernel (AC2).
- **T-Embed sysbin size.** Two more apps in flash; `dbt system check` (AC9) is the gate.
- **LEG-38 / commit-before-measure.** The tests must build board.yaml in `tmp_path` or read tracked files only, and must be run after `git add`.
- **A divergent dbt verdict.** A second `has_keyboard` derivation in `requires.py` could drift from bspgen's. AC5 forbids it.

## Open questions
- Q1 — Should a keyboard-unmet app also get REQ-01's "Run anyway?" prompt, or only the grid marker? (a) marker + prompt; (b) marker only, launch directly.
  Default: (a). ADR 045 (Accepted) says the launcher asks before launching any unmet app, and the app stays launchable through confirm. One code path for every unmet need.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — How is the warning marker rendered? (a) drawn from gfx primitives in the carousel (a small triangle or "!" over the icon corner), no asset; (b) `assets/icons/warning.png` → `/share/icons/warning.dr` through `_install_default_icons`.
  Default: (a). The pipeline forces 48×48 (`builder.py:70`), which is larger than a badge. A per-redraw file read costs I/O. An SD-only or older image would lose the marker silently. Primitives cannot go missing and add no RAM.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Which carousel items carry the marker? (a) the focused item only; (b) every visible item, scaled.
  Default: (a). It is visible at the decision point, every app passes through focus in a coverflow, and it costs the least stack and `.text`.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — How is ADR 045 updated? (a) amend its key table with a `keyboard` row ("Checked by: dbt via `input_map.topology()`, launcher via `INPUT_GET_TOPOLOGY`"); (b) write a new ADR.
  Default: (a). The decision is additive and inside the same rule. ADR 006 makes the field optional, with default `false`.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Is the dbt verdict a built-in key or a capability token? (a) a built-in key next to `psram`, using `input_map.topology()`; (b) a `CAPABILITY_MAP` token.
  Default: (a). A token would let `capabilities: [keyboard]` raise `CapabilityMissing` and skip the build, which is the hiding ADR 045 forbids. A board key path cannot express "keyboard_matrix or keyboard" either.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — What does the verdict do with a topology `version == 0` (no input driver, or a version mismatch)? (a) fact unknown: no marker, no prompt, log; (b) treat it as no keyboard.
  Default: (a). ADR 045 rule: the launcher cannot claim an incompatibility it cannot see.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q7 — What is the launcher budget rule for REQ-02? (a) its own +1024 B `.text+.literal` from the branch-base figure, +64 B `.bss`, +64 B computed worst-case stack; (b) the remainder of REQ-01's cumulative 2048 B (664 B).
  Default: (a), with every figure recorded in the PR. A ceiling per change keeps each REQ honest; (b) would make REQ-02's budget depend on REQ-01's overshoot.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q8 — Should gfx_demo, which is listed in t-embed-gfx as keyboard-only, also declare `requires: {keyboard: true}`?
  Default: no. The need names snake and tetris only; gfx_demo is left to a follow-up.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
