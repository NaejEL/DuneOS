Status: DELIVERED
Blocking questions: none
Files scope: tools/dbt/flashimg.py, tools/dbt/system.py, tools/dbt/capabilities.py, tools/dbt/tests/test_flashimg_profile.py, tools/dbt/tests/test_safe_init*.py, tools/duneos-bspgen.py, apps/system/jtag_shell/**, apps/system/usb_shell/duneos.yaml, apps/system/uart_shell/duneos.yaml, profiles/t-embed-recovery/profile.yaml, profiles/t-embed-default/profile.yaml, profiles/t-embed-gfx/profile.yaml, boards/lilygo-t-embed-cc1101/board.yaml, kernel/duneos_kernel/src/init.c, README.md, CLAUDE.md, ROADMAP.md, specs/SPEC-safe-01-recovery-console.md
Depends on: none
Priority: 2

# SPEC — SAFE-01: the recovery image reaches a usable console on every board that declares `recovery_pin`

## Context

Hardware finding, 2026-12-07, lilygo-t-embed-cc1101, profile t-embed-gfx, main 827530d. Holding the side
key (GPIO6) works — the kernel logs `recovery pin held — booting safe mode (/init.yaml.safe)` — then
`cannot open '/bin/usb_shell.dap'` → `ESP_ERR_NOT_FOUND`. (The need said SAFE-02; ROADMAP.md has no SAFE-*
item, so this is SAFE-01.)

1. **Hard-coded, unchecked safe init.** `tools/dbt/flashimg.py:287-301` `_SAFE_INIT_YAML` always lists
   `/bin/usb_shell.dap`; `:380-383` stages it unconditionally, never compared with `apps_flash` (`:322`).
   `system.check_profile` (`system.py:181-187`) checks `init_flash` ⊆ `apps_flash` but ignores the safe
   init. The only test, `tools/dbt/tests/test_flashimg_profile.py:155-163`
   `test_init_yaml_safe_is_staged`, asserts the hard-coded content — it pins the bug.
2. **usb_shell cannot run on this board.** `apps/system/usb_shell/usb_shell.c:17` opens `/dev/ttyUSB0`,
   created only by TinyUSB CDC (`usb:` section, `cdc.enabled`; CardPuter `board.yaml:166-173`). The T-Embed
   declares `console: usb_jtag` (`board.yaml:33`) and no `usb:` section; `profiles/t-embed-gfx/profile.yaml:8-10`
   already says so. `profiles/t-embed-recovery/profile.yaml:15-18` and `profiles/t-embed-default/profile.yaml:9,16`
   ship the same broken usb_shell.
3. **Who declares a recovery pin.** Only `boards/lilygo-t-embed-cc1101/board.yaml:230-232`; bspgen
   translates it (`tools/duneos-bspgen.py:591-605`); kernel `init.c:31-48`, `:175-186`. CardPuter has none
   (GPIO0 is a strap) yet still gets an `init.yaml.safe`.
4. **Existing transports.** `shell_core.c:341` `shell_run(fd_r, fd_w)` is fd-agnostic, and already allows a
   blocking stdin (`:339-340`, `:349-351`). `uart_shell` opens `/dev/uart0` (`uart_shell.c:9`) — on the
   T-Embed that is UART0 (GPIO43/44), unreachable over USB. The USB-Serial-JTAG console is already brought
   up with driver + VFS in `main/main.c:39-54`; ESP-IDF v6.0.1 registers it at `/dev/usbserjtag`
   (`esp_driver_usb_serial_jtag/src/usb_serial_jtag_vfs.c:674`), the path IDF's `/dev/console` opens
   (`esp_stdio/stdio_vfs.c:66`). DuneOS mounts `/dev` itself (`vfs_dev.c:426`); IDF resolves the longest
   prefix (`vfs.c:861`), so `/dev/usbserjtag` should still reach IDF — **to be confirmed on the board.**
   **fd 0/1 directly is not viable:** every captured run closes the global fd 1 and rebinds it to the
   capture file or `/dev/shellpipe` without restoring it (`loader.c:1891`, `:2017`, "The shell does not use
   fd 1 itself"); a shell writing `STDOUT_FILENO` would lose its output after the first `ls`.
5. **Stale wording.** `/flash` in `init.c:27`, `init.c:178`, `duneos-bspgen.py:576`. "usb_shell only" in
   `duneos-bspgen.py:576`, `boards/lilygo-t-embed-cc1101/board.yaml:224`, `README.md:174`. Stale line refs:
   CLAUDE.md's Phase 24.7 row (`board.yaml:118` → real `:230`, `duneos-bspgen.py:463` → `:591`) and
   ROADMAP.md:284 (same two, plus `flashimg.py:265` → `:380`).
6. **A mechanism to gate a board-specific app exists:** manifest `capabilities:` resolved against
   board.yaml (`tools/dbt/capabilities.py:82`, `CapabilityNotApplicable` `:67`).

### Options for "usable recovery console" (Q1)

| Option | What | Cost |
| --- | --- | --- |
| A — shell over USB-Serial-JTAG | New ~20-line `jtag_shell` (clone of `usb_shell.c`) opening `/dev/usbserjtag`, `shell_run(fd, fd)`. No kernel code. | 1 app dir; one unknown (open through the DuneOS `/dev` mount, see Risks); shares the wire with klog E lines |
| B — uart_shell | Exists | Useless on the T-Embed (UART0 has no USB path); still valid for `console: uart` boards (kincony-A16) |
| C — board-declared safe service list (`recovery: services:` in board.yaml) | Hand-written list; new bspgen schema key (`duneos-bspgen.py:164`) | The author can still name an unusable app, so the check is needed anyway; another key |
| D — derive transport from existing board.yaml facts | `usb.cdc.enabled` → usb_shell; `console: usb_jtag` (or `usb.mode: jtag`) → jtag_shell; explicit `console: uart` → uart_shell; none → no console | No new schema; rule lives in dbt, testable on synthetic board.yaml |

## Scope

Safe-init service list derived from board.yaml (D), not a constant in `flashimg.py`. A USB-Serial-JTAG
shell app (A). `dbt system check` and `dbt system flash` refuse an image whose safe init references an
app absent, unbuilt or unusable on the board. `t-embed-recovery` moved to the derived console. Stale
wording of Context item 5 corrected everywhere. SAFE-01 in ROADMAP.md; Phase 24.7 closed after the
hardware run.

## Acceptance criteria

1. **AC1 — no hard-coded shell.** `grep -n "usb_shell" tools/dbt/flashimg.py` returns no line that defines
   safe-init content.
2. **AC2 — derivation tested.** New pytest tests write synthetic `board.yaml` into `tmp_path` and never read
   `boards/*/sdkconfig.board` or any gitignored file (LEG-38). For `usb: {mode: otg, cdc: {enabled: true}}`
   the staged `init.yaml.safe` contains `path: /bin/usb_shell.dap` and `restart: always`; for
   `console: usb_jtag` with no `usb:` section it contains `path: /bin/jtag_shell.dap`; for explicit
   `console: uart`, `path: /bin/uart_shell.dap`. `python3 -m pytest tools/dbt/tests -q` passes.
3. **AC3 — recovery pin without transport is an error.** A synthetic board declaring `recovery_pin` with no
   derivable transport makes `flashimg._stage` exit non-zero with a message naming the board and
   `recovery_pin`. Tested.
4. **AC4 — absent app provided or refused.** When the derived safe app is not in the image, `_stage`
   either places it in `/bin` (per Q2) or exits non-zero naming the app and `init.yaml.safe`. Either way no
   staged image contains an `init.yaml.safe` referencing a file missing from staging `bin/` — tested by
   asserting every staged safe path exists in staging.
5. **AC5 — `dbt system check` catches it.** Via `dbt.cli.main()` (never the CLI script),
   `system.check_profile` returns non-zero when the safe app cannot be provided for the board, and 0 for
   `cardputer-default` and `t-embed-gfx`. Tested.
6. **AC6 — unusable app refused.** usb_shell for a board without `usb.cdc.enabled` (and jtag_shell for a
   board without USB-Serial-JTAG) is refused by name at check and at stage; suggested route: manifest
   `capabilities:` via `capabilities.py`. Tested.
7. **AC7 — CardPuter unchanged.** For the tracked `boards/m5stack-cardputer/board.yaml` and profile
   `cardputer-default`, the staged `init.yaml.safe` lists only `/bin/usb_shell.dap` with `restart: always`;
   `cardputer-recovery` still passes `test_recovery_profile_stages_exactly_one_app`.
8. **AC8 — jtag shell builds.** `apps/system/jtag_shell/` exists; `python3 tools/dbt.py buildall` with
   lilygo-t-embed-cc1101 selected passes and produces its `build/app.elf`. It does not define
   `SHELL_FLUSH_ON_START` (blocking reads, `shell_core.c:349-351`).
9. **AC9 — t-embed-recovery uses the derived console.** `profiles/t-embed-recovery/profile.yaml` stages and
   starts it, not usb_shell; `dbt system check` on it exits 0.
10. **AC10 — stale wording gone.** `grep -rn "/flash/init\.yaml\.safe" --exclude-dir=.git .` returns nothing (dots escaped so this line does not match itself);
    `grep -rn "usb_shell only" kernel tools boards README.md CLAUDE.md` returns nothing; line refs in
    CLAUDE.md's Phase 24.7 row and ROADMAP.md:284 match the code at merge; `init.c` changes in comments only.
11. **AC11 — kernel builds unchanged.** `python3 tools/dbt.py flash kernel --build-only` passes with no new
    warning for lilygo-t-embed-cc1101 and m5stack-cardputer; `python3 tools/dbt.py test` and
    `make -C tests/host test` pass.
12. **AC12 — ROADMAP.** A SAFE-01 entry; the Phase 24.7 hold-key bullet becomes `[x]` only after AC13
    passes, else stays `[~]`.
13. **AC13 — board-only, LEG-37: recovery on the T-Embed.** Flash t-embed-gfx (kernel + system), hold the
    side key, open `/dev/ttyACM0` (resets the board), keep holding until the boot log appears. The log
    shows `booting safe mode (/init.yaml.safe)` then the jtag_shell banner; `help`, `ls /bin` and a second
    `ls` each return output on the same port (the shell's fd survives the fd-1 rebind); a normal power-on
    afterwards boots the regular `/init.yaml`. Transcript in the PR.
14. **AC14 — board-only: CardPuter regression.** With cardputer-default, the normal boot still reaches
    usb_shell on its CDC port and `ls` works.

Added by PO answers:

15. **AC15 — regular init entries checked too.** `system.check_profile` refuses (non-zero, naming profile,
    app and board) any `init_flash` service unusable on the profile's board, e.g. usb_shell on a board
    without `usb.cdc.enabled`. Every tracked profile under `profiles/` passes `dbt system check` after this
    cycle (tested by iterating the tracked profiles through `dbt.cli.main()`, reading only tracked files).
16. **AC16 — t-embed-default reaches a shell.** `profiles/t-embed-default/profile.yaml` ships and starts
    jtag_shell instead of usb_shell. Board-only (LEG-37, T-Embed): flash it, open `/dev/ttyACM0`, the
    jtag_shell banner appears and `ls /bin` answers. `grep -n "no shell transport exists yet"
    profiles/t-embed-gfx/profile.yaml` returns nothing.

## Out of scope

bspgen-generated files. Kernel behaviour and ABI (`abi.h`, `DUNEOS_ABI_VERSION`), `main/main.c`,
`loader.c` (including the fd-1 rebind). Files owned by the parallel cycles:
`arch/xtensa_esp32s3/hal/hal_encoder.c` (ENC-01), `apps/user/wifi/**` (INPUT-02).
`profiles/t-embed-gfx/profile.yaml` beyond its comment lines. Adding `recovery_pin`
to other boards. `shell_core` behaviour changes; new kernel transport drivers.

## Risks

- **jtag open path unproven.** `open("/dev/usbserjtag")` goes through `api_open` with DuneOS's own `/dev`
  mount registered; if prefix resolution or `ESP_VFS_FLAG_CONTEXT_PTR` breaks it, option A needs another
  path (e.g. `/dev/console`). Only AC13 settles it.
- **Two writers on one wire.** klog E lines and other apps' `printf` share the USB-Serial-JTAG link and can
  interleave — acceptable in recovery, not a defect.
- **jtag shell inherits usb_shell's constraints.** Captured runs execute on its 20 KiB stack (ADR 016/029):
  keep `stack_size: 20480`. Never route anything to UART0 on the CardPuter.
- **LEG-38.** Derivation tests build board.yaml in `tmp_path`; `check_profile` reads `sdkconfig.board`
  today (`system.py:139`), a gitignored file tests must not read.
- **Commit before you measure.** Index-reading tests read the git index, not the working tree.
- **Merge conflicts.** ROADMAP.md is edited by three parallel cycles: touch only the SAFE-01 entry and the
  Phase 24.7 bullet; CLAUDE.md only its Phase 24.7 row.
- **MAGIC-01 gate.** Any literal added under `kernel/` or `arch/` may trip it; comment-only changes there.

## Open questions

- Q1 — "Usable recovery console" on a board with no shell transport: (A) new jtag_shell over
  `/dev/usbserjtag`, (B) uart_shell, (C) a hand-written board.yaml list; transport derived from board.yaml
  facts (D) or declared?
  Default: A + D — no kernel code, no new schema key, CardPuter unchanged by construction.
  Answer: A + D (default accepted by the PO).

- Q2 — Derived safe app not in `apps_flash`: refuse the build, or place it in `/bin` automatically
  (counted in the sysbin size check)?
  Default: place it automatically — "every board that declares recovery_pin" must not depend on the
  profile author remembering. Refusal still applies when the app is unbuilt or unusable on the board.
  Answer: place it automatically (default accepted).

- Q3 — Fix `t-embed-default` (usb_shell in `init_flash`) and t-embed-gfx's "no shell transport exists yet"
  comment in this cycle, and apply the usability check to regular `init_flash` entries too?
  Default: no — the check covers `init.yaml.safe` and `*-recovery` profiles only; t-embed-default is
  recorded as a follow-up in the SAFE-01 ROADMAP entry, away from profiles INPUT-02 may touch.
  Answer: **fix t-embed-default too (PO).** `profiles/t-embed-default/profile.yaml` moves to the derived console (jtag_shell) in both `apps_flash` and `init_flash`; the usability check applies to regular `init_flash` entries as well as the safe init, so a profile starting usb_shell on a board without CDC is refused (AC15). `profiles/t-embed-gfx/profile.yaml`: comment lines only — its "no shell transport exists yet" claim becomes false and is corrected (CLAUDE.md correction rule); its app list is not changed.

- Q4 — Boards with no `recovery_pin` and no derivable transport (esp32s3-devkitc, esp32c3, esp32p4): stage
  no `init.yaml.safe`, or one anyway?
  Default: stage none and print one line saying so; the kernel never reads it without a recovery pin. The
  CardPuter keeps its usb_shell file (AC7) because it has a transport.
  Answer: stage none, print one line (default accepted).

- Q5 — Name and location of the new app.
  Default: `apps/system/jtag_shell/`, banner `DuneOS jtag_shell`, matching `usb_shell` / `uart_shell`.
  Answer: `apps/system/jtag_shell/` (default accepted).
