# Writing a launcher front

The home screen is two layers. The **launcher core** (`apps/user/launcher_core/`)
does what every home screen does: it lists the installed apps, remembers the
selection across a launch, decides whether the board meets an app's `requires`,
hands the device to the app, and starts `iconcache` when an icon image is
missing. A **front** is the app that draws the home screen and reads the input.
The carousel in `apps/user/launcher/` is the front that ships; a grid, a list or
a touch screen is another front over the same core.

This is the same arrangement as the shells: `apps/system/shell_core` has no
manifest, and each front is a small app that compiles it in. The core is
compiled into the front's `.dap`; it is never a library and never resident on its
own, and it adds nothing to the kernel's export table.

## What the core gives you

Everything takes an index into the catalogue, never an intent, so a front can
drive it from keys, a rotary encoder or a hit-test.

| Call | Does |
| --- | --- |
| `lc_scan(&cat, &topo)` | Fills `lc_catalog_t`: `/bin`, `/sd/bin`, `/sd/apps` in the loader's order, one entry per display name (flash wins), launchable apps with the `display` capability. Each row has a name, a manifest icon name, a category, a keyboard-unmet bit and the file it came from. |
| `lm_build(&groups, names, stride, cats, n)` | Groups the catalogue by category in the fixed order radio, NFC, WiFi, tools, games, utilities, system, other, then by name. `lm_cat_label` and `lm_cat_icon_name` name each group and its icon. |
| `lc_sel_save`, `lc_sel_load` | The selected app's name in `/tmp/.launcher_sel`, and back to a catalogue index. The file format is shared, so switching fronts keeps the selection. |
| `lc_verdict(&cat, i, &topo, &v)` | Does the board meet the app's `requires` (PSRAM, heap, keyboard)? `v.unmet` holds the missing bits and `v.body` the sentence for your prompt ("*name* needs PSRAM"). An app that does not fit is warned about, never hidden. |
| `lc_launch_begin`, `lc_launch_commit` | Builds the path and saves the selection; then, after your front released its display and input, hands off to the app and exits. The supervisor relaunches the front when the app ends. |
| `lc_iconcache_miss`, `lc_iconcache_finished`, `lc_iconcache_handoff` | Report an icon you could not find; start `iconcache` once per boot and theme (not without an SD card); learn when it exited so you can repaint; hand the device over when a second task does not fit. |
| `lc_empty_body` | The body of the "no apps" message: how many `.dap` files the scan saw, read and kept. |

The core knows no pixel size and no display. You keep the icon paths: your cells
have your sizes, so resolving an icon name to a file at a size is yours.

## A minimal front

```yaml
# apps/user/launcher_grid/duneos.yaml (excerpt)
name: launcher_grid
launchable: false
capabilities: [display]
sources:
  - ../launcher_core/lc_catalog.c
  - ../launcher_core/lc_session.c
  # ... the display and input sources your front draws with
```

`dbt` puts the core's `include/` directory on the compiler path, so the front
includes `launcher_core.h`. The core must stay free of display, ui and input
translation headers; a test fails the build when one is added.

```c
static lc_catalog_t cat;
static lc_iconcache_t icc;

lc_scan(&cat, &input.topo);
int last = lc_sel_load(&cat);              /* reopen on the app we came back from */

/* the user picks app i: */
lc_verdict_t v;
if (lc_verdict(&cat, i, &input.topo, &v) == 0 &&
    (!v.unmet || ask_run_anyway(v.body))) {
    char path[LM_PATH_LEN];
    if (lc_launch_begin(&cat, i, path, sizeof(path)) == 0) {
        release_display_and_input();
        lc_launch_commit(path);            /* does not return */
    }
}
```

## Choosing the front on a board

A board picks its front through the profile's app lists, the way it picks its
shell. The carousel is named `launcher`; give another front its own name
(`launcher_grid`) and list it instead. The tooling that sizes the boot set names
`launcher` today, so a second front also means teaching `dbt system size` its name.

## What a front must know today

- **Icon sizes.** The SD icon cache and `iconcache` pre-render icons at the
  carousel's slot sizes, derived from the screen height. A front that draws icons
  at other sizes finds no image there until the pre-rendered sizes come from the
  front.
- **Touch.** A touch board gives the front two things. Gesture intents (tap,
  hold, swipes, left-edge back) keep an intent-driven front working with no
  change. A grid front reads pointer samples with `duneos_input_read_ptr()`
  (DOWN, MOVE, UP, CANCEL with x and y in display pixels), hit-tests them
  against its own layout and calls the core by index; it sets
  `touch_gestures_off` so a tap does not also arrive as a `VALIDATE`, and keeps
  the left-edge swipe as its way back. See [Input and intents](sdk/input-intents.md#touch).
- **RAM.** A front's resident size counts against the boot set. Keep the
  catalogue arrays the core defines, index into them instead of copying, and
  check `dbt system size` after adding code.
- **The display belongs to one app at a time.** Release it before
  `lc_launch_commit` and reacquire it when the supervisor relaunches the front.

See [ADR 068](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/068-launcher-core-and-fronts.md) for the decision and its
limits, and [Writing an app](writing-an-app.md) for the manifest.
