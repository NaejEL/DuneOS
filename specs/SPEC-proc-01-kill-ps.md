Status: APPROVED
Blocking questions: none
Files scope: apps/system/bin/kill/**, apps/system/bin/ps/**, profiles/*/profile.yaml, tools/dbt/system.py, tools/dbt/tests/**, tests/host/test_kill_cli.c, tests/host/Makefile, tests/host/.gitignore, docs/user/running-apps.md, docs/dev/dbt/system-images.md, CHANGELOG.md, ROADMAP.md, CLAUDE.md
Depends on: none
Priority: 1
Delivered when: board run on CardPuter and T-Embed headless over usb_shell: ps, kill <harmless service>, ps, services behave as specified
Verified: factory-run-20261215-210809

# SPEC — PROC-01: `kill` and the process tools in every profile

## Context

The owner decided on 2026-12-15 that `ps` and `kill` ship in every image. The repository today:

- **There is no `kill`.** The service bins are `stop`, `start`, `restart` and `services` (`apps/system/bin/`).
- **`stop <name>` already does what `kill` needs.** It calls the exported `duneos_supervisor_stop_by_name` (`apps/system/bin/stop/stop.c:30`, an exported symbol with no permission bit, `kernel/duneos_kernel/src/symbols.c:418`).
  - It looks up an **active** slot by manifest name (`supervisor.c:415-420`, name set at `:1076`), whatever launched it: init service, `supervisor_launch`, launcher chain, spawned app.
  - It sets `slot->stopped` and posts a forced exit (`supervisor.c:1738-1753`).
  - A stop wins over every policy, `restart: always` and a pending handoff included (`supervisor_policy.h:20-21, 37-41`, host-tested by `tests/host/test_svc_policy.c`).
  - The path and policy are kept in RAM so `start <name>` can relaunch it (`supervisor.c:1755-1793`).
  - It returns `-EINVAL`, `-ENOENT`, `-EBUSY` (the caller's own slot), or `-EAGAIN` (slot still loading) (`supervisor.h:204-212`).
  - **No new kernel export is needed, and there is no ABI impact.**
- **What `ps` shows.** `ps` lists active slots by `slot->name` (`supervisor.c:1667-1674`), which is the exact string `stop_by_name` matches. Names are padded but never truncated (`ps.c:31` `%-15s`). A bin run in the foreground from the shell is captured in the shell's own slot, so `ps` does not list it and nobody can kill it separately.
- **`ps` is missing from** `cardputer-default`, `cardputer-recovery`, `t-embed-default`, `t-embed-recovery` and `kincony-a16-default`.
- **The recovery profiles ship only** `usb_shell`, `reboot` and `sd` (`profiles/*-recovery/profile.yaml`).
- **The three devkit profiles have an empty `apps_flash` and no shell.** This is deliberate (`profiles/esp32s3-devkitc-default/profile.yaml:1-4`). `test_sd_bin_in_profiles.py:85` already leaves them alone.
- **A related check exists.** `recovery_path_error()` (`tools/dbt/system.py:197-226`) refuses a TinyUSB profile without `reboot`. `check_profile` calls it (`system.py:307`), and so do `system build` and `system flash` (`cli.py:393-397`).
- **Existing test constraint.** `tools/dbt/tests/test_profile_service_cmds.py:40` already requires `stop` and `start` in any profile that ships `services` or `restart`.
- **Size gate.** sysbin is 1 MiB on both boards (`tools/duneos-bspgen.py:1025`). `dbt system size` enforces a 10 % margin through `check_profile_sysbin` (`system.py:451, 481-506, 599`).

## Scope

1. **New bin `apps/system/bin/kill`:** `kill <name>...` stops each named running app through `duneos_supervisor_stop_by_name`.
   - Semantics are those of `stop`. The app is not relaunched whatever its `restart:` policy, and `start <name>` brings it back. This is answered as Q1.
   - Its argument and message logic lives in a pure source file that the host suite compiles (precedent: `apps/system/bin/sd/sd_cli.c`, `tests/host/Makefile:570-573`).
2. **Every profile whose `apps_flash` contains a system shell** (`usb_shell`, `uart_shell`, `jtag_shell`, `telnet_shell`) lists `ps`, `kill`, `stop`, `services` and `start` in `apps_flash`. `start` is already required by `test_profile_service_cmds.py:40`.
   - Concretely: `cardputer-{default,full,net,recovery,release}`, `t-embed-{default,gfx,recovery,release}` and `kincony-a16-default`.
   - The recovery profiles' header comments and `description:` are updated so they no longer say "reboot and sd only".
3. **A rule in `tools/dbt/system.py`, called by `check_profile`:** a profile with a system shell in `apps_flash` and without `ps`, `kill`, `stop` or `services` is an error. The error message names the profile and each missing command.
4. **`ps` stays as it is** (Q2). The docs state that `ps`'s NAME column is the argument `kill` takes.
5. **Tests, docs, CHANGELOG and ROADMAP** as listed in the acceptance criteria.

## Acceptance criteria

- [ ] **AC1 — Manifest.** `apps/system/bin/kill/duneos.yaml` is tracked with `name: kill`, `required_abi_version: 1` and `permissions: 32`. FS_READ is needed because `duneos_bin_args` reads `/tmp/.exec_args`.
  - Verified by a pytest under `tools/dbt/tests/` that reads it from the git index, as `test_profile_service_cmds.py:53` does for `stop` and `start`.
  - `test_bin_args_need_fs_read.py` stays green.
- [ ] **AC2 — Kernel interface.** `kill` uses only `duneos_supervisor_stop_by_name` among the supervisor exports. No file under `kernel/` changes, and `DUNEOS_ABI_VERSION` is unchanged.
  - Verified by `git diff --stat main...HEAD -- kernel/` being empty.
  - Verified by `python3 tools/dbt.py build` in `apps/system/bin/kill` passing, including the symcheck.
- [ ] **AC3 — Messages and exit status.** The host suite `tests/host/test_kill_cli.c` (built by `tests/host/Makefile` from the shipped `kill` source) asserts that for each name and each `stop_by_name` return value the output line is exactly:
  - `0` → `kill: '<name>' stopped (start <name> relaunches it)`
  - `-ENOENT` → `kill: no running app '<name>' (see ps)`
  - `-EBUSY` → `kill: '<name>' is this shell`
  - `-EAGAIN` → `kill: '<name>' is still starting, try again`
  - any other value → `kill: '<name>' failed (<rc>)`
  - no argument → `usage: kill <name>...`
  - an argument starting with `-` → `kill: signals are not supported` followed by the usage line; no name is processed.

  Exit status is 0 when every name succeeded, and 1 otherwise (`duneos_exit(1)`, as `cat.c:57` does). `make -C tests/host test` passes.
- [ ] **AC4 — Several names.** `kill a b` attempts both names, in order. A failure on `a` does not skip `b`. Covered in `test_kill_cli.c`.
- [ ] **AC5 — Profiles.** A pytest that reads the git index asserts that every `profiles/*/profile.yaml` whose `apps_flash` contains a system shell lists `ps`, `kill`, `stop`, `services` and `start`.
  - The test also asserts that it is not vacuous: `cardputer-recovery`, `t-embed-recovery`, `cardputer-default`, `t-embed-default` and `kincony-a16-default` are among the covered profiles.
  - It also asserts that the three devkit profiles still have an empty `apps_flash`.
- [ ] **AC6 — `dbt system check` refuses.** A pytest builds a profile under `tmp_path`. `check_profile` returns 1, and its output names the profile and the missing command, in each of these cases:
  - `usb_shell` without `kill`
  - `usb_shell` without `ps`
  - `uart_shell` without `stop`
  - `usb_shell` without `services`

  `check_profile` returns 0 for a profile without any shell. Existing fixtures that build a minimal shell profile (`test_recovery_path.py:40-58`, `test_safe_init.py`) are updated so that they still test what they tested.
- [ ] **AC7 — Every tracked profile passes the new rule.** A test calls the rule's function on every tracked profile and gets no error, the same way `test_recovery_path.py:131-138` does for the recovery rule.
- [ ] **AC8 — Size gate.** For each profile changed in AC5, `python3 tools/dbt.py system build --profile <p>` followed by `python3 tools/dbt.py system size --profile <p>` exits 0. The Builder records the sysbin block figures for `cardputer-full` and `cardputer-recovery` in the PR description.
- [ ] **AC9 — Gates.** `python3 tools/dbt.py test` and `make -C tests/host test` pass.
  - The LEG-17 row in `ROADMAP.md` carries the new host-suite count (76), as `test_gates_cover.py:163-166` enforces.
  - The new binary is listed in `tests/host/.gitignore`.
- [ ] **AC10 — Docs.** `docs/user/running-apps.md` has a section on listing and stopping apps. It states:
  - `ps`, `services`, `kill`, `stop` and `start`, and that the NAME column of `ps` is the name `kill` takes;
  - that `kill` on a `restart: always` service keeps it down until `start` or a reboot;
  - that killing an app the launcher opened returns to the launcher;
  - that a foreground command is not in `ps`.

  `docs/dev/dbt/system-images.md` documents the new `check` rule. `CHANGELOG.md` gets an `[Unreleased] / Added` entry. `ROADMAP.md` gets a `[~] PROC-01` row with an open board run, plus an entry in §6 "Pending board runs". The `bin/ (30 commands)` count in `CLAUDE.md` is corrected to the real number of directories under `apps/system/bin/`.

## Board run

This is done by the orchestrator, never by the cycle. Each board is headless over `usb_shell` (CDC, e.g. `/dev/ttyACM0`).

**CardPuter.** Flash with `python3 tools/dbt.py system flash --profile cardputer-default`, then run:

1. `ps`: the `wifi_daemon`, `kb_iomatrix` and `usb_shell` rows are present.
2. `kill wifi_daemon`: prints `kill: 'wifi_daemon' stopped (start wifi_daemon relaunches it)`.
3. Wait 5 s, then `ps`: there is no `wifi_daemon` row, so it was not relaunched despite `restart: always`.
4. `services`: `wifi_daemon` shows `stopped` with policy `always`.
5. `kill wifi_daemon`: prints `kill: no running app 'wifi_daemon' (see ps)`.
6. `kill usb_shell`: prints `kill: 'usb_shell' is this shell`.
7. `start wifi_daemon`, then `ps`: the `wifi_daemon` row is back.

**T-Embed.** Flash with `--profile t-embed-default`. Run the same sequence with `battery_daemon` in place of `wifi_daemon`.

**Both boards.** Flash the `*-recovery` profile. `ps`, `services` and `kill nosuch` each answer; none of them prints "not found" from the shell. On a `*-release`, `-full` or `-net` profile, `battery_pub` or `logd` can stand in as the harmless service.

## Out of scope

- Kernel changes, new exports and ABI changes. Signals and a `kill -9` path.
- `apps/system/shell_core/shell_cmds.c`. The help line at `:224-226` does not list `ps`, `kill` or `stop`; SHELL-BG-01 is editing that file in parallel (Q3).
- Making `system build` and `system flash` refuse on the new rule (`cli.py` untouched, Q4).
- Profiles without a shell: the three devkit profiles (Q5).
- Bspgen-generated files and `docs/cli-audit-2026-06.md` (a dated snapshot).

## Risks

- **Existing fixtures go red.** `test_recovery_path.py:55` (`["usb_shell", "reboot"]` must pass `check_profile`) and the `test_safe_init.py` profiles will fail the new rule until they are updated. `test_flashimg_profile.py:180-198` asserts that the recovery profile stages exactly 2 built apps. Apps without fakes are skipped as unbuilt, so it should still hold, but it must be confirmed.
- **Stopped records stay in RAM.** Every distinct name killed under policy `no` leaves a stopped record in RAM (`slot_alloc` does not reuse stopped slots, `supervisor.c:422`). Growth is bounded by the number of distinct names, but `services` will list killed launcher apps as `stopped`.
- **Launcher watch-name mismatch.** The launcher's chain watch matches on the path basename (`supervisor.c:913-917`), while `kill` matches on the manifest name. If those differ, killing the child still relaunches the launcher, but only if the watch name matches. This is not covered by the headless board run.
- **Size.** Size is a few KiB per bin against 1 MiB of sysbin. `cardputer-full` is the fullest image, and AC8 measures it.
- **Commit before running the gates.** The tests read the git index (CLAUDE.md "Commit before you measure"). The Builder commits work (new commits, never `--amend`) before running `python3 tools/dbt.py test` and `make -C tests/host test`.

## Open questions

- Q1 — `kill` on a `restart: always` service: stop it for good, or let the policy relaunch it (`kill` = `restart`)?
  Default: stop it for good, identical to `stop` and reusing `stop_by_name`. A kill that the supervisor immediately undoes is useless in a recovery image, and `restart <name>` already covers the other meaning. `start <name>` or a reboot brings the service back, and the success message says so.
  Answer: stop it for good, identical to `stop` and reusing `stop_by_name`. A kill that the supervisor immediately undoes is useless in a recovery image, and `restart <name>` already covers the other meaning. `start <name>` or a reboot brings the service back, and the success message says so. (default applied automatically)
- Q2 — Change `ps` output (for example a hint line, or widening NAME) to make the `kill` argument obvious?
  Default: no change. The NAME column is already exactly the string `kill` matches (`supervisor.c:1674` vs `:418`), and it is never truncated. The docs say so.
  Answer: no change. The NAME column is already exactly the string `kill` matches (`supervisor.c:1674` vs `:418`), and it is never truncated. The docs say so. (default applied automatically)
- Q3 — Add `ps`, `kill`, `stop` and `start` to the shell's `help` list (`shell_cmds.c:224-226`)?
  Default: not in this cycle, to avoid conflicting with SHELL-BG-01. Record it as a follow-up in the ROADMAP row.
  Answer: not in this cycle, to avoid conflicting with SHELL-BG-01. Record it as a follow-up in the ROADMAP row. (default applied automatically)
- Q4 — Should `system build` and `system flash` also refuse a profile that breaks the new rule, as the recovery rule does?
  Default: no, only `system check` (the need asks for `check`). A missing `ps` costs convenience, not recoverability.
  Answer: no, only `system check` (the need asks for `check`). A missing `ps` costs convenience, not recoverability. (default applied automatically)
- Q5 — Do the shell-less devkit profiles (empty `apps_flash`) count as "every profile"?
  Default: no. With no shell in the image, `ps` and `kill` cannot be run. This follows the precedent of `test_sd_bin_in_profiles.py:85`.
  Answer: no. With no shell in the image, `ps` and `kill` cannot be run. This follows the precedent of `test_sd_bin_in_profiles.py:85`. (default applied automatically)
- Q6 — `kill` with several names, and with a signal-style option?
  Default: accept several names, processed in order. Reject any argument starting with `-` with `kill: signals are not supported` plus usage, rather than ignoring it silently.
  Answer: accept several names, processed in order. Reject any argument starting with `-` with `kill: signals are not supported` plus usage, rather than ignoring it silently. (default applied automatically)
