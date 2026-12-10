Status: DELIVERED
Blocking questions: none
Files scope: tools/dbt/cli.py, tools/dbt/elfinfo.py, tools/dbt/tests/test_info_footprint.py, specs/SPEC-dbt-info-01-footprint-section-parse.md
Depends on: none
Priority: 2

# SPEC — DBT-INFO-01: `dbt info` footprint misparses `readelf -S` rows for sections 1-9
## Context
- `cmd_info` (`tools/dbt/cli.py:108-156`) runs `readelf -S --wide` on `build/app.elf` (`:123`). It sums `.text`/`.literal`, `.data`, `.rodata` and `.bss` from each row's whitespace tokens: name from `parts[1]` (`:130`), size from `int(parts[5], 16)` (`:133`).
- readelf prints section indices as `[%2u]`. For indices 1-9 the row starts `[ 1] .text PROGBITS <addr> <off> <size> …`, so `split()` yields `['[', '1]', '.text', …]`. `parts[1]` is `"1]"` (no prefix matches, so the row is dropped) and `parts[5]` is the Off column. From `[10]` up the row starts `[10] .name …` and both indices are correct.
- Apps are deliberately built without `-ffunction-sections`/`-fdata-sections` (`tools/dbt/constants.py:45-50`), so the relocatable `.dap` has few sections and the measured sections sit at indices 1-9. Result: every line of the "Memory footprint" block prints 0, or nearly so (any section at index ≥10 is still counted). Found during REQ-01.
- `dbt info` is cited as a validation instrument in `docs/audit-ram-2026-06.md:131` and `specs/SPEC-radar-ld2450.md:62`.
- Other consumers checked, none share the bug:
  - Stack auto-sizing (ADR 029) uses `-fstack-usage`/`-fcallgraph-info` output parsed by `tools/dbt/stackusage.py`, called from `tools/dbt/builder.py:254-272`.
  - `dbt system size` (`cli.py:408` → `system.py:308-393`), `tui.py:866` and `flashimg.py:234` use file sizes (`stat().st_size`).
  - `cli.py:165` (`readelf -r`) prints without parsing.
  - No other tracked Python file invokes readelf.
- ROADMAP.md does not record this defect.
- Test constraints: LEG-38 (a test must construct what it asserts against and never read a gitignored or build artefact) and the rule that a test must not shell out to `tools/dbt.py`.

## Scope
- Parse `readelf -S --wide` section rows correctly whatever the index width (`[ N]`, `[NN]`, `[NNN]` and wider), extracting the section name and the Size column.
- Make that parsing a pure function (text in, per-category byte totals out) that `cmd_info` uses, so it can be tested on constructed text.
- Keep the existing categorisation rules (`.text*`/`.literal*` → text, `.data*`, `.rodata*`, `.bss*`) and the printed layout of the footprint block unchanged.
- Add pytest coverage under `tools/dbt/tests/`.

## Acceptance criteria
- [ ] AC1 — A pure function exists in `tools/dbt/` that takes the text of `readelf -S --wide` and returns the `text`, `data`, `rodata` and `bss` byte totals. It runs no subprocess and opens no file. Verified by `tools/dbt/tests/test_info_footprint.py` importing and calling it with an in-memory string.
- [ ] AC2 — Fed constructed readelf text in which `.text` (`[ 1]`), `.literal` (`[ 2]`), `.data` (`[ 3]`), `.bss` (`[ 4]`) and `.rodata` (`[ 5]`) have known, distinct non-zero sizes, all different from their Off values, the function returns exactly those sizes per category. Named test: `test_single_digit_indices`.
- [ ] AC3 — Fed constructed text whose measured sections sit at `[12]` and `[123]`, the function returns their sizes. Named test: `test_multi_digit_indices`.
- [ ] AC4 — Fed one constructed table mixing single- and multi-digit rows of the same category (e.g. `.text` at `[ 1]` and `.text.x` at `[10]`), the function returns their sum. Named test: `test_mixed_index_widths`.
- [ ] AC5 — The function's result is unchanged by the header row (`[Nr] Name …`), the `[ 0]` NULL row, `.rela.*`/`.symtab`/`.strtab`/`.shstrtab` rows, zero-size rows, rows with an empty Flg column, and the trailing "Key to Flags" legend. None of them is counted and none raises. Named test: `test_ignores_non_measured_rows`.
- [ ] AC6 — `cmd_info` gets its four totals from this function. A test enters through `dbt.cli.main(["info"])` in a `tmp_path` working directory holding a constructed `build/app.elf` placeholder and manifest. It monkeypatches `get_board_plugin` and `run` to return constructed readelf/nm text, without running the real CLI or toolchain. The captured stdout shows the AC2 sizes on the `.text + .literal`, `.rodata`, `.data` and `.bss` lines and the matching `Total flash`/`Total RAM`. Named test: `test_cmd_info_prints_parsed_footprint`.
- [ ] AC7 — The new tests open no git-ignored path and build every input in memory or under `tmp_path`. Verified by the root `conftest.py` read guard passing.
- [ ] AC8 — `python -m pytest tools/dbt/tests -q` passes with the new tests counted (run after `git add`, per "Commit before you measure").

## Out of scope
- Kernel, HAL, loader, libdune, sdk, apps; no `idf.py build` impact and no ABI change.
- Changing which section prefixes map to which category, or the footprint block's wording or columns.
- The stack auto-sizing path (`stackusage.py`, `builder.py`), `dbt system size`, `tui.py` and `flashimg.py`: none of them share this parse.
- Replacing readelf with a Python ELF library, or reusing `lib/elf/` (C) from Python.
- bspgen-generated files and ROADMAP.md (see Q2).

## Risks
- Fixed-column slicing would break on other binutils versions or on names longer than the Name column under `--wide`. The fix should key on the closing `]` rather than on column offsets; AC2-AC5 cover both widths.
- Once fixed, `dbt info` figures will appear for the first time. Earlier conclusions drawn from the zeros (audit notes, spec checks) may need rereading, but no shipped artefact depends on them.
- AC6 depends on `cmd_info` using module-level names (`run`, `get_board_plugin`, `load_manifest`) that can be monkeypatched. A refactor that hides them would make the test brittle.

## Open questions
- Q1 — Where does the pure parser live: (a) a new `tools/dbt/elfinfo.py`, (b) a private function in `tools/dbt/cli.py`, (c) `tools/dbt/builder.py` next to `run`?
  Default: (a) `tools/dbt/elfinfo.py`. It keeps `cli.py` as wiring only, and the test imports it without importing the whole CLI. If the Builder prefers (b), Files scope narrows to `cli.py` and the test.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Should ROADMAP.md get an entry for DBT-INFO-01 (it records nothing today)? (a) no, (b) add a checked line in the legacy-debt section.
  Default: (a) no ROADMAP edit. It is a self-contained tooling bug fix, the user prefers lean roadmap prose, and the spec itself records it.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Should a malformed row that has a `[`index`]` but a non-hex Size be skipped silently (current behaviour) or reported?
  Default: skip silently, as today. Changing error reporting widens scope, and readelf output is trusted toolchain output.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
