Status: DELIVERED
Blocking questions: none
Files scope: arch/xtensa_esp32/arch.cmake, arch/xtensa_esp32s3/arch.cmake, apps/system/battery_daemon/battery_daemon.c, apps/system/battery_daemon/duneos.yaml, apps/system/bin/battery/battery.c, tools/dbt/boardgen.py, tools/dbt/capabilities.py, apps/system/shell_core/shell_cmds.c, apps/system/bin/find/find.c, apps/system/bin/find/duneos.yaml, apps/system/usb_shell/duneos.yaml, apps/system/uart_shell/duneos.yaml, apps/system/jtag_shell/duneos.yaml, apps/system/telnet_shell/duneos.yaml, apps/user/g_shell/duneos.yaml, apps/user/g_shell/font8x8.h, sdk/re/glob.c, sdk/re/include/duneos/glob.h, sdk/sensor/libbq27220.c, tools/dbt/tests/test_*.py, tests/host/Makefile, tests/host/test_glob.c, tests/host/test_smbus.c, .github/workflows/ci.yml, docs/dev/the-sdk.md, docs/adr/044-daemon-control-plane.md, ROADMAP.md, specs/SPEC-leg-20-doc-coherence-batch.md, specs/SPEC-dup-10-small-duplication-sweep.md, .duneos_board, .duneos_idf, .duneos_port, tools/dbt/magic.py
Depends on: none
Priority: 3

# SPEC — DUP-10: small duplication sweep (DUP-03, 06, 07, 08, 09 + LEG-20 font)

## Context

ROADMAP.md §4ter ("Semantic duplication — HIGH PRIORITY", ~l.629-661) lists pairs where a fix reaches only half the repo. This spec closes the five XS/S rows plus the one item left in LEG-20 (ROADMAP l.1208, `specs/SPEC-leg-20-doc-coherence-batch.md` criterion 1). Each pair below was checked in the code on 2026-12-13 (rgkb index fresh, no knowledge notes on the subject):

- **DUP-03** — `arch/xtensa_esp32/arch.cmake:25-76` has a `if(DUNEOS_ARCH STREQUAL "xtensa_esp32")` block that re-lists the S3 HAL sources (`../xtensa_esp32s3/hal/hal_{uart,gpio,time,i2c,spi,adc,encoder}.c`) and its own `DUNEOS_KERNEL_REQUIRES`. Its comment (l.34-48) says it has already drifted from `arch/xtensa_esp32s3/arch.cmake`: it still has the `driver` umbrella, it lacks `esp_hw_support` and the `hal_logic`/`hal_ir`/`hal_i2s`/`hal_wifi` entries, and "this arch-vs-arch case has no check". Nothing in the tree sets `DUNEOS_ARCH`: the only plugin, `tools/dbt/toolchain/esp_idf.py`, does not, and a grep for `DUNEOS_ARCH` finds only the two arch.cmake files and the glob in `kernel/duneos_kernel/CMakeLists.txt:122`. So the block is never compiled. `arch/xtensa_esp32s3/arch.cmake:24-26` yields to it for that same never-set value.
- **DUP-06** — the `/tmp/battery` path has three spellings: `AMBIENT_BATTERY_PATH` (`kernel/duneos_kernel/include/duneos/ambient.h:24`, used by battery_pub, sdk/ui/ui_statusbar.c and settings), `DUNEOS_BATTERY_TMPFS_PATH` (emitted by `tools/dbt/boardgen.py:189`, used only by `apps/system/battery_daemon/battery_daemon.c:71`), and a bare literal in `apps/system/bin/battery/battery.c:25` (plus its message at :45). The blob type `battery_info_t` is already defined once, in `<duneos/battery_ioctl.h>`. ADR 044 (l.27-30, l.66-67) records the two macros as follow-up debt.
- **DUP-07** — `sh_globmatch` (`apps/system/shell_core/shell_cmds.c:633`) and `globmatch` (`apps/system/bin/find/find.c:32`) are identical apart from the name (checked with diff). shell_cmds.c reaches five apps through `#include "../shell_core/shell_core.c"`: usb_shell, uart_shell, jtag_shell, telnet_shell and g_shell.
- **DUP-08** — `sdk/sensor/libbq27220.c` hand-builds `I2C_RDWR` transactions in `read_reg16` (:66), `read_byte` (:174), `read_bytes` (:185), `write_bytes` (:155) and `write_word` (:168). Each one matches, message for message, `smbus_read_word_data`, `smbus_read_byte_data`, `smbus_read_i2c_block`, `smbus_write_i2c_block` and `smbus_write_word_data` in `sdk/i2c/smbus.c`. The write helpers drive the gauge's data-memory provisioning, which runs on the T-Embed: its board.yaml declares a design capacity.
- **DUP-09** — `DUNEOS_PERM_*` (`abi.h:62-73`, bits 0-11) is copied by hand into `PERM_NAMES` / `PERM_TO_CONFIG` in `tools/dbt/capability_map.py`, under the comment "Keep in sync with DUNEOS_PERM_* in abi.h". No test reads abi.h to check the copy. `test_pure_logic.py:177` only checks that the two Python tables have the same keys, and `test_audio_capability.py:65` pins bit 11 alone.
- **LEG-20 font** — `apps/user/g_shell/font8x8.h` and `sdk/display/include/duneos/font8x8.h` are byte-identical (`cmp`). No file includes the g_shell copy: g_shell draws through `$SDK/display/gfx.c`, which includes the SDK header. The g_shell copy is dead.

Constraints that apply: tests must not open gitignored files (root `conftest.py`, LEG-38). `apps/*/build/` is gitignored and holds compiled SDK artefacts. Tests must not invoke `tools/dbt.py`. Tests that enumerate sources go through tracked files. LEG-37 requires a board run for any change to what a board links.

**LEG-37 assessment.** DUP-03 is inert in every ESP-IDF build, because `DUNEOS_ARCH` is never set. AC2 proves the kernel compiles the same sources. DUP-06, DUP-09 and the font removal leave every built image unchanged (same string, test-only, dead header). DUP-07 changes the code of the five shell `.dap` and of `find`. DUP-08 changes `battery_daemon` on the T-Embed, including its gauge-write path. Both alter what a board runs, hence `Delivered when:`.

## Scope

For each pair: one copy survives, the other consumes it, and a guard test fails if a second copy comes back.

| Item | Survivor | Other side becomes |
| --- | --- | --- |
| DUP-03 | `arch/xtensa_esp32s3/arch.cmake` is the only list of Xtensa standard HAL sources and their REQUIRES, and it also serves a `DUNEOS_ARCH=xtensa_esp32` build | `arch/xtensa_esp32/arch.cmake` keeps only its own RMII Ethernet HAL (`hal_eth.c`, `hal_phy.c`) and PHY REQUIRES |
| DUP-06 | `AMBIENT_BATTERY_PATH` in `ambient.h`, with `battery_info_t` from `battery_ioctl.h` | battery_daemon and bin/battery use the macro; boardgen stops emitting `DUNEOS_BATTERY_TMPFS_PATH` |
| DUP-07 | one SDK glob matcher (default `sdk/re/glob.c` + `<duneos/glob.h>`, see Q1) | shell_cmds.c and find.c call it; the six manifests list it under `sources:` |
| DUP-08 | `sdk/i2c/smbus.c` | libbq27220.c calls `smbus_*`; battery_daemon links smbus.c |
| DUP-09 | `abi.h` (the ABI) | `capability_map.py` keeps its table, and a pytest checks it against abi.h |
| LEG-20 | `sdk/display/include/duneos/font8x8.h` | `apps/user/g_shell/font8x8.h` deleted |

Plus the ROADMAP, ADR 044, SPEC-leg-20 and SDK doc updates in the same change, and the CI pytest floor raise.

## Acceptance criteria

- [ ] AC1 — **DUP-03 single list.** `arch/xtensa_esp32/arch.cmake` adds no source under `arch/xtensa_esp32s3/` and declares none of the S3 HAL REQUIRES. `tools/dbt/tests/test_arch_hal_single_list.py` passes, and it checks:
  - (a) after stripping comments, no `arch/*/arch.cmake` appends to `DUNEOS_KERNEL_SRCS` a path outside its own `arch/<a>/` directory;
  - (b) every HAL source file across all arch.cmake files is appended by exactly one arch.cmake;
  - (c) its checker, fed the pre-change `arch/xtensa_esp32/arch.cmake` content as an inline fixture string, reports the violation.
- [ ] AC2 — **DUP-03 is inert in IDF builds.** For `m5stack-cardputer` and `kincony-A16`, `idf.py build` passes with no new warning. The sorted list of `"file"` values in `build/compile_commands.json` is identical before and after the change. Both lists go in the PR record. The CI kernel-build job is green for every board derived by `tools/dbt/ci_matrix.py`.
- [ ] AC3 — **DUP-06 one path definition.** `tools/dbt/tests/test_battery_snapshot_path.py` passes, and it checks:
  - (a) among tracked `*.c`, `*.h` and `*.py` files (git ls-files), the quoted token `"/tmp/battery"` appears only in `kernel/duneos_kernel/include/duneos/ambient.h`. The test file builds its own pattern so that it does not match itself.
  - (b) `boardgen.py` output, regenerated under `tmp_path` for `lilygo-t-embed-cc1101`, contains no `DUNEOS_BATTERY_TMPFS_PATH`, and no tracked file references that name.
  - (c) `battery_daemon.c`, `battery_pub.c`, `bin/battery/battery.c`, `sdk/ui/ui_statusbar.c` and `apps/user/settings/settings.c` each reference `AMBIENT_BATTERY_PATH` and `battery_info_t`.
  - (d) `typedef … battery_info_t` is defined in exactly one tracked header.
- [ ] AC4 — **DUP-07 one glob matcher.** Exactly one tracked C file defines the glob matcher, the SDK unit chosen in Q1. `tools/dbt/tests/test_single_glob_matcher.py` passes, and it checks:
  - (a) no tracked `.c` under `apps/` defines a function whose name matches `globmatch`;
  - (b) the manifests of find, usb_shell, uart_shell, jtag_shell, telnet_shell and g_shell each list the SDK unit under `sources:`.

  `tests/host/test_glob.c` is in the `TESTS` list of `tests/host/Makefile` and passes under `make -C tests/host test`. It covers `*`, `?`, `[a-c]`, `[!x]`/`[^x]`, a trailing `*`, an empty string, an unterminated `[` and a no-match case. Each expected result is the one the pre-change `sh_globmatch` gives.
- [ ] AC5 — **DUP-08 libbq27220 over smbus.**
  - `sdk/sensor/libbq27220.c` contains neither `I2C_RDWR` nor `struct i2c_msg`, and it calls `smbus_*` for every gauge register access. `tools/dbt/tests/test_bq27220_uses_smbus.py` checks this.
  - `tests/host/test_smbus.c` is in `TESTS` and passes. It stubs the ioctl and checks that `smbus_read_word_data`, `smbus_read_byte_data`, `smbus_read_i2c_block`, `smbus_write_word_data` and `smbus_write_i2c_block` each submit exactly the message sequence the removed helper submitted: count, addr, flags, len, buffer bytes, and little-endian word assembly.
  - `tools/dbt/tests/test_bq27220_registers.py` still passes unchanged.
- [ ] AC6 — **DUP-09 cross-check.** `tools/dbt/tests/test_perm_bits_match_abi.py` passes, and it checks:
  - (a) it parses every `#define DUNEOS_PERM_<NAME> (1u << N)` from `kernel/duneos_kernel/include/duneos/abi.h`, and the parsed set is non-empty;
  - (b) `capability_map.PERM_NAMES` equals `{1 << N: "DUNEOS_PERM_<NAME>"}` exactly, with no bit missing, none extra and none renamed;
  - (c) `PERM_TO_CONFIG` has the same key set;
  - (d) the parser, fed an inline abi.h fragment with an extra bit, reports a mismatch.

  `abi.h` is not modified.
- [ ] AC7 — **LEG-20 font.** `apps/user/g_shell/font8x8.h` no longer exists. `tools/dbt/tests/test_single_font8x8.py` checks that exactly one tracked file defines `font8x8_basic`, namely `sdk/display/include/duneos/font8x8.h`, and passes.
- [ ] AC8 — **Builds.** `python tools/dbt.py buildall` builds every app the pre-change tree built, with no new compiler warning. That includes the five shells, find, battery_daemon on lilygo-t-embed-cc1101, and g_shell. `make -C tests/host test` passes.
- [ ] AC9 — **No kernel/ABI change.** `git diff --stat main...HEAD` modifies no file under `kernel/`, `lib/` or `main/`, and `DUNEOS_ABI_VERSION` is unchanged.
- [ ] AC10 — **Suite and CI floor.** `python -m pytest -q` (repo root) passes. `FLOOR` in `.github/workflows/ci.yml` is raised by exactly the number of test cases added, with a one-line `# DUP-10 added N … and raised it by N.` comment in the existing style.
- [ ] AC11 — **Docs in the same change.**
  - ROADMAP rows DUP-03, DUP-06, DUP-07, DUP-08 and DUP-09 read DELIVERED and link `specs/SPEC-dup-10-small-duplication-sweep.md`. DUP-07 and DUP-08 also note that their board run is open until `Delivered when:` is met.
  - The §4ter intro's "the other eight pairs still hold" states the remaining count (three: DUP-02, DUP-04, DUP-05).
  - The LEG-20 row reads DONE and points to this spec.
  - The status line of `specs/SPEC-leg-20-doc-coherence-batch.md` is updated per Q4.
  - ADR 044's follow-up bullet on the two battery macros is marked closed by DUP-10. The `/tmp/state` relocation in the same bullet stays open.
  - `docs/dev/the-sdk.md` names the glob unit in its `sdk/` area list.
  - `grep -rn DUNEOS_BATTERY_TMPFS_PATH` over tracked files returns only ADR 044's historical mention, if that is kept.

## Out of scope

- DUP-01 (delivered), DUP-02, DUP-04 and DUP-05.
- Moving `/tmp/battery` under `/tmp/state`, which is ADR 044 debt of its own.
- The same hand-rolled `I2C_RDWR` pattern in `sdk/sensor/libbq25896.c` and `apps/user/bqinfo/bqinfo.c` (see Q3).
- `s_perm_names` in `kernel/duneos_kernel/src/fs_perm.c`, which uses the macros and is not a value copy.
- Generating `capability_map.py` from abi.h.
- Changing glob semantics, for example its exponential backtracking on pathological patterns.
- Any edit to bspgen-generated files, `abi.h`, the kernel or `lib/`.
- LEG-23, which `specs/SPEC-release-01-version-and-dbt-release.md` carries.

## Risks

- **DUP-08 touches the gauge's data-memory write path on the T-Embed.** A wrong byte in the CONFIG UPDATE sequence can leave the BQ27220 with a wrong design capacity, the "96 %" / "54 %" class of silent error already recorded in board.yaml.
  - The bounds also differ: `write_bytes` refused more than 7 data bytes with `-EINVAL`, while `smbus_write_i2c_block` refuses more than 32. Every current caller passes 2-byte payloads.
  - `test_smbus` (AC5) proves the wire shape, and only the board run proves the gauge. That is why the run is in `Delivered when:`.
- **DUP-07 changes six app binaries.** The matcher stops being `static`, so the compiler may not inline it. The shell stacks are 12-20 KiB, and the recursion depth per `*` is unchanged. The board run covers a captured `find`.
- **The shells pull shell_cmds.c in by `#include`.** A shell manifest missing the new `sources:` entry fails at link or load time, not at compile time. AC4(b) and AC8 catch it.
- **Guard tests can trip LEG-38.** `apps/*/build/` holds `.su`/`.ci` copies of SDK units and is gitignored. A test that walks the filesystem instead of `git ls-files` would open them and be failed by the root conftest guard.
- **The DUP-03 edit runs in the requirements phase.** A guard change that makes `xtensa_esp32s3/arch.cmake` skip an IDF build would drop every HAL. AC2's compile-list comparison on both an S3 board and the plain-ESP32 kincony-A16 is the check.
- **AC2 can mislead.** It compares compile lists, not binaries. That is enough for LEG-37 only because no listed source changes.

## Open questions

- Q1 — Where does the single glob matcher live? Options: (a) `sdk/re/glob.c` + `sdk/re/include/duneos/glob.h`, next to the regex unit grep already pulls via `$SDK/re/re.c`; (b) a new `sdk/glob/`; (c) `lib/` as an ADR 043 shared pure unit. The kernel does not need it, so (c) is unjustified.
  Default: (a). It is pattern matching, the builder already derives the include dir from the source's sibling `include/`, and the SDK listing in docs/dev/the-sdk.md does not grow a new area.
  Answer: default.
- Q2 — DUP-03: should a `DUNEOS_ARCH=xtensa_esp32` (non-IDF) build keep any HAL? Options: (a) widen the S3 file's guard to accept `xtensa_esp32` and drop its yield, so one list serves every Xtensa target in both build modes; (b) delete the dead block and keep the yield, so such a build gets no standard HAL until Phase 28 writes one.
  Default: (a). It keeps the capability the dead block claimed to provide, from the copy that is actually maintained, and it is inert in IDF builds (AC2).
  Answer: default.
- Q3 — DUP-08 scope: the row names only the 16-bit read, but libbq27220 duplicates five smbus operations, and libbq25896.c and bqinfo.c repeat the pattern. Options: (a) all five libbq27220 helpers; (b) the read helpers only, leaving the gauge-write path untouched; (c) also convert libbq25896.c and bqinfo.c.
  Default: (a), because AC5's guard ("no I2C_RDWR in libbq27220.c") would be unenforceable under (b). libbq25896.c and bqinfo.c are recorded in the DUP-08 row as the same pattern remaining, not fixed here, which keeps the board run to the gauge alone.
  Answer: default.
- Q4 — The status line of `specs/SPEC-leg-20-doc-coherence-batch.md`. Its criteria 1-3 and 5-7 are delivered after this change (LEG-21 and LEG-22 are DONE in ROADMAP, the `/flash` sweep is done). Criterion 4 (LEG-23) is open and is now carried by SPEC-release-01. Options: (a) `Status: DELIVERED — criterion 4 (LEG-23) moved to specs/SPEC-release-01-version-and-dbt-release.md`; (b) leave PROPOSED until RELEASE-01 lands. This is a process-level choice for the PO.
  Default: (a). It follows the existing "DELIVERED — via/superseded by" wording in `specs/` and states the open remainder instead of hiding it.
  Answer: default.
- Q5 — Should the board run (LEG-37) gate the merge, or be waived and run afterwards? This is a product-level choice for the PO. The rule in CLAUDE.md says "before it reaches `main`", while the owner's standing autonomy practice has waived board runs at merge time before.
  Default: merge-on-green is allowed only with the DUP-07 and DUP-08 rows saying "board run open". The spec is not marked delivered until `Delivered when:` is met.
  Answer: default.

## Board run (post-merge)

Owner decision 2026-12-13: this spec merges on green CI; the board run below is done afterwards in a grouped hardware session and recorded in the spec's ROADMAP row, which stays "board run open" until then. It is **not** an acceptance criterion of the build cycle: the verifier does not wait for it and must not fail the cycle for its absence. Criteria above marked hardware or MANUAL are this same run: the verifier reports them as pending, never as failed.

- [ ] MANUAL (post-merge) — on the M5Stack CardPuter flashed from the PR branch, usb_shell expands `ls /bin/b*` to the `.dap` names starting with `b`, and `find /bin -name 'b*'` lists the same set. On the LilyGO T-Embed CC1101, battery_daemon starts from init.yaml, runs its design-capacity provisioning with no error in klog, and `battery` prints a voltage between 3000 and 4400 mV and a percentage between 0 and 100 that agrees with the cell voltage (not the 4111 mV = 54 % symptom recorded in board.yaml). Neither board shows a stack-overflow or end-of-stack watchpoint report. Results go in the PR and in the DUP-07 and DUP-08 rows of ROADMAP.md.
