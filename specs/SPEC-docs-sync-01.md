Status: DELIVERED
Blocking questions: none
Files scope: ROADMAP.md, docs/dev/legacy-audit.md, docs/dev/**, docs/user/**, docs/index.md, docs/adr/**, docs/assets/screenshots/**, mkdocs.yml, CLAUDE.md, CHANGELOG.md, README.md, tools/dbt/tests/test_gates_cover.py, .claude/agents/factory-builder.md, specs/SPEC-docs-sync-01.md, .knowledge/**
Depends on: none
Priority: 1

# SPEC — DOCS-SYNC-01: ROADMAP back under the size bound, wiki matches main

## Context

**Base.** The worktree HEAD is `bc42e223`. It is one merge behind `origin/main` (`b72f05c2`, PR #188 SHELL-ARGS-01). On `origin/main`, `ROADMAP.md` is **262141 B**. The bound is `MAX_TRACKED_BYTES = 256 * 1024` = 262144 B, enforced by `tools/dbt/tests/test_repo_dependencies.py::test_no_tracked_file_exceeds_the_size_bound`. Only 3 B are left.

**The section to move.** It starts at the heading `## 5. Technical debt — the 2026-09 legacy audit` (line 1090 at HEAD). It ends just before the `---` line that precedes `## 6. Phases — what comes next`. It weighs **29090 B** and has these subsections:
- Where these findings come from
- Why a Milestone 0
- Milestone 0 to Milestone 3 tables
- What the bench cost
- Deferred
- Findings rejected
- Remaining execution order

**What the section holds.**
- Rows LEG-01 to LEG-41, plus STACK-01 and TLSF-ARENA.
- Every row is DONE or FIXED except:
  - **LEG-23**: `PARTIAL`, the first tag is pending.
  - **LEG-24**: Deferred, a documented stub until Phase 28.
  - **TLSF-ARENA**: Deferred, it needs a lock decision.
- Other parts of ROADMAP refer to §5 by number:
  - line 9: "its own section with its own milestones (§5)"
  - line 66: "its own section (§5)"
- LEG-37 is cited about 30 times outside §5, as a rule ("LEG-37 run"). Those citations stay valid.

**Links into the section.**
- No tracked file contains `ROADMAP.md#`. Only `.knowledge/index.sqlite` matches, and it is generated.
- Prose pointers to the section:
  - `CLAUDE.md:231` ("carries the legacy-audit debt (LEG-01…LEG-38) as its own section")
  - `CLAUDE.md:332` (References)
  - `README.md:104` ("the legacy-audit debt live in ROADMAP.md")
  - `docs/dev/contributing.md:115-116`
  - `.claude/agents/factory-builder.md:77` ("A new host suite is … counted in ROADMAP's LEG-17 row")

**Tests that read ROADMAP.md, read from the git index:**

| Test | What it reads | Text after the move |
|---|---|---|
| `test_gates_cover.py`: `roadmap_row()`, `test_the_roadmap_suite_count_matches_the_makefile`, `test_the_closed_rows_are_marked_done[LEG-17/18/19/21]`, `test_leg_18_records_the_board_that_closed_it` | the rows `\| LEG-17 \|` (the `N suites` count must equal the `tests/host/Makefile` TESTS count, 90 on origin/main), `\| LEG-18 \|` ("on-board", "cardputer"), LEG-19, LEG-21 (ending `\| DONE \|`) | **moves**: the test must read `docs/dev/legacy-audit.md` |
| `test_magic_literals.py`: `DOCUMENTS`, `test_roadmap_no_longer_owes_magic01` | §4quater (MAGIC-01 "DONE", "generator-known", "(g)", MAGIC-05) | stays in ROADMAP, no change |
| `test_posix_inventory.py::test_the_roadmap_targets_pse52_plus_extensions` | the §6 POSIX lines | stays, no change |
| `test_one_elf_reader.py::test_no_tracked_file_cites_a_moved_header_at_its_old_path` | every tracked prose file | the content does not change, so the result does not change |
| `test_repo_dependencies.py` (size bound) | every tracked file | the target of this spec |

**Rows cut for size since 2026-12-14.** The pre-trim text is in `git show <commit>^:ROADMAP.md`.

| Commit | What was cut |
|---|---|
| `e9814dd5` (merge of #188) | `- [~] **SHELL-ARGS-01** (\`specs/SPEC-shell-args-01.md\`): no bin runs without its args; /tmp keeps 8 KiB for them. Board run open.` became `- [x] **SHELL-ARGS-01**: done.`, with no spec link. The board run of 2026-12-16 is recorded in the spec ("Board run (orchestrator, 2026-12-16)"). |
| `1a917c5b` | The §6 row `\| GFX-AUTO-01 ([spec](specs/SPEC-gfx-auto-01-banded-draw.md)) \| M + T \| Run 2026-12-16 passed (see spec); open: owner visual check, radar on T-Embed. \|` became `\| GFX-AUTO-01 \| M + T \| See spec. \|`. |
| `0d587652` | The GFX-AUTO-01 milestone bullet: 5 lines (`GFX_MODE_AUTO`, `GFX_MODE_BANDED`, `gfx_frame`, `gfx_frame_region`, `gfx_set_band_height`, `gfx_effective_mode`; migrated apps; `test_gfx_band`; ADR 058 link) cut down to a pointer. |
| `c068d8d8`, `d366b848` | The SHELL-SPAWN-01 bullet (line ~294: "Host and build gates done: `duneos_child_*` exports, streaming `/bin` pipes, Ctrl-C, `usb_shell` stack 20480 to 12288 B"). The SCRIPT pipeline bullet ("the threaded model of [ADR 034]…", "of up to four stages; the `/tmp` spool stays for mixed ones"). The SHELL-SPAWN-01 §6 row (headless command list; "Board run 4 (3b864637): all pass … except M11"). The Phase 24.5 paragraph (Nygard format sentence; ADR count). |
| `e8190863` | The MEM-01 bullet (D1-D7 detail) and the MEM-01 B0-B9 §6 row. |
| `deb7d07a`, `451c13c3` (SETTINGS-08), `34cf3be3` (SETTINGS-07), `2c597a81` (SETTINGS-04) | Bullet detail and §6 board-run checklists. |
| `86ba8997` (SETTINGS-02/03) | This one moved its detail into the specs' "Measurements" sections and linked them. It is **not** an amputation. |

**Merges since 2026-12-01.** All of these are on origin/main:
- SHELL-SPAWN-01 (#184)
- PROC-01 (#182)
- SHELL-BG-01 (#181)
- SHELL-ARGS-01 (#188)
- TWDT-01 (#186)
- PSRAM-EXEC-01 (#180)
- HEAP-PSRAM-01 (#183, `factory/heap-pool-psram`)
- DBT-BUILDDIR-01 (#185)
- RESET-01 (#176)
- GFX-AUTO-01 (#179)
- MEM-01 (#174)

**RAM-02 (#187) is not merged.**

**Docs already updated.** Most user and dev pages were updated in the same PRs, and the remaining stale claims are listed under AC10-AC21:
- `running-apps.md`: `run -b`, `&`, Ctrl-C, the `kill` request, streaming pipes, SHELL-ARGS-01
- `kernel-internals.md`: TWDT-01, HEAP-PSRAM-01
- `flashing.md`: RESET-01, DBT-BUILDDIR-01
- `build-and-flash.md`: `--no-psram-exec`
- `graphics.md`: GFX-AUTO-01

**ADRs.** `docs/adr/` holds **61** ADRs, 000 to 060, with no gap.
- `CLAUDE.md` says 60 ("000 to 057, 059 and 060").
- `ROADMAP.md:260` says 59.
- `abi.h` has `DUNEOS_ABI_VERSION 7` and `"0.7.0"`.

**Docs tooling.**
- mkdocs is **not installed** locally: `python3 -c "import mkdocs"` raises ModuleNotFoundError.
- `.github/workflows/docs.yml` runs `mkdocs build --strict` only on a push to `main` that touches `docs/**` or `mkdocs.yml`. It never runs on a PR.
- Wiki convention: a link out of the wiki uses `https://github.com/NaejEL/DuneOS/blob/main/<path>`, as in `abi.md` and `adding-a-board.md`.

**Screenshots.**
- `docs/assets/screenshots/app-*.png` (6 files) are mockups from `dc4ec6e9`.
- The dbt TUI captures (`dbt-dashboard.png`, `dbt-board-picker.png`, `dbt-profiles.png`) predate three `tui.py` commits (`5d8f290f`, `fad08902`, `72f2c8e9`). These commits renamed internal action ids (`build-all` became `apps-all`) and error messages. The binding labels ("Build All", "Build App") did not change.

## Scope

1. Merge `origin/main` into the branch first, as a merge commit.
2. Move §5 out to `docs/dev/legacy-audit.md` and add the page to the MkDocs nav.
3. Leave a short §5 in ROADMAP: a pointer plus the open rows.
4. Point `test_gates_cover.py` at the new file.
5. Fix every prose pointer.
6. Restore the amputated rows.
7. Reconcile the ROADMAP status of the merged features with their spec records.
8. Fix the stale wiki, README and CLAUDE.md claims listed below, against the code.
9. Mark the app mockups as mockups.
10. Add one CHANGELOG entry.

## Acceptance criteria

- [ ] **AC1 — base merged.** `git merge-base --is-ancestor b72f05c2 HEAD` exits 0. It is a merge, not a rebase or an amend.
- [ ] **AC2 — the moved text is kept.** `docs/dev/legacy-audit.md` exists. Let BASE be the `origin/main` commit merged in AC1. Take the text of `git show BASE:ROADMAP.md` from the line after `## 5. Technical debt — the 2026-09 legacy audit` up to (excluding) `\n---\n\n## 6. Phases`. Then:
  - Replace `](https://github.com/NaejEL/DuneOS/blob/main/` with `](` in the new file.
  - BASE's text must appear in the result as one contiguous block, byte for byte. The verifier checks this with a short `python3` snippet.
  - The only allowed differences are a page title and a preamble before the block.
- [ ] **AC3 — no broken link in the new page.** `docs/dev/legacy-audit.md` has no Markdown link whose target starts with `specs/`, `docs/`, `tools/`, `kernel/`, `../` or `tests/`. Links out of the wiki use the GitHub blob URL.
- [ ] **AC4 — nav.** `mkdocs.yml` `nav` has an entry `dev/legacy-audit.md` under "Kernel & contributing". The file parses with `yaml.safe_load`, the same way `test_release_online.py` does it. The page is not in `exclude_docs`.
- [ ] **AC5 — ROADMAP §5 is a stub.**
  - `ROADMAP.md` still has a `## 5.` heading, so the references at lines 9 and 66 stay true.
  - Under it: at most 15 lines of prose that link `docs/dev/legacy-audit.md`.
  - Then only the open rows: LEG-23, LEG-24 and TLSF-ARENA, with their BASE text and column headers.
  - No other `| LEG-` row and no `| STACK-01 |` row starts a line in `ROADMAP.md`.
- [ ] **AC6 — size.** `git cat-file -s :ROADMAP.md` is ≤ 245760 B (240 KiB). That leaves at least 16 KiB under the bound, counting the restorations. `MAX_TRACKED_BYTES` in `test_repo_dependencies.py` is unchanged.
- [ ] **AC7 — the test follows the text.**
  - `tools/dbt/tests/test_gates_cover.py` reads the LEG-17/18/19/21 rows from `docs/dev/legacy-audit.md`, through `blob()`, from the index.
  - The LEG-17 row there states the current `tests/host/Makefile` suite count.
  - No other test is modified.
  - `.claude/agents/factory-builder.md:77` says that a new host suite is counted in `docs/dev/legacy-audit.md`'s LEG-17 row (see Q3).
- [ ] **AC8 — pointers.** `git grep -n "legacy-audit debt\|LEG-01…LEG-38"` on tracked files outside `specs/` and `.knowledge/` returns no line that places the debt in ROADMAP. These are updated to name `docs/dev/legacy-audit.md`:
  - `CLAUDE.md` (lines ~231 and ~332)
  - `README.md:104`
  - `docs/dev/contributing.md:115-116`

  The LEG range is stated as LEG-01…LEG-41.
- [ ] **AC9 — rows restored.**
  - The SHELL-ARGS-01 bullet links `specs/SPEC-shell-args-01.md`, carries its one-line summary, and records the 2026-12-16 board run on both boards. It notes that the refusal path is covered by host tests only.
  - Each amputation listed in Context is restored from `git show <commit>^:ROADMAP.md`, except `86ba8997`. Wording may be updated only where a later fact changed it. Each such fact is cited from its spec.
  - The PR description lists each restored row with its source commit.
- [ ] **AC10 — ROADMAP status = spec records.**
  - TWDT-01: `[x]`. The spec's "Board run 2026-12-16" passed on both boards.
  - SHELL-ARGS-01: `[x]`.
  - SHELL-SPAWN-01: stays `[~]`, with M11 named as open.
  - PSRAM-EXEC-01: the bullet, the §6 table and `docs/dev/psram-app-exec.md` (line 6 and the "Decision and what is left" paragraph at ~276) all state the same open items, matching that page's "Default-on board run" section (see Q5).
  - GFX-AUTO-01: the §6 row names its open items (owner visual check, radar on T-Embed).
  - `ROADMAP.md:260`: "holds 61 today".
- [ ] **AC11 — CLAUDE.md.**
  - Both ADR count sentences say **61**, numbered 000 to 060.
  - The Implementation Status table marks open no item that ROADMAP marks `[x]`, for the features of this spec.
  - No sentence tells a `dbt` user to delete an `sdkconfig` or run `fullclean` when switching boards. Only a raw `idf.py` in `build/` gets that advice. This matches DBT-BUILDDIR-01 and `docs/user/flashing.md:90-93`.
- [ ] **AC12 — `docs/user/running-apps.md` matches the shell.**
  - **Built-ins.** The page no longer calls `ls`, `cat`, `free`, `klog` built-ins. The built-ins named are exactly those of `is_builtin()` in `apps/system/shell_core/shell_cmds.c`: `cd pwd echo run exit help test [ set source . break continue`. The other commands are the 33 bins of `apps/system/bin/`.
  - **Foreground commands.** The sentence "A command you run in the foreground (`ls`, `ping`, ...) runs inside the shell, so it is not in `ps` and cannot be killed separately" is replaced. The new text says: a foreground command is a child in its own task, `ps` in another shell lists it, and `kill <name>` from another shell stops it (`$?` 143).
  - **`wc < file` example.** The page carries one. Its output follows `apps/system/bin/wc/wc.c` (`%8ld` columns, no file name for stdin). It is either computed from a file whose content the example shows, or written as a format placeholder. No invented figure.
  - **Quoted output.** Any quoted output of `ps`, `kill`, `stop`, `start`, `[bg]` or the arguments refusal is character-for-character a string from:
    - `ps.c` (header `NAME             DATA   STACK use/rsv     HEAP use/rsv`)
    - `kill_cli.c`
    - `stop.c`, `start.c`
    - `shell_cmds.c:405`
    - `shell_exec_args.h:68-71`
  - **Streaming pipes.** The "two to four" stage limit agrees with `SHELL_STREAM_MAX`.
- [ ] **AC13 — `docs/dev/writing-an-app.md`.**
  - Line 32: the parenthesis "(the shell's output for a captured app)" is gone.
  - Line 60: the `heap_size` row no longer says "`0` → global heap (captured mode)". It says what 0 means for a shell child, in line with lines 136-148 of the same page.
- [ ] **AC14 — captured-only warnings.** These pages say their static-BSS or captured warnings apply only to a captured run, which only the QEMU payload makes since SHELL-SPAWN-01. A spawned app's static buffers are inside its slot (CLAUDE.md lesson):
  - `docs/dev/sdk/input-intents.md:99-105`
  - `docs/dev/sdk/ui-toolkit.md:13` and `:172-177`
  - `docs/dev/sdk/sensors-battery.md:310-315`
  - the note at `docs/dev/sdk/graphics.md:143-149`
- [ ] **AC15 — TWDT-01 for app authors.** Near "To wait on input alongside other sources" (line ~135), `docs/dev/sdk/input-intents.md` documents `duneos_input_select()`, declared at `sdk/input/include/duneos/input.h:204-207`. It states the rule "never read `select() <= 0` as a timeout" and links ADR 060 by GitHub URL.
- [ ] **AC16 — ABI pages.**
  - `docs/dev/abi.md:66-79` shows `DUNEOS_ABI_VERSION 7` / `"0.7.0"` and says "the version is **7**". It names what ABI 7 added, taken from `CHANGELOG.md` `[0.7.0]`.
  - `README.md:22` and `:104` say ABI v7.
- [ ] **AC17 — phase status in README and architecture.** `README.md:104` and `docs/dev/architecture.md` ("Roadmap status", lines ~123-141) state Phase 26 and Phase 27 as ROADMAP does: Phase 27 is "NOT STARTED in-tree", with draft PRs held. Neither says Phase 27 is "underway".
- [ ] **AC18 — RAM gate page.** `docs/dev/dbt/system-images.md:343` keeps describing what `tools/dbt/rambudget.py:267-290` computes. It adds that, since HEAP-PSRAM-01, the kernel puts heap pools above 8 KiB in PSRAM on PSRAM boards, so the gate over-counts internal RAM there.
- [ ] **AC19 — unverified gesture removed.** `docs/user/flashing.md:219-221` no longer claims that holding BOOT while the watchdog reboots enters download mode (see Q4). The confirmed fallback stays: G0 or the knob at reset.
- [ ] **AC20 — PSRAM page label.** The nav label of `dev/psram-app-exec.md` no longer says "(study)". It is the default on the T-Embed.
- [ ] **AC21 — mockups marked.** Every reference to `app-*.png` has the word "mockup" in its alt text:
  - `docs/user/running-apps.md:141-143` (whose caption "These are renders" also says mockups)
  - `docs/user/the-launcher.md:10`
  - `docs/user/what-is-duneos.md:12-13`

  `docs/assets/screenshots/README.md` also lists `dbt-board-picker.png` under the real captures. No PNG is added or changed.
- [ ] **AC22 — CHANGELOG.** `CHANGELOG.md` `## [Unreleased]` has one DOCS-SYNC-01 entry: the legacy audit moved to `docs/dev/legacy-audit.md`, and the wiki was resynced. `test_release_version.py` still passes.
- [ ] **AC23 — gates.**
  - All work is committed in **new** commits before measuring: no amend, no force-push.
  - `python3 tools/dbt.py test` then exits 0.
  - The PR states whether `python3 -m mkdocs build --strict` ran. If mkdocs can be installed into a scratch target, it must pass. Otherwise the PR says it did not run.
- [ ] **AC24 — scope.** `git diff --name-only BASE...HEAD` only lists files in *Files scope*. Under `tools/` it lists only `tools/dbt/tests/test_gates_cover.py`. Everything is in English.

## Out of scope

- Any code change: kernel, apps, `tools/dbt/*.py`, `rambudget.py`.
  - Adding `ps`/`kill`/`stop`/`start` to `cmd_help` is PROC-01's open follow-up, and it stays in ROADMAP.
- Raising `MAX_TRACKED_BYTES`.
- bspgen-generated files and ADR bodies: an ADR changes only if one of its own claims is false.
- `specs/*` other than this file: they are historical, even when they say "ROADMAP §5".
- New or regenerated screenshots. SHOTS-01 will replace these 6 files with device captures, at 240×135 on the CardPuter unless SHOTS-01 says otherwise:
  - `app-launcher.png`
  - `app-radar.png`
  - `app-snake.png`
  - `app-tetris.png`
  - `app-files.png`
  - `app-g_shell.png`
- The dbt TUI captures: the visible labels have not changed.
- RAM-02: not merged.
- `.claude/harness/**`.

## Risks

- **mkdocs is not gated on PRs.** A broken link only shows after the merge, in the Pages job. Some pages already use relative links into `adr/` or `../../specs/`: `usb-mtp.md:3`, `graphics.md:141`, `system-images.md:350`, `ui-toolkit.md`, `sd-card-admin.md`, `port-inventory.md`, `usb-msc-shared-spi.md`, `the-sdk.md:145`. Whether `--strict` tolerates them cannot be checked here. New text must use the GitHub URL convention.
- **Tests read the git index.** Running the gates before committing measures the previous tree (CLAUDE.md, "Commit before you measure").
- **The LEG-17 count keeps moving.** Every future host suite bumps it, now in the new file. If `factory-builder.md` is not updated, the next Builder edits ROADMAP and the test goes red.
- **Restorations eat the headroom.** If AC6 cannot be met with every row restored, restore all spec links and statuses first and report the overflow. Never cut other rows.
- **Status changes.** Marking an item `[x]` without its spec's board-run record would be an invented status. Each change cites the record.
- `test_release_online.py`: `docs/user/web-flash.md` must contain no `x.y.z` version and no board id. Edits there must keep that.
- A half-corrected claim (CLAUDE.md lesson): each fixed claim (ADR count, ABI version, `/tmp`, captured) must be grepped and fixed everywhere it appears in the wiki.
- `.knowledge/*` is regenerated by hooks. If a guard refuses it, move it aside or restore it with `git show origin/main:<file>`.

## Open questions

- Q1 — The moved text must be kept as is, but its repo-relative links (`specs/…`, `docs/adr/…`) break from `docs/dev/`. Options: (a) rewrite them to GitHub blob URLs, (b) keep them relative and exclude the page from mkdocs, (c) prefix `../../`.
  Default: (a). It follows the wiki convention and keeps the page in the nav, and AC2 normalises the prefix before comparing.
  Answer: (a). It follows the wiki convention and keeps the page in the nav, and AC2 normalises the prefix before comparing. (default applied automatically)
- Q2 — Should the open rows (LEG-23, LEG-24, TLSF-ARENA) stay in both files?
  Default: yes. `legacy-audit.md` is the full record, with a preamble saying that ROADMAP §5 tracks the live status of these three rows. ROADMAP keeps only them.
  Answer: yes. `legacy-audit.md` is the full record, with a preamble saying that ROADMAP §5 tracks the live status of these three rows. ROADMAP keeps only them. (default applied automatically)
- Q3 — `.claude/agents/factory-builder.md:77` (repo-specific section, outside the harness markers) points at the LEG-17 row in ROADMAP. Edit it?
  Default: yes, change that one line only. If a guard refuses the write, leave it and say so in the PR.
  Answer: yes, change that one line only. If a guard refuses the write, leave it and say so in the PR. (default applied automatically)
- Q4 — `flashing.md:219-221` (BOOT held during a watchdog reboot enters download mode) is not owner-confirmed: a software reset may not re-latch the strapping pins.
  Default: remove the paragraph and keep only the confirmed gestures (G0 / knob at reset) and the PC-side commands.
  Answer: remove the paragraph and keep only the confirmed gestures (G0 / knob at reset) and the PC-side commands. (default applied automatically)
- Q5 — The PSRAM-EXEC-01 status disagrees between the ROADMAP bullet ("board run open"), `8c9d31a7` ("§6 row closed") and `psram-app-exec.md` (line 6 "pending", line ~276 "Open: …", plus a passed "Default-on board run" section).
  Default: the board run is recorded as passed (2026-12-16). Only the items that page lists as not measured stay open (launcher median, like-for-like load table, LEG-37 load path), and the bullet stays `[~]` while any remain.
  Answer: the board run is recorded as passed (2026-12-16). Only the items that page lists as not measured stay open (launcher median, like-for-like load table, LEG-37 load path), and the bullet stays `[~]` while any remain. (default applied automatically)
- Q6 — HEAP-PSRAM-01 says "T-Embed run pending", but the PSRAM-EXEC-01 run shows radar's 49 KiB pool in PSRAM on the T-Embed.
  Default: keep it pending. Add a pointer to that observation, but do not close it without a run aimed at HEAP-PSRAM-01.
  Answer: keep it pending. Add a pointer to that observation, but do not close it without a run aimed at HEAP-PSRAM-01. (default applied automatically)
- Q7 — Should the dbt TUI captures be regenerated?
  Default: no. The labels shown did not change.
  Answer: no. The labels shown did not change. (default applied automatically)
