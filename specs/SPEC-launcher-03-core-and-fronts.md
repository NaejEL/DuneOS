Status: APPROVED (owner, 2026-12-17) — "Oui parfait", every open-question default taken
Blocking questions: none
Files scope: apps/user/launcher/**, apps/user/launcher_core/**, tests/host/Makefile, tests/host/test_launcher_*.c, tools/dbt/tests/test_launcher_*.py, tools/dbt/tests/icon_tree.py, tools/dbt/tests/test_app_icon_glyphs.py, tools/dbt/tests/test_builder_source_prefix.py, docs/adr/068-*.md, docs/adr/README.md, docs/dev/**, ROADMAP.md, CHANGELOG.md, CLAUDE.md
Depends on: SDK-SLIM-01 (merged, origin/main `140cd52e`), which follows RAM-GC-01 (`da107327`). The RAM and size baseline of AC6, AC7 and AC14 is `140cd52e`, not `da107327`: wherever this spec names `da107327` as a baseline, read `140cd52e`. Line numbers cited below were taken from `da107327` and may have moved.
Delivered when: the board run (AC14) passes on the CardPuter and the T-Embed. LEG-37 applies because this change alters what the CardPuter links and the depth of the launcher's stack.

# SPEC — LAUNCHER-03: split the launcher into a front-end-neutral core and swappable fronts

## Context

**The owner's need (2026-12-17):** "découper le front et le back du launcher comme on a fait pour le shell. Aujourd'hui on a que la version carrousel mais demain on aura une version grid tactile sur le Guition." The Guition JC4880P433C is the ESP32-P4 board with a 480x800 touch panel and the Phase 28 target. It has no `boards/` entry yet: `boards/` holds `esp32p4-devkitm` but no Guition. This spec makes a second front possible. It does not build the grid.

**How the shell was split.** No ADR records the split itself: ADRs 016, 029, 032, 034 and 037 only cite files under `shell_core`. The split is a compile-time inclusion convention.
- `apps/system/shell_core/` has no `duneos.yaml`, so dbt does not build it as an app.
- Each front is a tiny app that `#include`s the core `.c` and calls one entry point with its fds:
  - `usb_shell.c:13,22`
  - `uart_shell.c:5,14`
  - `jtag_shell.c:20,29`
  - `telnet_shell.c:15,77`, which accepts a socket and passes its fd.
- The seam is `static void shell_run(int fd_r, int fd_w)` (`shell_core.c:369`).
- One level down, `shell_cmds.c:1-14` requires the including file to define `s_cwd`, `sh_out`, `sh_outln`, `sh_write` and `sh_poll_ctrl_c`. `g_shell` uses this to supply graphical versions of them (`g_shell.c:60-90`). These are direct calls resolved at compile time. There is no ops table, no shared library and no resident code.
- A board picks a front through the profile's app list. A front that needs a device is gated by `capabilities:`, for example `usb_shell` declares `usb_cdc`.

**What the launcher is today.** It is the app `launcher` (`apps/user/launcher/duneos.yaml`):
- `permissions: 869`, `heap_size: 6144`, `heap_size_psram: 917504`, `stack_size: 5552`, `launchable: false`.
- Its `sources:` list is explicit (`$SDK/ui/ui_carousel.c`, `ui_icon_cache.c`, `ui_wallpaper.c`, `gfx*.c`, `libappmeta.c`, `$ROOT/lib/elf/elf_parse.c`, …).

It already has a pure half, `launcher_model.c/.h`, host-tested by `tests/host/test_launcher_model.c` (22 test functions, rule at `tests/host/Makefile:627-637`). That half mixes two things:
- **Catalogue, front-neutral:**
  - `lm_scan` scans `/bin` → `/sd/bin` → `/sd/apps`, flash wins (`launcher_model.h:151`, `launcher_model.c:214`).
  - `lm_build` groups and orders the catalogue (`.h:51`).
  - `lm_cat_label` and `lm_cat_icon_name` (`.h:94,100`).
  - `lm_app_path` (`.h:145`).
  - The probe and fs indirection types `lm_probe_t` and `lm_fs_t` (`.h:111-126`).
- **Carousel navigation:**
  - The focus state `screen`/`cat`/`app` inside `lm_t` (`.h:31-40`).
  - `lm_intent`, which handles the PREV/NEXT/VALIDATE/BACK category-screen ↔ carousel transitions (`launcher_model.c:136-166`).
  - `lm_drain` (`.c:168-191`).
  - `lm_restore`, which reopens the right carousel (`.c:193-210`).

`launcher.c` (898 lines) mixes:
- **Neutral behaviour:**
  - The manifest probe with the keyboard check (`:189-201`).
  - Selection persistence in `/tmp/.launcher_sel` (`:63`, `:628-650`, ADR 031).
  - The requires verdict against `/board.info` (ADR 045, `:656-689`).
  - The launch handoff `duneos_supervisor_chain` + `duneos_exit` (`:741-750`, ADR 031).
  - The iconcache controller: once per boot and theme (`/tmp/.iconcache`, `:74`, `:320-386`), a background launch, a handoff on failure (`:756-770`), and the running poll (`:332-339`).
  - The empty-catalogue diagnostic (`:832-844`).
- **Carousel-specific code:**
  - Layout (`:825-827`).
  - The icon providers and the per-size path memo `s_icon_src[MAX_APPS][UI_ICON_SIZES]` (`:160-165`, `:267-299`).
  - The pixel cache and warm-up (`:142-152`, `:301-316`, `:589-616`).
  - Wallpaper (`:416-482`), dirty-rect present (`:535-587`), the "Run anyway?" prompt drawing (`:691-718`), frame statistics (`:99-140`, `:490-533`) and the event loop (`:854-897`).

**Facts that constrain the split:**
- **The kernel does not depend on the launcher's name.** The supervisor relaunches the parent through the path recorded by `duneos_supervisor_chain` (`supervisor.c:309-313`, `:480-485`). Screen idle is kernel-owned and swallows the waking input (ADR 051:15), so a front needs nothing for it.
- **Icon pre-render sizes are carousel geometry, hard-wired system-wide:**
  - `ui_icon_sizes()` (`sdk/ui/ui_themes.c:78`, `UI_ICON_SIZES` = 3 at `ui_themes.h:21`).
  - Its Python twin `icon_sizes_for_height()` (`tools/dbt/board_facts.py:23-38`), used by `icons.board_icon_sizes()` (`tools/dbt/icons.py:159-166`) and therefore by the SD icon cache and iconcache.
  - The icon path lookup `ui_icon_path_theme()` lives in `sdk/ui/ui_carousel.c:307`.
- **Touch input does not exist.** `INPUT_EV_ABS`, `ABS_X`, `ABS_Y` and `ABS_PRESSURE` are "reserved, not implemented: no producer emits it, no consumer reads it" (`kernel/duneos_kernel/include/duneos/input_ioctl.h:63-67`, `:91-94`). `duneos_intent_t` carries no position (`:194-198`). `input_topology_t` has no pointer field (`:176-185`). ADR 042:11 names a touchscreen as a future input only.
- **dbt and the tests name `launcher` and its directory:**
  - `rambudget.py:225-228` (scenarios S2a/S2b/S3).
  - `tools/dbt/icons.py:45` (`CATEGORY_ICON_DIR = apps/user/launcher/icons`).
  - `tools/dbt/tests/icon_tree.py:7`, `test_app_icon_glyphs.py:65`, `test_builder_source_prefix.py:28-78`, `test_assets_sd.py:34`.
  - Every `profiles/*-full|release/profile.yaml`.
- **App source resolution** (`tools/dbt/builder.py:115-131`): a `sources:` entry without a prefix resolves relative to the app. A source's sibling `include/` is added to `-I`.
- **RAM baseline** (RAM-GC-01, ADR 022 addendum at `da107327`):
  - Launcher resident SHF_ALLOC: CardPuter **27524 B**, T-Embed **30920 B**.
  - `dbt system size`, cardputer-full: S1 39056, S2a 58624, S3 44160 B.
  - `dbt system size`, t-embed-full: S1 41504, S2a 61072 B.
  - The exec-pool need is checked against 61440 B (65536 pool − 4096 margin, `boards/m5stack-cardputer/ram_budget.yaml`), so S2a has **2816 B** of margin on the CardPuter.

## Scope

**1. A front-end-neutral launcher core.** A directory compiled in place into each front, like `shell_core`: no `duneos.yaml`, never a `.dap`, never resident on its own, and never a shared or resident library (owner rule: apps stay statically linked). It owns:
- **Catalogue:**
  - The scan and its merge rules.
  - Grouping and order by category.
  - The category labels and `cat_<slug>` icon names.
  - Per app: display name, manifest icon name, category, keyboard-unmet flag, full `.dap` path.
  - The cap and diagnostic counters (`total_dap`, `meta_ok`, `capped`).
- **Selection persistence:** save the selected app *name* to `/tmp/.launcher_sel` and return it as a catalogue index. The file and its format do not change, so a front switch keeps the selection.
- **Requires verdict** for a catalogue index (PSRAM, heap, keyboard, unknown fact), with the prompt's body text ("<name> needs PSRAM" / "needs N KiB heap" / "needs a keyboard", `launcher.c:695-702`). The front draws the prompt.
- **Launch by catalogue index:** persist the selection, then hand off through `duneos_supervisor_chain` + `duneos_exit` (ADR 031), after the front has released its display and input. The iconcache handoff follows the same sequence.
- **Iconcache controller:**
  - The front reports a miss.
  - The controller starts iconcache once per boot and theme, not at all without `/sd`, and with a handoff when the background launch fails.
  - It reports when a running iconcache exits so the front can repaint.

  It contains no knowledge of pixel sizes.

  The core takes an **app index**, never an intent. A front can therefore drive it from intents (carousel) or from a hit-test (a future pointer front).

**2. The carousel front.** This is today's `launcher` app with zero visible change. It keeps:
- Layout, the carousel navigation model (focus state, `lm_intent`/`lm_drain`/`lm_restore` semantics, still host-tested), and icon path resolution at its slot sizes.
- The pixel and wallpaper caches, dirty-rect present, the prompt drawing, frame statistics and the event loop.
- Its app name `launcher`, its directory `apps/user/launcher/`, and its manifest values.

**3. A host-only stub front.** A test that drives the core with no gfx, no ui, no intents, and with test doubles for the directory listing, the manifest probe, `/tmp`, `/sd` presence, the supervisor and `/board.info`. It proves the seam.

**4. ADR 068 and documentation.** ADR 068 records:
- the seam;
- where the core lives;
- how a board or profile picks its front;
- the touch-input gap;
- the icon-size coupling.

The documentation adds a developer wiki section on writing a launcher front, plus a ROADMAP entry.

### Decided (from the code and the owner, not up for review here)
- A front picks the core up at compile time, as the shells do. There is no runtime-loaded core and no new kernel export.
- No change to the kernel, the ABI, `input_ioctl.h`, `board.yaml` or bspgen-generated files.
- A board picks its front the way it picks its shell: the profile's app lists (`apps_flash`/`init_flash`).

## Acceptance criteria

- [ ] **AC1 — Core directory.**
  - `apps/user/launcher_core/` exists (or the location Q1 settles on) and holds the catalogue, selection, verdict, launch and iconcache code.
  - It contains no `duneos.yaml`.
  - `apps/user/launcher/launcher_model.{c,h}` no longer define `lm_scan`, `lm_build`, `lm_app_path`, `lm_cat_label` or `lm_cat_icon_name`; the core does.
  - Verified by `ls`, plus `rg -n "^(void|int|const char \*) lm_(scan|build|app_path|cat_label|cat_icon_name)\(" apps/user`, which shows matches only under the core directory.
- [ ] **AC2 — The core is front-neutral.** A new pytest, `tools/dbt/tests/test_launcher_core_neutral.py`, reads the tracked files of the core directory from the git index (LEG-38, commit before measuring). It fails if a core file:
  - includes `duneos/gfx.h`, `duneos/gfx_blend.h`, `duneos/disp.h`, any `duneos/ui*.h` or `duneos/input.h`; or
  - names an identifier starting with `gfx_`, `ui_carousel`, `ui_icon_cache`, `ui_wallpaper` or `UI_ICON_SIZES`.

  The test passes on the delivered tree. A second assertion in the same test injects a forbidden include into a `tmp_path` copy and checks that the check goes red.
- [ ] **AC3 — Catalogue pinned on the host.** A host test `tests/host/test_launcher_core.c` is built by a `tests/host/Makefile` rule that links the core with **no** `sdk/display/*.c` or `sdk/ui/*.c` file. It carries over, unchanged in their expectations, the assertions of the existing catalogue tests:
  - `test_grouping`, `test_category_order`, `test_name_order`, `test_full_list`, `test_empty`, `test_cat_icon_name`;
  - `test_scan_merges_flash_and_sd`, `test_scan_lists_a_name_once_flash_wins`, `test_scan_without_a_card_lists_flash`, `test_scan_never_lists_a_non_launchable_app`, `test_scan_falls_back_to_the_file_name_and_skips_junk`, `test_scan_reports_the_cap`;
  - `test_app_path_and_long_file_names`.

  `make -C tests/host test` passes. Each of these test names, or a renamed equivalent listed in the PR, appears in the new file.
- [ ] **AC4 — Carousel navigation still pinned.** The navigation tests keep their assertions in a host test of the carousel front:
  - `test_category_screen`, `test_carousel`, `test_restore`;
  - `test_drain_coalesces_a_spin_into_one_redraw`, `test_drain_with_nothing_queued_does_not_move`, `test_drain_stops_at_a_launch_and_leaves_the_rest_queued`, `test_drain_is_bounded_when_the_knob_never_stops`, `test_drain_ends_on_a_dead_input`.

  They pass under `make -C tests/host test`. All 22 test functions of today's `test_launcher_model.c` are accounted for between AC3 and AC4.
- [ ] **AC5 — Selection, verdict, launch and iconcache pinned through the stub front.** `tests/host/test_launcher_core.c` (or a sibling `test_launcher_front_stub.c`) drives the core by **app index only, without constructing any `duneos_intent_t`**, and asserts:
  - (a) Launching index k persists that app's name to the selection file double **before** the supervisor-chain double receives exactly `lm_app_path`'s path for k. The exit double is reached after the chain double.
  - (b) A selection file naming an app returns its catalogue index; an unknown name or no file returns "none".
  - (c) For a manifest double needing PSRAM, a 64 KiB heap, or a keyboard on a keyboard-less topology, the verdict carries the matching flag, and the body text is byte-identical to today's strings (`launcher.c:697`, `:699-700`, `:702`).
  - (d) Iconcache:
    - A reported miss starts it once per theme. A second miss with the same theme mark does not start it again.
    - Without `/sd` it is not started.
    - A failed background launch yields a pending handoff, and a refused handoff does not retry.
    - "running" becoming false is reported exactly once.
- [ ] **AC6 — The carousel front is the shipped `launcher`, with an unchanged manifest.** In `apps/user/launcher/duneos.yaml`, these values are identical to `da107327`:
  - `name: launcher`, `permissions: 869`, `heap_size: 6144`, `heap_size_psram: 917504`, `launchable: false`, `capabilities: [display]`.
  - `stack_size` ≤ 5552.

  Verified by `git diff da107327 -- apps/user/launcher/duneos.yaml`, which shows only `sources:` changes and a `stack_size` that has not risen.
- [ ] **AC7 — Resident size does not grow.**
  - Built from the branch, the launcher's resident SHF_ALLOC bytes as computed by `tools/dbt/rambudget.read_app` are ≤ **27524 B** for `m5stack-cardputer` and ≤ **30920 B** for `lilygo-t-embed-cc1101`.
  - `python3 tools/dbt.py system size` reports these exec-pool needs, none above its RAM-GC-01 value:
    - cardputer-full: S1 ≤ 39056, S2a ≤ 58624, S3 ≤ 44160 B;
    - cardputer-release: S1 ≤ 39056, S2a ≤ 58624, S3 ≤ 44160 B;
    - t-embed-full: S1 ≤ 41504, S2a ≤ 61072 B.

  The PR records the before/after output.
- [ ] **AC8 — Builds.**
  - `python3 tools/dbt.py buildall` passes for `m5stack-cardputer` and `lilygo-t-embed-cc1101` with no new warning in the launcher's objects.
  - The post-link gates pass for `launcher`: imports/symcheck, TLS gate and relocation types. These gates are part of `dbt build`.
- [ ] **AC9 — No kernel, ABI or board change.** `git diff --name-only da107327...HEAD` lists no path under:
  - `kernel/`, `arch/`, `platform/`, `lib/`;
  - `boards/*/board.yaml` or any bspgen output;
  - `kernel/duneos_kernel/src/symbols.c`.

  `DUNEOS_ABI_VERSION` is unchanged.
- [ ] **AC10 — Statically linked, no new shared code path.**
  - The core reaches the launcher only through the launcher's own `sources:`/`#include`. No core symbol is added to the export table.
  - No `.dap` other than `launcher` gains a core source.
  - Verified by `rg -n "launcher_core" apps --glob '*.yaml' --glob '*.c'`, whose hits are only the carousel front and the core itself.
- [ ] **AC11 — No new indirect call on the scan or launch path.** The core adds no function-pointer call beyond the existing `lm_fs_t` and probe indirection (`launcher_model.h:120-126`). Verified by review of the diff and by AC6's `stack_size` floor.

  ADR 029 is the reason: `tools/dbt/stackusage.py` cannot follow indirect calls, so the launcher's `stack_size` is already a hand floor (`duneos.yaml` comment).
- [ ] **AC12 — Gates.** `python3 tools/dbt.py test` passes. In particular `test_builder_source_prefix.py`, `test_app_icon_glyphs.py`, `test_assets_sd.py`, `test_enomem_logged.py` and `test_wiki_is_product_docs.py` pass with their path constants updated where they move.
- [ ] **AC13 — Docs.**
  - `docs/adr/068-launcher-core-and-fronts.md` exists, `Status: Proposed`, and records:
    - (a) the seam and the index-based core API;
    - (b) the core location;
    - (c) front selection through profile app lists;
    - (d) the touch gap: `INPUT_EV_ABS` reserved, no pointer intent, no topology field;
    - (e) the icon-size coupling (`ui_icon_sizes`, `board_facts.icon_sizes_for_height`) as a constraint the first non-carousel front must lift.
  - `docs/adr/README.md` lists ADR 068.
  - A `docs/dev/` page has a section on writing a launcher front, with no ticket IDs (`test_wiki_is_product_docs.py` passes).
  - `ROADMAP.md` has the LAUNCHER-03 entry and its board-run row in §6.
  - The `CLAUDE.md` repository tree mentions the core directory.
- [ ] **AC14 — Board run (LEG-37).** On the CardPuter (cardputer-full) and the T-Embed (t-embed-full, wallpaper on), flash the kernel and sysbin from `da107327`, then from the branch, with the same SD card and theme:
  - (a) Capture the category screen and the first category's carousel with `python3 tools/dbt.py screenshot` on each build. The two captures are pixel-identical.
  - (b) Navigate, launch an app, exit it: the launcher reopens on that app in its category.
  - (c) T-Embed: selecting `g_shell` shows the "Run anyway? / g_shell needs a keyboard" prompt. Back cancels; OK launches.
  - (d) Delete one theme's SD icon directory and remove `/tmp/.iconcache` by rebooting: iconcache starts once, and the carousel repaints with the rendered icons when it exits.
  - (e) No stack-overflow or watchpoint report in `klog` during (a)-(d).

## Out of scope

- The touch grid front itself, the Guition board definition, and any Phase 28 work.
- A pointer or touch input path: `drv_input` producers, `INPUT_EV_ABS` handling, pointer intents, an `input_topology_t` field. ADR 068 records the gap only.
- Changing the icon pre-render sizes, the SD icon cache layout, iconcache or `tools/dbt/icons.py` beyond a path constant.
- Kernel, ABI, `board.yaml`, bspgen outputs, profiles (beyond none being needed), `rambudget.py` scenarios.
- Moving any part of the core into `sdk/` as a public SDK API, or into a shared or resident library.
- Visual or behavioural changes to the carousel: layout, timing, wallpaper, blending, frame logs.
- `drview`'s use of `ui_carousel`.

## Risks

- **S2a has 2816 B of margin on the CardPuter.** An extra struct, wrapper or duplicated table in the split eats the margin that iconcache needs to run in the background (`rambudget.py:225`). Section GC (RAM-GC-01) removes unused code but not live indirection. AC7 is the gate.
- **Stack depth (LEG-37, ADR 029).** Extra call layers between `app_main` and `appmeta_read`'s ELF walk can deepen the scan path. That path is hidden from the computed stack because `lm_fs_t.probe` is indirect, so the 5552 B floor is a hand value. An overflow would show as heap corruption, not as a report. `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` and AC14(e) are the detectors.
- **The `noinline` frame isolation of `board_verdict`, `ask_run_anyway` and `confirm_requires`** (`launcher.c:674-733`) exists to keep their buffers out of `app_main`'s frame. Moving that code into the core must preserve it, or the stack peak rises.
- **Paths hard-coded in tests and tooling:** `icons.py:45`, `icon_tree.py:7`, `test_app_icon_glyphs.py:65`, `test_builder_source_prefix.py:28-78`, `tests/host/Makefile:630`. Moving `icons/` or the model breaks gates far from the launcher. Default: the category SVGs stay under `apps/user/launcher/icons` (Q6).
- **The `UI_NO_PIXEL_CACHES` variant** (CardPuter, streaming) and the buffered variant (T-Embed) must both build. A core that silently depends on a front-only macro would compile on one board and not the other. AC8 covers both boards.
- **LEG-38:** the neutrality test must read the git index and build its own red case, never read a build artefact.
- **"Zero visible change" is only provable on the board.** The screenshot comparison in AC14(a) needs the same SD contents and theme on both runs.

## Decided questions (owner took every default, 2026-12-17)

- Q1 — Where does the core live? (a) `apps/user/launcher_core/`, sibling of its fronts, like `apps/system/shell_core`; (b) `sdk/launcher/`, an SDK unit; (c) `lib/launcher/`, a neutral unit (ADR 043).
  Default: (a). It mirrors the shell. It keeps system policy (scan dirs, `/tmp` marks, iconcache) out of the app-author SDK (ADR 065). Unlike `lib/` the core is userspace-only, and `lib/` exists for code shared with the kernel.
- Q2 — How is the core pulled in? (a) `#include "../launcher_core/x.c"` as the shells do; (b) app-relative `sources:` entries in the front's `duneos.yaml`, with an `include/` sibling.
  Default: (b). The core stays separate translation units, so dbt's stack and size accounting and the host Makefile see real files. Either satisfies AC10. The Builder may choose (a) if (b) raises the resident size.
- Q3 — Front naming and selection once a second front exists: (a) the carousel keeps the name `launcher` and later fronts are `launcher_<style>`, picked by listing one in the profile; (b) every front is named `launcher` and dbt picks the directory per board; (c) a new `touch` capability gates the grid front the way `usb_cdc` gates `usb_shell`.
  Default: (a), with (c) left to the grid's spec. (a) needs no tooling change today. The grid spec then generalises the `"launcher"` name checks in `rambudget.py:225-228` and `test_assets_sd.py:34`.
- Q4 — Ship a device-side stub front (a `.dap`) to prove the seam on hardware?
  Default: no. A host-only stub front (AC5) proves the seam at no flash cost: cardputer-release is near its block margin.
- Q5 — Does icon *path* resolution (SD theme, then flash generic, `ui_icon_path_theme`, `sdk/ui/ui_carousel.c:307`) belong to the core or to the front?
  Default: the front. It is per pixel size, and the sizes are the front's geometry. The core keeps icon *names* and the iconcache trigger.
- Q6 — Do the category icon SVGs (`apps/user/launcher/icons/cat_*.svg`) move with the core?
  Default: no. They stay put to avoid touching the icon pipeline and its tests. ADR 068 notes that they are catalogue assets.
- Q7 — Does the carousel navigation model (focus state, `lm_intent`, `lm_drain`, `lm_restore`) stay in the carousel front, or become a shared "intent navigation" helper for any non-touch front?
  Default: it stays in the carousel front. A second intent-driven front would justify extracting it then.
- Q8 — How will touch enter a future grid front? (a) a pointer event stream (`INPUT_EV_ABS` producer plus an SDK pointer read), hit-tested by the front, which calls the core by index; (b) a pointer translated into intents by libinput.
  Default: (a), recorded in ADR 068 as the expected path. This spec does not decide it. Its only obligation is the index-based core API (AC5).
- Q9 — Ticket ID.
  Default: LAUNCHER-03, following LAUNCH-01 and LAUNCHER-02.
