# Testing & gates

DuneOS has four test gates, and every one of them runs in CI. `dbt test` is the
single command that runs the ones the current machine can run and tells you,
per gate, what actually happened — because the failure mode this whole subsystem
exists to prevent is a green run that tested less than it looked.

The deep references are
[`docs/testing.md`](https://github.com/NaejEL/DuneOS/blob/main/docs/testing.md)
(how to *write* a test and where it belongs) and
[`docs/qemu-test-bench.md`](https://github.com/NaejEL/DuneOS/blob/main/docs/qemu-test-bench.md)
(the QEMU bench in full). This page is the overview and the local-to-CI map.

## Running the gates locally

```bash
python tools/dbt.py test                 # host-C + pytest
python tools/dbt.py test --fuzz --qemu   # also the two opt-in gates
```

`dbt test` runs the gates cheapest-first, so a broken tree is reported in
seconds. It does **not** build the kernel — that gate is still yours to type
(see [Contributing](../contributing.md)), because a change that alters what a
board links has to pass a real kernel build before it reaches a PR.

The four gates:

| Gate | What it runs | How |
| --- | --- | --- |
| kernel build | the firmware compiles for a board, no new warning | `dbt flash kernel --build-only` (typed by hand) |
| host-c | the pure-C host suites | `make -C tests/host test` |
| pytest | the `dbt`/bspgen tooling and repo invariants | `python -m pytest -q` |
| fuzz | libFuzzer on the ELF validation entry point | `--fuzz` → `make -C tests/host fuzz-run` |
| qemu | a real image booted under QEMU | `--qemu` → `dbt qemu` |

`--fuzz` and `--qemu` are opt-in because each needs a toolchain `dbt test` will
not assume is present (clang for libFuzzer, a QEMU-capable board selection for
the bench).

## The gate model: unavailable is never a pass

`dbt test` exits with one of three codes, and the distinction is the point:

| Exit | Meaning |
| ---: | --- |
| 0 | every selected gate ran and passed |
| 1 | a selected gate ran and **failed** |
| 3 | a selected gate **could not run** |

A gate that could not run — no pytest, no `make`, no C compiler, submodules not
checked out, the wrong board selected for QEMU — is reported as *unavailable*
and exits 3, not 0. A machine that cannot run a gate must be told so by a
non-zero exit, not reassured by a green run.

!!! note "Failure outranks unavailability"
    A run with both a failed gate and an unavailable one exits 1 — the failing
    gate is the thing to go and look at.

`--allow-missing` downgrades an unavailable gate (exit 3) to a pass (exit 0),
printing a warning naming what did not run. It is how you say "I accept this
machine cannot run that gate"; it never masks a real failure, which still
exits 1.

## The host-C suite (`tests/host`)

Pure C logic with no ESP-IDF dependency — a parser, a decoder, a validator —
lives in `tests/host/`, compiled and run by `make`. The harness is
`tests/host/tassert.h`, 41 lines, no runner and no registration:

```c
#include "tassert.h"

int main(void) {
    CHECK(cond);                 // boolean
    CHECK_INT(got, want);        // integer equality, prints both on mismatch
    CHECK_STR(got, want);        // string equality
    return t_report("my_unit");  // return value of main; non-zero if any failed
}
```

Each suite is one `test_<unit>.c` with its own `main`. Adding one is two steps:
write the file, then add `test_<unit>` to `TESTS` in `tests/host/Makefile` with
a rule. Suites build with `-Werror` and `-D_POSIX_C_SOURCE=200809L`.

**The rule compiles the shipped source** — the exact `.c` the firmware links,
not a copy and not an extract. If the unit will not compile on host, that is the
finding: split the I/O off from the logic (the way `sdk/sensor/libld2450.c`
splits decoding from the device read) and test the part that can.

Where each kind of test belongs:

| Under test | Where |
| --- | --- |
| Pure C logic, no ESP-IDF | `tests/host/`, run by `make` |
| Python tooling — `dbt`, bspgen, repo invariants | `tools/**/test_*.py`, pytest |
| The kernel booting, mounting, loading a `.dap` | the QEMU bench |
| A real peripheral, SD card or real timing | on the board, by hand, before merge |

## The pytest suite (`tools/dbt/tests`)

`pytest.ini` collects `tools/**/test_*.py`, so a new file under
`tools/dbt/tests/` needs no registration. Four rules keep the suite honest, each
enforced rather than reviewed:

- **Build what you assert against.** The root `conftest.py` fails any test that
  opens a path git ignores — `sdkconfig.board`, `board_config.h`, anything under
  `build/`. A test that reads a generated file passes only on the machine that
  produced it. Regenerate the input into `tmp_path` (the `regenerated_root`
  fixture does this for bspgen), or read the tracked blob with `git cat-file`.
- **The count floor.** `pytest -q` exits 0 for a run that skipped every test, so
  the exit code alone cannot tell a pass from a suite that tested nothing. The
  gate parses the junit report and counts the tests that **ran** (collected
  minus skipped); a run below `FLOOR` in `.github/workflows/ci.yml` fails. Raise
  `FLOOR` in the same commit as the tests you add — it counts runs, so a
  mass-skip lands under it and nothing goes red if you forget.
- **Stub the environment, not the logic.** `test_testing.py` asserts `dbt test`'s
  exit codes with every gate replaced by a lambda: the verdict is the subject,
  the presence of `clang` is not.
- **No hardware literal in `kernel/` or `arch/`.** `tools/dbt/magic.py` fails the
  suite on a `#define` whose name carries a hardware concept (`PIN`, `FREQ`,
  `HZ`, `ADDR`, `CS`, `BAUD`, …) and whose value is a constant integer other
  than 0 or 1, unless a `DUNEOS_*` guard around it repeats the quantity, names
  the subsystem and is not a mere presence flag. A protocol opcode or buffer
  length that trips it takes a waiver with a reason beside the rule.

!!! tip "Prove a test bites"
    A new suite that stays green against a broken implementation has bought
    nothing. Before believing one, break the thing it covers and watch it fail —
    revert when done. The pytest CI job does exactly this with a deliberately
    failing scratch test on every run.

## Board test scripts

A test that needs a board (a boot, a reboot, a klog check) is a YAML file
under `tests/board/`, run with `dbt shell script FILE --usb <path>`. `--check`
validates it without a port, and a pytest case validates every tracked script, so
a malformed one fails CI even though CI has no board. The pytest tests of
`dbt shell` use an in-memory board (`tools/dbt/tests/shell_fakes.py`) and a fake
clock: no serial port, no `pyserial` import.

```yaml
description: free text
needs: [ping, sha256sum]   # optional: commands the board must have, outside the `base` group
steps:
  - kind: wait_prompt
    timeout: 60            # seconds, default 60
  - kind: run
    command: echo hi       # one line
    timeout: 30            # default 30
    interrupt_after: 18    # optional: Ctrl-C after this many seconds
    send:                  # optional: type text into the running command, as a person typing ahead
      after: 1             # seconds after the command started
      text: "x"            # what to type (YAML escapes work: "line\r")
      repeat: 4000         # optional: the text this many times
    status: 0              # an integer, nonzero or any (default 0)
    expect: ['^hi$']       # regexes that must each match an output line
    expect_not: ['panic']  # regexes that must match no line
    capture: {free: 'free\s+(\d+)'}  # optional: a number read from the output, one group
  - kind: loss             # fails when the first capture minus the second exceeds max
    from: free
    to: free2
    max: 1024
  - kind: reboot           # plain reboot; waits for the port and the prompt (timeout 120)
  - kind: exit_shell       # types a line ending in `exit` (nothing chained); passes when the prompt of the restarted shell comes back
    command: 'false; exit'
    timeout: 6
  - kind: klog
    previous: true         # the log of the boot before this one, instead of this boot's
    save: klog-after.txt   # written next to --log (or the working directory)
    alerts: none           # fail on an alert word
    alerts_pattern: 'foo'  # replaces the default pattern
  - kind: sleep
    seconds: 2
  - kind: repeat
    count: 3
    steps: []              # any steps, repeat included
```

Unknown keys and unknown kinds are errors that name the step (`step 2.1`). The
default alert pattern, case-insensitive: `backtrace`, `canary`, `watchpoint`,
`guru`, `panic`, `abort`, `corrupt`, `starved`, `liveness`, `stack overflow`,
`task watchdog`. Each step prints one `PASS` or `FAIL` line (a failure says which
expectation or status was wrong) and the run ends with `N passed, M failed`; it
exits 0 only when every step passed, continues after a failure unless
`--fail-fast`, and exits 125 when the port is lost or does not come back after a
`reboot` step. `tests/board/smoke.yaml` uses only commands every profile's shell
has.

`needs:` lists every command a step uses that is not in the `members:` of the `base` group, as a
list of names with no space or `/`. Before step 1 the script looks for each one in `/bin`,
`/sd/bin` and `/sd/apps` with shell built-ins only; if one is missing it prints the script and the
missing names, runs no step and exits 125. A test fails when a step uses such a command and the
script does not list it; a step with `127`, or with `status: any` and no `expect` or `expect_not`, is not counted.

## Fuzzing (`fuzz-elf`)

The `--fuzz` gate runs a time-bounded libFuzzer session against the ELF
validation entry point — the loader's first line of defence against a malformed
`.dap`. It needs `clang` with the compiler-rt fuzzer runtime; absent that,
`dbt test` reports it unavailable rather than silently fuzzing nothing.

In CI it is a separate `fuzz-elf` job (120 s per run, 25 s per-input timeout) so
the host suite never depends on a libFuzzer-capable toolchain. A crash writes a
reproducer under `tests/host/fuzz_artifacts/`, uploaded as a build artifact and
replayable with `./fuzz_elf_validate <artifact>`. The job also asserts the
binary built and the run completed, so "fuzzed nothing" cannot pass as "ran
clean".

## `dbt qemu` — booting without hardware

`dbt qemu` builds the kernel and a flash image for a QEMU board, splices the
`sysbin` LittleFS image into the flash layout, boots the whole thing under
Espressif's `qemu-system-xtensa`, and asserts on the serial output that boot
went all the way through the ELF loader:

```
flash root mounted → /bin scanned → <payload>.dap loaded → the app's own marker
```

The kernel is built in the board's own `build-<board>/` (`--build-dir` overrides
it), the directory `dbt flash kernel` uses, so switching to a QEMU board and
back needs no clean.

It needs no physical board and reads no serial port — the only channel is QEMU's
stdio-backed UART0. The emulator installs itself: `qemu-xtensa` is an
`on_request` ESP-IDF tool, so `dbt qemu` resolves it in the IDF tools tree and
runs `idf_tools.py install qemu-xtensa` when it is absent. See
[`docs/qemu-test-bench.md`](https://github.com/NaejEL/DuneOS/blob/main/docs/qemu-test-bench.md)
for the full reference, including the GDB post-mortem and the boot-progress
diagnostics.

It runs **one payload per boot**, in sequence, exiting non-zero if any fails:

| Payload | What it proves |
| --- | --- |
| `qemu_smoke` | boot reaches the ELF loader and the loaded code runs |
| `qemu_calloc` | the app `calloc()` rejects an `n * size` overflow; every task of a pooled app allocates from, and returns to, the app's own pool |

Its exit codes are distinct on purpose, because each calls for a different
investigation:

| Code | Meaning |
| ---: | --- |
| 0 | every assertion matched, no crash in the settle window |
| 1 | assertion failure (incl. QEMU exiting before the run completed, or the payload dying) |
| 2 | timeout — the expected state was never reached |
| 3 | panic or reboot detected |
| 4 | `qemu-system-xtensa` missing and the auto-install failed |
| 5 | kernel or app build failure |
| 6 | configuration error (unknown board, `--board` ≠ `.duneos_board`, PSRAM mismatch, …) |

`dbt test --qemu` maps a code-6 configuration answer (most often: the active
board is not a QEMU board) to *unavailable*, not to a firmware failure — and it
never rewrites `.duneos_board` to get past it.

### What a green QEMU run proves — and what it does not

A pass validates **the loader, the VFS and the boot sequence**: ELF parsing,
relocation, symbol resolution, scan, select, launch, mount. It keeps reading for
a settle window after the last marker so a crash one line later is not scored
green, and it counts ROM boot banners so a silent reboot fails rather than
passing as silence.

It says **nothing** about the shipping board. The QEMU boards declare no display,
no keyboard and no SD, so the CardPuter's display/keyboard/SD paths stay
untested. One property is structurally beyond it: QEMU does not implement the
ESP32-S3 IRAM/DRAM SRAM alias, so the loader compiles a board-scoped write path
under `qemu: true` and the real silicon DRAM-alias path is proven only by a
periodic hardware run. Reporting a green QEMU run as proof of the board
overstates it.

## CI → local gate map

Every CI job reproduces locally through one of the gates above. Run the local
command and you run what CI runs.

| CI job (`.github/workflows/ci.yml`) | Local gate |
| --- | --- |
| `host-tests` → *Run host unit tests* | `make -C tests/host test` (host-c) |
| `host-tests` → *Run dbt Python unit tests* (with the count floor + self-proof) | `python -m pytest -q` (pytest) |
| `fuzz-elf` | `dbt test --fuzz` → `make -C tests/host fuzz-run` |
| `qemu-smoke` (matrix over `esp32s3-qemu`, `esp32s3-qemu-psram`) | `dbt test --qemu` / `dbt qemu --board <b> --build-dir build-<b>` |
| `kernel-build` (matrix over discovered boards) | `dbt flash kernel --build-only` |
| `profile-check`, `apps-build` | `dbt system check` / `dbt system build` (see [Build and flash](../build-and-flash.md)) |
| `apps-buildall` (matrix over kernel boards) | `dbt buildall`: every app under `apps/`, including the ones no profile ships |

The board, QEMU and profile matrices are derived from the tree — a board enters
CI the day its architecture gets an `arch/<a>/arch.cmake`, with no workflow edit;
`tools/dbt/tests/test_ci_matrix.py` fails on a hardcoded literal. The pytest job
carries a count floor and a deliberately-failing scratch test so a run that
verifies nothing goes red instead of reporting a green nothing.
