# SPEC-usb-02 — bin apps that read arguments must declare FS_READ

Status: APPROVED
Blocking questions: none
Files scope: apps/system/bin/usbmode/duneos.yaml, apps/system/bin/reboot/duneos.yaml, tools/dbt/tests/**, ROADMAP.md, CLAUDE.md
Depends on: USB-01 (SPEC-usb-01-mode-switch, shipped in #75)
Priority: high (USB-01 is non-functional on hardware without it)

## Problem (confirmed on CardPuter hardware, 2026-12-12)

`usbmode jtag` and `usbmode otg` print `usage: usbmode jtag|otg` and never switch the
boot mode; `reboot download` silently degrades to a plain reboot. Root cause is a
missing permission bit, not the mode-switch logic (which is correct).

Both `apps/system/bin/usbmode` and `apps/system/bin/reboot` declare `permissions: 0`.
Both call `duneos_bin_args()` (`kernel/duneos_kernel/include/duneos/bin_args.h`) to read
their argv. `duneos_bin_args` does `open("/tmp/.exec_args", O_RDONLY)` — which the VFS
permission layer gates on **FS_READ (bit 32)**. With `permissions: 0` the open fails,
`duneos_bin_args` returns `0`, so `argc < 2` is always true: the argument is never seen.

Evidence:
- Static: every other argument-taking bin carries FS_READ — `ls`/`cat`/`tail` = 32,
  `mv`/`mkdir`/`rm` = 96 (FS_READ|FS_WRITE), `ping` = 48 (NET|FS_READ). Only `usbmode`
  and `reboot` are at 0.
- The two kernel entry points are registered with `SYM(...)` in `symbols.c` → `required_perm = 0`
  (always allowed), so **FS_READ is the only missing bit**; no further permission is needed.
- Dynamic: on the CardPuter, `cat /board.info` and `ls /bin` (both FS_READ) return their
  arguments correctly, while `usbmode jtag` returns usage.

This class of bug is invisible to the host tests and CI (they exercise the pure
`duneos_usbmode_parse_arg` / `duneos_reboot_arg_is_download` logic, which is correct) and
only surfaces on hardware — exactly what the USB-01 AC9 hardware pass is for.

## Fix

1. `apps/system/bin/usbmode/duneos.yaml`: `permissions: 32` (FS_READ — `duneos_bin_args`
   opens `/tmp/.exec_args`). Add a trailing comment naming the reason.
2. `apps/system/bin/reboot/duneos.yaml`: `permissions: 32` (same reason; `reboot download`
   reads argv). Plain `reboot` with no argument keeps working regardless.

## Regression guard

Add a pytest (e.g. `tools/dbt/tests/test_bin_args_need_fs_read.py`) that, for every bin app
manifest under `apps/`, checks: if the app's C source calls `duneos_bin_args(`, its
`duneos.yaml` `permissions` must have bit 32 (FS_READ) set. Follow the existing test-hygiene
rules in this repo (read tracked content via the git index where the sibling tests do; do not
read gitignored artefacts; do not shell out to `tools/dbt.py`). The test must fail if either
bit is cleared and pass with the fix applied.

## Docs

- Add a Hard-Won Lesson to `CLAUDE.md`: a bin app that reads its arguments via
  `duneos_bin_args` must declare FS_READ (permissions ≥ 32) — it `open()`s
  `/tmp/.exec_args`; `permissions: 0` silently yields `argc = 0` and the app never sees its
  args. Invisible to host/CI tests; only shows on hardware.
- Add a USB-02 line to `ROADMAP.md` recording this follow-up to USB-01.

## Non-goals / constraints

- ABI-neutral: no symbol, struct, or `abi.h` change — `DUNEOS_ABI_VERSION` stays **5**.
- No change to any `.c` logic, kernel, or the mode-switch mechanism.

## Acceptance criteria

- AC1 — `usbmode` and `reboot` manifests both set FS_READ (bit 32).
- AC2 — the regression test exists, passes with the fix, and fails if either FS_READ bit is cleared.
- AC3 — `PYTHONPATH=tools python -m pytest tools/dbt/tests -q` is green.
- AC4 — the cardputer kernel + sysbin image build clean (`python tools/dbt.py flash kernel --build-only`, `system build`).
- AC5 — `abi.h` unchanged; ABI stays 5.
- AC6 — CLAUDE.md lesson + ROADMAP USB-02 entry present.
- AC7 (hardware, deferred) — on the CardPuter: `usbmode jtag` brings the next boot up in mode B
  (USB-Serial-JTAG, no MSC), `usbmode otg` / cold power cycle return to mode A, and
  `reboot download` enters ROM download without the BOOT button.
