Status: DELIVERED
Blocking questions: none
Files scope: lib/elf/elf_parse.c, lib/elf/include/duneos/elf_parse.h, kernel/duneos_loader/src/loader.c, tests/host/elf_corpus.c, tests/host/elf_corpus.h, tests/host/test_elf_scan.c, tests/host/test_appmeta.c, docs/backlog.md, ROADMAP.md, specs/SPEC-symtab-01-empty-symtab.md
Depends on: none
Priority: 3

# SPEC — SYMTAB-01: reject a zero-size or malformed SHT_SYMTAB in the shared ELF validator

## Context

- `duneos_elf_image_open()` (`lib/elf/elf_parse.c:180-255`) runs `check_section_extents()` (`:87-145`) then `check_section_table()` (`:147-178`) over every section header. It already rejects an `SHT_SYMTAB` whose `sh_link` is out of range (`DUNEOS_ELF_REJ_SH_LINK`, `:159-166`) or does not name an `SHT_STRTAB` (`DUNEOS_ELF_REJ_SH_LINK_TYPE`, `:168-175`). Nothing checks the symbol table's `sh_size` or `sh_entsize`.
- The loader takes the first `SHT_SYMTAB` (`kernel/duneos_loader/src/loader.c:1426-1430`), sets `symcount = sh_size / sizeof(elf32_sym_t)` and calls `malloc(sh_size)`: `malloc(0)` for an empty table; a size that is not a multiple of 16 is silently truncated; `sh_entsize` is never read. An empty table fails only at `:1630` with "app_main not found in symbol table".
- Reject enum: `lib/elf/include/duneos/elf_parse.h:27-48`; guarantee comment of `duneos_elf_image_open()`: `:113-132`. The kernel logs each reason in `elf_log_reject()` (`loader.c:256-331`), one case per reason.
- Corpus case `symtab_size_zero` (`tests/host/elf_corpus.c:307-310, 466-469`) is the only expected failure left (`"UNPLANNED:LEG-35/BL-ELF-EMPTY-SYMTAB"`, `ELF_CORPUS_EXPECTED_XFAILS 1`, `tests/host/elf_corpus.h:73, 96`). `test_elf_validate.c:315-320, 338-347` fails on an XPASS and on a pin mismatch. `tests/host/test_elf_scan.c:54, 68` lists `symtab_size_zero` as accepted. `test_appmeta.c:13` says "the 24 pinned mutations".
- Second consumer `sdk/app/libappmeta.c:122-136` reads only section names and `.duneos_manifest`; its well-formed fixture has **no** symtab (`tests/host/test_appmeta.c:86-87`). **Decision:** the new checks apply only to an `SHT_SYMTAB` that is present; an image without one is still accepted by `open()`.
- Real `.dap` files are never stripped (`tools/dbt/builder.py`); `ld -r` writes `sh_entsize = 16` for `.symtab`, as does the corpus reference image (`elf_corpus.c:101`).
- Stale after the fix: `docs/backlog.md:37`, `ROADMAP.md:905` (LEG-35 row), `:938`, `:1010-1013`.
- `duneos_elf_reject_t` is not kernel ABI: no `DUNEOS_ABI_VERSION` bump.

## Scope

1. In `duneos_elf_image_open()`, every `SHT_SYMTAB` is rejected with `-EINVAL` and a named reason when `sh_entsize != sizeof(elf32_sym_t)`, `sh_size == 0`, or `sh_size % sizeof(elf32_sym_t) != 0`; `reject_index`, `reject_value`, `reject_bound` filled as for existing section-table rejects.
2. `elf_log_reject()` gets one case per new reason naming section index, offending value and expected value.
3. The guarantee comment in `elf_parse.h` lists the new invariant.
4. Corpus and host tests: `symtab_size_zero` becomes a passing case; one case for a bad `sh_entsize`, one for an `sh_size` not a multiple of 16; counts re-pinned; stale comments and lists updated.
5. Backlog item removed; ROADMAP LEG-35 lines corrected.
6. This spec records the board run.

## Acceptance criteria

- [x] AC1 — `elf_parse.h` adds the symtab reject reasons after `DUNEOS_ELF_REJ_SH_LINK_TYPE` (`grep -n "DUNEOS_ELF_REJ_SYMTAB" lib/elf/include/duneos/elf_parse.h`). The guarantee block states that a present `SHT_SYMTAB` has `sh_entsize == sizeof(elf32_sym_t)` and a non-zero `sh_size` that is a multiple of it.
- [x] AC2 — `symtab_size_zero` in `tests/host/elf_corpus.c` expects `-EINVAL`, `ELF_CORPUS_WHY_EXACT` and the size reason, `xfail_owner == NULL`, `defect == NULL`.
- [x] AC3 — New passing cases `symtab_entsize_bad` (`sh_entsize` = 0 on the reference symtab) and `symtab_size_not_multiple` (`sh_size` = 24), `ELF_CORPUS_WHY_EXACT`. `ELF_CORPUS_EXPECTED_CASES` = 26, `ELF_CORPUS_EXPECTED_XFAILS` = 0; the `elf_corpus.h` comment about the last UNPLANNED marker removed or rewritten.
- [x] AC4 — `make -C tests/host test` exits 0; output contains `elf corpus: 26 cases, 26 passed, 0 expected failures, 0 unexpected passes, 0 hard failures, 0 not run` and no `UNPLANNED`.
- [x] AC5 — `tests/host/test_elf_scan.c`: `k_accepted` no longer contains `symtab_size_zero`, the `:54` comment entry is gone; the scan rejects all three symtab cases.
- [x] AC6 — `tests/host/test_appmeta.c` passes; its no-symtab well-formed fixture is still accepted; the "24 pinned mutations" comment says 26.
- [x] AC7 — `elf_log_reject()` has one `case` per new enumerator (`grep -c "case DUNEOS_ELF_REJ_SYMTAB" kernel/duneos_loader/src/loader.c` = number of new enumerators); no reliance on `default:`.
- [x] AC8 — `python3 tools/dbt.py flash kernel --build-only` succeeds with no new warning vs `main` 827530d; `python3 tools/dbt.py buildall` succeeds.
- [x] AC9 — `PYTHONPATH=tools tools/.dbt-venv/bin/python -m pytest tools/dbt/tests -q` passes after `git add` (includes `test_one_elf_reader.py` and the MAGIC-01 gate); `python3 tools/dbt.py test` exits 0.
- [x] AC10 — `make -C tests/host fuzz-run FUZZ_SECONDS=60` finishes with no crash artefact; if no libFuzzer-capable compiler exists, the spec records that the gate could not run.
- [x] AC11 — `grep -n "BL-ELF-EMPTY-SYMTAB" docs/backlog.md` is empty. ROADMAP: LEG-35 row `DONE` pointing to this spec; the sentences at `:938` and `:1010-1013` no longer say LEG-35 is failing or remaining. `grep -rn "symtab_size_zero" tests/host` finds only the passing case. Historical `specs/SPEC-leg-*` / `SPEC-dup-01*` untouched.
- [ ] AC12 — **board-only (LEG-37)** — on an M5Stack CardPuter, flash kernel and sysbin, boot three times: (a) launcher grid lists the installed apps; (b) `hello_world` and one display app launch and exit normally; (c) no stack-overflow hook, end-of-stack watchpoint or watchdog reboot; (d) the main_task free-stack figure from `free` is recorded for each boot in this spec, the smallest ≥ 844 B (lowest on record, `loader.c:1346-1349`).

## Out of scope

- Requiring an `SHT_SYMTAB` to exist; multiple symtabs; `sh_info`; `SHT_DYNSYM`; per-symbol validation.
- The existing `sh_link` checks (kept, in `elf_parse.c` and as local guards in `load_read_symbols()`).
- `abi.h`, bspgen outputs, the QEMU bench, historical specs; ROADMAP edits beyond the three LEG-35 locations.

## Risks

- A toolchain path writing `sh_entsize` ≠ 16 would stop every app loading — `buildall` + AC12 + `readelf -S` on a built `.dap`.
- libappmeta silently drops a `.dap` that fails the check from the launcher grid — AC12(a).
- LEG-37: loader-path code on a physical board; main_task margin ≈ 800 B.
- Pin drift: marker deletion and both constants change together; gates read the git index (commit before you measure).
- ROADMAP conflicts with parallel branches: in-place edits on the three named lines only.
- Leftover claims: grep `LEG-35`, `symtab_size_zero`, `24 pinned`, `EXPECTED_XFAILS` and fix every hit.

## Open questions

- Q1 — One reason or two?
  Default: two (`DUNEOS_ELF_REJ_SYMTAB_ENTSIZE`, `DUNEOS_ELF_REJ_SYMTAB_SIZE`); `reject_value` = bad field, `reject_bound` = `sizeof(elf32_sym_t)`.
  Answer: default — two (`DUNEOS_ELF_REJ_SYMTAB_ENTSIZE`, `DUNEOS_ELF_REJ_SYMTAB_SIZE`); `reject_value` = bad field, `reject_bound` = `sizeof(elf32_sym_t)`. (PO, 2026-12-08)
- Q2 — Minimum size: one entry or two?
  Default: one entry (structural rule only; `app_main` presence stays a loader check at `loader.c:1630`).
  Answer: default — one entry (structural rule only; `app_main` presence stays a loader check at `loader.c:1630`). (PO, 2026-12-08)
- Q3 — Local `symcount == 0` guard in `load_read_symbols()`?
  Default: no; `open()` guarantees it and is the only path in.
  Answer: default — no; `open()` guarantees it and is the only path in. (PO, 2026-12-08)
- Q4 — Check in `check_section_extents()` or `check_section_table()`?
  Default: `check_section_table()`, after the `sh_link` checks for the same section.
  Answer: default — `check_section_table()`, after the `sh_link` checks for the same section. (PO, 2026-12-08)

## Board run (AC12)

Pending — not yet run on an M5Stack CardPuter. AC12 stays unchecked until the three boots are
recorded here: launcher grid, `hello_world` and one display app, no stack-overflow hook /
end-of-stack watchpoint / watchdog reboot, and the main_task free-stack figure of each boot from
`free` (the smallest must be >= 844 B).

| Boot | (a) grid | (b) apps | (c) no overflow/WDT | (d) main_task free stack |
| --- | --- | --- | --- | --- |
| 1 | pending | pending | pending | pending |
| 2 | pending | pending | pending | pending |
| 3 | pending | pending | pending | pending |

Bench evidence gathered instead, which does not replace the board run: on the 60 apps of
`dbt buildall` (board lilygo-t-embed-cc1101), `readelf -S` shows every `.symtab` with
`ES = 0x10` and an `sh_size` that is a multiple of 16; `make -C tests/host fuzz-run FUZZ_SECONDS=60`
ran (clang libFuzzer, 30 482 141 runs in 61 s) with no crash artefact.

## Roadmap record

Moved from `ROADMAP.md`, where the table row keeps its first sentence. Nothing was removed.

### LEG-35

**Status (full text)**

**DONE** — AC12 board run 2026-12-14 (main `fc8c2e7`): the device refuses an empty symtab with the right message. Code: `elf_parse.c` `check_section_table()` rejects a present `SHT_SYMTAB` whose `sh_entsize` is not `sizeof(elf32_sym_t)` (`DUNEOS_ELF_REJ_SYMTAB_ENTSIZE`) or whose `sh_size` is 0 or not a multiple of it (`DUNEOS_ELF_REJ_SYMTAB_SIZE`); corpus cases `symtab_size_zero`, `symtab_entsize_bad`, `symtab_size_not_multiple`

