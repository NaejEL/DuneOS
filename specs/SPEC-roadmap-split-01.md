Status: DELIVERED
Blocking questions: none
Priority: 1
Depends on: none
Files scope: specs/SPEC-roadmap-split-01.md, ROADMAP.md, project/roadmap/*.md, project/roadmap-closed.md, project/roadmap-archive.md, CLAUDE.md, tools/dbt/tests/test_roadmap_split.py, tools/dbt/tests/test_magic_literals.py, tools/dbt/tests/test_posix_inventory.py, tools/dbt/magic.py, .github/workflows/ci.yml, .harness/tmp-*, .gitignore
Delivered when: verifier approves, no board run (docs/tooling only)
Verified: factory-run-20261220-101921

# SPEC — ROADMAP-SPLIT-01: split ROADMAP.md below the tracked-file bound

## Context

`tools/dbt/tests/test_repo_dependencies.py::test_no_tracked_file_exceeds_the_size_bound` refuses any tracked blob above `MAX_TRACKED_BYTES` (262144 B). On origin/main `ROADMAP.md` is about 261460 B, so any branch that adds a line goes red (PR #270 BALA-01 is at 264849 B; NET-RAM-01, NET-FIX-01, OSAL-05 will hit it too). Two earlier one-off moves (`project/roadmap-closed.md`, `project/roadmap-archive.md`) bought only weeks.

Measured on `521c137d`: `## 6ter` runs from line 1188 to EOF (140 KB) but only ~20 KB is the app layer (intro, infrastructure, app families, first app, WIFISCAN-01); the rest are `###` subsections nested under it: Phase 26 and 27 (17 KB), "Milestone — Finished Xtensa product" (22 KB), "Pending board runs" (58.4 KB, 81 rows, 19 fully passed = 13.1 KB), Phase 28-34 plus M5CORE-01 (22 KB). `## 4` 49 KB, `## 4bis`-`4sexies` 26 KB, `## 6` 18.6 KB, `## 6bis` 19.4 KB, `## 5` 2.2 KB, head §1-§3 5 KB.

Readers of ROADMAP.md (git index): `test_magic_literals.py` (`DOCUMENTS` has `"ROADMAP.md"`; `test_roadmap_no_longer_owes_magic01` needs `**MAGIC-01**` ... `DONE` in §4quater and `MAGIC-05`); `test_posix_inventory.py::test_the_roadmap_targets_pse52_plus_extensions` (lines "The target is a **named", `- [x] **POSIX-01`, POSIX-07, in §6's POSIX subsection); the harness `tick_roadmap()` (`.claude/harness/hcore/chain.py`) ticks `- [ ]` lines naming a delivered spec only in `ROADMAP.md`. Prose references: ~76 "§6" (mostly "§6 Pending board runs"), §4sexies, §6bis, §6ter, "§4quater" in `tools/dbt/magic.py:4`, CLAUDE.md "Single file; `ROADMAP_v2.md` and `ROADMAP-legacy.md` were merged into it". No tracked file uses a `ROADMAP.md#anchor` link; the wiki may not link ROADMAP.

Also on main by mistake: six tracked scratch files `.harness/tmp-pr-body.md`, `.harness/tmp-size-*.txt`. Remove them from the index (`git rm --cached`, keep nothing) and make sure `.gitignore` ignores `.harness/` scratch files so they cannot come back.

## Scope

1. Cut and paste whole blocks out of `ROADMAP.md` into new files under `project/roadmap/` (layout D1). Moved text is byte-identical: no rewording, reflow or renumbering. Sole exception (review of PR #272): a relative link target written from the repo root is rewritten to resolve from `project/roadmap/` (`specs/…` and `docs/…` → `../../specs/…`, `../../docs/…`; `project/…` → `../…`), otherwise every cross-reference in the moved text is dead.
2. Every moved `##` and `###` heading keeps a stub in `ROADMAP.md`: the identical heading line, then one line linking to the file now holding the text, so "ROADMAP §6bis", "§4sexies", "Pending board runs" still resolve without editing specs or ADRs.
3. Re-point the two tests above to the file now holding each asserted line, without weakening any assertion. `ROADMAP.md` stays in `DOCUMENTS`; every new file is added.
4. Add `tools/dbt/tests/test_roadmap_split.py` with an early-warning bound; raise the CI `FLOOR` by the number of tests added, with the usual comment line.
5. Update the CLAUDE.md lines saying the roadmap is a single file (References entry and the status sentence) to name `ROADMAP.md` plus `project/roadmap/`; grep the tree for other "single file" roadmap claims and fix every hit.
6. Remove the six `.harness/tmp-*` files from the index and ignore them.

## Acceptance criteria

- [ ] AC1 — `git cat-file -s :ROADMAP.md` ≤ 122880 B.
- [ ] AC2 — Each `project/roadmap/*.md` ≤ 163840 B; `test_no_tracked_file_exceeds_the_size_bound` passes with `MAX_TRACKED_BYTES` unchanged (262144).
- [ ] AC3 — Nothing lost, moved blocks identical. With B the origin/main commit the cut was made from (named in the PR body): (a) every line of `git show B:ROADMAP.md` occurs, with at least the same count, in the concatenation of the new `ROADMAP.md`, `project/roadmap/*.md`, `project/roadmap-closed.md`, `project/roadmap-archive.md`, once the rewritten link targets of `project/roadmap/*.md` are mapped back to the root (Scope 1); (b) each moved block (PR body's old-heading → new-file table) is one contiguous byte-identical substring of its destination, after the same mapping; (c) lines in the new `ROADMAP.md` not in `git show B:ROADMAP.md` are only stub-pointer lines. The PR body contains the exact check command/script and its output.
- [ ] AC4 — Every `##` heading of `git show B:ROADMAP.md` is still present, byte-identical, in the new `ROADMAP.md`; each moved one is followed within 3 lines by a relative link to an existing `project/roadmap/*.md`. A heading "Pending board runs" exists in `ROADMAP.md` and holds the board-runs table header row.
- [ ] AC5 — `tools/dbt/tests/test_roadmap_split.py` has at least two tests reading the git index: one fails when `ROADMAP.md` or any `project/roadmap/*.md` exceeds 163840 B; one fails when a `ROADMAP.md` link to `project/roadmap/…` names a file absent from the index. Both pass; a `tmp_path` proof shows the size check failing on an oversized copy.
- [ ] AC6 — `pytest tools/dbt/tests/test_magic_literals.py tools/dbt/tests/test_posix_inventory.py` passes; the diff only changes the path(s) read and extends `DOCUMENTS`; no `assert` removed or loosened.
- [ ] AC7 — `python3 tools/dbt.py test` passes; CI `FLOOR` raised by exactly the number of tests added, with a comment naming ROADMAP-SPLIT-01.
- [ ] AC8 — `git grep -n -i "single file" -- CLAUDE.md CONTRIBUTING.md .claude/agents` returns no line describing the roadmap as one file; CLAUDE.md's References entry links `ROADMAP.md` and `project/roadmap/`.
- [ ] AC9 — The PR body contains the old-heading → new-file table and merge guidance for open branches: merge origin/main; for each ROADMAP hunk in a moved section, re-apply the same line edit in the file the table names; keep the hunk in `ROADMAP.md` if its section stayed.
- [ ] AC10 — `git ls-files .harness` lists none of the six `tmp-*` files; a new file `.harness/tmp-x.md` is ignored (`git check-ignore`).

## Out of scope

- Raising `MAX_TRACKED_BYTES` or exempting a path.
- Rewording, reordering inside a block, de-duplicating, correcting stale `ROADMAP.md:<line>` citations, changing any status or checkbox.
- Editing specs, ADRs or `docs/` to retarget references (stubs keep them valid).
- `.claude/harness/` (vendored claude-skills) and `.knowledge/` (generated, except its normal reindex).
- Kernel, apps, ABI, generated files.

## Risks

- **Concurrent edits**: BALA-01 (#270), NET-RAM-01, NET-FIX-01, OSAL-05 edit ROADMAP.md; their hunks will conflict or land in a stub. If main moves under this branch, redo the cut from the new tip and redefine B.
- **Auto-ticking**: `- [ ]` spec lines moved out of ROADMAP.md are no longer ticked by `tick_roadmap()` (D3).
- **Tight budget**: hence D2 and the 160 KiB early-warning test.
- **Size check read too early**: commit before measuring (index-reading tests).

## Decisions

- Q1/D1 — Layout. Default: ROADMAP.md keeps §1-§3, §5, §6 with its subsections, "Milestone — Finished Xtensa product" and "Pending board runs", plus stubs. Moved: `project/roadmap/delivered.md` (§4, §4bis-§4sexies, ~75 KB); `project/roadmap/apps.md` (§6bis plus the §6ter app layer up to "### Phase 26", ~40 KB); `project/roadmap/platform.md` (Phases 26, 27, 28, 28.5, 29-34 and M5CORE-01, ~39 KB).
- Q2/D2 — Move the 19 fully passed board-run rows? Default: yes, verbatim to `project/roadmap/board-runs-passed.md`, stub line under the table, rule "a row whose run fully passed moves there" stated above the table.
- Q3/D3 — Moved `- [ ]` spec lines. Default: accept manual ticking, say so in the PR; the orchestrator files a claude-skills issue to make `ROADMAP_FILES` configurable. No duplicate lines in ROADMAP.md.
- Q4/D4 — Byte-identity check as a committed test? Default: no; run once, paste command and output in the PR.
- Q5/D5 — Existing `project/roadmap-closed.md`, `project/roadmap-archive.md`: leave in place, unchanged, linked from the new files.
- Q6/D6 — Merge order: ROADMAP-SPLIT-01 first, then each open branch merges origin/main per AC9.
