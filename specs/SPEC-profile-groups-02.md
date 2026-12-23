# SPEC — PROFILE-GROUPS-02: every profile takes its commands from the group

Status: APPROVED (owner 2026-12-23: "Tu me rappelles le but des métapaquets ?")
Blocking questions: none
Priority: 2
Files scope: specs/SPEC-profile-groups-02.md, profiles/**, tools/dbt/**, apps/system/bin/sh/duneos.yaml, apps/system/bin/nano/duneos.yaml, apps/system/bin/fwupdmgr/duneos.yaml, apps/system/bin/usbmode/duneos.yaml, apps/system/bin/evtest/duneos.yaml, apps/system/bin/iw/duneos.yaml, apps/system/bin/wpa_cli/duneos.yaml, apps/system/bin/i2cdetect/duneos.yaml, apps/system/bin/gpio/duneos.yaml, apps/system/bin/battery/duneos.yaml, boards/guition-jc4880p443c/ram_budget.yaml, boards/lilygo-t-embed-cc1101/board.yaml, boards/lilygo-t-embed-cc1101/ram_budget.yaml, boards/m5stack-cardputer/ram_budget.yaml, tests/board/**, docs/dev/**, docs/user/**, docs/adr/**, .github/workflows/ci.yml, CHANGELOG.md, ROADMAP.md, project/**
Depends on: LINUX-02 (the command names)
Delivered when: the verifier approves AND the orchestrator has flashed the changed default profile of the CardPuter, the T-Embed, the M5Stack Core and the Guition, and run `tests/board/profile-groups-02.yaml` green on each, with three boots per board (LEG-37).

## Context
PROFILE-GROUPS-01 introduced `profiles/groups/cli-core.yaml` so that a new command reaches every image without anybody remembering it. It converted 7 profiles of 17. The Guition's default profile is still a hand-written list, and it lacks `grep`, `sed`, `find`, `head`, `tail` and `sh`: on 2026-12-23 every `for` line on that board answered `sh: command not found`, because a PSRAM shell hands compound lines to `/bin/sh`.
Two causes:
1. Nine other profiles name their commands by hand: `cardputer-default`, `cardputer-net`, `esp32c3-devkitc-default`, `esp32p4-devkitm-default`, `esp32s3-devkitc-default`, `guition-jc4880p443c-default`, `kincony-a16-default`, `t-embed-default`, `t-embed-gfx`.
2. `sh`, `nano`, `fwupdmgr` and `usbmode` are excluded from the group for reasons that are board capabilities (PSRAM, a display, a companion board, a USB-Serial/JTAG console), although the expansion already skips, with one printed line, a member the board cannot run (`tools/dbt/profile_groups.py`, `capabilities.unavailable`).

## Scope
1. **Capabilities, not exclusions.** The four bins declare what they need in their manifest, with the vocabulary `tools/dbt/capabilities.py` has, extended where a name is missing (`psram`, a usb_jtag console). They become members of `cli-core`. `excluded:` keeps only what no board should get by default, each with a reason that is not a capability. Every other member whose need is a capability (WiFi, battery, I2C, input) declares it too, so the group fits a board that lacks it.
2. **Every profile that ships a shell uses the group**, except the `*-recovery` ones, which stay minimal on purpose and say so in a comment. An `exclude:` in a profile carries its reason in a comment (flash budget, SD copy of the same command).
3. **The shell always finds its interpreter.** On a board whose shell hands lines to `/bin/sh`, `dbt system check` refuses a profile that ships a resident shell without `sh` in `apps_flash`.
4. **A gate for next time.** A test fails when a tracked profile names a group member by hand beside or instead of the group, and when a new bin under `apps/system/bin` is neither a member nor excluded with a reason (the second exists: keep it). Shown red on a planted profile.
5. **Budgets.** Flash margin and `ram_budget` hold for every profile. Where a small sysbin cannot take the whole group, exclude the largest optional commands with the reason, never the ones a script needs (`sh`, `grep`, `sed`, `cat`, `sleep`, `test`-side tools). The T-Embed's 2 MiB sysbin (`factory/tembed-sysbin`, owner's decision) is assumed: take its `board.yaml` change here.
6. `tests/board/profile-groups-02.yaml`: a `for` loop, a pipe through `grep`, `head`, `sleep`, `ps`, and a check that `sh` runs where the board has PSRAM; same script on all boards, no SD access, no network.
7. Docs: the page on profiles says "name the group"; the reference of the group lists each member's capability.

## Acceptance criteria
- [ ] AC1: the table profile → commands before and after is written in this spec; no profile loses a command it had, except by a stated reason.
- [ ] AC2: the expansion for the Guition contains `sh`, `grep`, `sed`, `head`, `tail`, `find`, `sleep`; for the CardPuter and the M5Stack Core it skips `sh` with the printed line.
- [ ] AC3: the gates of points 3 and 4 fail on planted cases built in `tmp_path`.
- [ ] AC4: `dbt system check` and `dbt system size` pass for every tracked profile that builds in this environment, figures recorded.
- [ ] AC5: `python3 tools/dbt.py test`, `make -C tests/host test`, `buildall` pass; CI floor raised by the new cases.

## Out of scope
New commands; the launcher's app lists; `apps_sd` policy; the Guition's Ctrl-C (its own ticket); generated files; `dependencies.lock`.

## Rules
Never run git reset, git restore, git checkout -- <path>, git stash or git commit --amend; never create or remove a worktree or a clone; never commit or restore `dependencies.lock`; `--no-ship`; commit before index-reading tests; `docs/` is product documentation; no build under /tmp; no serial port. `.duneos_board` is untracked: it may be switched for the size checks and goes back to `m5stack-cardputer`.
