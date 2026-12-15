# ADR 057 — libgfx drawing models: BUFFERED, STREAM, BANDED and AUTO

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

`GFX_BAND_BYTES` = 7680. Band height = `7680 / (width * 2)` clamped to `[1, height]`: 16 lines
on 240 px, 12 on 320 px (9 and 15 bands). `gfx_set_band_height()` changes it. The buffer comes
from the app's `malloc`, so from its spawned pool: apps raise `heap_size` by at least
`GFX_BAND_BYTES`. A captured run would take 7.5 KiB of the shared 8 KiB pool; if the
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
