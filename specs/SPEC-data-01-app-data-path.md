Status: DELIVERED
Blocking questions: none
Files scope: libdune/src/*.c, kernel/duneos_kernel/include/duneos/libdune.h, tests/host/Makefile, tests/host/test_data_path.c, apps/user/test_data/**, ROADMAP.md, specs/SPEC-data-01-app-data-path.md
Depends on: none
Priority: 2

# SPEC — DATA-01: app writable state under /data/<app>/
## Context
- `ROADMAP.md:1226-1229` asks for a libdune `duneos_data_path()` that mirrors `duneos_config_path()`. Small state goes in `/data/<app>/` and bulk captures go on `/sd`. It is to be verified by a value that survives a reboot on the CardPuter. SETTINGS-01 depends on it (`ROADMAP.md:1236`).
- ADR 044 (c) (`docs/adr/044-daemon-control-plane.md:47-48`) says: "Persistent config lives in `/data/<name>/`, seeded from `/etc/<name>/`; DATA-01 will provide the path helper."
- The model to follow is `duneos_config_path()` (`libdune/src/libdune_sys.c:154-162`, declared at `libdune.h:165-182`). It only formats a string, makes no kernel call, and returns `-1` on truncation.
- `/data` is the `userdata` LittleFS partition (`vfs.c:34-35`, mounted at `:164-191`). It is best-effort (`:408`): an old partition table has no `/data`. bspgen emits the partition (`duneos-bspgen.py:819-835`). Because the root LittleFS mounts at `""` (`vfs.c:31`), a path under `/data` resolves to the **sysbin root** when `/data` is not mounted, and data written there is lost on reflash. `duneos_fs_info("/data", …)` returns `-ENODEV` when `/data` is unmounted (`vfs.c:81-83`) and is already exported (`symbols.c:311`, used by `apps/system/bin/df/df.c:19`).
- Current ad-hoc users: `wifi_daemon.c:41` hardcodes `/data/wifi/known.yaml` and seeds from `/etc` (`:75-86`). `apps/user/wifi/wifi.c:141` calls `mkdir("/data/wifi")` itself. In the unmerged Settings branch, `apps/user/settings/settings.c:49` hardcodes `KNOWN_PATH "/data/wifi/known.yaml"`, and its spec defers the helper to "SETTINGS-02" (`specs/SPEC-settings-01-settings-app.md:52`). Neither is changed here.
- libdune.a is built from every `libdune/src/*.c` (`tools/dbt/builder.py:35`). Host C suites are listed in `tests/host/Makefile` `TESTS`. `tools/dbt/tests/test_gates_cover.py:133-140` requires the "N suites" count in the `ROADMAP.md` LEG-17 row (`:973`, currently 10) to equal the size of that list.
- ABI: `mkdir` is already in `duneos_api_t.fs` (`api.h:83`) and `duneos_fs_info` is already exported. A libdune-side helper therefore changes neither `duneos_api_t` nor the symbol table, so `DUNEOS_ABI_VERSION` (`abi.h:23`, = 3) stays the same.

## Scope
- A libdune function `duneos_data_path()`, declared in `libdune.h` next to `duneos_config_path()`. It builds `/data/<app>/[<file>]` and makes sure `/data/<app>/` exists. Its contract is documented in the header, including the one-sentence rule: small state in `/data/<app>/`, bulk captures on `/sd`.
- A host C suite `tests/host/test_data_path.c` that compiles the shipped libdune source, not a copy of it.
- A minimal probe app `apps/user/test_data` for the on-hardware reboot check.
- Update the suite count in the `ROADMAP.md` LEG-17 row. Tick DATA-01 only after the hardware criterion passes.

## Acceptance criteria
- [ ] AC1 — `libdune.h` declares `int duneos_data_path(const char *app_name, const char *file, char *out, size_t outsz);`, with a comment block that states the return values from AC3–AC6 and the small-state vs `/sd` rule. Verify with `grep -n "duneos_data_path" kernel/duneos_kernel/include/duneos/libdune.h`.
- [ ] AC2 — `make -C tests/host test_data_path && tests/host/test_data_path` exits 0. The `test_data_path` rule in `tests/host/Makefile` compiles a file under `libdune/src/`, not a copy.
- [ ] AC3 — Path building, asserted by AC2's suite: `("notes","state.bin")` → `/data/notes/state.bin`, return 0. `("notes",NULL)` → `/data/notes`, return 0.
- [ ] AC4 — Truncation, asserted by AC2's suite: when `outsz` is one byte too small for the full path, the call returns `-ENAMETOOLONG` and `out` is either empty or NUL-terminated (never an unterminated or partial path silently returned as success). When `outsz` is exactly long enough, it returns 0.
- [ ] AC5 — Argument rejection, asserted by AC2's suite: each of these returns `-EINVAL` and calls `mkdir` 0 times: `app_name` NULL, empty, `"."`, `".."`, or containing `/`; `out` NULL; `outsz` 0; `file` containing `/` or equal to `".."`.
- [ ] AC6 — Directory creation, asserted by AC2's suite with a stubbed `mkdir`/`duneos_fs_info`:
  - with `/data` present, `mkdir("/data/<app>")` is called and the call returns 0;
  - a `mkdir` failing with `EEXIST` still returns 0, so the call is idempotent;
  - any other `mkdir` failure returns its `-errno`;
  - when `duneos_fs_info("/data",…)` reports `-ENODEV`, the call returns `-ENODEV` and calls `mkdir` 0 times, so nothing is written to the sysbin root.
- [ ] AC7 — `make -C tests/host` (`all`) builds with `-Wall -Wextra -Werror` and no new warning, and `test_data_path` is in `TESTS`.
- [ ] AC8 — After `git add`, `python -m pytest tools/dbt/tests -q` passes, which includes `test_the_roadmap_suite_count_matches_the_makefile` with the LEG-17 row updated to 11.
- [ ] AC9 — `python tools/dbt.py buildall` succeeds with no new warning, and `test_data` is among the built apps. `idf.py build` still passes with no new warning, and `abi.h` is unchanged (`git diff --quiet main -- kernel/duneos_kernel/include/duneos/abi.h kernel/duneos_kernel/include/duneos/api.h kernel/duneos_kernel/src/symbols.c`).
- [ ] AC10 — Probe behaviour: `apps/user/test_data` gets `/data/test_data/count` through `duneos_data_path()`, reads an unsigned integer from it (missing file = 0), writes back value+1, and prints `test_data: count=<n>`. If the helper fails, it prints `test_data: no /data (<errno>)` and exits non-zero.
- [ ] AC11 — Hardware, **deferred** (LEG-37 rule): on the CardPuter, run `test_data`, reboot, and run it again. The second line printed reads `count=<n+1>`. Report it as not-run until done, and do not tick DATA-01 in `ROADMAP.md` before it passes.

## Out of scope
- Migrating `wifi_daemon` and `apps/user/wifi` to the helper. Record it as a follow-up (e.g. DATA-02) under §6ter.
- Any change to the unmerged Settings branch.
- Seeding `/data/<app>/` from `/etc/<app>/`. ADR 044 leaves that to each daemon.
- Kernel, VFS, partition table, bspgen, bspgen-generated files, `abi.h`/`api.h`/`symbols.c`, and ADR 044's text.
- Quotas, permissions on `/data`, wear-levelling policy.

## Risks
- **Silent sysbin fallback**: without the AC6 `-ENODEV` guard, a board with an old partition table writes "persistent" state onto sysbin, where the next `dbt system flash` erases it.
- **Link footprint**: adding the helper to `libdune_sys.c` adds an undefined `duneos_fs_info` reference to every app that pulls that object. Load-time resolution covers it on every current kernel, but the Builder should consider a separate TU.
- **Host compilation**: `libdune_sys.c` dereferences `__duneos_api_ptr`. The test must either stub it or host-compile a pure split-out TU without copying the logic (LEG-38: build what you assert against).
- **LEG-37**: this changes what every libdune-linked app links on the CardPuter. A deep stack frame or large local in the helper is unacceptable. AC11 stays open until it has run on hardware.
- **Commit-before-measure**: AC8 reads the git index, so stage the change before running it.
- **Flash budget**: `/data` is small LittleFS. The header must steer bulk writes to `/sd`.

## Open questions
- Q1 — Signature: `(app, file, out, outsz)` returning a file path, or `(app, out, outsz)` returning the directory only (an exact mirror of `config_path`)?
  Default: `(app, file, out, outsz)` with `file` allowed to be NULL for the directory. This covers both uses and avoids a second `snprintf` at every call site.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Error convention: `-1` like `duneos_config_path()`, or `-errno`?
  Default: `-errno` (ADR 001). Callers need to tell `-ENODEV` (no `/data`) apart from `-ENAMETOOLONG`. `config_path` is left unchanged.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Should the helper create the directory, or only build the string as `config_path` does?
  Default: create `/data/<app>/` with `EEXIST` tolerated. Every current writer (`wifi.c:141`, `dlog.c:43`) already does the `mkdir` by hand, and the need names directory creation semantics.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — How should a missing `/data` be detected?
  Default: `duneos_fs_info("/data",…) == -ENODEV`, which is already exported, so there is no ABI bump. Exporting `duneos_vfs_data_available` would bump `DUNEOS_ABI_VERSION`.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Probe: reuse an existing app (e.g. `wifi` saving `known.yaml`) or a new minimal app?
  Default: the new `apps/user/test_data` (`permissions` as required for FS write, no `heap_size`, captured-safe: no malloc, stack buffers only). It is the only probe that exercises the helper itself.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — Should `test_data` go into a profile or `init.yaml`?
  Default: no. Deploy it on demand to `/sd/apps` like the other `test_*` apps.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
