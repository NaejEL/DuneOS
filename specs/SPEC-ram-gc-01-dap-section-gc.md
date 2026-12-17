Status: APPROVED (owner, 2026-12-17)
Blocking questions: none
Files scope: tools/dbt/**, libdune/**, tests/host/**, docs/adr/022-app-elf-section-optimization.md, docs/dev/**, .github/workflows/ci.yml, CLAUDE.md, ROADMAP.md, CHANGELOG.md
Depends on: none
Delivered when: the LEG-37 board run (below) passes on the CardPuter and the T-Embed (every app's bytes change).

# SPEC - RAM-GC-01: garbage-collect unused functions and data in every .dap

## Problem

`dbt` links an app with `ld -r` over objects compiled without `-ffunction-sections`. ADR 022 chose that
because "`ld -r` does no gc-sections". That claim is false: GNU ld runs `--gc-sections` under `-r` as soon as a
root is given (`--require-defined=app_main`, `KEEP`). Every function of every linked object (libdune, SDK
libs, the app's own helpers) therefore stays resident in the exec pool and the app arena even when nothing calls it.

## Measured (2026-12-17, Xtensa, CardPuter boot set: launcher, usb_shell, wifi_daemon, logd, battery_pub, kb_iomatrix)

- Resident SHF_ALLOC bytes 77088 -> 65768 (-11320 B, -14.7%). Launcher 34128 -> 27588.
- Section counts <= today after the merge script; largest loader transient table 7198 -> 4348 B.
- All dbt post-link gates pass on all 77 buildable apps; only R_XTENSA_32 and R_XTENSA_SLOT0_OP remain;
  worst L32R distance 19.8 KB (limit 256 KB).
- LTO was considered and **rejected**: about 260 B more resident than section-GC and it breaks ADR 029's
  stack auto-sizing, which reads the per-TU call graph.

## Decision

1. Compile Xtensa apps and libdune with `-ffunction-sections -fdata-sections`.
2. Link Xtensa apps with `-Wl,--gc-sections -Wl,--require-defined=app_main` and a tracked linker script
   (`tools/dbt/toolchain/app_gc_xtensa.ld`) that folds the per-function sections back into one `.text`,
   `.rodata`, `.data`, `.bss`, `.xt.lit`, `.xt.prop` and keeps `.duneos_manifest` and `__duneos_api_ptr`.
   Every output section sits at VMA 0 (the loader adds `base + st_value`).
3. RISC-V keeps today's link: not measured, and the script has no `.sdata`/`.sbss`/`.srodata`.
4. libdune's cache key covers the compile flags, so an archive built without sections is never reused.
5. No loader change, no ABI change.

## Acceptance criteria

1. The Xtensa compile flags (`CFLAGS_SECTION_GC`, appended to `CFLAGS_XTENSA`: on RISC-V, with no gc script, they would only multiply sections) carry `-ffunction-sections` and `-fdata-sections`; the comment no longer claims `ld -r` cannot gc.
2. The Xtensa `ldflags` carry `--gc-sections`, `--require-defined=app_main` and `-T` the tracked script; RISC-V's do not.
3. The script puts every output section at VMA 0, names `.xt.lit`/`.xt.prop` exactly, and has `KEEP` for `.duneos_manifest` and `__duneos_api_ptr`; it does not use `-u`.
4. An app built by dbt from a fixture source with an unused function does not contain that function; `app_main` and `__duneos_api_ptr` survive; the loaded section count stays bounded.
5. An app that links no libdune wrapper still links and passes symcheck (no undefined `__duneos_api_ptr`).
6. The built variant opens with `lib/elf`'s parser (host check) and the loader's section classification handles the merged `.rodata`.
7. libdune's build directory changes when the compile flags change.
8. The pure-libc relink (second link) keeps the manifest and the API pointer.
9. `dbt test`, the four kernel builds, `test --qemu`, `buildall` on both boards, `system size` for the six profiles: green; RAM numbers before/after are recorded in ADR 022.
10. Docs: ADR 022 addendum with the numbers, the app-build page in `docs/dev`, ROADMAP, CHANGELOG.

## LEG-37 board run (human)

Every app's bytes change: boot both boards; launcher; a few shell commands; a UI app (settings, files); WiFi
(wifi_daemon, wifiscan); `run test_crash` returns to the prompt.
