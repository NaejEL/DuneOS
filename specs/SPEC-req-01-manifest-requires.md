Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/vfs.c, tools/duneos-bspgen.py, tools/dbt/*.py, tools/dbt/tests/test_*requires*.py, tools/dbt/tests/test_bspgen_*.py, sdk/app/libappmeta.c, sdk/app/include/duneos/appmeta.h, tests/host/test_appmeta.c, tests/host/Makefile, apps/user/launcher/launcher.c, apps/user/launcher/duneos.yaml, apps/user/test_requires_psram/**, docs/adr/045-*.md, docs/adr/README.md, docs/adr/035-micropython-app.md, ROADMAP.md, specs/SPEC-req-01-manifest-requires.md
Depends on: none
Priority: 2

# SPEC — REQ-01: manifest `requires:` and an incompatibility warning
## Context
- ROADMAP.md:1204-1217 (§6ter, APPS-01) defines REQ-01. REQ-02 (:1218) and the first app `subghz_scan` (:1257-1261, `requires: {radio: cc1101}`, "warns on the CardPuter") build on it.
- Main has no `requires` handling anywhere. Searching `requires` in tools/dbt, sdk, apps/user/launcher and the loader finds only unrelated comments and the loader's ABI-version check.
- ADR 006 (docs/adr/006-manifest-extensibility.md) says the loader ignores unknown manifest fields and an optional field needs no ABI bump. It also says each field must document its default.
- ADR 035 (docs/adr/035-micropython-app.md:28-30) proposes `requires: [psram]` in **list** form. It uses it to keep micropython.dap **out of** the image on no-PSRAM boards. That contradicts "warn, never hide".
- dbt: `tools/dbt/manifest.py:46` `_KNOWN_FIELDS` does not include `requires`, so `validate_manifest` (:80) prints "unrecognised field". The builder embeds the manifest as compact JSON (`builder.py:279`, `separators=(",",":")`). The loader allows manifest nesting up to depth 4 (`manifest_depth.h:74`). `requires` has depth 2.
- Capabilities: `tools/dbt/capabilities.py:82` `CAPABILITY_MAP` holds `display`, `input`, `battery`, `charger`. There is no `radio` token yet (6bis.1 adds it). When a declared capability is missing on the board, `resolve()` raises `CapabilityMissing`. The builder then **skips building the whole app**.
- Deploy and image: `deploy.py:47` `deploy_single` does no board check. `flashimg.py:478` `cmd_flashimg` and `system.py:149` `check_profile` already emit soft warnings (`⚠`, warnings counter).
- board.info: `vfs.c:309-381` `write_board_info` exists only `#ifdef DUNEOS_HAVE_DISPLAY`. It is called at `vfs.c:428-432` for `/board.info` and `/sd/board.info`. It uses `char buf[768]` on the stack in the boot path. The format is `key: value\n`. The only reader is `apps/user/i2cscope/i2cscope.c:42-50` (key lookup). The display libraries no longer read it.
- bspgen already emits `DUNEOS_PSRAM_SIZE_MB` into board_config.h (`tools/duneos-bspgen.py:334`). Values: `m5stack-cardputer` 0, `lilygo-t-embed-cc1101` 8. No board.yaml key describes heap.
- libappmeta: `sdk/app/include/duneos/appmeta.h` `appmeta_t` = {name, icon, has_display, launchable}. `libappmeta.c` is a flat `strstr` scanner with no cJSON. It is host-tested by `tests/host/test_appmeta.c`, which `-Werror` compiles against the shipped sources.
- Launcher: `apps/user/launcher/launcher.c:127-131` filters on `has_display` and `launchable`. `launch()` (:234) hands off through `duneos_supervisor_chain`. Its manifest sets `heap_size: 8192` (spawned mode) and has no `stack_size`, so the default of 8192 applies (`supervisor.h:35`). sdk/ui has no confirm-dialog widget.
- Measurement tools that exist: `dbt info` prints section sizes (`cli.py:136-149`). `ps` (`apps/system/bin/ps/ps.c`) shows `stack_used` (high-water mark, `supervisor.c:1142-1148`).

## Scope
1. ADR 045 decides the `requires:` block: its shape, its keys (`psram`, `min_heap`, capability tokens), its defaults per ADR 006, the warn-never-hide rule, and per-app declaration with no central table. It supersedes ADR 035's "keeps it out of the flash/SD set" bullet.
2. Kernel: `/board.info` is written on every board, with or without a display. It gains `psram:` and `heap:` lines. Display and I2C lines stay gated as they are today.
3. bspgen: the PSRAM fact (and the heap fact, if Q1 makes it static) is emitted into board_config.h and pinned by pytest.
4. dbt: `requires` becomes a known, shape-validated manifest field. `dbt deploy`, `dbt system flash` (flashimg) and `dbt system check` print a warning when the target board does not meet an app's `requires`. Exit codes do not change.
5. libappmeta exposes the `requires` fields. The launcher keeps listing the app. Before launch it shows a confirm prompt (e.g. "needs PSRAM — run anyway?") that the user can operate with intents on both boards.
6. A minimal test app with `requires: {psram: true}` serves the hardware criterion.

## Acceptance criteria
- [ ] AC1 — `docs/adr/045-*.md` exists with Status Accepted and is listed in `docs/adr/README.md`. It names ADR 006 as its basis. It gives the default of every `requires` key, states warn-never-hide, and records that it supersedes ADR 035:28-30. ADR 035 carries a one-line pointer to ADR 045. Verified by reading the files.
- [ ] AC2 — The bspgen pytest regenerates board_config.h into `tmp_path` for `m5stack-cardputer` and `lilygo-t-embed-cc1101` (`regenerated_root` fixture, never reading `boards/*/board_config.h`, per LEG-38). It asserts the PSRAM fact (0 and 8) and the heap fact if Q1 makes it static. Verified by `python -m pytest tools/dbt/tests -q` green after commit.
- [ ] AC3 — In `vfs.c`, the board.info write is no longer conditioned on `DUNEOS_HAVE_DISPLAY`. Output includes `board:`, `psram: <MB>` and `heap: <value per Q1>`. `idf.py build` passes with no new warning for `m5stack-cardputer`, `lilygo-t-embed-cc1101` and one display-less board (`esp32s3-devkitc`), each after a fullclean.
- [ ] AC4 — `manifest.py`: `requires` is in `_KNOWN_FIELDS`. A `requires` that is not a mapping, a `psram` that is not a bool, or a `min_heap` that is not a non-negative int fails validation. A capability token missing from `CAPABILITY_MAP` gives a warning (Q4). Each case is covered by a named pytest.
- [ ] AC5 — dbt warning pytest: an app with `requires: {psram: true}` checked against a board.yaml built in `tmp_path` with `psram_size_mb: 0` prints a warning naming the app and the unmet requirement. With `psram_size_mb: 8` it prints nothing. The same holds for a capability token, using an existing token such as `display` against a display-less board. All of this runs through `dbt.cli.main()` or the module functions, never `tools/dbt.py`. The test checks that `deploy`, `system check` and flashimg staging all emit the warning and that the exit code does not change.
- [ ] AC6 — `appmeta_t` exposes the `requires` fields. `tests/host/test_appmeta.c` gains cases for: `requires` absent (defaults), `{psram:true}`, `{min_heap:N}`, an unknown key inside `requires` (ignored), and a malformed `requires` (no crash, defaults). Verified by `make -C tests/host test_appmeta && tests/host/test_appmeta` green.
- [ ] AC7 — The compatibility verdict (app `requires` against board.info facts) is plain C with no ESP-IDF dependency. A host test covers four cases: psram required with board psram 0 (warn), with psram 8 (no warn), `min_heap` above board heap (warn), and board.info absent or missing the key (no warn).
- [ ] AC8 — Launcher size and stack on the CardPuter. The PR description records three figures, before and after: `dbt info` for `apps/user/launcher` (`.text+.literal`, `.data`, `.bss`), the launcher's `stack_used` from `ps` on the CardPuter while the warning prompt is shown, and `free` before and after. Thresholds are set by Q5.
- [ ] AC9 — Hardware run (LEG-37, before merge, postponed). On the CardPuter and the T-Embed, `cat /board.info` shows `psram: 0` and `psram: 8` respectively, plus `heap:`. `test_requires_psram` is listed in the launcher on both boards. On the CardPuter, launching it shows the prompt: confirm runs it, cancel returns to the grid. On the T-Embed it launches with no prompt. Each boot completes with no stack-overflow or watchpoint report.
- [ ] AC10 — ROADMAP.md REQ-01 stays `[ ]` until AC9 is done. The REQ-01 entry gets one status line saying it is code-complete with the hardware run open.

## Out of scope
- bspgen-generated files (`boards/*/board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`): change bspgen, never its outputs.
- `DUNEOS_ABI_VERSION`, `duneos_app_manifest_t`, the loader. The kernel does not parse `requires` (ADR 006).
- The "needs a keyboard" marker and any grid-level warning icon (REQ-02). The `radio` token (6bis.1). The MicroPython and SSH apps themselves.
- Hiding or skipping apps on unmet `requires` (contrary to the need). Changing `CapabilityMissing` build-skip behaviour (Q3).
- Stale `/flash/board.info` mentions in `sdk/display/include/duneos/{st7789,disp}.h`.

## Risks
- **Boot-path stack (LEG-37).** Display-less boards gain the `write_board_info` frame (`buf[768]`) on the boot path, where they never had it. This is the exact pattern behind the `main_task` overflow. Mitigations: a board run on the CardPuter and the T-Embed (AC9), `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` armed, and the per-board main stack (`test_bspgen_main_task_stack.py`) left untouched or re-checked.
- **Launcher RAM on the CardPuter.** No PSRAM, 8 KiB heap pool, default 8 KiB stack. Reading board.info, the prompt and the bigger `appmeta_t` all add to it. The `appmeta_t` returned per scanned file must not grow per-entry launcher arrays. AC8 measures this.
- **libappmeta parser.** A flat `strstr` lookup for `"psram":` could match a key outside `requires` (for example in `opens` or `data`). The host tests in AC6 must include a decoy.
- **Two sources of truth.** The board.info PSRAM fact comes from board.yaml, not from what the chip initialised. If PSRAM is declared but fails at boot, the fact is wrong. This is accepted as the vendor-neutral descriptor the need asks for.
- **LittleFS.** board.info is now written on every board at every boot (wear on boards that never wrote it).
- **LEG-38 / commit-before-measure.** Tests must build board.yaml and board_config.h in `tmp_path`, never read `.duneos_board` or gitignored outputs, and run after `git add`.

## Open questions
- Q1 — What is the `heap` fact, and where does it come from? No board.yaml key describes heap, so bspgen has no such fact today. (a) A runtime value: free 8-bit heap measured when board.info is written. (b) A new static board.yaml key emitted by bspgen. (c) Internal and PSRAM heap reported separately.
  Default: (a), as `heap: <bytes>`. `min_heap` is checked on the device only, and dbt checks `psram` and capability tokens. The bspgen pytest (AC2) then pins only the PSRAM fact. This departs from "facts bspgen emits", so the PO should confirm.
  Answer: (a) runtime value — free 8-bit heap measured when board.info is written, `heap: <bytes>`; min_heap checked on the device only. (PO, 2026-12-08)
- Q2 — Shape of `requires` and of the PSRAM fact. (a) A mapping, `{psram: true, min_heap: N, <token>: <value|true>}`, with board.info `psram: <MB>`. (b) ADR 035's list form `[psram]`.
  Default: (a). The need and ROADMAP:1260 (`{radio: cc1101}`) use a mapping. `psram: true` is met when MB > 0.
  Answer: default. (PO, 2026-12-08)
- Q3 — A capability token in `requires` that the app also lists in `capabilities:` is never built on a board without it (`CapabilityMissing`), so it can never warn. This conflicts with "subghz_scan warns on the CardPuter". (a) Leave it, and document that `requires` tokens are for apps that build without the hardware. (b) Let a `requires` token turn build-skip into warn for that app.
  Default: (a). Changing builder skip semantics belongs to 6bis.1 and subghz_scan.
  Answer: (a) leave build-skip as is; `requires` tokens are for apps that build without the hardware; subghz_scan handled with 6bis.1. (PO, 2026-12-08)
- Q4 — Behaviour for an unknown key, or a capability token missing from `CAPABILITY_MAP`, inside `requires`. Default: dbt warns (typo visibility, like `validate_manifest:100`). libappmeta and the launcher ignore it (ADR 006 forward compatibility).
  Answer: default. (PO, 2026-12-08)
- Q5 — Launcher budget thresholds for AC8. Default: `.text+.literal` grows by no more than 2048 B (same budget as DUP-01). `stack_used` stays at least 1024 B below the stack size. No change to `heap_size`/`stack_size` in `launcher/duneos.yaml` unless the measurement forces one, and then the PR states the reason.
  Answer: default. (PO, 2026-12-08)
- Q6 — The test app for AC9. Default: a new minimal `apps/user/test_requires_psram/` with a display that shows a line and exits on any intent. It is not added to any profile and is side-loaded with `dbt deploy`.
  Answer: default. (PO, 2026-12-08)
- Q7 — Is board.info missing or lacking a key a warning in the launcher (older kernel)? Default: no warning, plus a `dlog` line. We cannot claim an incompatibility we cannot see.
  Answer: default. (PO, 2026-12-08)
- Q8 — Should a QEMU assertion (display-less `esp32s3-qemu`) check that `/board.info` has `psram: 0`? Default: no. qemu_smoke's marker contract "claims no more". The display-less path is covered by AC3 and AC9.
  Answer: default. (PO, 2026-12-08)
