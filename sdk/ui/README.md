# The UI widget toolkit

Widgets for apps: lists, bars, text entry and an on-screen keyboard that look the same on every board.
`libui` (`<duneos/ui.h>`) is the SDK's widget toolkit: a few kilobytes of
allocation-free C that gives every app a consistent, themeable look on top of
[`libgfx`](../display/README.md). It is deliberately **not** LVGL —
a DuneOS app's code lives in a shared 64 KiB IRAM exec pool, and LVGL's `.text`
alone would overflow it. `libui` is linked into the app like any other `sdk/`
source, pulled in through the manifest's `capabilities`/`sources` (see
[Writing an app](../../docs/dev/writing-an-app.md#the-manifest)).

The toolkit is **retained-less**: a widget is a plain struct the caller owns,
and `libui` only draws it and runs its navigation logic. There is no global
state, no per-widget allocation, and no writable statics — so even a captured
run can use it. Each draw call touches only the widget's own rectangle, so
after one full repaint a navigation step can redraw just the affected widget —
cheap even over SPI.

| Widget | Header | What it is for |
| --- | --- | --- |
| list / textview / input | `<duneos/ui.h>` | a scrolling list/menu, a terminal line ring, an editable line |
| `ui_carousel` | `<duneos/ui_carousel.h>` | the launcher's coverflow icon strip, reusable by any picker |
| `ui_action_menu` | `<duneos/ui_action_menu.h>` | a short verb menu opened on `INPUT_INTENT_MENU` |
| `ui_pager` | `<duneos/ui_pager.h>` | a scrollable read-only text view |
| `ui_step` | `<duneos/ui_step.h>` | the next place in a list of your own: it stops at the ends, and starts again after the last one on a board whose one button only says "next" |
| `ui_hexview` | `<duneos/ui_hexview.h>` | a scrollable hexdump of a byte buffer |
| `ui_wave` | `<duneos/ui_wave.h>` | a digital-timing (logic-analyzer) chronogram |
| `ui_text_entry` | `<duneos/ui_text_entry.h>` | portable "ask for a string": line editor or on-screen keyboard |
| `ui_vkbd` | `<duneos/ui_vkbd.h>` | the on-screen keyboard backend behind `ui_text_entry` |

## The context and theme model

### Text scale

On a screen whose short side is 480 px or more the 8 px glyph is too small to read, so the launcher's
statusbar, labels and carousel draw it at an integer scale: `ui_text_scale(ui_short_side(w, h))` is
`max(1, short side / 240)`, capped at 4, and `ui_set_text_scale()` applies it to a `ui_t`
(`ui_glyph_h()` is then the glyph height to lay out with, never a literal 8). The
carousel's focused icon may grow to `64 x scale` px, and `ui_icon_sizes_scaled()` gives
the three slot sizes for a scale. A screen under 480 px on its short side keeps scale 1, whichever way it is held, the 64 px cap
and today's layout exactly.

### `ui_t` — a borrowed gfx context

Everything starts from a `ui_t`, created over an already-open gfx context:

```c
gfx_ctx_t *g  = gfx_open_mode(GFX_MODE_STREAM);
ui_t      *ui = ui_create(g);   /* borrows g; caller still gfx_close()s it */
```

`ui_create()` borrows the context — it does **not** take ownership, so the app
still `gfx_close()`s the gfx itself and `ui_destroy()`s the `ui_t`. It returns
`NULL` on allocation failure or a `NULL` gfx. The toolkit works in either gfx
mode: in `GFX_MODE_BUFFERED` the caller must `ui_flush(ui)` to present a frame;
in `GFX_MODE_STREAM` every call paints immediately and `ui_flush()` is a no-op.
In `GFX_MODE_AUTO` / `GFX_MODE_BANDED` ([ADR 058](../../docs/adr/058-gfx-drawing-models.md))
draw the whole screen inside a `gfx_frame()` callback: libui clips to each band
like any `gfx_*` call and the frame flushes itself (Settings does this).

Two accessors bridge to the layers underneath:

- `ui_gfx(ui)` returns the borrowed `gfx_ctx_t` for widgets that need raw blits
  (`ui_carousel` reaches for it to draw icons).
- `ui_theme(ui)` returns the active `ui_theme_t`; `ui_set_theme(ui, &t)` swaps it.

### The system theme

`ui_create()` starts on the **system theme**: the `theme` pref
(`/data/settings/prefs`, [ADR 054](../../docs/adr/054-persisted-system-preferences.md)),
one of the palettes in `/share/themes.bin`, or `dune` when the pref is absent,
unreadable or names no theme of the file (for instance when `/data` is not mounted).
It is read once per process; `ui_icon_theme()` returns the same name and picks the
icon directory. `ui_set_theme()` still overrides the palette for one app, and
`ui_theme_default()` keeps its navy palette for apps that copy it.

The palettes are not compiled into the apps. `dbt system build` writes them to
`/share/themes.bin` on every image of a board with a display, from
`sdk/ui/include/duneos/ui_themes_table.h`, and an app reads only the record it
needs, with no heap allocation:

- `int ui_theme_count(void)` is the number of themes in the file (0 without a usable file);
- `int ui_theme_def_at(int index, ui_theme_def_t *out)` and
  `int ui_theme_def_find(const char *name, ui_theme_def_t *out)` copy a record
  and return 0, or `-ENOENT` past the end, for an unknown name or without a usable
  file, or `-EINVAL` for a NULL name. `ui_theme_def_t.name` is an inline `char[UI_THEME_NAME_MAX]`.

Adding a theme is one row in `ui_themes_table.h` and a rebuilt image: no app is
rebuilt. Without the file (an app run on an older image) `ui_create()` falls back
to `ui_theme_default()`, `ui_icon_theme()` to `dune`, and Settings lists no theme.

`int ui_theme_save(const char *name)` persists a choice and makes it the process's
theme: `-ENOENT` for a name the file does not list or without a usable file,
`-EINVAL` for a NULL name, otherwise `duneos_pref_set()`'s result (`-ENODEV` without `/data`), with the
theme unchanged on error. It needs FS_WRITE; only Settings calls it. Other apps
pick the new theme at their next start. An app that lists `$SDK/ui/ui.c` must
also list `$SDK/ui/ui_themes.c`, and declare FS_READ (it opens the file).

### The wallpaper

`<duneos/ui_wallpaper.h>` (`$SDK/ui/ui_wallpaper.c`, no libimage needed) holds the
`wallpaper` pref ([ADR 054](../../docs/adr/054-persisted-system-preferences.md) addendum):
a bare file name, `/sd/share/wallpapers/<name>`, ending in `.dr` in any case.

- `ui_wallpaper_name()` / `ui_wallpaper_path(out, outsz)` resolve it once per
  process: `""` / `-ENOENT` when the pref is absent, unreadable, empty or invalid
  (a `/`, a `..`, no `.dr`).
- `ui_wallpaper_save(name)` persists it (`NULL` or `""` clears; needs FS_WRITE):
  `-EINVAL` for an invalid name, otherwise `duneos_pref_set()`'s result, the
  process's value unchanged on error.
- `ui_wallpaper_draw(ui, x, y, w, h)` paints a rectangle of the screen from the
  chosen file, `ui_wallpaper_blit(g, path, sw, sh, rx, ry, rw, rh, bg)` from any
  path. By default it streams one clipped row at a time through a `GFX_ROW_PIECE_PX`
  stack buffer, a wider row in pieces (no `malloc`, no canvas; `lseek` per row, so a cropped image costs no
  extra read, and the picture's size is read once per process), centres an image
  smaller than the screen on `bg` and crops a larger one. A missing, malformed or
  short file fills the rectangle with `bg` and returns a negative errno: the caller
  decides whether to keep trying.
- `ui_wallpaper_cache(ui)` asks once for a buffer of exactly
  `screen width x height x 2` bytes. On success `ui_wallpaper_draw()` decodes the
  file into it at the first draw (and again after `ui_wallpaper_save()`) and every
  later draw copies the rows it repaints from RAM, with no file access; a `.dr`
  larger than the screen, or with a bad header, gives the plain background and one
  negative errno. On `-ENOMEM` (the CardPuter's 6 KiB pool) the draw keeps
  streaming. It never allocates during a draw. `ui_wallpaper_cache_bytes()` says
  which way it runs and `ui_wallpaper_opens()` counts the files opened.
  On a board whose display is not `/dev/fb0` the code is not even built:
  `<duneos/ui_cache_cfg.h>` defines `UI_NO_PIXEL_CACHES` from the generated
  `_board.h` (no `DUNEOS_DISPLAY_DEV`), `ui_icon_cache.c` is then an empty unit,
  and the cache calls in the headers are inline stubs answering "no cache" (the
  CardPuter's sysbin has no flash for dead code). A host build has no `_board.h` and
  keeps the caches, so the suites test them (`test_ui_cache_cfg` covers the stubs).

`ui_carousel_t.bg_fn` (with `bg_ctx`) is an optional hook that paints the carousel's
rectangle in place of the flat `th->bg` fill the draw opens with; left unset
(`ui_carousel_init()` does), nothing changes. The launcher sets `bg_fn` to a function
calling `ui_wallpaper_draw()` and drops it after the first error, and stops calling
`ui_clear()` while a wallpaper is on.

### Showing a picture through the widgets

By default every widget paints opaque. An app with a picture behind its widgets can
let it show through:

- `ui_set_blend(ui, &gfx_blend_ops, backdrop, ctx)` gives libui the blend table
  (`<duneos/gfx.h>`; libui does not link the blend, so an app that never calls this
  carries none of it: add `$SDK/display/gfx_alpha.c`). `backdrop(ui, x, y, w, h, ctx)`
  repaints what lies behind a rectangle just before a bar is laid over it, so a
  repaint of a bar never blends over its previous self; the launcher passes its
  wallpaper draw.
- `ui_set_over(ui, true)` says there is a picture behind. Then `ui_titlebar`,
  `ui_statusbar` and `ui_statusbar_top` lay the theme's `bar_over` colour over it at
  `bar_alpha` (their text and indicators have no box), `ui_label` draws no box and
  puts one pixel of the theme's `shadow` behind its text, and a carousel with
  `bg_fn` repaints its label's rectangle from the picture too. Leave it off with no
  picture and the bars stay opaque.
- `ui_carousel_t.alpha_fn` (with `pixels_fn`) returns the alpha plane of the picture
  `pixels_fn` just returned, so the icon's transparent corners blend over the
  wallpaper (`ui_icon_cache_alpha()` is the cache's answer).
- `ui_blend(ui)` and `ui_over(ui)` say whether this works right now. Both need pixels
  to read (`gfx_can_blend()`): on a STREAM context they answer NULL and false and
  every call keeps its opaque form, a carousel's streamed icon lays its transparent
  pixels over the theme `bg`.

The theme's three roles come from the record in `/share/themes.bin` (the table in `ui_themes_table.h`): `bar` (a grey,
chosen per theme so the bar reads against the text colour), `bar_pct` (how opaque it
lays over the picture, 70 on dark themes and 75 on light ones) and `shadow`.
`ui_theme_from_def()` turns them into `bar_over`, `bar_alpha` (0..15) and `shadow`;
`ui_theme_default()` is opaque.

Lay out responsively rather than hardcoding pixels — a CardPuter panel is
240×135, a T-Embed 320×170 (ADR 024). `ui_screen_w()`/`ui_screen_h()` give the
panel size and `ui_pct_w(ui, 50)`/`ui_pct_h()` a fraction of it, so one `.dap`
lays out on any board.

### The theme palette

`ui_theme_t` is twelve fields (the last three are the roles over a picture, below); `ui_theme_default()` returns a dark theme you can
copy and tweak before `ui_set_theme()`. The defaults:

| Field | Role | Default `GFX_RGB(r,g,b)` |
| --- | --- | --- |
| `bg` | screen background | `(8, 10, 16)` |
| `fg` | default text | `(220, 224, 232)` |
| `accent` | selection / highlight fill | `(36, 92, 200)` |
| `accent_fg` | text drawn on `accent` | `(255, 255, 255)` |
| `bar_bg` | title / status bar fill | `(20, 24, 40)` |
| `bar_fg` | title / status bar text | `(255, 255, 255)` |
| `panel_bg` | `ui_panel` fill | `(14, 16, 26)` |
| `border` | panel / divider lines | `(64, 72, 96)` |
| `pad` | inner padding (px) | `3` |
| `bar_over` | bar fill over a wallpaper | `(20, 24, 40)` |
| `bar_alpha` | its opacity, `0`..`GFX_ALPHA_MAX` | `15` (opaque) |
| `shadow` | behind a text with no box | `(0, 0, 0)` |

A selected list row, the cursor block in an input line, and the WiFi bars in the
status bar all draw in `accent`; bars use `bar_bg`/`bar_fg`. Restyle the whole
app by editing these eight colours in one place.

## Primitives

Below the widgets sit the drawing primitives, all clipped to their own rect:

- `ui_clear(ui)` — fill the screen with `theme.bg`.
- `ui_panel(ui, x, y, w, h, border)` — a `panel_bg` rectangle, optional 1 px
  border.
- `ui_label(ui, x, y, w, s, align, fg, bg)` — one line, aligned within
  `[x, x+w)`, truncated to fit (never wraps).
- `ui_titlebar(ui, title)` / `ui_statusbar(ui, hint)` — a full-width bar at the
  top (centred title) and bottom (left-aligned hint). The hint is cut at the
  screen width, so a keyboard hint that is longer than `ui_hint_cols(width,
  ui_theme(ui)->pad)` columns (29 on a 240 px panel) picks a shorter wording with
  `ui_hint_fit()` (`<duneos/ui_hint.h>`).
- `ui_message(ui, title, body)` — clear the screen and centre a title plus a
  `\n`-split body; the idiom for "Loading…" / error / empty-state screens.
- `ui_spans(ui, x, y, w, spans, n, bg)` — a row of colour-coded text runs, e.g.
  an I2C decode with the address, data and ACK/NACK in different colours.

Text is the built-in 8×8 gfx font; `GLYPH_W`/`GLYPH_H` are 8, which is why row
heights and widths below are quoted in multiples of 8.

## Intent-driven navigation

The toolkit is portable because widgets dispatch on **intents**, not raw key
codes. A board declares what its hardware can express, and `libinput`
translates events into a small fixed vocabulary — `PREV`/`NEXT`,
`ALT_PREV`/`ALT_NEXT`, `VALIDATE`, `BACK`, `TEXT`, `ERASE`, `MENU`. See
[input & intents](../input/README.md) for the full model and
[ADR 042](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/042-input-intents-in-the-sdk.md).

Every navigable widget has a `*_intent()` entry point taking a
`const duneos_intent_t *`, so one `.dap` drives a CardPuter keyboard and a
T-Embed rotary wheel alike:

```c
switch (ui_list_intent(&list, &it)) {
case UI_LIST_SELECT: run(items[list.sel]); break;
case UI_LIST_MOVED:  ui_list_draw(ui, &list); break;
case UI_LIST_CANCEL: /* up a level */        break;
default: break;
}
```

Each widget maps the vocabulary to its own geometry: a list has one axis, so it
moves on either pair; `ui_wave` zooms on the primary pair and pans on `ALT_*`;
an input line moves the cursor. Key-code entry points (`ui_list_key()`, …) still
exist and take `KEY_*` from `<duneos/input_ioctl.h>` — the intent variant simply
names the gesture rather than the hardware, and delegates to the key path so the
two cannot diverge.

> **Warning: Intent translation state must not be a file-scope static in a captured run**
> The `duneos_input_state_t` you feed to `libinput` is caller-owned. In a
> **captured** run, which only the QEMU payload makes,
> file-scope `static` BSS lives in the app's heap pool, outside the shell
> slot's bounds, and the kernel's `read()` pointer validation rejects it. A
> spawned app has its own slot and its statics are inside it. Keeping the
> state on the stack or in a struct the app already owns works in both modes.

## The core widgets (`ui.h`)

### `ui_list_t` — list / menu

A scrolling, selectable list of borrowed label pointers. `ui_list_init()` sets
geometry and a 13 px row height (override `row_h` after init);
`ui_list_set_items()` points it at `const char *const *`; `ui_list_draw()`
paints the visible window with the selected row in `accent`. `ui_list_key()` /
`ui_list_intent()` return `UI_LIST_MOVED`, `UI_LIST_SELECT`, `UI_LIST_CANCEL`
or `UI_LIST_NONE`. Up/Down **wrap** around the ends.

### `ui_textview_t` — terminal line ring

A push-as-you-go scrolling text area: the caller owns a flat
`max_lines × stride` buffer, `ui_textview_push()` appends a line (overwriting the
oldest when full), and `ui_textview_draw()` shows the newest lines that fit. Use
it for live log/output panes.

### `ui_input_t` — editable line

A single editable line with a prompt and a block cursor over caller-owned
storage. `ui_input_key()` handles printable insert, Backspace/Delete,
Left/Right cursor moves, Enter (`UI_INPUT_SUBMIT`) and Esc; the view scrolls to
keep the cursor visible. `ui_input_intent()` maps `TEXT` to insertion and
`ERASE` to backspace. Prefer `ui_text_entry` (below) when the board might lack a
keyboard.

## The optional widget modules

Each lives in its own translation unit(s); an app that does not list the source
in its manifest pays zero bytes for it.

### `ui_carousel` — coverflow picker

A horizontal icon carousel: the focused item is drawn large and centred with its
label, and up to two neighbours on each side are drawn in smaller slots — the
launcher's coverflow look. **The launcher's coverflow *is* `ui_carousel`.**
Icons are fetched lazily through an `icon_fn(idx, size, ctx)` callback returning
the `.dr` path of item `idx` at exactly `size` px (or `NULL` → a tinted
placeholder with the label's initial), so the widget stores no per-item paths.
The widget never resizes a picture: it blits the file 1:1, so every slot size is
pre-rendered. The three slot sizes derive from the widget height with
`ui_icon_sizes()`, the rule `dbt` applies to the panel to know which sizes to
render. `ui_icon_path(icon_name, size, out, outsz, &missed)` resolves an app's
icon in the active theme (`ui_icon_theme()`): `/sd/share/icons/<theme>/<size>/`,
then flash, then the generic `application` icon; `missed` reports that only the
generic one answered, so the caller can ask `iconcache` to render the image.
`ui_icon_path_packed(&entry, ..., has_pack, &missed)` asks the theme's icon pack
(`<duneos/icon_pack.h>`, `libicon_pack.c`) first and returns a pack reference
(`<pack path>#<size>:<name>`) in place of a path; the app sets `blit_fn` of the
carousel to `icon_pack_blit` (`libicon_pack_blit.c`) to draw it and calls
`icon_pack_end()` after a draw, which closes the one pack a redraw opens. An app
that does neither (drview) links no pack code.
`ui_icon_path_cached(&entry, ...)` does the same and remembers, in one byte per
(item, size), which candidate answered, so a repaint formats the path instead of
probing the card (on the T-Embed the SD shares the display's SPI bus); reset the byte to
`UI_ICON_UNRESOLVED` when the cache may have changed. An
optional `badge_fn` marks the focused item with a warning glyph.

This module pulls in `libimage`, so add **both** `$SDK/ui/ui_carousel.c` and
`$SDK/image/libimage.c` to the app's `sources`.

Two optional pieces make a repaint cheap (ADR 054 and 058 addenda):

- `pixels_fn(idx, size, path, ctx)` returns the `size` x `size` pixels of an icon the
  app keeps in RAM, or `NULL` for "no usable picture": the placeholder is drawn and the widget never opens a file once a `pixels_fn` is set. `$SDK/ui/ui_icon_cache.c`
  (`<duneos/ui_icon_cache.h>`) is such a store: `ui_icon_cache_new(sizes, n, per_size)`
  reserves every slot with one `malloc` (the launcher: `LM_MAX_APPS` + `APPMETA_CAT_COUNT` = 40 slots for each of
  the 64, 40 and 32 px classes, 537,600 B of pixels), `ui_icon_cache_get()` decodes a
  file once and evicts the least recently used slot of a full size class, an item is a
  number the app owns, and the theme is part of the key (another theme drops
  everything). A missing or wrong-sized file is never kept as present, but the answer "unusable" is kept, so it is asked once and not at every repaint. Call
  `ui_icon_cache_reset()` wherever `ui_icon_path_cached()`'s bytes are reset. An app
  that sets no `pixels_fn` (drview) links none of it.
- `ui_carousel_redraw()` repaints only the icon band, the label and what lies under
  them after a selection move, and `ui_carousel_dirty(c, w, h, bar_h, kind, out)`
  returns the rectangles to present for a move (band, label, bottom bar), a screen
  change (the widget and both bars) or a status-bar poll (the top bar). Present each
  with `ui_flush_rect()`; on `/dev/fb0` that is one `FB_FLUSH_RECT` instead of the
  108,800 B `FB_FLUSH`.

### `ui_action_menu` — verbs on `MENU`

A short list of verbs an app offers when the user presses `INPUT_INTENT_MENU`
(a long-press on the T-Embed knob; a keyboard board never yields `MENU`, so its
letter shortcuts stay untouched). It is how a board with no keyboard reaches
what a keyboard does with a letter shortcut. Split into a pure state machine
(`ui_action_menu.c`, host-tested) and a renderer (`ui_action_menu_draw.c`).
Results are encoded in the return value: a non-negative value is the chosen
item's `id`; the negatives are `UI_ACTION_MENU_NONE`, `_MOVED`, `_CANCEL`.
Selection is **clamped**, not wrapping — a wheel flick overshooting the first
item would otherwise pick the wrong action.

### `ui_pager` — read-only text

A scrollable, read-only view of a borrowed char buffer, rendered line by line
with long lines clipped (not wrapped). The `files` app uses it as its text file
viewer. Distinct from `ui_textview`: the pager views an existing buffer with a
scroll offset, the textview is a push-as-you-go ring.

### `ui_hexview` — hexdump

A scrollable `OFFSET  HH HH …  |ascii|` dump of a borrowed byte buffer;
bytes-per-row adapts to the widget width. `files` uses it as its binary viewer
alongside the pager.

### `ui_wave` — logic chronogram

Renders N channels as square waves on a shared time axis from a transition
stream — each `ui_wave_sample_t` is a `{t_us, levels}` bitmask, the same shape a
logic capture or VCD produces (buffers can be cast across). Pan and zoom along
time; apps overlay their own protocol decode aligned via `ui_wave_time_x()`.
Generic to any digital signals (I2C, SPI, UART, GPIO).

### `ui_gauge` — live readouts

Three small widgets for a value that changes many times a second. Each draws
only inside the rectangle you give it, in scale-1 text and in the theme's
colours, so an app repaints one row with `ui_flush_rect()` instead of the screen.
Link `$SDK/ui/ui_gauge.c` and `#include <duneos/ui_gauge.h>`.

| Widget | Draws |
| --- | --- |
| `ui_value_row(ui, &r, label, value, unit)` | the label on the left, `value unit` right-aligned (`unit` may be `NULL`) |
| `ui_signed_bar(ui, &r, v, vmax)` | a bar from the middle of `r`: right for `v > 0`, left for `v < 0`, half the width at `\|v\| = vmax`; larger values are clamped |
| `ui_tilt_indicator(ui, &r, deg)` | a line from the bottom centre of `r`, tilted `deg` degrees to the right (negative to the left, clamped to ±90), over a vertical reference mark |

```c
ui_rect_t row  = { 0, 40, 200, 8 };
ui_rect_t bar  = { 0, 50, 200, 10 };
ui_rect_t tilt = { 210, 40, 41, 21 };

char v[16];
snprintf(v, sizeof v, "%.1f", tilt_deg);
ui_value_row(ui, &row, "Tilt", v, "deg");
ui_signed_bar(ui, &bar, out_left, 1.0f);
ui_tilt_indicator(ui, &tilt, tilt_deg);
ui_flush_rect(ui, &row);
```

The placement is also available without drawing: `ui_gauge_bar_extent()` gives
the filled `x` and `width` of a bar, `ui_gauge_tilt_points()` the two ends of the
tilt line; both always lie inside the rectangle.

### `ui_text_entry` + `ui_vkbd` — portable string entry

`ui_text_entry` is the portable way to ask for a string. It resolves at runtime:
on a board with a full keyboard it is the `ui_input_t` line editor; on a board
without one it is the on-screen keyboard (`ui_vkbd`). Pass
`have_keyboard` from `duneos_input_has_keyboard()` — the board's answer, not a
compile-time guess — and a `ui_vkbd_backend()` (or `NULL` to force the line
editor everywhere).

`ui_vkbd` is itself driven by only `PREV`/`NEXT`/`VALIDATE`/`BACK` (plus
`ALT_*` to jump rows), which is what makes `INPUT_INTENT_TEXT` reachable on a
knob-only board: any board that can navigate a list can type. It is reached
**only** through the backend pointer the app passes in — there is no weak
reference and no registry — so an app that never asks for the keyboard does not
link it.

To start from existing text rather than an empty string, call
`ui_text_entry_prefill(&te, s)` right after `ui_text_entry_init()`. It copies `s`
into the caller's buffer (cut at `cap - 1`, so it can never overflow), puts the
cursor after it, and works the same on the line editor and the on-screen
keyboard; `s` may be `NULL` or the buffer itself. `ui_vkbd_prefill()` is the same
for a bare `ui_vkbd_t`. Callers that do not prefill behave exactly as before, and
the SDK is compiled into each app, so this changes no ABI. The `edit` app uses it
to edit one line at a time on a board with no keyboard.

## The system status bar

`ui_statusbar_top(ui, title)` draws a system bar at the top: an optional app
title on the left, the wall clock in the middle, and on the right the **ambient
indicators** — WiFi signal, battery and modifier locks. When the indicators
reach the middle (four modifier locks on a narrow panel), the clock moves to
their left. It reads each signal from its
well-known tmpfs path published by another component (ADR 027) and renders only
the slots whose producer is present: no WiFi glyph until WiFi runs, no clock
until the realtime clock is set. Nothing here owns or polls a device — the
producers do. It is drawn opt-in by the foreground app in place of
`ui_titlebar`; games omit it to keep the whole panel. Requires linking
`$SDK/ui/ui_statusbar.c`.

Pair it with `ui_statusbar_top_poll(ui, title)` on the app's idle tick: it
repaints only when an indicator changed, and it is necessary because one-shot
modifier locks arm on key **release** without emitting an input event, so
event-driven repaints alone cannot track the lock indicator.

## Putting it together

The launcher's main loop shows the full shape — a coverflow carousel between two
bars, intents driving navigation, and the status bar polled on an idle wake:

```c
ui_t *ui = ui_create(gfx);
int bar_h = 8 + 2 * ui_theme(ui)->pad;

ui_carousel_t car;
ui_carousel_init(&car, 0, bar_h, ui_screen_w(ui), ui_screen_h(ui) - 2 * bar_h);
ui_carousel_set_items(&car, labels, n, icon_fn, ctx);

ui_statusbar_top(ui, "Launcher");       /* ambient indicators + title */
ui_carousel_draw(ui, &car);
ui_statusbar(ui, "Turn: browse   Press: run");
ui_flush(ui);

for (;;) {
    /* block on input, waking ~150 ms to refresh the modifier indicator */
    if (/* select() timed out */) { ui_statusbar_top_poll(ui, "Launcher"); continue; }

    duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
    int m = duneos_input_read(&in, it, INPUT_INTENT_BATCH_MAX);
    bool moved = false;
    for (int i = 0; i < m; i++) {           /* drain the batch, repaint once */
        switch (ui_carousel_intent(&car, &it[i])) {
        case UI_CAROUSEL_MOVED:  moved = true;      break;
        case UI_CAROUSEL_SELECT: launch(labels[car.sel]); break;
        default: break;
        }
    }
    if (moved) ui_carousel_draw(ui, &car);
    else       ui_statusbar_top_poll(ui, "Launcher");
}
```

> **Tip: Drain the whole intent batch before repainting**
> A fast wheel spin yields several intents in one `duneos_input_read()`. Walk
> the batch, apply each, and redraw once — one repaint per notch over SPI lags
> behind the knob.

## See also

- [The SDK](../../docs/dev/the-sdk.md) — the libraries overview and `libgfx`/`libinput`.
- [Input & intents](../input/README.md) — the portable input vocabulary the
  widgets dispatch on.
- [Writing an app](../../docs/dev/writing-an-app.md) — manifest `capabilities`/`sources`,
  captured vs spawned mode.
