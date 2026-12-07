Status: DELIVERED
Blocking questions: none
Files scope: tools/dbt/magic.py, tools/dbt/tests/test_magic_literals.py, .github/workflows/ci.yml, CONTRIBUTING.md, docs/testing.md, ROADMAP.md
Depends on: MAGIC-02 (delivered — supplies the fixed form the gate must accept), LEG-38 (delivered — the read guard this gate obeys)
Priority: 1

# SPEC — MAGIC-01: a gate that fails on a hardware literal in `kernel/` or `arch/`

## Context

ADR 015 and ADR 018 already forbid this. Three violations landed anyway
(`ROADMAP.md` §4quater), and the section's own verdict is that a fourth ADR
changes nothing: *"A check would."* So this cycle delivers a gate and no
document. The design claim it rests on is also the section's: bspgen owns the
`DUNEOS_*` macro vocabulary, so a board-varying quantity that reaches `kernel/`
or `arch/` without passing through a generated macro is mechanically detectable.

The roadmap names the real risk — *"the hard part is the false-positive rate,
not the detection"*. The scale of that risk was measured before designing
anything, over the 91 tracked `.c`/`.h` files (14 041 lines) under `kernel/` and
`arch/`, with comments and string/char literals stripped.

**1 609 integer-literal occurrences.** Single-pass bucketing:

| Bucket | Count | Example |
| --- | --- | --- |
| `0` or `1` | 1 048 | everywhere; structural |
| on a `#define` line | 220 (218 distinct lines) | `socket.h:46` `IPPROTO_UDP 17` |
| inside `[...]` (index or dimension) | 74 | `hal_adc.c:49` `atten_map[cfg->atten & 3]` |
| in `#if`/`#elif` | 7 | — |
| remaining in expressions | 260 | see below |

The 260 expression literals, same single pass: 127 small decimals
(`drv_fb_st7789.c:127` `info->bpp = 16`; `hal_spi.c:123` `.length = len * 8`),
66 hex (`drv_usb.c:58` `.idVendor = 0x303A`; `loader.c:691` Xtensa slot
masks), 36 shift amounts (`loader.c:807` `(offset + 0x800) >> 12`), 16 large
decimals (`vfs.c:253` `.max_transfer_sz = 4096`), 14 delays and timeouts
(`st7789_hw.c:87` `vTaskDelay(pdMS_TO_TICKS(120))` — a datasheet wake time),
1 buffer arithmetic.

**Conclusion that decides the gate's shape: the expression surface is
undefendable and the `#define` surface is not.** Of the 260 expression
literals, essentially none are board-varying — they are bit packing, protocol
field widths, USB descriptor constants and panel power-up delays. A rule over
them would be pure noise. Of the 218 `#define` lines, a crude substring lexicon
(`PIN|GPIO|FREQ|HZ|…`) flags 68, and the overwhelming majority of those 68 are
also structural: `socket.h` option numbers, `gpio_ioctl.h` ioctl codes,
`input_ioctl.h` key codes, `st7789_hw.c` command opcodes, `abi.h` permission
bit positions, and capacity ceilings (`vfs_tmp.c:25` `TMPFS_MAX_FILES 16`).
Substring matching is itself a source of hits: `TCP_KEEPINTVL` matches because
`KEE·PIN·TVL` contains `PIN`, and every `GPIOCHIP_*` ioctl matches `GPIO`.

Two mechanical refinements collapse that to a defensible number, and both were
measured on the working tree:

1. **Match on underscore-delimited segments, not substrings**, against a
   curated concept set (`PIN`, `FREQ`, `HZ`, `WIDTH`, `HEIGHT`, `ROTATION`,
   `MADCTL`, `DETENT`, `COUNTS`, `GLITCH`, `ADDR`, `CHANNEL`, `UNIT`, `VDIV`,
   `MV`, `HOST`, `SDA`, `SCL`, `MOSI`, `MISO`, `SCLK`, `COL`, `ROW`). `GPIO`
   and capacity words (`SIZE`, `MAX`, `LEN`, `COUNT` singular, `MS`) are
   deliberately absent: they name ceilings and protocol enums, not board wiring.
2. **Be preprocessor-block aware.** A literal `#define` lexically inside an
   `#ifdef`/`#ifndef`/`#if defined` of a generated `DUNEOS_*` macro is a
   declared default for a board that says nothing, which is the shape MAGIC-02
   shipped. It passes.

Measured result of the two together: **4 candidates, 2 flagged, 2 correctly
recognised as guarded defaults.**

```
[GUARDED-by-DUNEOS_ENCODER_COUNTS_PER_DETENT] arch/xtensa_esp32s3/hal/hal_encoder.c:36       DETENT_COUNTS = 4
[GUARDED-by-DUNEOS_ENCODER_COUNTS_PER_DETENT] kernel/.../input/hal_encoder_fallback.c:22     DETENT_COUNTS = 4
[FLAG]                                        kernel/.../battery/drv_battery_adc_simple.c:15 ADC_FULL_SCALE_MV = 3100
[FLAG]                                        kernel/.../display/st7789_hw.c:25              ST7789_MADCTL = 0x36
```

That is the whole point: the pre-fix MAGIC-02 form was `#define DETENT_COUNTS 4`
at file scope with no guard and no `board_config.h` (recovered from `6a71d30`,
line 28), which the rule flags; the post-fix guarded form, which it must accept,
is at `hal_encoder.c:33-37`. One rule separates them.

**Two companion rules cover the failure mode that made MAGIC-02 inert for a
day** — the knob was wired, the macro was never defined, and the literal
fallback ran the whole time. Both were run on the tree:

- **Vocabulary liveness.** Every `DUNEOS_*` name a `kernel/`/`arch/` file guards
  on must be a name bspgen can actually emit. 26 distinct names, over 44
  guarded directives, are guarded today — this paragraph's original count of 19
  undercounted, the regex behind it lacking a word boundary; the suite now pins
  both floors. A naive grep of `tools/duneos-bspgen.py` for the vocabulary
  reports 7 of them as unknown (`DUNEOS_SPI1_HOST`, `DUNEOS_SPI1_BUS_SHARED`
  and siblings, `DUNEOS_UART1_TX_PIN`) because bspgen builds those names by
  f-string interpolation. **The vocabulary must therefore be harvested by
  running the generators, not by grepping their source** — this is the single
  largest implementation hazard in the cycle.
- **Include liveness.** A translation unit that guards on a generated macro must
  reach `board_config.h`. Direct-include checking alone reports 6 hits in
  `drv_gpiochip_pcf8574.c` and `drv_gpiochip_sx1509.c`, all false: they reach it
  through `gpiochip_table.h:20`. Resolution must be transitive over tracked
  headers.

ADRs 015 and 018 already state the rule; this gate enforces them. **No new ADR
is owed.** (`docs/adr/` holds 44 entries, 000–043.)

## Scope

A checker module plus a pytest suite that enforces the three rules above over
the tracked content of `kernel/` and `arch/`, reachable from
`python -m pytest -q`, `python tools/dbt.py test` and CI, with a waiver
mechanism that cannot silently accumulate.

**Host-only. This change needs no board** — it adds no `kernel/` or `arch/`
source and alters nothing a board links, so LEG-37 does not apply. If the
Builder instead resolves a flag by editing a file under `kernel/` or `arch/`,
LEG-37 *does* apply and that edit must be moved to its own cycle with a hardware
run (see Q1).

## Acceptance criteria

Every criterion below is host-testable. None needs a board.

1. **The checker exists as an importable module with no CLI and no side
   effects.** `tools/dbt/magic.py` exposes a function returning, for a given
   root, the list of findings (path, line, macro name, value, rule) and the set
   of paths scanned. Verified: `test_magic_literals.py` imports it with
   `PYTHONPATH=tools` and never shells out to `tools/dbt.py` (the bootstrap
   lesson in `CLAUDE.md`).

2. **The gate runs under the existing pytest gate, with no new `Gate` in
   `tools/dbt/testing.py`.** `pytest.ini` collects `tools/**/test_*.py`, and
   `testing.py`'s `pytest` gate plus CI's pytest job then both carry it with
   zero wiring. Verified: `python -m pytest -q tools/dbt/tests/test_magic_literals.py`
   collects and runs, and `git diff` on `tools/dbt/testing.py` is empty.

3. **All input comes from the git index.** The suite reads tracked blobs via
   `git ls-files -s` + `git cat-file blob`, as `test_repo_dependencies.py` does,
   and opens no working-tree `.c`/`.h` and no generated file. Verified: the root
   `conftest.py` read guard stays green, and the suite passes in a tree whose
   `boards/*/board_config.h` are absent.

4. **The rule accepts the post-fix MAGIC-02 form.** Both
   `arch/xtensa_esp32s3/hal/hal_encoder.c` and
   `kernel/duneos_kernel/src/drivers/input/hal_encoder_fallback.c` produce no
   finding. Verified by a named test asserting zero findings for those two
   paths.

5. **The rule is *proven* to catch the pre-fix MAGIC-02 form** (`docs/testing.md`,
   "Proving a test bites"). A test feeds the checker a constructed fixture
   reproducing `6a71d30`'s `hal_encoder.c` — `#define DETENT_COUNTS 4` at file
   scope, no `#ifdef`, no `board_config.h` — and asserts exactly one finding at
   that line, naming `DETENT_COUNTS`. The fixture is a string literal in the
   test file, **not** a `git show` of the historical blob: CI's
   `actions/checkout@v4` fetches depth 1 (`.github/workflows/ci.yml:19`), so a
   history read would be unavailable there and the test would skip or error
   rather than bite.

6. **The gate bites on the other two §4quater violations in their own class.**
   A constructed fixture for each: a file-scope `#define PWR_EN_PIN 15` (the
   declared-pin-nothing-drove class) and `#define PANEL_WIDTH 240` (the
   geometry class) each produce exactly one finding; the same two names guarded
   by `#ifdef DUNEOS_BOARD_PWR_EN_PIN` / `#ifdef DUNEOS_DISPLAY_WIDTH` produce
   none. Verified by a parametrised test over the three §4quater classes.

7. **Zero findings on the tracked tree, after waivers.** The suite asserts the
   finding list minus the waiver list is empty, and prints the full list on
   failure with `path:line` and the rule that fired.

8. **The waiver list is central, reasoned, and exact.** A single structure in
   `tools/dbt/magic.py` keys each waiver by `(path, macro name, value)` and
   carries a mandatory non-empty reason. A waiver that omits the reason, or
   whose value no longer matches, fails the suite. Verified by a test that
   mutates a copy of the waiver list.

9. **A stale waiver reddens.** Every waiver entry must match a finding that the
   checker actually produces on the current tree. A waiver for a line that was
   fixed or deleted fails the suite, naming it. This is what stops the list
   becoming a dumping ground: it can only shrink by fixing the code, and it
   cannot carry dead weight.

10. **The waiver count is pinned.** A test asserts `len(waivers)` equals an
    integer declared beside it. Adding a waiver is therefore a two-line diff a
    reviewer cannot miss. Verified by a named test; the declared count at merge
    is whatever Q1 settles (2 under the default).

11. **Coverage of the scanned set is verified, not assumed.** A test asserts the
    checker's scanned-path set equals exactly the tracked `.c`/`.h` files under
    `kernel/` and `arch/` as `git ls-files` reports them — set equality, not a
    subset and not a count. A new subdirectory is covered automatically; a glob
    regression that scans 3 files reddens. A separate assertion pins a floor of
    85 scanned files (91 today) so a path-resolution bug cannot pass as an empty
    sweep. *This criterion exists because last cycle's 11bis specified a `grep`
    pattern narrow enough to pass over a live stale path: a rule must be shown
    to look everywhere it claims to look, not only to fire where it is aimed.*

12. **Coverage of the concept lexicon is verified.** Every segment in the
    concept set must appear as a segment of at least one macro name in the
    harvested bspgen vocabulary. A segment matching nothing bspgen emits is a
    typo or dead weight and fails the suite, naming the segment. Verified by a
    named test.

13. **The vocabulary is harvested by running the generators.** The suite builds
    the `DUNEOS_*` vocabulary by running `tools/duneos-bspgen.py` (and
    `tools/dbt/boardgen.py` where it emits `DUNEOS_*`) over all 8 tracked
    `boards/*/board.yaml` into `tmp_path` and collecting the macro names
    emitted — never by grepping generator source, and never by reading a
    gitignored `board_config.h` (LEG-38). Verified: a test asserts the harvested
    vocabulary contains `DUNEOS_SPI1_HOST` and `DUNEOS_UART1_TX_PIN`, the two
    interpolated names a source grep misses.

14. **Vocabulary liveness fires.** A test asserts every `DUNEOS_*` name guarded
    in `kernel/`/`arch/` is in the harvested vocabulary, and a constructed
    fixture guarding on `DUNEOS_NO_SUCH_KNOB` produces a finding naming it.

15. **Include liveness fires, transitively.** A TU guarding a generated macro
    must reach `board_config.h` through its own includes or a tracked header
    under `kernel/`/`arch/`. The two `drv_gpiochip_*.c` files, which reach it via
    `gpiochip_table.h`, produce no finding; a constructed fixture guarding a
    generated macro with no include path to `board_config.h` produces one.

16. **The failure message tells the reader what to do.** Each finding prints the
    `path:line`, the macro, the value, and either the generated macro that
    should carry it or, when none exists, the instruction to declare it in
    `board.yaml` and emit it from bspgen. Verified by a test asserting the
    rendered message for a known fixture contains the path, the macro name and
    the string `board.yaml`.

17. **`FLOOR` moves in the same commit.** `.github/workflows/ci.yml:61` reads
    `FLOOR=659`; it is raised by exactly the number of tests this suite adds
    that run unconditionally. Verified: CI's own floor step passes, and
    `python tools/dbt.py test` reports `ran >= FLOOR` with the new count.

18. **The gate is listed where gates are listed.** `CONTRIBUTING.md`'s pre-PR
    list stays at four commands — this rides the pytest one and adds no fifth —
    and `docs/testing.md` gains the rule's one-line statement under "A pytest
    case" so the next person writing a `#define` in `arch/` knows it exists.
    `ROADMAP.md` §4quater marks MAGIC-01 delivered and records the declared
    false-negative classes from criterion 19. Verified: a test asserts
    `ROADMAP.md` no longer describes MAGIC-01 as owed and that
    `CONTRIBUTING.md`'s fenced pre-PR block still contains exactly four commands.

19. **The declared blind spots are written down, in the tree, not only here.**
    `tools/dbt/magic.py`'s module docstring names what the rule knowingly does
    not catch: (a) a board-varying literal in an expression rather than a
    `#define` — 260 occurrences live in that surface and none are defensibly
    separable today; (b) a board-varying literal whose macro name uses no
    concept segment (`#define FOO 15`); (c) an enum constant rather than a
    `#define`; (d) a pin whose number is `0` or `1`, since those are excluded
    before the name is examined. Verified by a test asserting the docstring
    names all four, so deleting one from the code deletes it from the gate's
    stated contract and reddens.

## Out of scope

- Any edit under `kernel/` or `arch/`. The two live flags are resolved by
  waiver this cycle (Q1); routing either through bspgen is kernel work with a
  board run attached (LEG-37) and belongs to its own cycle.
- `sdk/`, `apps/`, `libdune/` — the roadmap names `kernel/` and `arch/`.
- bspgen itself: no new macro, no `board.yaml` schema change, no
  unconsumed-YAML-key check (that is the mirror of this gate and a separate
  finding).
- Expression-level literals (criterion 19a).
- Any new ADR, and any restatement of ADR 015 or ADR 018.
- bspgen-generated files: `sdkconfig.board`, `board_config.h`, `partitions.csv`,
  `idf_target.txt`, `_board.h`.
- `tools/dbt/testing.py` (criterion 2) and the four-command pre-PR list
  (criterion 18).

## Risks

- **Noise kills the gate.** The roadmap's stated failure mode. Mitigated by the
  measured 2-flag result and by criteria 9 and 10, which make the waiver list
  cost something to grow. The residual risk is the next *new* driver whose
  legitimate `#define` happens to carry a concept segment; the reviewer's answer
  is a waiver with a reason, which is visible.
- **A silently narrow sweep.** The §11bis failure, one cycle old. Criteria 11
  and 12 are the direct countermeasure: set equality on the scanned paths, a
  file-count floor, and every lexicon segment proven reachable.
- **Generator harvesting is brittle.** Running bspgen over 8 boards inside
  pytest is slower and more fragile than a grep; if it breaks the suite errors
  rather than passes vacuously, which is the correct direction. Measured hazard:
  the grep shortcut misses 7 of 26 guarded names, so the shortcut is not
  available.
- **Name collision in the vocabulary.** `DUNEOS_ETH_PHY_LAN8720` is both a
  bspgen output string (`duneos-bspgen.py:645`) and a C enum constant
  (`hal_phy.h:19`), and `arch/xtensa_esp32/hal/hal_phy.c` switches on it without
  including `board_config.h`. The include-liveness rule must treat a name
  defined as an enum in a tracked kernel header as not-a-generated-macro, or it
  reports that file falsely.
- **Suite runtime.** 8 bspgen runs plus 91 blob reads per session; keep the
  vocabulary harvest and the index read at module-scope fixtures or the pytest
  gate's 3.8 s baseline moves.
- **No memory, ABI or board-link impact.** Nothing compiled, nothing exported,
  `DUNEOS_ABI_VERSION` untouched.

## Open questions — all answered 2026-12-04

- Q1 — The two live flags. (a) Waive both with a reason; (b) route
  `ADC_FULL_SCALE_MV 3100` through a bspgen macro and waive only
  `ST7789_MADCTL`; (c) route both. `ST7789_MADCTL 0x36` is an ST7789 register
  opcode, not a board value, and is a genuine false positive — the board's own
  MADCTL already arrives as `DUNEOS_DISPLAY_MADCTL`. `ADC_FULL_SCALE_MV` is a
  real finding: the full-scale millivolts depend on attenuation and on the
  board's divider, and `board.yaml` already carries `battery.vdiv_factor` next
  to it.
  Default: (a). It keeps the cycle host-only and board-free, which is what makes
  it mergeable without a hardware run; the `ADC_FULL_SCALE_MV` waiver reason
  cites a new `MAGIC-05` roadmap line so the finding is not lost — the gate
  having found it on its first run is the evidence it works.
  Answer: (a) waive both, with a `MAGIC-05` roadmap line for `ADC_FULL_SCALE_MV`
  (default applied, confirmed by the Product Owner). The cycle stays host-only
  and board-free, so it is mergeable without a hardware run. `ST7789_MADCTL` is
  waived as a genuine false positive — an ST7789 register opcode, not a board
  value. `ADC_FULL_SCALE_MV` is waived as a *known finding*, not as a
  non-finding: the waiver reason must cite MAGIC-05 so the roadmap carries it,
  and routing it through bspgen is explicitly deferred to that cycle because it
  edits `kernel/` and would drag LEG-37 in.

- Q2 — Waiver storage: (a) a dict in `tools/dbt/magic.py`; (b) a separate
  `tools/dbt/magic_waivers.toml`; (c) inline `/* magic-ok: reason */` comments
  in the C source.
  Default: (a). (c) requires editing `kernel/`/`arch/` and drags LEG-37 in for a
  tooling change; (b) adds a parser and a file nobody reads. A dict beside the
  rule is diffable, reviewable and carries the reason where the rule lives.
  Answer: (a) a dict in `tools/dbt/magic.py` (default applied, confirmed).
  Diffable, reviewed with the rule, and the reason lives where the rule lives.
  The anti-dumping-ground requirement of criterion 9 applies to it: every entry
  carries a reason, and an entry that no longer matches anything in the tree is
  itself a failure.

- Q3 — Should the concept set be hand-curated, or derived automatically from the
  tail segments of the harvested bspgen vocabulary?
  Default: hand-curated, with criterion 12 proving every segment is reachable in
  the vocabulary. Full derivation would pull in `DRV`, `HAVE`, `TYPE`, `LIST`
  and `NAME`, which match structural macros and reintroduce the noise the
  measurement eliminated.
  Answer: hand-curated (default applied), with criterion 12 proving every segment
  is reachable in the harvested vocabulary. Full derivation would pull in `DRV`,
  `HAVE`, `TYPE`, `LIST` and `NAME`, reintroducing the noise the measurement
  eliminated.

- Q4 — Does the gate scan headers under `kernel/duneos_kernel/include/duneos/`,
  which hold the ABI and the ioctl vocabularies, or only `src/` and `hal/`?
  Default: scan them. 38 of the 91 files are there, and excluding them would
  create a place to hide a pin number. The segment lexicon already clears
  `socket.h`, `gpio_ioctl.h` and `input_ioctl.h` without a single waiver, which
  is the evidence that inclusion is affordable.
  Answer: scan them (default applied). 38 of the 91 files sit under
  `include/duneos/`, and excluding them would create a place to hide a pin
  number. The segment lexicon already clears `socket.h`, `gpio_ioctl.h` and
  `input_ioctl.h` with no waiver, which is the evidence that inclusion is
  affordable.

- Q5 — Should a finding be an error or a warning on first introduction?
  Default: error. A warning is the "noisy enough to be ignored" outcome the
  roadmap names, arrived at by a different road.
  Answer: error (default applied). A warning is the "noisy enough to be ignored"
  outcome the roadmap names, reached by a different road.

## Envelope widened 2026-12-04 (Product Owner, after verification round 1)

Round 1 was APPROVED — all 19 criteria hold and each was proven to bite — and it
surfaced two gaps in *this spec's* envelope, not in the implementation. Both are
in scope for this cycle rather than deferred, because a hardware-literal gate
that misses `LCD_CS` and `UART_TX` does not do its job.

20. **A guard exempts only the quantity it names.** Criterion 6's wording let an
    `#ifdef`/`#if` of *any* generated `DUNEOS_*` macro exempt every literal
    inside it: `#define SD_CS_PIN 10` after `vfs.c:411`'s `#if DUNEOS_HAS_SD`
    produced zero findings, and such regions already exist in `vfs.c`,
    `st7789_hw.c`, `drv_uart.c` and both `drv_gpiochip_*.c`.

    **Superseded by rounds 2 and 3 — this is the shipped wording.** The
    round-2 rule ("shares a concept segment") made `PIN` a universal exemption
    key: a guard on any one pin exempted every other pin, 9 of the 44 live
    guarded directives affected, worst case `#ifdef DUNEOS_HAVE_RECOVERY_PIN`
    — a presence flag that happens to contain the word `PIN`. A guarded
    literal now passes only when **one single** guarding macro satisfies all
    four of: it is not a presence flag (`HAS`/`HAVE`); it carries **every**
    concept the literal carries; it shares a segment beyond
    `GENERIC_SEGMENTS` (`PIN`, `PINS`, `COUNT`, `COUNTS`, `NUM`, `N` —
    quantity words naming no particular quantity); and it names every
    subsystem the literal names, subsystems being read off
    `EXCLUDED_SEGMENTS`.

    **The declared boundary, measured rather than asserted.** A guard exempts a
    literal that repeats its signal word and names no *generator-known* other
    subsystem. Two classes therefore still pass, and both are declared in the
    code, `docs/testing.md` and `ROADMAP.md` rather than implied: (f) a sibling
    quantity on the guarded subsystem (`UART1_RTS_PIN` under
    `#ifdef DUNEOS_UART1_TX_PIN`), and (g) a literal naming its device with a
    word no generator emits — `TOUCH`, `LORA`, `RADIO`, `IMU`, `OLED`, `TFT` —
    which leaves clause 4 vacuous (`TOUCH_RST_PIN` under
    `#if DUNEOS_DISPLAY_RST_PIN >= 0`). Sized exhaustively over the live tree:
    **20 escaping combinations out of 75 guarded sites x 26 realistic
    literals**, against a universal key before round 3. The 14 most realistic
    literals — `SD_CS_PIN`, `LCD_CS_PIN`, `KB_ROWS`, `TOUCH_ADDR`, `IMU_ADDR`,
    `NEOPIXEL_PIN`, `SPEAKER_EN_PIN`, `PANEL_WIDTH` among them — escape at
    0/75. Closing (g) was considered and refused: every rule that closes it also
    rejects `#define PANEL_WIDTH 240` under `#ifdef DUNEOS_DISPLAY_WIDTH`, which
    criterion 6 requires the gate to accept. The gate's stated contract must be
    true of the shipped rule (criterion 19); it is not required to be complete.

    Verified: the two reference acceptances (`hal_encoder.c:33-37`,
    `hal_encoder_fallback.c:19-23`) still produce no finding; neutering
    `guard_exempts()` entirely adds exactly two findings to the whole tree, both
    `DETENT_COUNTS 4`, which is the evidence the four-clause conjunction is not
    over-tightened; `GUARD_PAIRS` pins the falsifying cases, including the live
    `DUNEOS_HAVE_RECOVERY_PIN` and one `(g)`-class row; and the tree stays at
    zero unwaived findings.

20bis. **Departures from this spec's letter, declared.** Two, both decided with
    the Product Owner and recorded here so the spec describes what shipped:
    (1) SPEC section 1 sanctioned excluding `COUNT` as a capacity word, but
    bspgen emits `DUNEOS_BTN_GPIO_COUNT`, `DUNEOS_NUM_RAW_SPI_BUSES`,
    `DUNEOS_INPUT_N_AXES` and `DUNEOS_INPUT_N_KEYS` as board-varying integers,
    so `COUNT`, `NUM` and `N` are promoted into the lexicon at a measured cost
    of zero false positives; `MAX` (31) and `SIZE` (5) are the capacity class
    section 1 meant and stay excluded. (2) Criterion 20's original single-segment
    wording is superseded above. Criterion 19's contract is unchanged and is what
    binds: whatever the rule does, the tree must say so truthfully.

21. **The lexicon covers the segments bspgen actually emits, in both
    directions.** The first cut's 23 segments left 66 of the 125 harvested
    macros with no concept segment at all. The lexicon is now 56 segments, and
    criterion 12's converse is pinned as well: every segment of the harvested
    vocabulary is either in `LEXICON` or in `EXCLUDED_SEGMENTS`, which carries a
    reason per entry exactly as `WAIVERS` does and reddens on an entry no
    generator emits any more. Verified by named tests, including one asserting
    that 16 escapes written in realistic developer style now fire.

22. **A constant expression on the `#define` line is a literal.**
    `#define BL_PIN (32+6)` escaped the bare-integer form. Any value built only
    from integer literals, operators and parentheses now counts, measured at
    zero extra findings on the tree; `#define FOO(x) ...` stays a function-like
    macro.

Re-measured result: **6 findings, 6 waivers, 0 unwaived.** The three new ones
are all false positives — `SPI_SET_CS 0x03` (an ioctl request code, the class of
the already-waived `ST7789_MADCTL`), `DEFAULT_RX_BUF_SIZE 256` and
`CDC_RX_BUF_SIZE 512` (RAM buffer lengths reached through the `RX` segment the
lexicon carries for the UART pins). No new real finding, so no second roadmap
line is owed and `MAGIC-05` stands as it is.
