Status: APPROVED (owner, 2026-12-17: defaults)
Blocking questions: none
Files scope: .gitmodules, third_party/picolibc, tools/dbt/**, tools/constraints.txt, tools/dbt.py, apps/user/test_posix_libc/**, kernel/duneos_kernel/include/duneos/api.h, docs/dev/posix-conformance.md, docs/dev/the-sdk.md, docs/dev/abi.md, docs/adr/**, .github/workflows/**, CLAUDE.md, ROADMAP.md
Depends on: SPEC-posix-02 (delivered)
Delivered when: the extended `test_posix_libc` board run (AC13) passes on the CardPuter and the T-Embed (LEG-37: the app link changes).

# SPEC — OSAL-03: a vendored, TLS-free PicoLibc for apps

## Context

- **What the kernel uses today.** The kernel libc is already PicoLibc. ESP-IDF v6 makes it the default (`esp_libc/Kconfig:6` `default LIBC_PICOLIBC`). DuneOS never overrides it: `sdkconfig.defaults` sets no `CONFIG_LIBC_*`, and the build sdkconfigs read `CONFIG_LIBC_PICOLIBC=y` and `CONFIG_LIBC_PICOLIBC_NEWLIB_COMPATIBILITY=y`. The `esp_libc` component provides the glue: the errno definition in `src/picolibc/errno.c`, `getreent.c`, locks and the PSRAM workaround asm. The ROADMAP's own premise (`ROADMAP.md:1804`, "it is `esp_libc` that provides PicoLibc") is right. `api.h:23` ("Newlib (kernel) and PicoLibc (apps)") and CLAUDE.md:293 ("printf … through newlib") are stale.
- **What apps use today.**
  - Headers: the toolchain's PicoLibc headers (`tools/dbt/toolchain/esp_idf.py:118-142`, `-isystem <cc>/../picolibc/include`), with `-D__PICOLIBC_ERRNO_FUNCTION=__errno` (`tools/dbt/constants.py:69`).
  - errno: libdune defines `__errno`, which calls the kernel's `errno_fn` (`libdune/src/libdune_sys.c:12-25`, `api.h:186`). The kernel returns the calling task's errno.
  - Pure functions (POSIX-02): `tools/dbt/purelibc.py` links members of the **toolchain's** `picolibc/<triple>/lib/<multi>/libc.a` into the app (`archives_for`, `:148-151`). It refuses any member whose closure reaches TLS (`_closure`, `:105`).
- **Why TLS blocks so much.**
  - The toolchain's PicoLibc is 1.8.10 with `__THREAD_LOCAL_STORAGE` on (`xtensa-esp-elf/picolibc/include/picolibc.h:129,149`).
  - Its `errno` is in `.tbss` of `libc_errno_errno.c.o`. Fourteen members carry TLS sections: errno, localedata, rand48, random, strtok, strsignal, asctime/lcltime buffers, ecvt/fcvt.
  - Measured with `nm`/`readelf` on `esp-15.2.0_20251204`: 432 of the 1038 public definitions reach a TLS member. Among them are `strtod`, `strtof`, `atof`, `strtoimax`, `strerror`, `mktime`, `strftime`, `localtime_r`, `getopt` and `printf`/`fopen`.
  - `docs/dev/posix-conformance.md` therefore lists `strtod`, `strtof`, `strtoimax`, `strftime`, `mktime`, `localtime_r`, `asctime_r` and `strerror_r` as absent (`:186-188, :171, :146, :404, :396, :408`). POSIX-02 left strtod/strtof/atof out "errno through TLS" (`ROADMAP.md:1177`). libdune re-implements strtoll, strtoull, atol, atoll, strtok, rand, srand, strdup and strndup for the same reason.
- **Why the loader cannot simply handle TLS.** The app has no TLS block, so TLS relocations have nothing to point at. Today they would be skipped silently: `loader.c:1174-1177` (Xtensa) and `:1025-1028` (RISC-V) log unknown relocation types at debug level and continue.
- **Why vendor.**
  1. **errno.** A PicoLibc built with `__PICOLIBC_ERRNO_FUNCTION=__errno` and no TLS makes every errno-touching member linkable. Its errno goes through the same `__errno` the app already uses.
  2. **Portability.** RISC-V (P4, C3) and ARM have the same problem: different TLS relocations (`R_RISCV_TPREL_*`, `__aeabi_read_tp`), and none of them supported. Today the app libc is "whatever the toolchain of this ISA ships". One pinned, DuneOS-configured build gives the same POSIX surface for every ISA's `.dap`. That is the precondition the ROADMAP names for `dbt sim` and Phase 29 (`ROADMAP.md:1804-1808, 2234-2235`).
  3. **Size control.** We own the build flags.

## Scope

1. `third_party/picolibc` as a git submodule (same strategy as cJSON/LittleFS), pinned to a tag.
2. `dbt` builds an **app libc** from it for each (toolchain, arch, cpu, flags) set, cached in the build tree. The build has no TLS, routes errno through `__errno`, and excludes the errno-defining member.
3. `purelibc.archives_for` and the app `-isystem` path point at the vendored build. The toolchain's archive stays as a fallback only if Q2 says so.
4. `libc_pure.yaml` gains the names blocked today **only** by TLS errno that keep no kernel state (Q4).
5. A build gate refuses any `.dap` carrying TLS.
6. A layout gate keeps every libc type that crosses `duneos_api_t` identical between app headers (vendored) and kernel headers (`esp_libc`).
7. Docs: ADR, wiki, ROADMAP, the stale newlib claims.

## Design (what is decided, not how to code it)

- **What moves.** The app libc only. On ESP-IDF targets the kernel keeps ESP-IDF's PicoLibc (`esp_libc`). Replacing it would rewire locks, reent compatibility, ROM/IRAM placement (`CONFIG_LIBC_MISC_IN_IRAM`, `CONFIG_LIBC_LOCKS_PLACE_IN_IRAM`) and the PSRAM workaround on the LEG-37 boot path, for no portability gain on an SDK that ships a libc anyway. A kernel built from `third_party/picolibc` belongs to the first target with no SDK libc (`dbt sim`, Phase 29). This amends `ROADMAP.md:1808` ("bundled PicoLibc on every target") to "every app on every target; the kernel where the SDK provides none" (Q1).
- **Coexistence during the transition.** Two PicoLibc builds exist side by side: the toolchain's in the kernel, the vendored one in apps. They never link together, because apps are `ld -r -nostdlib` (`constants.py:81-84`). The only contract between them is the `duneos_api_t` layout plus errno values and flag constants. The layout gate (AC4) enforces it. Pinning the vendored version to the toolchain's 1.8.10 first (Q3) makes that gate trivially green. Moving to a newer version later is a separate, gated step.
- **ABI.** No export is removed or added, so `DUNEOS_ABI_VERSION` does not change: 7 on main, 8 if N4 (#204) lands first. Names the table already exports still win: purelibc never links an exported name. De-exporting `strtol`, `snprintf`, `sscanf`, … would be an ABI break, and POSIX-02 measured it at about 27 KB across 43 flash apps (`ROADMAP.md:1177`). It stays out of scope (Q5).
- **Effect on POSIX-02's link model.** Unchanged in shape: undefined name → policy → member closure → `ld -r`. Only the archive and the policy list change. The TLS refusal in `_closure` stays as the guard.
- **Cost estimates on the CardPuter** (no PSRAM, sysbin 1 MiB = 256 × 4 KiB blocks; the tightest profile has 201 used / 55 free, `ROADMAP.md:1177`):
  - Kernel: 0 B, because `esp_libc` is kept. For reference, from `build-m5stack-cardputer/duneos.map` dated 2026-11-11 (stale): `libc.a` gives 19.9 KB flash text, 2.1 KB rodata and 132 B DRAM; `libesp_libc.a` gives 1.6 KB IRAM, 0.9 KB DRAM and 1.8 KB flash.
  - sysbin: 0 blocks for every app that imports no newly allowed name (AC5). An app that adopts one pays only for the closure. From the toolchain's members: strtod about 3 KB with its closure (`ROADMAP.md:1177`; the `strtod.c.o` member alone is 975 B and `atod_ryu.c.o` 570 B), strtof 871 B, strtoimax 366 B, strerror 3759 B (string table), strftime 3550 B plus tzset 1236 B, mktime 1235 B.
  - RAM: linked libc code is app `.text`. On a no-PSRAM board it loads into the shared IRAM exec pool (ADR 022: 64 KB). So 3 KB of strtod is 3 KB of exec pool per running app that uses it, not only flash. State that used to be TLS becomes plain app globals in the app's data pool: tens of bytes (the rand48 seed, the strtok pointer, a 26 B asctime buffer). Kernel heap: 0.
  - Build time: one PicoLibc build per configuration, cached.
- **Staged plan with gates.**
  - **A — Vendor and build (Xtensa).** Submodule, dbt build of the TLS-free archive, purelibc points at it, policy unchanged. Gates: AC1-AC3, AC5, AC11, AC12, `dbt test` green.
  - **B — Headers.** Apps compile against the vendored headers. Gates: AC4, AC5 again.
  - **C — Policy and guard.** New names, TLS build gate, the `test_posix_libc` extension. Gates: AC6-AC9, then the board run AC13 (LEG-37).
  - **D — RISC-V archive.** Gate: AC10 (host build only, no RISC-V board run before Phase 28).
  - **E — deferred to Phase 28.5/29.** Kernel libc from `third_party/picolibc` on non-ESP-IDF targets. Not part of this spec.

## Acceptance criteria

- [ ] AC1 — `.gitmodules` declares `third_party/picolibc`, pinned to a release tag. `git submodule status third_party/picolibc` shows that tag. A pytest reads the pin from the git index and checks it matches the version recorded for the layout gate (AC4).
- [ ] AC2 — `dbt build` of any app on `m5stack-cardputer` produces (or reuses from cache) a vendored app `libc.a` for that configuration, and purelibc's archive lookup returns it. On that archive, `parse_tls_members` (`purelibc.py`) returns the empty set. No member defines `errno`. Every errno access compiles to a call to `__errno`: `nm` shows `U __errno` and no TLS-typed symbol. Verified by a pytest on the pure helpers with recorded `nm`/`readelf` text, plus the build-time assertion. The gate counts as "could not run" where no toolchain is installed (`dbt test` rule).
- [ ] AC3 — App compiles use the vendored include path in place of the toolchain's. `esp_idf.py`'s `-isystem` resolves under `third_party/picolibc` (or its build output). `python3 tools/dbt.py buildall` passes for `m5stack-cardputer` and `lilygo-t-embed-cc1101`.
- [ ] AC4 — Layout gate. `tools/dbt/tests/test_libc_layout.py` (or equivalent) checks that the sizes, offsets and values below are identical between the vendored app headers and the kernel's ESP-IDF PicoLibc headers:
  - `struct stat`, `struct timespec`, `struct timeval`, `time_t`, `off_t`, `ssize_t`, `clockid_t`, `struct dirent`, `mode_t`;
  - every `O_*`, `F_*` and `FD_CLOEXEC` value;
  - every `E*` errno value apps use;
  - every other type appearing in `kernel/duneos_kernel/include/duneos/api.h`.
  The gate uses a recorded probe (same model as `posix_probe.json`). It fails when one recorded value is perturbed (a negative test shows it).
- [ ] AC5 — No size regression for apps that do not adopt a new name. `python3 tools/dbt.py system size` reports, for each profile under `profiles/`, the same block count as the parent commit, measured on the same tree. `dbt system size` passes against `boards/<board>/ram_budget.yaml`.
- [ ] AC6 — `tools/dbt/libc_pure.yaml` gains exactly the names Q4 settles. Default: `strtod`, `strtof`, `atof`, `strtoimax`, `strtoumax`, `strerror_r`/`__xpg_strerror_r`. For each one, a pytest with a recorded vendored-archive index checks that `select_members` now returns a member closure.
- [ ] AC7 — `docs/dev/posix-conformance.md` is regenerated by `dbt posix`. The rows for the AC6 names read `provided`, source `libc`. `tools/dbt/tests/test_posix_inventory.py` passes.
- [ ] AC8 — No allocator or stdio state reaches an app. For every member purelibc selects, the closure defines none of `malloc`, `free`, `realloc`, `calloc`, `stdin`, `stdout`, `stderr`, `__iob`. A pytest on `select_members` with a recorded index checks it.
- [ ] AC9 — TLS build gate. `dbt build` refuses an app whose final relocatable object has a `.tbss`/`.tdata` section or any TLS relocation type (Xtensa `R_XTENSA_TLS*`, RISC-V `R_RISCV_TPREL_*`/`R_RISCV_TLS_*`). The error names the section or symbol. A pytest on the pure checker uses crafted `readelf` text, and a fixture with `__thread int x;` is refused.
- [ ] AC10 — RISC-V: the same build produces a TLS-free archive with the `riscv32-esp-elf` toolchain. `python3 tools/dbt.py build` of `apps/user/test_posix_libc` for board `esp32c3-devkitc` (or `esp32p4-devkitm`) succeeds, and `symcheck` reports no unresolved name. Host gate only.
- [ ] AC11 — Kernel untouched. `python3 tools/dbt.py flash kernel --build-only` passes with no new warning on `m5stack-cardputer` and `lilygo-t-embed-cc1101`. `CONFIG_LIBC_PICOLIBC` stays the ESP-IDF default, and no kernel CMake file changes.
- [ ] AC12 — ABI unchanged. `git diff <parent> -- kernel/duneos_kernel/include/duneos/abi.h kernel/duneos_kernel/src/symbols.c` is empty.
- [ ] AC13 — Board run. `apps/user/test_posix_libc` gains checks for each AC6 name. It must include `strtod("1e999", …)` returning `HUGE_VAL` with `errno == ERANGE` read in the same task, and an errno set in a second pthread not visible in the first (per-task errno through `__errno`). On the CardPuter and the T-Embed, booting the unchanged release image, `run test_posix_libc` prints `ok` on every line and ends `test_posix_libc: <N> checks, 0 failed` with exit 0. `ps`/`free` look normal and the launcher still starts.
- [ ] AC14 — Docs, all in the same change, with no internal IDs in `docs/`:
  - a new ADR (061) records "app libc = vendored TLS-free PicoLibc; kernel libc = SDK's where one exists";
  - `ROADMAP.md` Phase 26 "Libc prerequisite" is updated, including the amended `:1808`;
  - the stale newlib claims are fixed everywhere a `grep -rn "newlib" CLAUDE.md docs kernel/duneos_kernel/include` finds them (at least `api.h:23` and CLAUDE.md:293);
  - `docs/dev/the-sdk.md` and `docs/dev/abi.md` describe the app libc;
  - CLAUDE.md's ADR count moves from 61 to 62.

## Out of scope

- Replacing the kernel's libc on any ESP-IDF target (stage E, Phase 28.5/29).
- Removing any export from `symbols.c`, or any ABI bump.
- stdio `FILE*` (`printf`, `fopen`, …) for apps, `setlocale`, and environment/TZ support (`getenv` is POSIX-04).
- Time conversion functions, unless Q4 says otherwise.
- Retiring libdune's own `strtoll`/`strtok`/`rand`/`strdup`… copies.
- A loader-side refusal of unknown relocations (Q6).
- bspgen-generated files and `sdkconfig.defaults`.

## Risks

- **Build-option names.** "No TLS, errno through a function" must be expressed in the pinned PicoLibc's build. Whether it uses a meson option or `-D__PICOLIBC_ERRNO_FUNCTION=__errno` in its CFLAGS has to be confirmed against that version. An archive that still carries `.tbss` is caught by AC2.
- **Silent layout drift** between the two PicoLibc builds (time_t width, `struct stat`, `O_*`). That kind of bug shows only on a board. AC4 is the only defence, so it must be generated from the headers, not hand-written.
- **Exec pool on the CardPuter.** Each adopting app carries its own copy in IRAM. Several resident apps with strtod/strerror could exhaust the pool earlier. AC5 covers flash only; record the exec-pool cost in the ADR.
- **Former-TLS globals.** The strtok pointer, rand48 state and asctime buffer become per-app globals shared by every thread of the app. That is allowed by POSIX for these non-reentrant functions, but it is a behaviour change for a multi-threaded spawned app.
- **Build dependencies (LEG-38 / CLI lesson).** Tests must not shell out to `tools/dbt.py` or read the gitignored build cache. Regenerate into `tmp_path`. A meson dependency in `tools/.dbt-venv` widens the PyPI surface (Q2).
- **CI must check out submodules recursively.** A missing `third_party/picolibc` must fail loudly, not leave gates unrun (LEG-38, `6395ac4`).
- **Silent relocation skip.** Until Q6 is addressed, AC9 at build time is the only barrier, because the loader would skip a TLS relocation silently (`loader.c:1174-1177`).

## Open questions

- Q1 — What moves: (a) app libc only; (b) app and kernel on every target; (c) kernel too, but only on non-SDK targets later.
  Default: (a) now, (c) later (stage E). Swapping `esp_libc` adds boot-path risk on ESP-IDF and buys no portability. Amend `ROADMAP.md:1808` accordingly.
- Q2 — How dbt builds PicoLibc: (a) its meson build, with `meson` added to the dbt venv; (b) its CMake build; (c) dbt compiles a curated source list with the app compiler, like libdune.
  Default: (b) if the pinned version's CMake build covers Xtensa and RISC-V with these options, otherwise (a). Keep no fallback to the toolchain archive once AC2 passes, so there are not two app libcs.
- Q3 — Version pin: (a) 1.8.10, the toolchain's; (b) the latest release.
  Default: (a). It makes AC4 green by construction and keeps the transition to one variable. Upgrade in its own spec.
- Q4 — Which names to add.
  Default: the TLS-blocked, state-free set in AC6. Defer `mktime`, `localtime_r`, `strftime` and `asctime_r` to POSIX-03, because they need a TZ/environment answer (`tzset` reads `TZ` through `getenv`). Defer `getopt` until a caller asks.
- Q5 — De-export the small libc names the kernel exports, now that apps could carry them?
  Default: no. That is an ABI break plus about 27 KB of flash (`ROADMAP.md:1177`). Revisit when the sysbin margin allows.
- Q6 — Should the loader also refuse unknown relocation types (fail closed, like LOADER-01) instead of skipping them at debug level?
  Default: yes, as its own small loader slice right after this one. It changes loader behaviour for every app, so it needs a separate board gate.
