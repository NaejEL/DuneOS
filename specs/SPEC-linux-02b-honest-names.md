# SPEC — LINUX-02B: a Linux name only for a tool that keeps its contract

Status: APPROVED (owner 2026-12-23)
Blocking questions: none
Files scope: apps/system/bin/nano/**, apps/system/bin/edit/**, apps/system/bin/fwupdmgr/**, apps/system/bin/companion/**, apps/system/**, apps/user/**, sdk/**, kernel/duneos_kernel/include/duneos/**, boards/**, profiles/**, tests/**, tools/dbt/**, docs/**, project/**, specs/**, mkdocs.yml, CHANGELOG.md, ROADMAP.md, CLAUDE.md, .github/workflows/ci.yml
Delivered when: the verifier approves, CI is green, and LINUX-02's own board runs pass on a build of this branch.
Verified: factory-run-20261223-191021

## Context
Owner, 2026-12-23: "je veux pas singer des apps dont on ne remplit pas le contrat". ADR 083 asks for the Linux name when a counterpart exists. It does not yet say what the name promises. Two commands of LINUX-02, not merged yet, take a name they do not honour:
- `nano`: every key a `nano` user knows is a Ctrl chord (Ctrl-X, Ctrl-O), and none works: `Esc` is the only command key. It was `edit`.
- `fwupdmgr`: on Linux it talks to the fwupd service and its online catalogue, for every device of the PC. Ours updates only the board's second chip, from a file already on the device. It was `fwupd`, which is also the name of a Linux service.

## Scope
1. **`nano` becomes `edit` again**, in every place: folder, manifest, messages, profiles, the file explorer, tests, docs, the renamed-commands lists. Its prompts are its own plain words; it no longer quotes nano's menu names (`^O Write Out`).
2. **`fwupdmgr` becomes `companion`**, after `/dev/companionN`: `companion list`, `companion check`, `companion update [ID] [--dry-run] [--yes] [--force --reason "<why>"]`. Behaviour, safety checks, exit statuses and the log are unchanged. State files that carry the old name follow it.
3. **ADR 083** gets the rule, in these terms: a command takes a Linux name only when someone who knows the Linux tool succeeds with its ordinary use; missing options are refused by name; otherwise it takes its own name, with the reason written. The table of names with no Linux counterpart gains `edit` (closest: `nano`, whose Ctrl keys the keyboard layer does not deliver) and `companion` (closest: `fwupdmgr`, which needs the fwupd service). `wpa_supplicant`/`wpa_cli` stay: same configuration file, same commands, the missing control socket is documented.
4. No alias, no compatibility path: `nano`, `fwupdmgr` and `fwupd` answer "command not found".

## Acceptance criteria
- [ ] AC1 — No in-tree file outside `specs/`, `CHANGELOG.md`'s history and ADR 083's table names `nano` or `fwupdmgr` as a DuneOS command. The verifier checks with `git grep`; the existing old-names test of LINUX-02 covers code, profiles and scripts with the two new pairs.
- [ ] AC2 — The host tests of both tools pass under the new names, with the same cases; `companion`'s argument tests cover the three verbs and refuse `get-devices`.
- [ ] AC3 — `apps/user/files` opens a text file with `edit` (its test follows).
- [ ] AC4 — `dbt system check` and `system size` pass for every CardPuter profile; the images are not larger than at 83501445.
- [ ] AC5 — ADR 083 has the rule and the two rows; `docs/user/editing-text.md`, `docs/user/companion-firmware.md` and `docs/user/commands.md` follow. No ticket ID in `docs/user` or `docs/dev`.
- [ ] AC6 — `python3 tools/dbt.py test`, `buildall` and the CardPuter kernel build pass; the ABI number is unchanged; the CI floor follows the collected count.

## Notes for the Builder
- Commit before the full pytest run and give it TMPDIR=/home/naej/repos/DuneOS.harness-wt/_tmp and more than 20 minutes: the PC is loaded.
- The only way to put a file back is `git show <rev>:<path> > <path>`; `git mv` is fine. No other git command that rewrites the working tree, the index or a past commit, and no forced deletion: even a refused attempt ends the run. No worktree, no board, no serial port. Never commit dependencies.lock or .duneos_board.
