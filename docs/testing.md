# Writing a test

Which gates to run before a PR, and in what order, is
[`CONTRIBUTING.md`](../CONTRIBUTING.md) — this file does not repeat it.
`python tools/dbt.py test` runs what the current machine can run and exits
non-zero when a gate merely could not run (`--allow-missing` to accept that,
`--fuzz` / `--qemu` for the two opt-in gates).

This file is about writing the test in the first place.

## Where a test belongs

| The thing under test | Where |
| --- | --- |
| Pure C logic with no ESP-IDF dependency — a parser, a decoder, a validator | `tests/host/`, run by `make` |
| Python tooling — `dbt`, bspgen, the repo's own invariants | `tools/**/test_*.py`, run by pytest |
| The kernel booting, mounting and loading a `.dap` | the QEMU bench (ADR 039), `tools/dbt/qemu.py` |
| The cryptography and the event loop of the WiFi supplicant, the eFuse reads: they need hostap's files from ESP-IDF | `python3 tests/wifi_crypto/run.py host`, `host32`, `eloop`, `efuse`, `ct` and `count` (constant time, with `clang` and in the compiled instructions) and `qemu` |
| Anything needing a real peripheral, a real SD card, or real timing | on the board, by hand, before merge |

The boundary that matters is the first row against the last: a host test that
needs a `#define` to fake a peripheral is a host test of the fake. Split the
unit instead, the way `sdk/sensor/libld2450.c` splits decoding from I/O.

## A host C suite

`tests/host/tassert.h` is the harness: `CHECK(cond)`, `CHECK_INT(got, want)`,
`CHECK_STR(got, want)`, and `t_report("name")` as the return value of `main`.
Each suite is one `test_<unit>.c` with its own `main`; there is no runner and
no registration.

Adding one is two steps:

1. Write `tests/host/test_<unit>.c`.
2. Add `test_<unit>` to `TESTS` in `tests/host/Makefile` and give it a rule.

**The rule compiles the shipped source.** Not a copy of it, not an extract:
the `.c` the firmware links.

```make
test_ld2450: test_ld2450.c $(ROOT)/sdk/sensor/libld2450.c \
             $(ROOT)/sdk/sensor/include/duneos/ld2450.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/sensor/include test_ld2450.c \
	    $(ROOT)/sdk/sensor/libld2450.c -o $@
```

If the unit will not compile on host, that is the finding. `sdk/net/known_yaml.c`
exists because the known.yaml parser lived inside three app `.c` files that
could not; the test compiled a fourth copy and was green whatever the shipped
parsers did. Extract, then test the extract.

Suites build with `-Werror` and `-D_POSIX_C_SOURCE=200809L`.

### The POSIX conformance suite

`apps/user/posix_suite/` holds one app per area. Its cases build twice: as a
`.dap` that runs on a board, and, through `tests/host/posix_suite/`, against the
host libc, where `make -C tests/host test` runs them as an oracle that the cases
assert POSIX behaviour. How to run the suite on a board and where its results
land is on the [POSIX conformance](dev/posix-conformance.md) page.

### The scheduler core's explorer

`lib/sched` runs on the PC through a simulator of virtual cores. The explorer re-runs a scenario along every
order the simulator can take and checks the invariants after every step. A failure prints a schedule to replay:
`test_dsched_explore_2 replay <scenario> <string>`, with `EX_TRACE=1` for the trace.

| `make -C tests/host ...` | What it runs |
| --- | --- |
| `test` | Unit suites on 1, 2 and 4 cores, a few seeds, a smoke pass of the explorer |
| `sched-explore-fast` | Every schedule with at most 2 forced preemptions on 2 cores, about ten minutes (CI) |
| `sched-explore` | The long pass, on 2 and 3 cores |
| `sched-fuzz SEEDS=N`, `sched-random SEEDS=N` | Random calls and schedules; a failure prints the seed to replay |
| `sched-guard` | Reports an access made without the lock (x86-64 Linux) |
| `sched-mutants` | Puts 122 faults in the core, one at a time; a fault no test sees fails the run. About an hour, before a change to `lib/sched` merges |
| `sched-qemu-m33`, `sched-qemu-riscv` | The port's contract suite and the OSAL conformance suite on emulated Cortex-M33 and RISC-V cores |
| `kernel-qemu-m33` | DuneOS on its own scheduler: boot, loader, shell, files, pipes, threads and signals on emulated Cortex-M33 cores |
| `sched-qemu-riscv-mutants` | Puts faults in the RISC-V port, one at a time; a fault the suites do not see fails the run |
| `sched-qemu-s3` | The ESP32-S3 port's bring-up, contract and conformance images on two emulated cores; needs ESP-IDF's QEMU |
| `sched-qemu-s3-mutants` | Puts faults in that port, one at a time; a fault no image sees fails the run |
| `sched-figures` | Rewrites `project/sched-figures.md`; needs the ESP-IDF toolchains and `clang` |

### An opt-in corpus run

`make -C tests/host irdb-corpus IRDB_DIR=/path/to/Flipper-IRDB` passes every `.ir`
file of a checkout through the shipped reader and prints
`files=<n> records=<m> structural_errors=<k>` plus the buttons it cannot send, by
protocol. With `IRDB_DIR` unset it is skipped. It is not a CI gate and the corpus
is never committed: fetch it yourself.

## A pytest case

`pytest.ini` collects `tools/**/test_*.py`, so a new file under
`tools/dbt/tests/` needs no registration. Three rules:

- **Build what you assert against.** The root `conftest.py` fails any test that
  opens a path git ignores — `sdkconfig.board`, `board_config.h`, anything
  under `build/`. Generate the input into `tmp_path` (the `regenerated_root`
  fixture does this for bspgen), or read the tracked blob with
  `git cat-file` as `test_repo_dependencies.py` does. A test that reads a build
  output passes only on the machine that produced it (LEG-38).
- **Do not compare against the clock, a live port or a nap.** Two bspgen
  outputs are compared through `dbt/tests/bspgen_stamp.py` (it blanks only the
  date and time of the `Generated by` line). A test never takes the real
  `dbt shell` lock: `shell.LOCK_DIR` is private per case and the root
  `conftest.py` fails a test that opens `dbt-shell-*.lock` in the temp directory.
  A host C test polls with a deadline instead of asserting after a fixed sleep.
- **Stub the environment, not the logic.** `test_testing.py` asserts `dbt test`'s
  exit codes with every gate replaced by a lambda: the verdict is the subject,
  the presence of `clang` is not.
- **No hardware literal in `kernel/` or `arch/`.** `tools/dbt/magic.py` fails the
  suite on a `#define` — at file scope or inside a function body — whose name
  carries a hardware concept segment (`PIN`, `FREQ`, `HZ`, `WIDTH`, `ADDR`,
  `CS`, `BAUD`, `MAH`, … 56 of them; the other 86 segments bspgen emits are
  excluded, each with a reason, and the two sets cover all 142) and whose value
  is a constant integer other than 0 or 1. A guard exempts the literal only
  when one `DUNEOS_*` macro guarding it **repeats the quantity the literal
  carries, names every generator-known subsystem the literal names, and is not
  a presence flag**: `#define DETENT_COUNTS 4` under
  `#ifdef DUNEOS_ENCODER_COUNTS_PER_DETENT` is a declared default and passes,
  while `#define SD_CS_PIN 10` fires under `#if DUNEOS_HAS_SD` (a presence
  flag), under `#if DUNEOS_SD_CD_PIN >= 0` (another pin) and under
  `#ifdef DUNEOS_DISPLAY_CS_PIN` (another subsystem). Sharing one segment was
  not enough: nearly every generated pin macro carries `PIN`, so a guard on any
  one pin exempted every other. Two classes still pass, and the word
  *generator-known* is what lets the second in. Blind spot (f): a sibling of the
  guarded quantity on a subsystem both names — `#define UART1_RTS_PIN 7` under
  `#ifdef DUNEOS_UART1_TX_PIN`, because nothing lexical separates it from the
  default the gate must accept. Blind spot (g): a *different device's* quantity
  whose device word no generator emits, which leaves the subsystem clause with
  nothing to require — `#define TOUCH_RST_PIN 5` under
  `#if DUNEOS_DISPLAY_RST_PIN >= 0`, and likewise `LORA_TX_PIN`, `IMU_HOST`,
  `TFT_BL_PIN`. Sized exhaustively, not assumed: 20 escaping combinations out
  of 75 guarded sites x 26 realistic literals. Closing (g) also rejects
  `#define PANEL_WIDTH 240` under `#ifdef DUNEOS_DISPLAY_WIDTH`, which the gate
  must accept, so it stays open and declared. It also fails a guard on a
  `DUNEOS_*` macro no
  generator emits, and a translation unit that reads one without reaching
  `board_config.h`. If your `#define` is a protocol opcode or a buffer length
  rather than a board value, add a waiver with a reason beside the rule; the
  list is pinned and an entry matching nothing reddens (MAGIC-01).

Raise `FLOOR` in `.github/workflows/ci.yml` in the same commit as the tests you
add. It counts tests that *ran*, so a mass-skip lands under it; forgetting to
raise it weakens the gate silently and nothing goes red.

## Proving a test bites

A new suite that would stay green against a broken implementation has bought
nothing. Before believing one, break the thing it covers and watch it fail:

```bash
# sdk/net/known_yaml.c: the missing-file return the seed fallback branches on
sed -i 's|if (fd < 0) return -1;|if (fd < 0) return 0;|' sdk/net/known_yaml.c
make -C tests/host test   # must exit non-zero
git checkout sdk/net/known_yaml.c
```

The CI job does the same for the pytest gate, with a deliberately failing
scratch test, on every run.
