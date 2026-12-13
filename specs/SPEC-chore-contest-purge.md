Status: DELIVERED
Blocking questions: none
Files scope: profiles/cardputer-contest/** (rename), tools/dbt/tests/test_ci_matrix.py, tools/dbt/tests/test_flashimg_profile.py, CLAUDE.md, ROADMAP.md, sdkconfig.defaults, apps/user/i2cscope/i2cscope.c, apps/user/launcher/launcher.c, sdk/display/include/duneos/gfx.h
Priority: medium (public-launch prep — de-contest the live/public surface)

# SPEC-chore — Remove CardPuter-contest framing from the live/public surface

## Context
The M5Stack CardPuter contest (deadline 2026-08-07) is over. Ahead of the public launch (end-Dec-2026/early-Jan-2027) the project must read as a general ESP32-S3 OS, not a contest entry. The CardPuter stays as the primary **dev board** — only the "contest" framing is removed. This purge touches **live/public files only**. ADRs (`docs/adr/*`), specs (`specs/*`), and historical audits (`docs/audit-*.md`, `docs/cli-audit-*.md`) are immutable records and are LEFT UNTOUCHED. `README.md` is excluded here — it gets a full separate rewrite. `.knowledge/` is auto-generated (reindex at the end).

## Scope
- **Rename the profile** `profiles/cardputer-contest/` → `profiles/cardputer-full/` (git mv the dir; update the `name:`/description inside `profile.yaml` and any in-file "contest" wording to "full"/"full-featured image"). The profile CONTENT (its app list) stays identical.
- **Update every live reference to the old profile name**:
  - `tools/dbt/tests/test_ci_matrix.py` — the hardcoded `check_profiles`/`build_profiles` expectations and the representative-profile scoring comments that name "cardputer-contest" (and its "44 distinct apps") → "cardputer-full". The CI matrix is DERIVED from the `profiles/` listing, so the discover logic needs no change, only the test's expected values + comments.
  - `tools/dbt/tests/test_flashimg_profile.py:311` `system.load_profile("cardputer-contest")` → "cardputer-full".
  - Any other live reference the grep below finds (init.yaml, profile cross-refs, capability_map, system.py).
- **Purge "contest" wording** from the live docs/config/comments (reword, don't just delete if the sentence carries real meaning):
  - `CLAUDE.md` — remove contest framing.
  - `ROADMAP.md` — remove contest framing ONLY (do not restructure or restate phase status; a separate ROADMAP refresh handles that).
  - `sdkconfig.defaults` — the contest comment.
  - `apps/user/i2cscope/i2cscope.c`, `apps/user/launcher/launcher.c`, `sdk/display/include/duneos/gfx.h` — code comments mentioning the contest.

## Out of scope
- `README.md` (full rewrite handled separately).
- `docs/adr/**`, `specs/**`, `docs/audit-ram-2026-06.md`, `docs/cli-audit-2026-06.md` (historical records — do not edit).
- `.claude/harness/**` (harness internals).
- Any functional/behaviour change — the profile content, app lists, and build output must be byte-identical except for the directory/name change.

## Acceptance criteria
- [ ] AC1 — `profiles/cardputer-contest/` no longer exists; `profiles/cardputer-full/` exists with the same files (git shows a rename, not delete+add losing history where possible); `profile.yaml` `name` is `cardputer-full` and its app list is unchanged (diff of the app list is empty).
- [ ] AC2 — `git grep -il contest -- . ':(exclude)docs/adr' ':(exclude)specs' ':(exclude)docs/audit-*' ':(exclude)docs/cli-audit-*' ':(exclude).knowledge' ':(exclude)README.md' ':(exclude).claude'` returns **zero** files (no contest reference remains in the live/public surface defined above).
- [ ] AC3 — `PYTHONPATH=tools python -m pytest tools/dbt/tests -q` is GREEN, including test_ci_matrix.py and test_flashimg_profile.py updated to the new profile name. The derived CI matrix now lists `cardputer-full` where it listed `cardputer-contest`.
- [ ] AC4 — The renamed profile still builds an image: `python tools/dbt.py system check cardputer-full` (or the equivalent dbt entry) resolves the profile without error; no dangling reference to the old name anywhere in `tools/` or `profiles/`.
- [ ] AC5 — No kernel/app behaviour change: `DUNEOS_ABI_VERSION` unchanged; `git diff --stat` touches no kernel/ or arch/ source (only the profile dir, tests, CLAUDE.md, ROADMAP.md, sdkconfig.defaults, and the three comment edits).
- [ ] AC6 — README.md, ADRs, specs, and historical audits are unmodified (`git diff` shows none of them).

## Risks
- The CI build matrix is derived from the profiles/ dir; renaming changes which profile name CI builds. Confirm the discover logic picks up `cardputer-full` and the test expectations match (AC3). Any `.github/workflows` hardcoded profile name must be updated too — grep for it.
- test_ci_matrix.py has a representative-profile scoring heuristic keyed on distinct-app count; the renamed profile keeps the same content so the heuristic still selects it — only the asserted name changes.
- If any board `init.yaml` or deploy default references `cardputer-contest`, it must be updated or the image build breaks.
