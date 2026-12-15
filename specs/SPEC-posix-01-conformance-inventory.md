# SPEC — POSIX-01, a generated conformance inventory: PSE52 + BSD sockets + spawn

Status: DELIVERED
Blocking questions: none
Files scope: tools/dbt/posix_inventory.py, tools/dbt/posix_profile.yaml, tools/dbt/posix_probe.json, tools/dbt/tests/test_posix_inventory.py, tools/dbt/cli.py, docs/dev/posix-conformance.md, docs/dev/dbt/overview.md, docs/dev/the-sdk.md, docs/dev/writing-an-app.md, mkdocs.yml, ROADMAP.md, CHANGELOG.md, .github/workflows/ci.yml, specs/SPEC-posix-01-conformance-inventory.md
Depends on: none
Priority: 1

## Context

DuneOS tells app authors they can write "standard POSIX C" (`ROADMAP.md:30`, `docs/dev/the-sdk.md:49-52`, `docs/dev/writing-an-app.md:115-127`). Nobody has measured that claim (`ROADMAP.md:1300-1302`).

On 2026-12-15 the owner made a final decision on the target: **IEEE 1003.13 PSE52, extended with BSD sockets and process spawning, and extended further by need.** PSE53 is not the target. Without an MMU there is no `fork`, which puts PSE53 out of reach and against the design. PSE52 contains PSE51, so the same table also answers "PSE51?".

The current ROADMAP text names PSE51/PSE52 as the target and sends `posix_spawn` to SCRIPT-04:
- the target paragraph, `ROADMAP.md:1304`;
- the POSIX-01 bullet, `:1306`;
- the POSIX-07 bullet, `:1317`, which says "PSE51/PSE52 interfaces".

**How an app reaches an interface.** There are exactly three channels.

1. **A kernel export.** These are the `SYM(...)` / `SYM_P(...)` rows of `kernel/duneos_kernel/src/symbols.c`.
   - `tools/dbt/symcheck.py` already parses them:
     - `exported_names()` is at `:60`;
     - `exported_perms()` is at `:68` and gives each name with its `DUNEOS_PERM_*` token;
     - `_GUARDED` is at `:38` and covers `CONFIG_DUNEOS_DRV_WIFI` and `CONFIG_DUNEOS_DRV_USB_CDC`;
     - `undefined_symbols(elf)` is at `:100`.
   - The BSD sockets are exported only under `#ifdef CONFIG_DUNEOS_DRV_WIFI` (`symbols.c:366-401`), all as `SYM_P(..., DUNEOS_PERM_NET)`. The exported names are:
     - `socket`, `bind`, `listen`, `accept`, `connect` (`:382-386`);
     - `send`, `recv`, `sendto`, `recvfrom` (`:387-390`);
     - `setsockopt`, `getsockopt`, `shutdown` (`:391-393`);
     - `getaddrinfo`, `freeaddrinfo` (`:394-395`);
     - `inet_addr`, `inet_ntoa_r`, `inet_ntop`, `inet_pton` (`:396-399`);
     - `poll`, which is `lwip_poll` and works on sockets only (`:400`).
   - `select` is unconditional. It is esp_vfs `select`, which works on `/dev` fds and on sockets (`symbols.c:225-227`).
2. **A libdune definition.** These are the functions defined in `libdune/src/*.c` (seven files, including `libdune_data.c`), which is linked into every app. Examples: `pthread_create` (`libdune_thread.c:18`) and `sem_post` (`:89`).
   - The same names can also appear as exports, for example `symbols.c:256` and `:269`.
   - Nothing in `libdune/src` or `symbols.c` defines `posix_spawn`, `waitpid` or `getpid` today.
3. **A toolchain libc function compiled into the app.** Apps are built with `-fno-builtin -ffreestanding -nostdlib -std=c17 -D_POSIX_C_SOURCE=200809L` (`tools/dbt/constants.py:48-79`) and linked `-r -nostdlib` (`:81-84`), against the PicoLibc headers (`tools/dbt/toolchain/esp_idf.py:118-142`).
   - No libc archive is linked, so this channel today covers only what the headers resolve inline or as macros.
   - Anything else becomes an undefined import, and LOADER-01 refuses it.

**Planned items the rows point at:**
- networking: POSIX-06 (`ROADMAP.md:1316`), Phase 27 N3/N4 (`:2005-2006`) and ADR 013 (`docs/adr/013-network-architecture.md:28`, "socket(), connect(), poll(), select() (Phase 27)");
- spawning: POSIX-05 (`ROADMAP.md:1315`).

**Constraints on the tests and the probe:**
- CI (`.github/workflows/ci.yml`, job `host-tests`) installs no Xtensa toolchain.
- The same job enforces a count of tests that actually ran (`FLOOR=1578`, `ci.yml:92`), and the one-line comments above it record each raise.
- From CLAUDE.md:
  - LEG-38: a test constructs what it asserts against, and the root `conftest.py` fails any read of a gitignored path.
  - Tests read tracked content from the git index, so the Builder commits before running the gates.
  - A test never invokes `tools/dbt.py`; it enters through `dbt.cli.main()` (`cli.py:542`, which accepts `argv`).

**Leftover file.** An untracked `tools/dbt/posix_pse53.yaml` (393 lines, PSE53 framing) is in the worktree from the superseded draft. Its PSE51/PSE52 unit groups can be reused. It must not be committed under that name: the Builder deletes it once `posix_profile.yaml` replaces it.

## Scope

1. **`tools/dbt/posix_profile.yaml`**, the tracked list of interfaces.
   - Each entry has: a name, a header, a level, a unit or option group, and optionally a curated `partial` note and a `plan` reference.
   - The levels are:

     | Level | Contents |
     | --- | --- |
     | PSE51 | IEEE 1003.13 PSE51 interfaces |
     | PSE52 | interfaces PSE52 adds on top of PSE51 |
     | EXT-SOCKETS | the sockets extension |
     | EXT-SPAWN | the spawn extension |

   - **EXT-SOCKETS** contains:
     - `socket`, `bind`, `connect`, `listen`, `accept`;
     - `send`, `recv`, `sendto`, `recvfrom`, `sendmsg`, `recvmsg`;
     - `getsockopt`, `setsockopt`, `shutdown`;
     - `getaddrinfo`, `freeaddrinfo`;
     - the `<arpa/inet.h>` `inet_*` functions.
   - **EXT-SPAWN** contains:
     - the `<spawn.h>` `posix_spawn*` family;
     - `waitpid`, `getpid`.
   - Each name appears once, at the smallest level that contains it. For example, `poll`, `select`, `exit` and `_exit` are PSE51 rows (`POSIX_DEVICE_IO` / C language support). They keep their networking or spawn plan through their curated `plan`.
   - The header comment names the normative sources.
   - Other PSE53 interfaces (`fork`, `exec*`, `pipe`, …) are not listed.
2. **`tools/dbt/posix_probe.json`**, the tracked probe record.
   - For each name it records whether a probe translation unit compiles under the app CFLAGS and the PicoLibc include path, and the undefined symbols of the resulting object.
   - It records the identity (version string) of the toolchain that produced it.
3. **`tools/dbt/posix_inventory.py`**, a pure generator.
   - Inputs: the text of `symbols.c`, the texts of `libdune/src/*.c`, the profile and the probe record.
   - Output: the Markdown page.
   - It parses exports and permissions through `dbt.symcheck` and reads the probe objects' undefined symbols through `dbt.symcheck`.
   - It runs the probe when the toolchain is present.
4. **The `dbt posix [--check] [--probe] [--out PATH]` verb** in `cli.py`:
   - with no flag, it regenerates the page;
   - `--check` exits non-zero when the page is stale;
   - `--probe` refreshes the probe record and needs the toolchain.
5. **`docs/dev/posix-conformance.md`**, the generated page.
   - It has one row per interface with these columns: level, header, status, source (kernel / libdune / header), required permission, board condition, and what is missing or the planned item.
   - It has per-level counts.
   - It has a prose section "fork and exec", which gives the nommu answer: `posix_spawn`, POSIX-05.
   - It has a prose section "Adding an interface": edit `posix_profile.yaml`, run `dbt posix --probe` where the toolchain exists, run `dbt posix`, commit all three files.
   - It says it measures coverage and does not claim conformance.
6. **Doc and ROADMAP updates.**
   - Add an mkdocs nav entry.
   - Add the verb to the verb reference.
   - Add links from `the-sdk.md` and `writing-an-app.md`.
   - Retarget the ROADMAP POSIX section and tick POSIX-01.
   - Add a CHANGELOG entry.
   - Raise the CI floor.

**Classification rules.** These are the *what*; the data layout is the Builder's choice.

- **Resolvable** means two things hold: the probe compiles, and every non-weak undefined symbol of the probe object is a kernel export or a libdune definition.
- **provided** means resolvable on every board with no curated `partial` note. A `SYM_P` permission is not a gap: it fills the permission column.
- **partial** means resolvable, but either the export is guarded by a `CONFIG_*` (the condition column names it) or a curated note says what is missing.
- **absent** means not resolvable. The row shows its plan when the profile names one.
- **A curated note can never upgrade a status.** A `partial` note on an unresolvable interface is a generator error.

## Acceptance criteria

Unless stated otherwise, every test is in `tools/dbt/tests/test_posix_inventory.py` and reads its repository inputs from the git index (`git ls-files -s` + `git cat-file blob`). The Builder commits before running the gates.

- [ ] **AC1 — The profile is complete and well-formed.** `tools/dbt/posix_profile.yaml` is tracked.
  - Every entry has a unique name, a header, a level in {PSE51, PSE52, EXT-SOCKETS, EXT-SPAWN}, and a unit.
  - The header comment names its normative sources.
  - A test asserts these levels:

    | Level | Names |
    | --- | --- |
    | PSE51 | `pthread_create`, `pthread_cond_wait`, `sem_post`, `clock_gettime`, `poll`, `select` |
    | PSE52 | `opendir`, `mkdir` |
    | EXT-SOCKETS | `socket`, `bind`, `connect`, `listen`, `accept`, `send`, `recv`, `getsockopt`, `setsockopt`, `shutdown`, `getaddrinfo`, `freeaddrinfo`, `inet_pton` |
    | EXT-SPAWN | `posix_spawn`, `waitpid`, `getpid` |

  - The test also asserts that none of `fork`, `execve`, `pipe` is listed.
  - `git ls-files tools/dbt | grep pse53` prints nothing.
- [ ] **AC2 — Determinism.** The generator produces byte-identical output twice from the same inputs, and the page holds no date or timestamp. Verified by a test.
- [ ] **AC3 — The export channel comes through `dbt.symcheck`.**
  - `posix_inventory.py` imports `dbt.symcheck`. A test asserts the regex `SYM(?:_P)?\\(` does not occur in its source.
  - A test on synthetic inputs checks four cases:
    1. Adding `SYM("waitpid", x)` to the symbols text flips `waitpid` from absent to resolvable.
    2. A `SYM_P(..., DUNEOS_PERM_NET)` row shows `NET` in the permission column.
    3. A row inside `#ifdef CONFIG_DUNEOS_DRV_WIFI` classifies as partial, and its condition column names that macro.
    4. A name defined only in the libdune text classifies as resolvable with source `libdune`.
- [ ] **AC4 — The header channel uses the probe.** Two synthetic probe records, checked by a test:
  - one with an entry that compiles with no undefined symbol, which gives provided with source `header`;
  - one with an undefined symbol that nothing provides, which gives absent.
- [ ] **AC5 — A note cannot mask absence.** The generator raises when given a `partial` note on an unresolvable interface. Verified by a test with `pytest.raises`.
- [ ] **AC6 — Sockets are mapped.** Checked by a test on the regenerated table:
  - Every EXT-SOCKETS row whose status is not provided names at least one of POSIX-06, N3, N4, ADR 013.
  - `socket` is partial, with condition `CONFIG_DUNEOS_DRV_WIFI` and permission `NET`.
  - `poll` is partial, with condition `CONFIG_DUNEOS_DRV_WIFI`, a note saying sockets only, and a plan naming N4.
  - `select` has source `kernel` and an empty condition column.
- [ ] **AC7 — Spawn is mapped, and fork/exec are answered.** Checked by a test on the regenerated table and page:
  - Every EXT-SPAWN row whose status is not provided names POSIX-05.
  - `posix_spawn`, `waitpid` and `getpid` are absent.
  - The page has a "fork and exec" section containing `fork`, `posix_spawn` and `POSIX-05`.
  - No table row is named `fork` or `execve`.
- [ ] **AC8 — The page cannot drift.**
  - A test regenerates the page from index blobs into `tmp_path` and byte-compares it with the indexed `docs/dev/posix-conformance.md`.
  - A second test proves the comparison can fail: removing the `SYM("sem_post", …)` row from the symbols input changes the output.
- [ ] **AC9 — Counts are correct.** The page has a table of provided, partial and absent counts for each of:
  - PSE51;
  - PSE52 (cumulative: PSE51 + PSE52 rows);
  - EXT-SOCKETS;
  - EXT-SPAWN;
  - the DuneOS target (all rows).

  A test recomputes the counts from the rows.
- [ ] **AC10 — The probe is honest without a toolchain.**
  - These checks run unconditionally:
    - the probe record covers exactly the profile's names, none missing and none extra;
    - it names a toolchain version.
  - The re-probe test runs only when `xtensa-esp32s3-elf-gcc` is found through the toolchain plugin. It compares a fresh probe in `tmp_path` with the record. Otherwise it calls `pytest.skip` with a reason naming the compiler.
  - Through `dbt.cli.main()`, with the toolchain lookup monkeypatched to fail, `posix --probe` exits non-zero and prints a message.
- [ ] **AC11 — The CLI works.** Entered through `dbt.cli.main()` with `PYTHONPATH=tools`:
  - `posix --check` returns 0 on the committed tree;
  - `posix --check` returns non-zero against a stale page written in `tmp_path` via `--out`;
  - `posix --out <tmp>` writes the page.

  In `docs/dev/dbt/overview.md`, the "Verb reference" table (`:54-74`) has a `posix` row listing `--check`, `--probe`, `--out`.
- [ ] **AC12 — The docs are wired in.**
  - `mkdocs.yml` has `dev/posix-conformance.md` in the "App developer guide" section, next to `dev/abi.md` (`mkdocs.yml:90`).
  - `grep -n "posix-conformance.md" docs/dev/the-sdk.md docs/dev/writing-an-app.md` returns at least one line in each file.
  - The page contains the strings `posix_profile.yaml` and `dbt posix --probe` in its "Adding an interface" section.
  - In `CHANGELOG.md`, `## [Unreleased]` → `### Added` has a POSIX-01 entry containing "ABI unchanged".
- [ ] **AC13 — The ROADMAP is retargeted.** In the POSIX section (`ROADMAP.md:1300-1319`):
  - The target paragraph contains "PSE52", "sockets", "posix_spawn", "POSIX-05" and the literal phrase "extended by need". It says PSE53 is not the target.
  - The POSIX-01 bullet starts `- [x] **POSIX-01`, names PSE52 + sockets + spawn, and links `docs/dev/posix-conformance.md`.
  - The POSIX-07 bullet no longer contains "PSE51/PSE52 interfaces". It names the inventory's interfaces (PSE52 + extensions).
  - `grep -n "PSE51/PSE52 interface" ROADMAP.md` returns nothing.
- [ ] **AC14 — The gates pass and the change is host-only.**
  - `python3 tools/dbt.py test` passes.
  - `FLOOR` in `.github/workflows/ci.yml` is raised by exactly the number of new tests that always run (re-probe excluded), with one comment line in the existing style.
  - `git diff --name-only main...HEAD` lists only paths in *Files scope*. Nothing changes under `kernel/`, `libdune/`, `sdk/`, `apps/`, `arch/` or `boards/`, and `abi.h` is unchanged.

## Out of scope

- Any change to `symbols.c`, libdune, the kernel, the loader, `abi.h` or `DUNEOS_ABI_VERSION`. Closing gaps is POSIX-02 to POSIX-06.
- Linking a libc archive into apps (POSIX-02).
- Running a conformance suite (POSIX-07).
- PSE53 interfaces outside the two named extensions, including `fork`, `exec*` and `pipe`, and non-POSIX exports such as `strlcpy` or `inet_ntoa_r`.
- Editing ADR 013 or any other ADR. Editing bspgen-generated files.
- `docs/user/`. Its one POSIX statement (`what-is-duneos.md:80`, "a real POSIX programming layer") is a product description, not a per-interface claim. `README.md` is also out of scope.
- Board runs: nothing here changes what a board links.

## Risks

- **Misreading the result.** The page measures coverage. Its wording must not suggest "PSE52 conformant" while rows are absent.
- **The probe record ages.** A PicoLibc upgrade changes what headers resolve inline, and CI cannot see it. The recorded toolchain identity and the developer-side re-probe test (AC10) are the only defence.
- **Measuring the wrong libc.** A probe against host glibc or bare newlib headers measures the wrong library. It must use the PicoLibc include path that `esp_idf.py` injects.
- **Superset view.** Guarded exports would overstate what a board without WiFi offers, hence the condition column. `symcheck` treats any other guard as taken.
- **Level collisions.** `poll`/`select` and `exit`/`_exit` belong to PSE51 and to an extension. Listing them twice breaks the counts (AC1 uniqueness).
- **LEG-38 and index-reading.** Reading the working tree, or testing before committing, gives a green result on the wrong tree. `conftest.py` rejects any read of the gitignored `libdune/build/`.
- **The stray `posix_pse53.yaml`.** It is untracked, so `git diff` will not reveal a forgotten copy. It must be renamed or replaced, never committed.
- **The CI floor.** Not raising it lets tests vanish unnoticed. Counting the skippable re-probe would turn CI red.
- **Runtime cost.** None: no kernel or app change and no RAM impact.

## Open questions

- Q1 — Where does the PSE51/PSE52 list come from, given that IEEE 1003.13 is paywalled? Options: (a) the 1003.13-2003 unit mapping, with names from POSIX.1-2017; (b) Zephyr's public PSE51/PSE52 tables; (c) both, cross-checked.
  Default: (c). Store names only, with no standard text, and record the source in the header comment. No NOTICE entry is needed.
  Answer: (c). Store names only, with no standard text, and record the source in the header comment. No NOTICE entry is needed. (default applied automatically)
- Q2 — Should the table cover only functions, or also macros, types and constants (`FD_SET`, `WEXITSTATUS`, `pthread_t`)?
  Default: callable functions, including those PicoLibc implements as macros. Types and constants are covered indirectly, because the probe must compile.
  Answer: callable functions, including those PicoLibc implements as macros. Types and constants are covered indirectly, because the probe must compile. (default applied automatically)
- Q3 — How does a "header probe build" work when CI has no toolchain? Options: (a) a tracked record, re-verified wherever the toolchain exists; (b) install the toolchain in CI; (c) probe with host gcc.
  Default: (a), per AC10. (b) costs minutes and a download on every run. (c) measures glibc.
  Answer: (a), per AC10. (b) costs minutes and a download on every run. (c) measures glibc. (default applied automatically)
- Q4 — Is a `SYM_P` export "partial"?
  Default: no. It is provided, with the permission column filled. A manifest bit is a declaration, not a missing feature.
  Answer: no. It is provided, with the permission column filled. A manifest bit is a declaration, not a missing feature. (default applied automatically)
- Q5 — Is `pthread_create` partial or provided, given it returns `EPERM` in captured mode (ADR 016)?
  Default: partial, through a curated note citing the captured-app contract.
  Answer: partial, through a curated note citing the captured-app contract. (default applied automatically)
- Q6 — Which board view is used for guarded exports?
  Default: the superset, with the guard in the condition column. Such rows are partial. No per-board tables.
  Answer: the superset, with the guard in the condition column. Such rows are partial. No per-board tables. (default applied automatically)
- Q7 — Exactly which names make up the extensions beyond those the need lists (`sendmsg`/`recvmsg`, `getsockname`/`getpeername`, `htonl` family, `wait`, `posix_spawnattr_*`)?
  Default: the need's names; the full `send*`/`recv*` family of `<sys/socket.h>`; every `inet_*` of `<arpa/inet.h>`; the whole `<spawn.h>` function set; `waitpid`, `getpid`. `getsockname`, `getpeername`, `htonl` and `wait` wait for a need, through the "Adding an interface" procedure.
  Answer: the need's names; the full `send*`/`recv*` family of `<sys/socket.h>`; every `inet_*` of `<arpa/inet.h>`; the whole `<spawn.h>` function set; `waitpid`, `getpid`. `getsockname`, `getpeername`, `htonl` and `wait` wait for a need, through the "Adding an interface" procedure. (default applied automatically)
- Q8 — Should `fork`/`exec*` be "absent by design" rows or prose only?
  Default: prose only (AC7). The owner's decision removes PSE53 from the table, and a dedicated section answers "is fork supported?" without creating a row that cannot change.
  Answer: prose only (AC7). The owner's decision removes PSE53 from the table, and a dedicated section answers "is fork supported?" without creating a row that cannot change. (default applied automatically)
- Q9 — What is the verb name and form?
  Default: `dbt posix [--check] [--probe] [--out PATH]`.
  Answer: `dbt posix [--check] [--probe] [--out PATH]`. (default applied automatically)
- Q10 — Which architecture does the probe use?
  Default: Xtensa (`xtensa-esp32s3-elf-gcc` with `CFLAGS_COMMON` + `CFLAGS_XTENSA`). The export table and libdune do not depend on the architecture, and no RISC-V board exists.
  Answer: Xtensa (`xtensa-esp32s3-elf-gcc` with `CFLAGS_COMMON` + `CFLAGS_XTENSA`). The export table and libdune do not depend on the architecture, and no RISC-V board exists. (default applied automatically)
- Q11 — Should the SCRIPT-04 reference in the target paragraph (`ROADMAP.md:1304`) stay?
  Default: point `posix_spawn` at POSIX-05 and keep SCRIPT-04 only as "shares its design", as the POSIX-05 bullet (`:1315`) already says.
  Answer: point `posix_spawn` at POSIX-05 and keep SCRIPT-04 only as "shares its design", as the POSIX-05 bullet (`:1315`) already says. (default applied automatically)

## Roadmap record

Moved verbatim from `ROADMAP.md`; the roadmap entry keeps its first sentences.

- [x] **POSIX-01 — Conformance inventory, generated** ([`docs/dev/posix-conformance.md`](docs/dev/posix-conformance.md), `dbt posix`). Check every PSE52 + sockets + spawn interface against what an app can actually link and call: kernel export, a libdune definition, or a toolchain libc function that is safe to compile into the app. Classify each as provided, partial (with what is missing) or absent. A `dbt` test regenerates the table from `symbols.c`, libdune and a recorded header probe build (`tools/dbt/posix_probe.json`, refreshed by `dbt posix --probe` where the Xtensa compiler exists), so it cannot drift (LEG-38). The table is published in `docs/dev` as the single answer to "is X supported?".
