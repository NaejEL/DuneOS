# SPEC — PROFILE-GROUPS-02: every profile takes its commands from the group

Status: APPROVED (owner 2026-12-23: "Tu me rappelles le but des métapaquets ?")
Blocking questions: none
Priority: 2
Files scope: specs/SPEC-profile-groups-02.md, profiles/**, tools/dbt/**, apps/system/bin/sh/duneos.yaml, apps/system/bin/nano/duneos.yaml, apps/system/bin/fwupdmgr/duneos.yaml, apps/system/bin/usbmode/duneos.yaml, apps/system/bin/evtest/duneos.yaml, apps/system/bin/iw/duneos.yaml, apps/system/bin/wpa_cli/duneos.yaml, apps/system/bin/i2cdetect/duneos.yaml, apps/system/bin/gpio/duneos.yaml, apps/system/bin/battery/duneos.yaml, apps/system/bin/i2c/duneos.yaml, apps/system/bin/mkfs.vfat/duneos.yaml, apps/system/bin/ping/duneos.yaml, apps/system/bin/sd/duneos.yaml, apps/system/bin/shot/duneos.yaml, apps/system/bin/umount/duneos.yaml, boards/guition-jc4880p443c/ram_budget.yaml, boards/lilygo-t-embed-cc1101/board.yaml, boards/lilygo-t-embed-cc1101/ram_budget.yaml, boards/m5stack-cardputer/ram_budget.yaml, tests/board/**, docs/dev/**, docs/user/**, docs/adr/**, .github/workflows/ci.yml, CHANGELOG.md, ROADMAP.md, project/**
Depends on: LINUX-02 (the command names)
Delivered when: the verifier approves AND the orchestrator has flashed the changed default profile of the CardPuter, the T-Embed, the M5Stack Core and the Guition, and run `tests/board/profile-groups-02.yaml` green on each, with three boots per board (LEG-37).
Verified: factory-run-20261223-153959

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
Never run git reset, git restore, git checkout -- <path>, git stash or git commit --amend; never create or remove a worktree or a clone; never commit or restore `dependencies.lock`; `--no-ship`; commit before index-reading tests; `docs/` is product documentation; no build under /tmp; no serial port. `.duneos_board` is untracked and a cycle agent never edits it: the size checks of the non-CardPuter boards are done by the orchestrator with the board run (Delivered when; `project/roadmap/board-runs-pending.md`).

## Delivered: profile to commands, before and after
The group `cli-core` now holds 46 bins (`sh`, `nano`, `fwupdmgr`, `usbmode` added); `excluded:` is empty. "Skipped" is what the expansion leaves out for the board, with one printed line.

| Profile | Before | After |
| --- | --- | --- |
| cardputer-default | 27 commands by hand in flash; `shot` on the SD | group in flash except `nano`, `shot` (flash margin, SD copy); the same group on the SD takes those two; gains `head`, `wc`, `grep`, `sed`, `find`, `df`, `du`, `logread`, `cp`, `touch`, `sleep`; skipped `sh`, `fwupdmgr` |
| cardputer-net | 36 by hand | group except `nano`, `shot` (no display use); gains `evtest`, `iw`, `wpa_cli`, `sleep`; skipped `sh`, `fwupdmgr` |
| cardputer-full | group minus 10 in flash, those 10 + `shot` + `nano` by hand on the SD, `usbmode` by hand | group minus 11 in flash, the group on the SD; same set |
| cardputer-release | group minus `shot`, `usbmode` by hand | group except `shot`, `nano`; same set |
| cardputer-recovery | 8 by hand | unchanged, comment "minimal on purpose" |
| m5stack-core-default, -led, -netram | group | group; gains `nano`; skipped `sh`, `fwupdmgr`, `usbmode` |
| t-embed-default | 28 by hand in flash; `ifconfig`, `route`, `ping`, `shot` on the SD | group in flash except `nano`, `shot`; the group on the SD; gains the text and file tools |
| t-embed-gfx | 18 by hand | group except `nano`, `shot`; the group on the SD |
| t-embed-full | 18 by hand in flash, group minus those on the SD, `nano` by hand | group except `nano`, `shot` in flash; the group on the SD |
| t-embed-release | group, `sh` and `usbmode` by hand | group except `nano` (FLASH_EXEMPT, SD copy) |
| t-embed-recovery | 7 by hand | unchanged, plus `sh` (the shell hands a `for` to it on a PSRAM board), comment "minimal on purpose" |
| guition-jc4880p443c-default | 34 by hand, no `sh`, `grep`, `sed`, `head`, `tail`, `find`, `sleep` | group; gains all of those, `shot`, `du`, `logread`, `mv`, `touch`; skipped `battery`, `evtest`, `nano`, `usbmode`. **Loses `usbmode`**: the board has no TinyUSB CDC port and the command answered "not supported on this board" |
| kincony-a16-default | 19 by hand | group; gains the text and file tools; skipped `sh`, `sd`, `umount`, `mkfs.vfat`, `battery`, `evtest`, `shot`, `nano`, `fwupdmgr`, `usbmode` |
| esp32c3, esp32p4, esp32s3 devkitc | empty (no shell) | unchanged |

`usbmode` declares `usb_cdc`, not a usb_jtag console: the command's boot-mode hook exists only where `usb.cdc.enabled` is set.

Figures (`dbt system size`, apps built for the CardPuter): cardputer-default 162/256 blocks (94 free, margin 26), cardputer-net 175/256 (81 free), cardputer-full 198/256 (58 free), cardputer-release 218/256 (38 free). The other boards' images could not be size-checked in this environment: `dbt system build` builds only for the board of `.duneos_board` (`m5stack-cardputer`, which a builder may not switch). `python3 tools/dbt.py system build --profile t-embed-gfx` and `python3 tools/dbt.py system build --board lilygo-t-embed-cc1101` both end with `ERROR: profile ... targets board 'lilygo-t-embed-cc1101' but .duneos_board is 'm5stack-cardputer'. Run `dbt system use ...` first.`; `python3 tools/dbt.py system size --profile t-embed-gfx` ends with `staging failed: 52 app(s) were not built for board 'lilygo-t-embed-cc1101'`. Open for the orchestrator, with `.duneos_board` switched per board: `system build` then `system size` for t-embed-default, -gfx, -full (+26 commands in -gfx's flash), kincony-a16-default (+17 commands, 1 MiB sysbin), m5stack-core-default (+`nano`, 41 KB) and guition-jc4880p443c-default; a profile that overflows takes a commented `exclude:` (flash budget). Their `dbt system check` passes. Estimate only, not a measurement, for kincony-a16-default: `dbt system check` expands its flash list to 38 apps in `/bin` (the 10 skipped members are listed above), against 46 for cardputer-net (175/256 blocks, the same 1 MiB sysbin), whose apps are a superset of it; the kincony image is therefore expected to stay at or under 175/256 blocks. The measurement stays open in `project/roadmap/board-runs-pending.md`.
