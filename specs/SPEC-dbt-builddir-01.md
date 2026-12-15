# SPEC — dbt builds the kernel in one build directory per board

Status: APPROVED
Blocking questions: none
Files scope: tools/dbt/builddir.py, tools/dbt/kernel.py, tools/dbt/cli.py, tools/dbt/qemu.py, tools/dbt/testing.py, tools/dbt/system.py, tools/dbt/flashimg.py, tools/dbt/release.py, tools/dbt/tui.py, tools/dbt/sdkconfig_check.py, tools/dbt/toolchain/__init__.py, tools/dbt/toolchain/esp_idf.py, tools/dbt/tests/**, CMakeLists.txt, .gitignore, .github/workflows/ci.yml, CLAUDE.md, CONTRIBUTING.md, docs/dev/build-and-flash.md, docs/dev/adding-a-board.md, docs/dev/adding-an-architecture.md, docs/dev/dbt/overview.md, docs/dev/dbt/system-images.md, docs/dev/dbt/testing.md, docs/user/flashing.md, docs/adr/039-qemu-test-bench.md, CHANGELOG.md, ROADMAP.md
Depends on: none
Priority: 2
Delivered when: on the owner's machine with real ESP-IDF v6.0.1, `dbt flash kernel --build-only` runs four times in a row with no clean and no deletion: `m5stack-cardputer`, then `lilygo-t-embed-cc1101`, then `m5stack-cardputer`, then `lilygo-t-embed-cc1101`. Every run passes, and the third and fourth runs are incremental (they do not reconfigure from scratch). Then `dbt flash kernel` flashes the CardPuter from its own per-board directory and the board boots.
Verified: factory-run-20261216-002035

## Context

Owner decision of 2026-12-16: "add the per-board dbt option, it will be useful".

Today every kernel consumer uses the single `build/` directory and the repo-root `sdkconfig`:

- `kernel.py:68` builds into `DUNEOS_ROOT / "build"`, and `kernel.py:73` guards `DUNEOS_ROOT / "sdkconfig"`.
- `esp_idf.build_kernel` passes `-B build_dir` but no `-D SDKCONFIG`.
- The idf.py flash path, `esp_idf.flash_kernel` (`esp_idf.py:290`), and `esp_idf.monitor` (`:694`) pass no `-B` at all. They always configure the default `build/` with the root `sdkconfig`.
- The TUI's `_idf_cmd("build")`, its flash and its monitor (`tui.py:1589`, `:1597`, `:1720`) call raw `idf.py` with no `-B`, and its guard reads the root `sdkconfig` (`tui.py:1492`).
- These readers hardcode `build/`: `system.kernel_image_size()` (`system.py:533`), `flashimg._local_kernel_version()` (`flashimg.py:126`), the `flashimg.cmd_flashimg` default `out_dir` (`:791`, which writes `sysbin.bin` and `sysbin_staging`), and `release.build_firmware()` (`release.py:469`), which feeds `flash_args`, the bootloader, the partition table and `duneos.bin` into the merged image.

Switching `.duneos_board` therefore has two effects:

- `sdkconfig_check.enforce` refuses, with "rm sdkconfig / idf.py fullclean" (`sdkconfig_check.py:126-128`).
- The `CMakeLists.txt:19-34` FATAL_ERROR fires. Its stamp `duneos_last_board.stamp` lives in `${CMAKE_CURRENT_BINARY_DIR}`, so it is per build directory: a directory only ever configured for one board never trips it.

A per-board convention already exists. `dbt qemu` defaults to `build-<board>/` with `-D SDKCONFIG=<dir>/sdkconfig` (`qemu.py:985`, `:1019-1036`). `testing.py:136` and `ci.yml:310-328` pass `--build-dir build-<board>`. `.gitignore:4` ignores `build-*/`.

`KCONFIG_DEFAULTS_POLICY=kconfig` (`setup.build_idf_env`) is orthogonal and stays as it is. CMake already passes `SDKCONFIG_DEFAULTS` (`sdkconfig.defaults` + `boards/<b>/sdkconfig.board`, `CMakeLists.txt:50`) regardless of the `SDKCONFIG` location.

PSRAM-EXEC-01 (`--psram-exec`, `build-psram-exec/`, `sdkconfig.psram-exec`) exists only on the unmerged branch `factory/psram-exec-01-study`. It is **not** in this tree (see Q1).

## Scope

1. **One helper, `tools/dbt/builddir.py`**, with:
   - `kernel_build_dir(board, variant=None) -> Path`
   - `kernel_sdkconfig(board, variant=None) -> Path`, which returns `<dir>/sdkconfig`

   Both resolve against `constants.DUNEOS_ROOT` at call time, so tests can monkeypatch it. The layout is `build-<board>/`, or `build-<board>.<variant>/` for a variant (Q2). Every kernel-build consumer in `tools/dbt/` uses this helper. Nothing else spells the directory.

2. **Consumers that follow it:**
   - `dbt flash kernel`, including `--build-only`, `--flash-only` and `--monitor`. The idf.py flash and monitor paths get the same `-B`/`-D SDKCONFIG` as the build; the esptool path reads that directory's `flash_args`.
   - `dbt system flash`, `system build` and `system size`. This covers the kernel version comparison, `kernel_image_size()`, and the `sysbin.bin` / `sysbin_staging` default output.
   - `dbt release`, which builds and reads `flash_args` and the blobs from the per-board directory.
   - `dbt qemu`, whose `--build-dir` default becomes the helper's value; an explicit `--build-dir` still wins.
   - The `dbt test` QEMU gate in `testing.py`.
   - The TUI: build, flash, monitor and the sdkconfig guard.

   A consumer that is given a profile uses the profile's `board`. Otherwise it uses `.duneos_board`.

3. **The stale-sdkconfig refusal stays, per directory.** `enforce` checks `kernel_sdkconfig(board)` before build and before flash. Its remedy text names that file and that directory. It no longer suggests the bare `idf.py fullclean`, which targets `build/`.

4. **Plugin protocol.** Today `flash_kernel` and `monitor` cannot target a build directory or an sdkconfig. They gain whatever arguments that needs. The protocol table in `docs/dev/adding-an-architecture.md` and the `toolchain/__init__.py` docstring are updated to match.

5. **Legacy layout.**
   - A root `sdkconfig` / `sdkconfig.old` and a `build/` holding `CMakeCache.txt` are never read, written or deleted by dbt.
   - `dbt flash kernel` prints one notice line when any of them exists, naming the paths and the removal command.
   - The `CMakeLists.txt` stamp check is kept as is, so a raw `idf.py` in `build/` is still protected. Its message gains one line pointing to `dbt flash kernel` as the no-clean path.

6. **Docs** in the same change:
   - `CLAUDE.md`: the "Build & Test Commands" block, the line "CMake aborts with FATAL_ERROR if the board changes without a Full Clean" in "Build system — board selection", and the Hard-Won Lesson "`sdkconfig` at project root caches board-specific settings — must delete it when switching boards". The lesson is rewritten to say that dbt keeps one directory and sdkconfig per board, while a raw `idf.py` in `build/` still needs a fullclean.
   - Every "full clean when switching boards" claim: `CONTRIBUTING.md:51`, `docs/dev/build-and-flash.md:140-142`, `docs/dev/adding-a-board.md:207-214`, `docs/user/flashing.md:91,234`, `docs/adr/039-qemu-test-bench.md:53` (as an addendum line), the `qemu.py:964` and `testing.py:128` messages, and `.gitignore:2-4,15-17` comments.
   - `docs/dev/dbt/system-images.md:255,316` (`build/duneos.bin`).
   - `docs/dev/dbt/overview.md` (`flash kernel` row).
   - One `CHANGELOG.md` entry under `[Unreleased]`.
   - One `ROADMAP.md` line.

## Acceptance criteria

- [ ] AC1 — **Helper layout.** `tools/dbt/builddir.py` exists. Checked by `tools/dbt/tests/test_kernel_build_dir.py`, which asserts all of the following with `DUNEOS_ROOT` monkeypatched to `tmp_path`:
  - `kernel_build_dir("m5stack-cardputer") == tmp_path / "build-m5stack-cardputer"`.
  - The variant form differs from every board's base directory, including `esp32s3-qemu` versus `esp32s3-qemu-psram`.
  - `kernel_sdkconfig(b, v) == kernel_build_dir(b, v) / "sdkconfig"`.

- [ ] AC2 — **Switching boards needs no clean.** A pytest, using a fake `idf.py` runner and `DUNEOS_ROOT = tmp_path` (no real ESP-IDF), drives `cli.main(["flash", "kernel", "--build-only"])` with `.duneos_board` set to board A, then B, then A. All three runs exit 0, and the test asserts:
  - Each recorded idf.py argv contains `-B <tmp>/build-<board>` and `-D SDKCONFIG=<tmp>/build-<board>/sdkconfig` for the current board.
  - `tmp_path / "sdkconfig"` is never created.

- [ ] AC3 — **The stale-config guard is per directory.** A pytest seeds `build-A/sdkconfig` with a value that contradicts A's declared sources, and `build-B/sdkconfig` clean. The test asserts:
  - `flash kernel --build-only` for A exits 1, and the printed message names `build-A/sdkconfig`.
  - `--flash-only` for A is refused the same way.
  - For B, the run exits 0.
  - The message contains no bare `idf.py fullclean`.

  `test_sdkconfig_check.py` and `test_tui_sdkconfig_guard.py` are updated to the new remedy and the per-board path, and pass.

- [ ] AC4 — **Flash and monitor target the per-board directory.**
  - A pytest on `esp_idf.flash_kernel` (idf.py path, `reset=[]`) and on `esp_idf.monitor` asserts that the recorded argv carries the same `-B`/`-D SDKCONFIG` as `build_kernel` for the board.
  - The esptool path runs with `cwd == kernel_build_dir(board)`.
  - With no `flash_args` there, `--flash-only` exits with a message that names that directory and `dbt flash kernel --build-only`.

- [ ] AC5 — **Every consumer resolves the per-board path.** Pytests under `tmp_path` assert each of the following:
  - `system.kernel_image_size()` reads `build-<board>/duneos.bin`, where the board is the profile's board for `system size`.
  - `flashimg._local_kernel_version()` reads `build-<board>/duneos.bin`.
  - `flashimg.cmd_flashimg` with no `out_dir` writes `build-<board>/sysbin.bin`.
  - The `build_firmware()` of `release.make_steps()` returns `kernel_build_dir(board)`.
  - `dbt qemu` without `--build-dir` uses `kernel_build_dir(board)`, and with `--build-dir X` uses `X`.
  - The `testing.py` QEMU gate passes the helper's directory.
  - The TUI's build, flash and monitor commands contain the per-board `-B`/`-D SDKCONFIG`, and its guard reads `kernel_sdkconfig(board)`.

  Inside a fake root holding a populated legacy `build/duneos.bin`, none of these readers touches that file.

- [ ] AC6 — **Single source, enforced.** `tools/dbt/tests/test_kernel_build_dir_single_source.py` parses every `tools/dbt/**/*.py` except `tests/` and `builddir.py`. It fails on any of:
  - an expression `DUNEOS_ROOT / "sdkconfig"`;
  - a string or f-string literal that starts with `build-`;
  - a path joining the literal `"build"` with `"duneos.bin"`, `"duneos.elf"`, `"duneos.map"`, `"flash_args"`, `"flasher_args.json"`, `"sysbin.bin"` or `"bootloader"`.

  It passes on the delivered tree. A companion case runs the same scanner on a `tmp_path` file seeded with `DUNEOS_ROOT / "build" / "duneos.bin"` and asserts that it is caught.

- [ ] AC7 — **Legacy layout left alone, announced once.** A pytest seeds `tmp_path/sdkconfig`, `tmp_path/sdkconfig.old` and `tmp_path/build/CMakeCache.txt`, then runs `flash kernel --build-only` (fake idf.py). The test asserts:
  - All three files are still present, byte-identical.
  - Exactly one output line names them as unused and gives the removal command.
  - With none of them present, no such line is printed.

- [ ] AC8 — **gitignore covers the new layout.** A pytest runs `git check-ignore -q --no-index` on these paths (existence not required, nothing is opened) and asserts each is ignored: `build-m5stack-cardputer/sdkconfig`, `build-lilygo-t-embed-cc1101/duneos.bin`, and the variant form for one board.

- [ ] AC9 — **The raw-idf.py guard is kept.** `CMakeLists.txt` still contains the `duneos_last_board.stamp` comparison against `${CMAKE_CURRENT_BINARY_DIR}` and its `FATAL_ERROR`, and the FATAL_ERROR message mentions `dbt flash kernel`. This is asserted by a pytest reading the tracked `CMakeLists.txt`.

- [ ] AC10 — **CI unchanged in effect.**
  - `ci.yml` still builds every `kernel_boards` entry with `dbt flash kernel --build-only`.
  - The QEMU jobs' `build-${{ matrix.board }}` equals `kernel_build_dir(board)`. A pytest asserts that the `--build-dir` value and the `BUILD=` value in `ci.yml` follow the `build-<board>` pattern.
  - The pytest count floor is raised by the number of tests added, with one comment line in the existing style.

- [ ] AC11 — **Docs and size cap.** None of the files listed in Scope item 6 still says to fullclean or delete `sdkconfig` when switching boards with `dbt`. This is checked by `grep -n "fullclean"` over those files, where any remaining hit must be explicitly about raw `idf.py` in `build/`. In addition:
  - `CHANGELOG.md` has one `DBT-BUILDDIR-01` entry under `[Unreleased]`.
  - `ROADMAP.md` has one `DBT-BUILDDIR-01` line and is ≤ 262144 B: `tools/dbt/tests/test_repo_dependencies.py` passes.

- [ ] AC12 — **Gates.** `python3 tools/dbt.py test` passes, with the pytest gate and the host C suite. No C source changes.

## Out of scope

- Kernel, HAL, loader, apps, the ABI (`abi.h` is untouched), and bspgen with its generated files.
- App build directories (`apps/*/build/`, `libdune/build/`) and `icons.py`'s `build/iconrender`.
- The `dbt release` output under `build/release/` and `build/release-work/`. `release.yml` uploads `build/release/<board>`, and that stays.
- Deleting or migrating anything from the legacy layout.
- A `--board` flag on `flash kernel`: the board still comes from `.duneos_board`.
- Merging or reimplementing PSRAM-EXEC-01 (Q1).
- Changing `KCONFIG_DEFAULTS_POLICY` handling or `SDKCONFIG_DEFAULTS` composition.

## Risks

- **Silent fallback to `build/`.** If any idf.py invocation is left without `-B`/`-D SDKCONFIG` (flash, monitor, the TUI), ESP-IDF reconfigures `build/` with the root `sdkconfig`. That recreates the legacy layout and, on a board switch, the FATAL_ERROR. AC4, AC5 and AC6 exist for this. `monitor` matters too, because idf.py configures the project before monitoring.
- **Stale sysbin.** `system flash` compares the device kernel with the local image. Reading the wrong board's directory would declare a stale kernel fresh, or the reverse.
- **Release merged image from another board.** `release` must use the profile board's directory. `decide_board` already enforces profile board == active board.
- **Disk use.** Each board keeps a full IDF tree of roughly 200–400 MB. This is accepted by the owner's decision, and the docs mention it.
- **The VS Code ESP-IDF extension keeps `build/`.** Its users keep the fullclean rule. The docs must say that plainly rather than drop it.
- **Unmerged PSRAM-EXEC-01.** If it merges first, its `build-psram-exec/` and its guard against a cached `CONFIG_DUNEOS_PSRAM_EXEC` must be folded into the helper, or AC6 goes red. This is a merge-order risk.
- **LEG-38.** `build-*/` and `sdkconfig` are gitignored. Every test builds its fake root under `tmp_path`, and the root `conftest.py` fails any test that opens an ignored path.
- **"A test must not invoke the project's own CLI".** Tests enter through `dbt.cli.main()`, never `tools/dbt.py`.
- **ROADMAP.md is 42 B under the cap.** The new line needs an equal trim elsewhere in the same commit.

## Open questions

- Q1 — PSRAM-EXEC-01's `--psram-exec` is not in this tree (branch `factory/psram-exec-01-study`, unmerged). Fold it in now, or not?
  Default: deliver `variant` support in the helper (AC1) without adding a `--psram-exec` flag. Whichever of the two changes merges second moves `build-psram-exec/` to `kernel_build_dir(board, "psram-exec")`. AC6 makes that move mandatory.
  Answer: deliver `variant` support in the helper (AC1) without adding a `--psram-exec` flag. Whichever of the two changes merges second moves `build-psram-exec/` to `kernel_build_dir(board, "psram-exec")`. AC6 makes that move mandatory. (default applied automatically)
- Q2 — Layout: `build-<board>/` or `build/<board>/`? And which separator for a variant?
  Default: `build-<board>/` and `build-<board>.<variant>/`. It is the layout `dbt qemu`, `testing.py`, CI and `.gitignore:4` already use, so the QEMU directories and CI need no migration. Nesting under a legacy `build/` that holds a `CMakeCache.txt` would let `idf.py fullclean` or `rm -rf build` wipe every board. `.` cannot appear in a board name under `boards/`, so a variant can never collide with a board (`esp32s3-qemu-psram`).
  Answer: `build-<board>/` and `build-<board>.<variant>/`. It is the layout `dbt qemu`, `testing.py`, CI and `.gitignore:4` already use, so the QEMU directories and CI need no migration. Nesting under a legacy `build/` that holds a `CMakeCache.txt` would let `idf.py fullclean` or `rm -rf build` wipe every board. `.` cannot appear in a board name under `boards/`, so a variant can never collide with a board (`esp32s3-qemu-psram`). (default applied automatically)
- Q3 — How often is the legacy notice printed: once ever (a marker file) or on every `flash kernel` run while the legacy files exist?
  Default: on every run, as one line. It is stateless, writes nothing, and stops as soon as the user removes the files.
  Answer: on every run, as one line. It is stateless, writes nothing, and stops as soon as the user removes the files. (default applied automatically)
- Q4 — Which removal command does the notice give, given that `build/` also holds `release/` and `iconrender/`?
  Default: `rm -rf build sdkconfig sdkconfig.old`, adding that `build/` contents are regenerable outputs. A legacy `build/` cannot be removed selectively without knowing ESP-IDF's tree.
  Answer: `rm -rf build sdkconfig sdkconfig.old`, adding that `build/` contents are regenerable outputs. A legacy `build/` cannot be removed selectively without knowing ESP-IDF's tree. (default applied automatically)
- Q5 — Should `flash_kernel`/`monitor` receive an explicit `sdkconfig` argument, or derive it as `build_dir / "sdkconfig"`?
  Default: an explicit keyword `sdkconfig=None`, mirroring `build_kernel`. This keeps the plugin protocol uniform, and it is the only signature change documented in `adding-an-architecture.md`.
  Answer: an explicit keyword `sdkconfig=None`, mirroring `build_kernel`. This keeps the plugin protocol uniform, and it is the only signature change documented in `adding-an-architecture.md`. (default applied automatically)
