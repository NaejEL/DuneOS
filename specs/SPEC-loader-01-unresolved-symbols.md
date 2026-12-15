Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_loader/**, CLAUDE.md, apps/**, sdk/radio/**, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/api.c, kernel/duneos_kernel/include/duneos/abi.h, libdune/**, sdk/**, apps/**, tools/dbt/**, tests/host/**, .github/workflows/ci.yml, docs/dev/**, docs/adr/**, ROADMAP.md, CHANGELOG.md
Depends on: none
Priority: 1

# SPEC — LOADER-01: an app with an unresolved symbol is refused, and every in-tree app resolves

## Context

Board run 3 (main 525a84e, and already on 4868b72): every CardPuter boot logs `unresolved symbol: 'strpbrk'` three times for `wifi_daemon`. The call comes from `sdk/net/known_yaml.c:151`, and `strpbrk` is not in the kernel export table (`symbols.c`). `symbol_address()` in `loader.c` logs the miss with `klog_e` and returns NULL, and the relocation is still applied. The daemon therefore loads with those call sites pointing at address 0, and `known_yaml_serialize` crashes the first time it is reached (saving a known network).

Two defects:
1. **Fail-open loader.** An unresolved undefined symbol is logged, not refused. A load must fail closed, the same way it already refuses bad ELF input. `resolve_symbol` also returns NULL when the app lacks the permission bit of a `SYM_P` export, so a permission-denied import is refused too (`-EACCES`, the name and missing bit logged), at load and in the build gate (`symcheck.py` compares the import with the manifest `permissions`).
2. **No build-time gate.** Nothing checks that what an app imports is something the kernel exports, so a missing export shows up only at runtime on the board.

## Tooling note for the builder (headless run)

Create and edit files with the Write and Edit tools only. Shell heredocs (`cat > f <<EOF`), `mkdir`, `find` and compound shell commands are denied by the headless allow list, and two earlier attempts stopped on them. Write creates missing directories. Use Glob/Grep to search. Build and test only through `python3 tools/dbt.py …` and `make -C tests/host …`.

## Scope

- **Loader:** an `SHN_UNDEF` symbol (non-empty name) that `resolve_symbol` cannot resolve makes the load fail. The loader logs every unresolved name once (all of them, not just the first), frees everything it allocated, and returns the loader's existing error code for a bad image (`-ENOENT` or the established one; follow ADR 001). Weak undefined symbols (`STB_WEAK`), if the toolchain emits any, resolve to 0 as the ELF spec allows; the builder checks whether any in-tree app has them and documents the rule in a comment.
- **strpbrk:** export it, or rewrite `known_yaml.c` without it. Choose by what the kernel already exports (`strchr`, `strspn`/`strcspn`, …). If it is exported, follow the existing rule on export-table changes: `DUNEOS_ABI_VERSION` if the table layout requires it (read `abi.h` and ADR 001/the ABI doc for whether appending a name-resolved symbol is a bump).
- **Build-time gate:** a `dbt` check, run by `dbt build`/`buildall` or as a pytest over the built `.dap` files, lists each app's undefined symbols (pyelftools or `readelf`, both already used by dbt) and fails when one is not in the kernel export table. The list of exported names is parsed from `symbols.c` (the `SYM("name", …)` rows) plus the libdune-provided names, so it cannot drift. The test builds what it asserts against or parses tracked sources, and never reads a gitignored artefact (LEG-38). If building every app in pytest is too slow, a fixture with a small `.o` that imports one exported and one missing name proves the checker, and `buildall` runs it on the real apps.
- A host test of the loader's refusal path, if the loader's symbol pass can be exercised on the host (follow `tests/host` patterns). Otherwise a pytest over a crafted ET_REL proves the decision through whatever host harness exists (the QEMU bench, ADR 039, if it is the only one).

## Acceptance criteria

1. Loading an ET_REL that imports a name the kernel does not export fails, logs that name, and leaks nothing (host or QEMU test).
2. `wifi_daemon` (and every in-tree app) passes the build-time gate; `buildall` fails on a deliberately missing export (proved by a test fixture).
3. `python3 tools/dbt.py test` green; CI floor raised by the tests added.
4. `python3 tools/dbt.py flash kernel --build-only` and `python3 tools/dbt.py buildall` pass for the CardPuter and the T-Embed.
5. Docs: `docs/dev` (writing an app / ABI page) states that an app importing a non-exported symbol is refused at build and at load. CLAUDE.md "Hard-Won Lessons" gets one line on the fail-open loader.

## Board run (post-merge)

- [ ] MANUAL (post-merge) — CardPuter boot: no `unresolved symbol` lines in klog, and `wifi_daemon` runs. Every app in `/bin` and on the SD loads (`ls /bin` and run each of them, or the launcher). T-Embed: same klog check.

- [ ] MANUAL (post-merge) — CardPuter build (`.duneos_board` cannot be switched in the factory cycle): `python3 tools/dbt.py flash kernel --build-only` and `python3 tools/dbt.py buildall` pass, `usb_shell` included.

## Out of scope

- Lazy binding or optional imports.

## Risks

- An in-tree app that has been loading "fine" with an unused unresolved import becomes unloadable. The build-time gate finds these before merge. Fix each one in this spec.

## Open questions

- none

## Roadmap record

Moved from `ROADMAP.md`, where the entry keeps its first sentences. Nothing was removed.

### LOADER-01 — an app with an unresolved symbol is refused

Full ROADMAP text:

- [x] **LOADER-01 — an app with an unresolved symbol is refused** (`specs/SPEC-loader-01-unresolved-symbols.md`). Board run 3 logged `unresolved symbol: 'strpbrk'` on every boot: the loader relocated the call to address 0 and `wifi_daemon` would crash saving a network. Code delivered: `duneos_load_check_imports()` in `kernel/duneos_loader/src/load_imports.c` refuses the image (`-ENOENT` for a missing export, `-EACCES` for a permission-denied one) after logging every offending name; `dbt build` fails on the same condition (`tools/dbt/symcheck.py`, `tools/dbt/tests/test_symcheck.py`); `known_yaml.c` uses `strchr`. Board run 2026-12-14 (main `fc8c2e7`): no `unresolved symbol` line at boot on either board, and a crafted `.dap` is refused on the device. Not exercised (headless run): graphical SD apps loading; covered by the host and build gates.

