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

`lib/sched` is DuneOS's own scheduler, and it runs on the PC through a simulator of virtual cores
(`tests/host/sched/sim/`). Its tests do not rely on luck: `tests/host/sched/explore/` re-runs a
scenario along every order the simulator can take at each interrupt-off, interrupt-on, lock,
unlock, switch, directed interrupt and timer, checks the scheduler's invariants after every step,
and prints `complete at bound N` (every schedule with at most N forced preemptions ran), `exhaustive` (an unbounded search that ended) or `cut` (a time cap or a fairness cut stopped it). On 2 cores the fast pass gives each scenario the time it needs and fails on `cut`; on 3 cores and in the guard build it is time-capped and a `cut` is only printed. A bounded search
does not use sleep sets, which drop orders only an unbounded search covers. Scenarios marked with a kernel cost
make every locked section take virtual time, so a timer or a window can end inside a call. A failure prints a schedule string; replay it with
`test_dsched_explore_2 replay <scenario> <string>` (`EX_TRACE=1` prints the trace).

- `make -C tests/host test` runs the quick pass: 2 cores, at most 2 forced preemptions.
- `make -C tests/host test` runs, for the scheduler core, only what ends in about a minute on a quiet PC: the unit suites on 1, 2 and 4 cores, five fuzz seeds plus the kept ones (every seed that found a fault once), and a smoke pass of the explorer (four short scenarios, one second each at most). The bounded pass is not part of it.
- `make -C tests/host sched-explore-fast` is the bounded pass: every schedule up to 2 forced preemptions on 2 cores (a scenario that cannot finish in its time, counted in CPU seconds, fails; 90 s, 240 s for the scenarios with a kernel cost or marked long) and a time-capped one on 3 cores, about ten minutes. `make -C tests/host sched-guard` (the page guard) and the fuzz run in a second job. Both jobs run in CI on every push and pull request, and must pass before any change of `lib/sched` merges; `tools/dbt/tests/test_sched_explore_ci.py` fails when `ci.yml` stops running them or puts a condition on them.
- `make -C tests/host sched-explore` runs the long pass, on demand: on 2 cores every schedule up to 2 forced preemptions (then up to 3 when that ends in 30 minutes), 3 cores with at most 2 preemptions, and 100000 random schedules per scenario.
- `make -C tests/host sched-fuzz SEEDS=5000` runs random operations (mutex, semaphore, event group, sleep, suspend and resume, hard tasks, kernel cost on half the seeds) against the invariants on 1, 2 and 4 cores; a failure prints its seed and `test_dsched_fuzz_N 1 <seed>` repeats it. CI runs 100 seeds; `make test` runs 5 and the kept seeds.
- `make -C tests/host sched-random SEEDS=5000` runs wider random schedules (queues and semaphores with item and token accounting, recursive mutexes, interrupts on every core, two controllers that stop, resume and delete, tasks that exit, restricted sets of cores); a failure prints its seed and `test_dsched_random_N 1 <seed>` repeats it. CI runs 100 seeds, `make test` runs 5. A bounded explorer run (`complete at bound 2`) covers every schedule with at most two forced preemptions and nothing deeper; the small scenarios get a bound-3 pass of 10 seconds, whose cut is only printed.
- `make -C tests/host sched-guard` runs the same scenarios in a build that protects the
  scheduler's shared state with page protection and reports an access made without the lock
  (x86-64 Linux only).
- `make -C tests/host sched-mutants` applies the recorded edits (`tests/host/sched/mutants/mutants.py --list`)
  to a copy of the core, one at a time, and builds the suites on 1 to 4 virtual cores (a restricted set of
  allowed cores exists only from 3); a mutation that no suite catches fails the run (126 edits in 122 mutations, about an hour on two jobs: on demand, before a change to `lib/sched` merges). A new check of the core earns its place by
  catching a mutation it was written against.
- `make -C tests/host sched-figures` rewrites `project/sched-figures.md` (object sizes, code size
  and the cost of a locked section); it needs the ESP-IDF toolchains and `clang`.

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
