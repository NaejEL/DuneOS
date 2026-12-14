Status: DELIVERED
Blocking questions: none
Files scope: tools/dbt/toolchain/esp_idf.py, tools/dbt/setup.py, tools/dbt/tui.py, tools/dbt/kernel.py, tools/dbt/sdkconfig_check.py, tools/dbt/qemu.py, tools/dbt/system.py, tools/dbt/tests/**, .github/workflows/ci.yml, docs/dev/**, docs/adr/040-config-layering.md, CLAUDE.md, ROADMAP.md, CHANGELOG.md
Depends on: none
Priority: 1

# SPEC — DBT-SDKCONFIG-02: a changed Kconfig default reaches existing build trees, with no manual clean

## Context

Board run 4: TMPFS-02 changed `CONFIG_DUNEOS_TMPFS_RESERVE_KB`'s Kconfig default from 8 to 32 (`kernel/duneos_kernel/Kconfig`). A CardPuter build tree configured before that change still built with 8. Its `sdkconfig` carries the entry as `# default:` / `CONFIG_DUNEOS_TMPFS_RESERVE_KB=8`, and ESP-IDF's kconfig reported "Defaults policy: sdkconfig", so it kept the cached default. The only fix was to delete `sdkconfig` by hand. The owner's goal is that `dbt` alone gives a correct build. A manual `idf.py fullclean` or file deletion is not acceptable.

`tools/dbt/sdkconfig_check.py` already refuses a cached `sdkconfig` that contradicts `sdkconfig.defaults` or `boards/<board>/sdkconfig.board` (LEG-37). It does not cover a **Kconfig default** change, because no source fragment declares that symbol.

ESP-IDF v6.0.1's `esp_kconfiglib` (`core.py`) reads `KCONFIG_DEFAULTS_POLICY` from the environment. The values are `sdkconfig` (the default), `kconfig` and `interactive`. With `kconfig`, an entry the sdkconfig marks as a default follows the current Kconfig default. A value the developer set explicitly, such as one from menuconfig, is not marked `# default:` and is kept.

## Scope

- Every ESP-IDF invocation `dbt` makes sets `KCONFIG_DEFAULTS_POLICY=kconfig` in the child environment: kernel build, flash, `system build`, QEMU build, and any other `idf.py`/cmake call in `tools/dbt/toolchain/esp_idf.py` or elsewhere. Put it in the single place that builds the IDF environment, if one exists. Do not override a value the developer already exported.
- Host tests (no real IDF): the environment `dbt` passes to its IDF subprocess carries the variable on every path that calls IDF, and a pre-set value is preserved. Use the existing monkeypatched runner pattern in `tools/dbt/tests`.
- Verify once on this machine with a real build:
  1. take a build tree whose `sdkconfig` has `# default:` `CONFIG_DUNEOS_TMPFS_RESERVE_KB=8`; you can edit the generated `sdkconfig` of a scratch build tree under `.harness/tmp`, never the repo's;
  2. run `python3 tools/dbt.py flash kernel --build-only`;
  3. check that the `sdkconfig` now says 32 and the log reports the Kconfig policy.

  Record the evidence in the PR.
- Docs: ADR 040 gets an addendum (Kconfig defaults now follow the sources on every `dbt` build; explicit menuconfig choices are kept). `docs/dev` (build page) and the CLAUDE.md lesson on cached sdkconfig both say a full clean is no longer needed after a Kconfig default change.

## Acceptance criteria

1. Tests green; `python3 tools/dbt.py test` green; CI floor raised by the tests added.
2. The real-build verification above is documented in the PR with the before and after values.

## Board run (post-merge)

- none (host-only change). The next board flash from an old build tree should show the new default without a clean.

## Out of scope

- Board switches. They still need a full clean, and CMake already refuses a board change (CLAUDE.md).

## Open questions

- none

## Tooling note for the builder (headless run)

Create and edit files with the Write and Edit tools only. The headless allow list denies shell heredocs (`cat > f <<EOF`), `mkdir`, `find` and compound shell commands. Write creates missing directories. Search with Glob/Grep. Build and test only through `python3 tools/dbt.py …`.
