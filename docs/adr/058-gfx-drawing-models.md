# ADR 058 — libgfx drawing models: BUFFERED, STREAM, BANDED and AUTO

Status: Proposed 2026-12-15 (GFX-AUTO-01, [spec](../../specs/SPEC-gfx-auto-01-banded-draw.md)). Accepted once the board runs pass.

## Context

libgfx had two models. BUFFERED costs `w*h*2` bytes in the app (63 KiB at 240x135, 106 KiB at
320x170), which a no-PSRAM CardPuter cannot give each app. STREAM costs nothing but every
primitive reaches the panel at once, so a full redraw (clear, then widgets) is visible
piece by piece. On a PSRAM board `/dev/fb0` already holds the frame in the kernel, and a
userspace copy would add 106 KiB for nothing.

## Decision

Four modes. `BUFFERED = 0` and `STREAM = 1` are unchanged.

- **BANDED**: the app draws a whole frame from a callback (`gfx_frame`). The library runs it
  once per horizontal band; every `gfx_*` primitive is clipped to the band and drawn into one
  band buffer, which goes to the panel in a single `disp_write_area`. A `gfx_*` call outside a
  frame behaves exactly as STREAM, so unmigrated code keeps working.
- **AUTO**: resolves at open. `/dev/fb0` answers `FB_GET_INFO`: the kernel framebuffer, no
  userspace buffer, the frame becomes visible at one `FB_FLUSH`. Otherwise BANDED.
  `gfx_effective_mode()` reports the result (`BUFFERED` for the fb0 case, `BANDED`, or `STREAM`).
- `gfx_frame_region(x, y, w, h, ...)` is the dirty-rectangle form: only the bands intersecting
  the rectangle run, nothing outside it is written, and fb0 ends in one `FB_FLUSH_RECT`.

### Band size and placement

`GFX_BAND_BYTES` = 3840. Band height = `3840 / (width * 2)` clamped to `[1, height]`: 8 lines
on 240 px, 6 on 320 px (17 and 29 bands). A band only exists where `/dev/fb0` is absent, which
is every board without PSRAM, so one value serves; the first board run measured 7680 B (16
lines) leaving settings 1164 B under its free-RAM floor and the arena at 2 KB. `gfx_set_band_height()` changes it. The buffer comes
from the app's `malloc`, so from its spawned pool: apps size `heap_size` to
measured need plus `GFX_BAND_BYTES`. A captured run would take 3.75 KiB of the shared 8 KiB pool; if the
allocation fails the context is still returned, in STREAM, and `gfx_frame` calls the callback
once and draws as before.

DMA-capable memory is not required: `libst7789` copies each row through a stack line before
the SPI transfer, so the band buffer is never read by DMA. Revisit if a zero-copy panel path is
added (no export is created for it).

### Callback contract

The callback draws the whole frame, repaints every pixel (start with `gfx_fill`; the band
buffer is not cleared between bands), and is repeatable: it runs up to 9 times per frame. State
updates, file reads and other I/O stay outside it. This is why the launcher, whose wallpaper
streams from SD one row at a time (SETTINGS-08, `test_wallpaper_streamed.py`), stays STREAM.

## Apps

Migrated to AUTO, `heap_size` raised by 8 KiB: settings, radar, snake (through
`game_open_mode`; the snake now repaints one frame per tick). Kept as they are:

| App | Mode | Reason |
| --- | --- | --- |
| launcher | STREAM | wallpaper streamed from SD per row; a band callback would re-read it 9 times |
| tetris | STREAM + canvas | its well is already composed in an offscreen canvas (ADR 028) |
| wifi, wifiscan, g_shell, gfx_demo, splash, files, drview, waves, i2cscope, tone, audio_player, ir_*, nfc_read, subghz_*, tvbgone, test_requires_psram | STREAM | not migrated before board numbers exist (frame time, free RAM) |

## Consequences

- No kernel, ABI or export change; the code is compiled into each app.
- Per-frame cost is one SPI write per band instead of one per primitive row. On fb0 the
  per-row `FB_SET_POS` + `write` cost remains, so gains there may be nil.
- A band callback adds no large stack local: a clip rectangle and the existing 640 B row buffer.

## Addendum — TEMBED-UI-02: `gfx_region`, presenting only what was repainted

`gfx_region(ctx, x, y, w, h)` is the entry point the earlier addendum named and that did not exist. After a partial repaint of a STREAM or AUTO context on `/dev/fb0` it issues one `FB_FLUSH_RECT` for the rectangle, clipped to the screen; on a libdisp context it does nothing (STREAM draws already went out); a BUFFERED context on `/dev/fb0` sends only the rows of the rectangle from its back-buffer (one `SET_POS` + `write` per row) and then the one `FB_FLUSH_RECT`, not the 108,800 B of the whole screen (on libdisp it falls back to the full `gfx_flush()`). The launcher uses this: on a board with the pixel caches it opens BUFFERED (falling back to STREAM if the pool refuses the buffer), because streaming each primitive to fb0 costs one `SET_POS` + `write` per row drawn, hundreds per selection move, where composing in RAM costs one per row presented. `ui_flush_rect()` is its `libui` wrapper.

The launcher uses it for every navigation: a selection move repaints and presents the icon band, the label strip and the bottom bar (`ui_carousel_redraw()`, `ui_carousel_dirty()`); a screen change presents the carousel and both bars; a status-bar poll presents the top bar only (before, that repaint never reached the panel on fb0 until the next move). No navigation path calls `gfx_flush()`. "One flush per update" stands: it is now one flush per rectangle of the update. On fb0 a STREAM write is still `FB_SET_POS` + `write` per row, so the gain is fewer rows and no card access, not a cheaper row.

## Addendum — TEMBED-UI-01: STREAM on fb0 still needs one flush per update

On a `/dev/fb0` board a STREAM context draws into the kernel framebuffer (`fb_write` is a
memcpy) and the panel changes only at `FB_FLUSH`, which `gfx_flush()` issues. `tone`, `nfc_read`,
`ir_read`, `ir_remote`, `tvbgone` and `subghz_scan` never called it: the CardPuter (no fb0, draws
reach the panel at once) hid it, the T-Embed showed the launcher's last image.

Decision: the contract does not change. A STREAM app flushes once per finished update, and
`gfx.h`/`ui.h` now say so instead of "gfx_flush is a no-op". Making `gfx_frame` or every primitive
flush on fb0 was rejected: a full-screen push is 108 KB of SPI, so a per-primitive flush costs far
more than the one the app can place at the end of its update, and a hidden flush on `gfx_frame`
would only move the divergence to apps that do not use it. The guard is a test instead:
`test_gfx_apps_flush.py` fails any app that opens libgfx and never calls `gfx_flush`, `ui_flush`,
`gfx_frame`, `gfx_frame_region` or `gfx_region`.

## Addendum — blending needs something under the pixel (UI-ALPHA-01)

The launcher's wallpaper, icons and bars needed a way to mix a colour with what is on the
screen. Which drawing models can do it follows from one fact: a blend reads the
destination.

| Model | Under the pixel | `gfx_can_blend()` |
| --- | --- | --- |
| BUFFERED, a canvas | the back-buffer | yes |
| BANDED, inside a `gfx_frame()` callback | the band buffer | yes |
| STREAM | nothing: the panel cannot be read back | no |
| AUTO on `/dev/fb0` | the kernel's buffer, not mapped into the app | no |

`gfx_blit_alpha`, `gfx_rect_alpha` and `gfx_text_over` (`sdk/display/gfx_alpha.c`, not in
`gfx.c`, so an app that never blends carries none of it) blend where they can and fall
back to an opaque form where they cannot: the image laid over a colour the caller names,
a solid rectangle, a glyph cell with a background. Alpha is 4 bits, the maths is one
multiply per pixel on red+blue and green together (`<duneos/gfx_blend.h>`). It stays
within two levels of a channel's 32 of the exact mix, checked against every pair of
sampled levels.

`.dr` format 1 stores the alpha beside the pixels, row by row, so a streamed read stays one
read per row. 4 bits and not 1 because the icons' edges are anti-aliased (a 1-bit mask
turns the rounded corners into a stair) for a plane a quarter the size of the pixels
where 1 bit would be an eighth. A reader that knows only format 0 refuses a format 1 file;
format 0 files read as before.

The launcher keeps its modes: BUFFERED where the pixel caches are built (the T-Embed), STREAM
elsewhere. Moving the CardPuter launcher to BANDED would let it blend too, but its wallpaper
would then have to be repainted for each band, which this change does not take on.

## Addendum, PORT-P4-03: a row piece instead of a widest screen

`GFX_MAX_ROW_PX` (320, "the widest row any board supports") no longer exists. The per-row stack buffers of `gfx_rect`, `blit_alpha`, `ui_wallpaper`, `splash` and `gfx_demo` are `GFX_ROW_PIECE_PX` pixels, a fixed piece, and a row wider than that is drawn in pieces, so a STREAM draw covers every column of an 800 px `/dev/fb0` and no stack buffer grows with the screen. See [074](074-mipi-dsi-framebuffer-and-wide-screens.md).
