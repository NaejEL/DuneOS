# ADR 063 — The libc is a vendored, TLS-free PicoLibc

**Status:** Proposed · 2026-12-17 — accepted once the extended `test_posix_libc` board run passes on both boards (AC13).

## Context

The kernel's libc is already PicoLibc: ESP-IDF v6 makes it the default and `esp_libc` supplies the glue (errno definition, locks, the PSRAM workaround). Apps compile against the toolchain's PicoLibc headers and link, since POSIX-02, the pure members of its `libc.a`.

That archive is built with thread-local storage. Its `errno` is a `.tbss` variable, and fourteen members carry TLS sections (errno, locale data, `rand48`, `random`, `strtok`, `strsignal`, the `asctime` buffers, `ecvt`). An app has no TLS block, so `purelibc._closure` refuses every member that reaches one: 432 of the archive's 1038 public definitions, among them `strtod`, `strtof`, `atof`, `strtoimax`, `strerror` and `mktime`. libdune re-implements the small ones over `__errno()`. The rest stay absent from `docs/dev/posix-conformance.md`.

The same problem repeats on every other ISA: RISC-V uses `R_RISCV_TPREL_*`, ARM `__aeabi_read_tp`, and the loader supports none of them. Today the app libc is "whatever the toolchain of this ISA ships".

## Decision

1. **The app libc is built by dbt from a pinned upstream PicoLibc.** `third_party/picolibc` is a git submodule at the tag `1.8.10` (the toolchain's version), unpatched, the same strategy as cJSON and LittleFS. `tools/dbt/applibc.py` builds it with PicoLibc's own CMake project for the app's machine flags and caches it under `build/applibc/<key>/`, the key covering the PicoLibc commit, the compiler and the flags.
2. **No TLS, errno through a function.** The build sets `__THREAD_LOCAL_STORAGE=OFF` and `__PICOLIBC_ERRNO_FUNCTION=__errno`. Every errno access in the archive is a call to the `__errno` libdune defines, which the kernel answers per task. No member defines `errno`; no member carries TLS. `applibc.ensure` asserts both on the archive it just built, and `dbt build` refuses an app whose final object carries a `.tbss`/`.tdata` section or a TLS relocation (`tlsgate.py`).
3. **The kernel keeps ESP-IDF's PicoLibc.** Replacing `esp_libc` would rewire locks, reent compatibility, the ROM and IRAM placement and the PSRAM workaround on the LEG-37 boot path for no gain on an SDK that ships a libc. A kernel built from `third_party/picolibc` belongs to the first target with no SDK libc (the host simulator, the pico-sdk port). The ROADMAP's "bundled PicoLibc on every target" becomes "every app on every target; the kernel where the SDK provides none".
4. **Two PicoLibc builds, one contract.** The kernel's and the apps' never link together: an app is `ld -r -nostdlib`. What crosses is the `duneos_api_t` layout, errno values and flag constants. `tools/dbt/libc_layout.json`, written by `dbt libc-layout --probe`, records the size, alignment and field offsets of every libc type `api.h` mentions and the value of every `O_*`, `F_*`, `E*`, `S_I*` and similar macro, measured with both header sets by the same compiler; `test_libc_layout.py` fails when one differs.
5. **The headers are the vendored tree with the SDK's POSIX layer laid over it.** The toolchain's PicoLibc is upstream plus Espressif's patches: the pthread types (`pthread.h`, `sys/_pthreadtypes.h`), `<dirent.h>` (upstream's is an `#error`), `htonl` in `<endian.h>`, `sched_yield`, the POSIX feature macros. The kernel's headers carry the same layer, so those files are what both sides must share. `applibc.overlay_headers` copies every header of the toolchain's tree that differs from upstream's over the built tree, except `picolibc.h`, the build configuration. Apps get that merged tree as their one `-isystem` directory.
6. **No ABI change.** No export is added or removed (`DUNEOS_ABI_VERSION` stays). A name the table already exports is never linked in, so an app that adopts nothing new links the same bytes. De-exporting `strtol`, `snprintf`, `sscanf` and the like would be an ABI break and about 27 KB across the flash apps; it stays out.
7. **The policy grows by the state-free names TLS blocked:** `strtod`, `strtof`, `atof`, `strtoimax`, `strtoumax`, `strerror_r`, `__xpg_strerror_r`. `mktime`, `localtime_r`, `strftime` and `asctime_r` waited for the time-zone and environment answer (`tzset` reads `TZ` through `getenv`) and joined with POSIX-03 slice B (addendum below); `getopt` waits for a caller.

## Consequences

- Positive: errno-touching members become linkable on Xtensa and RISC-V alike; one pinned build gives every ISA's `.dap` the same POSIX surface; the build flags are ours.
- Cost: an app that adopts a new name carries its closure as code. `strtod` pulls the Ryu conversion tables with it and `strerror_r` the message table, a few tens of KiB between them for an app that uses both. On a board with no PSRAM that code loads into the shared IRAM exec pool (ADR 022), so it is paid per running app, not only in flash. State that was TLS (the `strtok` pointer, the `rand48` seed, the `asctime` buffer) becomes plain app globals shared by the app's threads, which POSIX allows for these non-reentrant functions.
- First build of an app on a machine compiles PicoLibc once (about a minute) and caches it. `cmake` must be on the PATH or in ESP-IDF's tools; a missing submodule fails loudly with the command that fixes it.
- A TLS relocation the loader does not know is still skipped at debug level; refusing unknown relocation types is its own loader slice.
- Moving to a newer PicoLibc is a separate step: the pin, the layout record and the toolchain's version are then three variables, and the layout gate is what tells them apart.

## Alternatives rejected

- *Fork or patch PicoLibc.* Unpatched upstream keeps the pin auditable and the upgrade path open.
- *Meson build.* PicoLibc's CMake project covers Xtensa and RISC-V with these options and adds no Python dependency; meson would widen the PyPI surface of the dbt venv.
- *Use the toolchain's archive and teach the loader TLS.* Needs a TLS block per task and a different relocation set on each ISA; the kernel does not give apps one.
- *Replace the kernel's libc as well.* See decision 3.

## Addendum — POSIX-03: the calendar names

`time`, `gmtime`, `gmtime_r` and `difftime` join the policy: their members reference only `gettimeofday` (exported) and libgcc's `__divdi3`, `__moddi3` and `__floatdidf`, so they hold no state and link into the app. `timegm` is not among them: in the vendored PicoLibc it lives in `mktime.c.obj`, whose closure is the time-zone, `getenv` and lock layer (`tzset`, `getenv_r`, `__retarget_lock_*`), so it ships with `localtime_r`, `mktime`, `strftime`, `asctime_r` and `ctime_r` once the environment and a real app-side lock layer exist (decision 7, unchanged). `<semaphore.h>`, which the toolchain does not ship, comes from the SDK include path; `libc_layout.json` records the size and alignment of `pthread_cond_t`, `pthread_condattr_t`, `pthread_rwlock_t`, `pthread_rwlockattr_t`, `pthread_once_t`, `pthread_key_t` and `sem_t`, the offsets of the attribute fields libdune writes, and `TIMER_ABSTIME`.

## Addendum — POSIX-03 slice B: calendar time and the zone

`localtime`, `localtime_r`, `mktime`, `timegm`, `strftime`, `tzset`, `asctime`, `asctime_r`, `ctime` and `ctime_r` join the policy; decision 7's deferral is lifted. The closure of these members needs `getenv` and the PicoLibc lock functions, both of which POSIX-04 gave libdune (`libdune_env.c`, `libdune_lock.c`: real recursive locks over the exported pthread mutex, so several threads of an app may call them). The zone is whatever `getenv("TZ")` returns: unset is UTC, a POSIX string is parsed by the libc, a set but empty `TZ` is the libc's own `EST5EDT`, and there is no zone database.

The second link pass of `dbt build` (`link_pure_libc`) used to see only the libc and libgcc archives and the objects of pass 1, so a libc member naming `getenv` or `__retarget_lock_*` was resolved against the libc's own unbacked definitions (and refused). It now indexes `libdune.a` too, searched first: the libdune members a libc member needs are extracted and linked beside it, and a name libdune defines is never taken from the libc. `struct tm` joins `libc_layout.json`. No export is added and the ABI stays at 10.

## Addendum — 2026-12-27: the ESP-IDF kernels too

Decision 3 is reversed: leaving ESP-IDF needs a kernel whose C library is not the SDK's.

- **One source, two configurations.** `applibc.py` builds `third_party/picolibc` a second time for the kernel, with the image's own compiler flags and the options ESP-IDF's toolchain had chosen: long long and positional arguments in every printf, locked streams, 128-byte buffers. Apps call the kernel's `snprintf` family, so its output must not move: `test_posix_libc` holds a list of formats, run by `dbt qemu`.
- **A component named `esp_libc`** (`platform/esp_idf/esp_libc`) takes the place of ESP-IDF's. Its `project_include.cmake` puts our headers and archive first in the compiler's specs file, for every component. The hooks are ours: `errno`, allocator names, file calls, locks and atomics on the OSAL, the clock kept across deep sleep, `abort` and `assert`. The console streams `stdout` and `stderr` are one.
- **Still from elsewhere:** ESP-IDF's `platform_include` headers, the chip's ROM functions (`memcpy`, `strlen`, `qsort` and others, at no cost in flash; on RISC-V the seven copy and compare functions are ours, in internal RAM, because they run while the flash cache is off, and `dbt` refuses an image that has them in the flash: `tools/dbt/cachecheck.py`), the compiler's `libgcc`, its `libstdc++` while NVS is linked, and the bootloader's C library.
- **Two of PicoLibc's CMake defaults are wrong for us**, and the kernel's configuration header corrects them: `__INIT_FINI_FUNCS` (`__libc_init_array` of 1.8.10 then runs no constructor, so no driver registers) and the missing `_XTENSA_HAVE_CONFIG_CORE_ISA_H` (the Xtensa assembly is then that of a core without register windows). After each build `dbt` reads the linked image and refuses one that would not run its constructors (`tools/dbt/ctorcheck.py`, the three architectures).
- **Each chip's library is built for its own core**, the apps' and the kernel's. All Xtensa chips share one toolchain, whose version line and linker do not tell them apart, so the cache key holds the compiler's predefined macros. `dbt` refuses another core's library when it builds one and after each ESP-IDF kernel build (`tools/dbt/isacheck.py`). It reads the library's members, not the linked image, where data between functions disassembles as instructions. On Xtensa it knows only SALT and SALTU, on a core older than the LX7: the ESP32-S3's vector instructions are not checked. On RISC-V and Arm it compares the architecture tag with that of the image's own flags. On RISC-V it also refuses Espressif's loop and vector instructions (`esp.*`): their registers are saved per task, never in an interrupt.
- `errno` is the one thread variable of a task, 4 bytes where there were 16.
