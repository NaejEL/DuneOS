# Contributing

This page is the practical onboarding path for a new contributor: set up the
tree, run the gates before you open a pull request, and follow the house rules.
The canonical copy of the pre-PR checklist is
[`CONTRIBUTING.md`](https://github.com/NaejEL/DuneOS/blob/main/CONTRIBUTING.md)
at the repo root; this page mirrors it and links the surrounding docs.

## Licence

DuneOS is LGPL-3.0-or-later. By contributing you agree your work ships under
those terms — there is no CLA and no copyright assignment. The choice rests on
the ABI being a *linking* boundary, not a syscall one; `NOTICE` carries the
reasoning, so read it before you touch the ABI and keep it true if the boundary
moves.

## Setting up

Pick a board and generate its support files. The four generated files
(`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`) are
never hand-edited — edit `boards/<board>/board.yaml` and re-run bspgen:

```bash
git submodule update --init --recursive   # cJSON and LittleFS; the host suites link them
echo m5stack-cardputer > .duneos_board     # gitignored; your per-developer board
python tools/duneos-bspgen.py boards/m5stack-cardputer/board.yaml
```

Python dependencies are pinned in `tools/constraints.txt`. `tools/dbt.py`
bootstraps its own venv from it on first run; if you install by hand, pass
`-c tools/constraints.txt`. Adding a package means adding its pin in the same
commit — a test enforces it. The `.devcontainer/` image is the reference
environment, pinned to the same ESP-IDF tag as CI.

Use `dbt`, not raw `idf.py`, outside the IDF container: it resolves the pinned
toolchain for you. See [Build and flash](build-and-flash.md) for the full verb
reference.

## Before you open a pull request

There are four gates, each covering something the others do not, and CI runs every
one — skipping a gate just means CI finds the breakage instead of you. The
**authoritative list of the exact commands lives in one place**,
[`CONTRIBUTING.md`](https://github.com/NaejEL/DuneOS/blob/main/CONTRIBUTING.md) —
a kernel-build gate, the C host suites, the Python tooling suite, and a
hardware-free QEMU boot. This page does not restate them (one copy, one source of
truth); run what `CONTRIBUTING.md` lists.

`python tools/dbt.py test` runs the host-C and pytest gates in one shot (add
`--qemu` for the emulator leg). It does **not** build the kernel — that gate is
still yours to run, and a change that alters what a board links has to pass it
before it reaches a PR.

!!! warning "The QEMU leg needs the right board selected"
    The qemu gate needs no *physical* board, but it does need `.duneos_board` to
    say `esp32s3-qemu`. On a cardputer checkout the command exits 6 rather than
    running. Switch the board (and full-clean — `sdkconfig` is board-specific),
    run it, switch back. It is the only check that actually boots the kernel and
    loads a `.dap`.

!!! note "Cross-target builds rewrite `dependencies.lock`"
    If you build for a target other than `esp32s3` (`kincony-A16`,
    `esp32c3-devkitc`, `esp32p4-devkitm`, `guition-jc4880p443c`), the build rewrites the tracked
    `dependencies.lock`. Revert it before committing — the churn is expected,
    the commit is not.

A change that touches a wiki page, a README under `apps/` or `sdk/`, or a menu entry
adds one more check: `pip install -r docs/requirements.txt`, then
`mkdocs build --strict`. CI runs it on every pull request that touches those files.

How the gates work — exit codes, the "unavailable is never a pass" rule,
`--allow-missing`, the fuzzer, and what a green QEMU run does and does not prove
— is [Testing & gates](dbt/testing.md). How to *write* a test and where it
belongs is
[`docs/testing.md`](https://github.com/NaejEL/DuneOS/blob/main/docs/testing.md).

## House rules

- **C17 kernel.** No C++, no exceptions, no external dependencies beyond
  ESP-IDF.
- **Errors are `int`.** Return `0` on success, `-errno` on failure
  ([ADR 001](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/001-error-model.md)).
  There is no `duneos_status_t` enum.
- **Bump the ABI version on any ABI change.** Any change to an exported symbol
  or an ABI struct layout bumps `DUNEOS_ABI_VERSION` in `abi.h`. If you change
  a struct, update its one header; never grow a struct the kernel writes into an
  app's array, such as `duneos_slot_info_t` (see [The ABI](abi.md)).
- **A test builds what it asserts against.** Reading a generated file makes a
  test pass only on the machine that generated it; the read guard in
  `conftest.py` fails you for opening a git-ignored path. Regenerate into
  `tmp_path`, or read the tracked blob with `git cat-file`.
- **No hardware literal in `kernel/` or `arch/`.** A bare `#define SOME_PIN 10`
  is a board value that belongs in `board.yaml`; the magic-number gate rejects
  it unless it is a declared, guarded default or carries a waiver.
- **Comments explain a non-obvious *why*, never what the code does.**
- **Test on hardware what only hardware can prove.** A change that alters what a
  physical board links, or how deep it recurses, is run on that board before it
  reaches `main` — the QEMU bench cannot see a stack overflow that an added call
  frame introduces on silicon.

!!! tip "Commit before you measure"
    The tests that read tracked content read the git **index**, not the working
    tree. Running the suite before `git commit` measures the *previous* tree.
    The sequence is `git add` (or commit), then run the gates, then read the
    result.

## Where documentation goes

- **How to use an app or a command** goes in its own `README.md`, next to its
  `duneos.yaml`. Its first sentence is its line in the catalogue, its
  `category` is its group, and a folder under `apps/system/bin/` is a command.
- **The API of a library** goes in `sdk/<area>/README.md`.
- **A guide** stays in `docs/` and has an entry in the menu of `mkdocs.yml`;
  the build fails on a page that has none.
- **How the system works inside** goes on a developer page under `docs/dev/`.
- **Planning records** (ticket identifiers, phases, hardware test runs) go in
  the roadmap, the specs, the decision records and the changelog, not on a
  published page.
- **Documentation never goes into a `.dap` or the flash image.**

## Where the design intent lives

Before changing a contract — the error model, a device interface, how drivers
are placed, how apps stay board-portable — read the decision that set it. The
**Architecture Decision Records** are authoritative for design intent:

- [ADR index](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/README.md) —
  all ADRs with a one-line consume/consumed-by note, plus a reading order for
  new contributors.

`CLAUDE.md` at the repo root carries the long form — conventions, architecture,
and the hard-won lessons behind the rules above. When you add an architecture,
an SDK, a driver, a board, an app, or bump the ABI, update the relevant ADR and
these docs in the same change: a half-corrected tree is worse than an
uncorrected one.
