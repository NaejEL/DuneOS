# ADR 068 — The launcher is a neutral core and swappable fronts

**Status:** Proposed · 2026-12-18 — accepted once the board run of `specs/SPEC-launcher-03-core-and-fronts.md` (AC14) passes on the CardPuter and the T-Embed.

## Context

The home screen was one app, `launcher`, that mixed two things: what any home screen does (list the installed apps, remember the selection across a handoff, decide whether the board meets an app's `requires`, hand the device to the app, start `iconcache` when an image is missing) and what the carousel does (layout, icon paths at the carousel's slot sizes, pixel and wallpaper caches, dirty-rectangle presents, the prompt's drawing, the event loop). The next board, the Guition JC4880P443C (ESP32-P4, 480x800 touch panel), wants a grid, not a carousel. Two fronts that each carried their own scan, selection file, verdict and iconcache trigger would drift.

The shells solved the same problem without an ADR: `apps/system/shell_core` has no `duneos.yaml`, and each front (`usb_shell`, `uart_shell`, `telnet_shell`, `g_shell`) is a small app that compiles the core in and calls one entry point.

## Decision

- **The seam is a catalogue and an index.** `apps/user/launcher_core/` owns the catalogue (`lc_catalog_t`: the scan of `/bin`, `/sd/bin`, `/sd/apps`, flash first and one entry per display name, the grouping and order by category, the category labels and `cat_<slug>` icon names, per app the display name, manifest icon name, category, keyboard-unmet flag and `.dap` path, the cap and diagnostic counters), the selection file `/tmp/.launcher_sel` ([031](031-navigation-stack-handoff.md)), the requires verdict ([045](045-manifest-requires.md)), the launch handoff, and the `iconcache` trigger. Every call takes an app index into the catalogue and returns data: a front draws, the core never does. No call takes an intent, so a front may drive it from intents (the carousel) or from a hit-test (a pointer front).
- **The core is compiled into each front, never loaded.** No `duneos.yaml`, so `dbt` never builds it as an app; the front lists `../launcher_core/lc_catalog.c` and `lc_session.c` in its `sources:` and `dbt` puts the core's `include/` on the compiler path. No shared or resident library, no new kernel export, no ABI change: apps stay statically linked ([065](065-sdk-boundary.md)). The core uses no gfx, ui, display or input-translation header and none of their identifiers; `tools/dbt/tests/test_launcher_core_neutral.py` fails the build of any core file that does, and `tests/host/test_launcher_core.c` links the core with none of `sdk/display` or `sdk/ui`.
- **The carousel is the shipped `launcher`.** It keeps its name, its directory, its manifest and its behaviour: the focus state, `lm_intent`, `lm_drain`, `lm_restore`, the layout, the icon providers at its three slot sizes, the caches, the wallpaper, the frame statistics and the event loop. The category screen icons (`apps/user/launcher/icons/cat_*.svg`) are catalogue assets that stay where the icon pipeline finds them.
- **A launch is three steps so the front releases what it owns.** `lc_launch_begin` builds the path and saves the selection, the front destroys its UI and closes its display and input, `lc_launch_commit` registers the app as the successor (`duneos_supervisor_chain`) and exits. The iconcache handoff follows the same order: the supervisor accepts, the front saves and releases, then exits.
- **A board picks its front the way it picks its shell**: through the profile's app lists (`apps_flash`, `init_flash`), the front named `launcher` today and `launcher_<style>` for a later one. A front that needs a device is gated by `capabilities:` as `usb_shell` is by `usb_cdc`; a `touch` capability is for the grid's spec. `rambudget.py` and `test_assets_sd.py` name `launcher` and generalise with that spec.
- **The core is tested by a stub.** `test_launcher_core` drives the catalogue, selection, verdict, launch and iconcache by index with doubles for the card, the manifest reader, tmpfs, the supervisor and `/board.info`, and constructs no intent.

## The two gaps the first non-carousel front meets

- **Touch does not exist yet.** `INPUT_EV_ABS`, `ABS_X`, `ABS_Y` and `ABS_PRESSURE` are reserved in `input_ioctl.h` and no producer emits them or consumer reads them; `duneos_intent_t` carries no position and `input_topology_t` has no pointer field ([042](042-input-intents-in-the-sdk.md) names a touchscreen only as a future input). The expected path is an `INPUT_EV_ABS` producer plus an SDK pointer read that a front hit-tests, calling the core by index; the alternative, translating a pointer into intents in `libinput`, would lose the position a grid needs. This ADR does not decide it.
  *Closed 2026-12-18 (PORT-P4-04): touch exists. A kernel GT911 driver emits `INPUT_EV_ABS` frames, and `sdk/input` returns pointer samples a front hit-tests, calling the core by index, beside the gesture intents that keep intent-only fronts working; a pointer front sets `touch_gestures_off` and keeps the edge-swipe `BACK`. See [073](073-touch-input.md).*
- **Icon sizes are the carousel's geometry, hard-wired system-wide.** `ui_icon_sizes()` (`sdk/ui/ui_themes.c`, three sizes) and its Python twin `icon_sizes_for_height()` (`tools/dbt/board_facts.py`) set the pre-rendered sizes of the SD icon cache and of `iconcache`; the path lookup lives in `sdk/ui/ui_carousel.c`. A front whose cells are another size has no image at that size until the pre-render sizes come from the front rather than from the screen height. The core keeps icon names and the iconcache trigger and knows no size, so the constraint stays visible and in one place.

## Consequences

- The launcher's resident size must not grow: the seam's cost (cross-file calls, an index check) is bought back by sharing one file helper and by keeping the two one-line wrappers `static inline` in the core header. Section GC ([022](022-app-elf-section-optimization.md) addendum) removes unused core code; live indirection it cannot. The boot-set budget is checked by `dbt system size`.
- The core adds no indirect call beyond the existing `lm_fs_t` and probe; the launcher's `stack_size` stays a hand floor ([029](029-app-stack-auto-sizing.md)) and the verdict's buffers keep their `noinline` frames.
- A second front costs its drawing and its input, not another scan, selection or verdict. Moving the carousel's focus model into a shared helper for other intent-driven fronts waits for one.
- The launcher's stack depth and link set changed: LEG-37 applies and the board run is required.

## Alternatives rejected

- **The core in `sdk/launcher/`**: it would make system policy (scan directories, `/tmp` marks, iconcache) part of the app-author SDK ([065](065-sdk-boundary.md)).
- **The core in `lib/`**: that tree holds code shared with the kernel ([043](043-shared-pure-units.md)); the core is userspace only.
- **A resident or shared core library**: the owner's rule is that apps stay statically linked, so authors can bring their own SDK.
- **A stub front as a `.dap`**: it costs flash on a release image near its block margin; the host stub proves the seam for nothing.
