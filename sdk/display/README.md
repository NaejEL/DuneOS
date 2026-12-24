# Graphics and display

Draws text, shapes and images on the board's screen.
Everything an app draws goes through the DuneOS display stack. This
page is the reference for that stack: the three layers (`libgfx` →
`libdisp` → `libst7789`), how to open the display and which memory trade-off
that commits you to, the drawing primitives, how you find the device node
without hard-coding it, and the `.dr` image format. For the SDK as a whole, see
[The SDK](../../docs/dev/the-sdk.md); for where the display chip sits in the system, see
[Architecture](../../docs/dev/architecture.md).

The display is RGB565, host byte order (little-endian on ESP32). Pack a colour
with `GFX_RGB(r, g, b)` and you never touch the wire format yourself.

## The stack

An app includes exactly one of these headers depending on how much it wants the
SDK to do for it:

```mermaid
block-beta
  columns 1
  app["Your app — #include <duneos/gfx.h>"]
  gfx["libgfx — gfx.c · drawing primitives + back-buffer/stream, picks a backend"]
  block:mid
    columns 2
    fb["Tier B: /dev/fb0 — kernel PSRAM framebuffer (drv_fb_st7789)"]
    disp["Tier A: libdisp — disp.h · chip-agnostic vtable (duneos_disp_ops)"]
  end
  chip["libst7789 — talks SPI + GPIO through /dev/spidev<B>.<C>, /dev/gpiochip0"]
  style app fill:#1e88e533,stroke:#1e88e5,stroke-width:2px
  style gfx fill:#43a04733,stroke:#43a047,stroke-width:2px
  style fb fill:#e0a80033,stroke:#e0a800,stroke-width:2px
  style disp fill:#e0a80033,stroke:#e0a800,stroke-width:2px
  style chip fill:#7e57c133,stroke:#7e57c1,stroke-width:2px
```

- **`libgfx`** (`<duneos/gfx.h>`) is the drawing API almost every app wants:
  primitives, colours, a back-buffer. At open time it probes the two backends
  in order and picks whichever the board offers. An app built for a board
  compiles only that board's backend (the generated `<duneos/board.h>` names
  it), so the other costs it no code.
- **`libdisp`** (`<duneos/disp.h>`) is the chip-agnostic front-end below
  `libgfx`. It is a vtable (`open`/`width`/`height`/`write_area`/`close`, and
  an optional `fill_area` that paints one colour over a rectangle in a single
  window) dispatched through the `duneos_disp_ops` symbol. `libdisp.c` never
  changes as chips are added — a new panel is a new `lib<chip>.c` that defines
  that symbol. Reach for it directly only when a `libgfx` back-buffer is too
  expensive and you want to push single rows yourself (see `apps/user/g_shell`,
  ~3 KiB total).
- **`libst7789`** (`<duneos/st7789.h>`, but you never include it) is the
  concrete ST7789 backend. Pure-C userspace: it speaks SPI and GPIO through the
  kernel's `/dev/spidev<B>.<C>` and `/dev/gpiochip0` ioctl interfaces, with no ESP-IDF
  or FreeRTOS dependency, and pulls every pin and timing from
  `<duneos/board.h>`. The driver boundary here is deliberate — a display chip
  on an SPI bus is userspace (see [Adding a driver](../../docs/dev/adding-a-driver.md) and
  [ADR 009](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/009-driver-boundary.md)).
  The init sequence, window and RGB565 byte-swap are not its own: they come
  from the shared `lib/st7789/` unit (ADR 043), the same one the kernel's
  `/dev/fb0` driver uses, and the `display` capability compiles it in.

The two backends are mutually exclusive per board. A **PSRAM** board gives the
panel to the kernel (`/dev/fb0`, Tier B); a **no-PSRAM** board drives it from
userspace (`libst7789` on a raw SPI bus, Tier A). `libgfx` hides the choice —
apps on a PSRAM board should not link `libst7789` at all.

## Opening the display

```c
gfx_ctx_t *gfx_open(void);                   /* == gfx_open_mode(GFX_MODE_BUFFERED) */
gfx_ctx_t *gfx_open_mode(gfx_mode_t mode);   /* BUFFERED | STREAM | BANDED | AUTO */
```

`gfx_open_mode()` is an inline wrapper: a constant `GFX_MODE_STREAM` links only the
streaming open, with none of the back-buffer and band set-up, so a streaming app is
that much smaller. A mode known only at run time links all of them
(`gfx_open_moded()` takes any mode directly).

On a board whose panel sits on a raw SPI bus (no `/dev/fb0`), the library holds the
panel's data/command, reset and backlight pins as one exclusive GPIO line request, so
only one app can have the display open at a time: a second `gfx_open()` fails with
`EBUSY` until the first closes. On such a board a display app cannot be started from
`g_shell`, which keeps the panel open; start it from a shell that does not use the display (`usb_shell`, `uart_shell`).

Both return `NULL` if no display is available. On failure, `gfx_last_error()`
returns a numeric step code (1–6) identifying which stage broke — apps commonly
fold it into a distinct `duneos_exit()` code so a boot failure names itself
without kernel logs:

```c
gfx_ctx_t *ctx = gfx_open_mode(GFX_MODE_STREAM);
if (!ctx) { duneos_exit(10 + gfx_last_error()); return; }
```

The mode is the one real decision, and it is about DRAM, not features:

**BUFFERED (default)**


All drawing lands in a userspace RGB565 back-buffer; `gfx_flush()` pushes
the whole frame in one shot, decoupling draw speed from SPI bandwidth. Best
for animation and per-pixel work — every change is cheap until the flush.

**Cost:** `width × height × 2` bytes on the app's heap — 63 KiB at
240×135, ~150 KiB at 320×240. The app's `duneos.yaml` must declare a
`heap_size:` at least that large plus ~16 KiB of slack.

**STREAM**


No back-buffer; each draw call writes straight to the display through
`libdisp`, and `gfx_flush()` is a no-op (except on `/dev/fb0`, where it
still triggers the SPI push). Memory cost is a single row buffer on the
stack inside each call — a few hundred bytes of library state.

The catch: `gfx_pixel()` becomes one SPI transaction per pixel. Prefer the
batched calls (`gfx_rect`, `gfx_text`, `gfx_blit`, `gfx_fill`), which
compose a row and write it once.

**BANDED**


The app draws a whole frame inside a callback; the library calls it once per
horizontal band and pushes each band to the panel in one write, so no partial
frame is ever visible. Outside `gfx_frame()` a BANDED context behaves as STREAM.

**Cost:** `GFX_BAND_BYTES` (3840 B) from the app's heap: 8 lines on 240 px,
6 on 320 px. Size `heap_size:` to cover it. If the allocation
fails the context falls back to STREAM and the frame still draws.

**AUTO**


The library chooses: the kernel framebuffer when `/dev/fb0` opens (no
userspace buffer, the frame appears at one flush), otherwise BANDED.
`gfx_effective_mode()` returns what it got (`BUFFERED` on fb0).

```c
typedef void (*gfx_frame_fn)(gfx_ctx_t *ctx, void *user);
void gfx_frame(gfx_ctx_t *ctx, gfx_frame_fn fn, void *user);
void gfx_frame_region(gfx_ctx_t *ctx, int x, int y, int w, int h,
                      gfx_frame_fn fn, void *user);   /* dirty rectangle */
int  gfx_set_band_height(gfx_ctx_t *ctx, int lines);  /* 0 / -errno */
gfx_mode_t gfx_effective_mode(const gfx_ctx_t *ctx);
uint32_t   gfx_first_frame_us(const gfx_ctx_t *ctx);
int        gfx_describe(const gfx_ctx_t *ctx, char *buf, size_t n);
```

`gfx_describe()` writes one diagnostic line (mode actually chosen, band lines, buffer
bytes, first full-frame time) for the app to hand to `dlog` once at start.

The callback must repaint every pixel (start with `gfx_fill`) and be repeatable:
it runs up to 17 times per frame on a 240x135 panel, so keep state updates and
I/O (SD reads, wallpapers) outside it. `gfx_frame()` on BUFFERED or STREAM calls
it once, then flushes. RAM cost of a BANDED frame: 3.75 KiB
(240 px: 8 lines, 320 px: 6 lines). AUTO resolves to BANDED
on the CardPuter; on the T-Embed it uses the kernel framebuffer and allocates
nothing. Settings, radar and snake use AUTO; the
launcher stays STREAM on the CardPuter (its wallpaper streams from SD per row, so
nothing there can be blended) and composes in a back-buffer on the T-Embed; the
other apps stay STREAM until board numbers exist. Rationale and the app list: [ADR 058](../../docs/adr/058-gfx-drawing-models.md).

> **Note: Why low-RAM apps use STREAM**
> STREAM mode exists so the graphical launcher and several gfx
> apps can coexist on the CardPuter's ~320 KiB of DRAM, where a 63 KiB
> back-buffer per app does not fit. It is also the right default for an
> app with no `heap_size`, which shares one small fixed pool when it is free and
> the kernel heap otherwise — see
> [Captured vs spawned](../../docs/dev/the-sdk.md#captured-vs-spawned). An app that wants
> BUFFERED should declare `heap_size:` for a pool of its own. A *captured* run
> (the QEMU payload only) is bounded by that fixed pool.

## Primitives

All primitives are mode-transparent: the same call draws into the back-buffer
(BUFFERED) or straight to the panel (STREAM). Coordinates are clipped to the
display bounds; out-of-bounds writes are silently dropped.

| Call | Does |
| --- | --- |
| `gfx_get_info(ctx, &w, &h)` | read the panel dimensions in pixels |
| `gfx_fill(ctx, colour)` | fill the whole surface with one colour |
| `gfx_pixel(ctx, x, y, colour)` | set one pixel (slow in STREAM) |
| `gfx_rect(ctx, x, y, w, h, colour)` | filled rectangle |
| `gfx_text(ctx, x, y, s, fg, bg)` | NUL-terminated string, built-in 8×8 font |
| `gfx_blit(ctx, x, y, w, h, pixels)` | copy a `w×h` RGB565 buffer onto the surface |
| `gfx_flush(ctx)` | push the back-buffer to the panel (BUFFERED); no-op in STREAM |

A few behaviours worth knowing:

- **There is no line primitive.** `libgfx` draws rectangles, text, pixels and
  blits — nothing else. Compose shapes from `gfx_rect`, or plot points, or
  build a row and `gfx_blit` it.
- **`gfx_text`** sends up to four glyphs of a row as one rectangle (one window command and SPI write per run on a panel, not per glyph) and keeps a 512 B run buffer on the stack. It uses the built-in `font8x8_basic` glyphs (ASCII 32–127; any
  other byte renders as `?`). Each glyph is 8×8; `\n` returns to the start
  column and advances 8 rows, and text wraps when it would run off the right
  edge. There is no scaling — one glyph is 8 pixels.
- **`gfx_blit`** is the fast path for images, sprites and gradients: the caller
  composes the pixels, and in BUFFERED mode it is a plain `memcpy` into the
  back-buffer. The buffer must hold exactly `w × h` host-endian RGB565 pixels.
- **Always call `gfx_flush`** after drawing in BUFFERED mode — nothing is
  visible until you do. It is harmless (a no-op on `libdisp`) in STREAM.

### Colours

`GFX_RGB(r, g, b)` packs three 0–255 channels into RGB565. Named constants are
provided for the obvious ones: `GFX_BLACK`, `GFX_WHITE`, `GFX_RED`,
`GFX_GREEN`, `GFX_BLUE`, `GFX_YELLOW`, `GFX_CYAN`.

> **Tip: Compose a wide row in pieces of `GFX_ROW_PIECE_PX`**
> When you compose a row on the stack (common in STREAM mode, and for
> gradients), size the buffer with `GFX_ROW_PIECE_PX` (320) and draw a wider
> row piece by piece (`for (x = 0; x < w; x += GFX_ROW_PIECE_PX)`). Never size
> a buffer from one board's width: a 240-wide buffer overflows the stack on a
> 320 px panel, and a 320-wide one on an 800 px screen. Every libgfx primitive
> draws rows of any width up to `/dev/fb0`'s, so `gfx_fill` and `gfx_rect` cover
> an 800 px screen too.

### Scaled text

`gfx_text_scaled(ctx, x, y, s, fg, bg, k)` draws the 8x8 font with every font pixel a
`k` x `k` square (`k` from 1 to `GFX_TEXT_SCALE_MAX`, 4), and `gfx_text` is `k = 1`.
Apps that lay themselves out with the ui toolkit take the factor from `ui_text_scale()`
instead of choosing one: it is 1 on screens whose short side is under 480 px and 2 on a 480 px one, held either way.

### Offscreen canvas (flicker-free partial redraws)

A `gfx_canvas_new(w, h)` canvas is a `gfx_ctx_t` with its own RAM buffer and no
backing device: pass it to any primitive, draw the region that moves, then
`gfx_canvas_present(display, canvas, x, y)` blits it onto the live display in
one atomic write — the panel never shows a half-drawn frame. This is the
TFT_eSPI-sprite / LVGL-partial-buffer model, and on a no-PSRAM board the fact
that you size the canvas to the moving region (a 60×120 well is 14 KiB, not a
63 KiB full frame) is what makes it viable. Free it with `gfx_canvas_free()`,
**not** `gfx_close()`.

### Presenting a rectangle: `gfx_region`

On `/dev/fb0` a STREAM or AUTO context reaches the panel at a flush. After a partial
repaint, `gfx_region(ctx, x, y, w, h)` presents only that rectangle (clipped to the
screen) with one `FB_FLUSH_RECT`; on a libdisp context it does nothing (the draws
already went out) and a BUFFERED context falls back to `gfx_flush()`. Repaint the
rectangle and nothing else, then flush it: the launcher's selection move presents
three small rectangles instead of the full 320x170 frame (ADR 058
addendum). `ui_flush_rect()` in `libui` wraps it.

## Finding the device node

Apps never name a device path or a board. `<duneos/board.h>` resolves to a
per-app `_board.h` that `dbt build` generates for the active board (see
[ADR 015](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/015-declarative-driven-architecture.md)),
so the same source moves between boards untouched. The display macros it emits:

| Macro | Meaning |
| --- | --- |
| `DUNEOS_DISPLAY_DEV` | the device path — `"/dev/fb0"` on a PSRAM board |
| `DUNEOS_DISPLAY_SPI_DEV` | the display's SPI node, `"/dev/spidev<B>.<C>"` (no-PSRAM); `libst7789` opens it |
| `DUNEOS_DISPLAY_WIDTH` / `_HEIGHT` | panel dimensions |
| `DUNEOS_DISPLAY_CS_PIN` / `_DC_PIN` / `_RST_PIN` / `_BL_PIN` | panel pins |
| `DUNEOS_DISPLAY_MADCTL` / `_SWAP_XY` / `_COL_OFFSET` / `_ROW_OFFSET` | orientation + CASET/RASET offsets |

Only one of `DUNEOS_DISPLAY_DEV == "/dev/fb0"` or `DUNEOS_DISPLAY_SPI_DEV` is
defined for a given board — which is exactly how `libst7789` decides whether it
has a bus to drive (`#ifdef DUNEOS_DISPLAY_SPI_DEV`) or should stand down and
let `libgfx` use `/dev/fb0`. Through `libgfx` you never read these yourself; the
library does.

## Blending

`<duneos/gfx.h>` has four calls that mix a colour with what is already on the screen
(link `$SDK/display/gfx_alpha.c`; an app that never blends carries none of it).
Alpha is 4 bits, `0` leaves the pixel under, `15` (`GFX_ALPHA_MAX`) replaces it:

- `gfx_blit_alpha(ctx, x, y, w, h, pixels, alpha, under)` — `gfx_blit()` with an
  alpha plane: `h` rows of `GFX_ALPHA_STRIDE(w)` bytes, two pixels to a byte, low
  nibble first (the plane of a `.dr` with alpha, below).
- `gfx_rect_alpha(ctx, x, y, w, h, color, alpha)` — a translucent rectangle.
- `gfx_text_over(ctx, x, y, s, fg, shadow)` — text with no box: only the glyph
  pixels are written, `shadow` one pixel right and down first.
- `gfx_can_blend(ctx)` — whether any of this can work.

A blend reads the pixel under, so it needs something to read: a BUFFERED context (the
back-buffer), a canvas, or the band inside a `gfx_frame()` callback. **In STREAM mode
there is nothing under the pixel** (the panel cannot be read back), and neither is there
on `/dev/fb0` under `GFX_MODE_AUTO` (the kernel owns the buffer). There
`gfx_can_blend()` is false and each call falls back to its opaque form:
`gfx_blit_alpha` lays the image over the colour `under` before blitting,
`gfx_rect_alpha` fills opaque, `gfx_text_over` draws the glyph cell with `shadow` as its
background. The pixel maths is one multiply per pixel on the red+blue and green
channels at once (`<duneos/gfx_blend.h>`, header only), within two levels of a channel's
32 of the exact mix. `gfx_blend_ops` is the same four calls as a table, for a library
that must not link them itself: libui takes it through `ui_set_blend()`
([UI toolkit](../ui/README.md)).

## The `.dr` image format

`libimage` (`<duneos/image.h>`) loads **`.dr` (Dune Raster)** files: an 8-byte
header (`magic 0xD12E`, `width`, `height`, `format`) followed by raw
host-endian RGB565 pixels — exactly what `gfx_blit` already expects. It exists
instead of PNG because a PNG decoder would drag in zlib and ~50–100 KiB of
libpng to blit a logo. Generate one with:

```bash
python tools/dbt.py img convert in.png out.dr [--resize WxH]
```

**Format 0** is the 8-byte header with `format = 0` and the pixels. **Format 1**
(`DUNEOS_IMAGE_FMT_RGB565_A4`) adds a 4-bit alpha plane: after the same header each row
is its `width` RGB565 pixels followed by `(width + 1) / 2` alpha bytes, two pixels to a
byte, low nibble first, so a streamed read is still one read per row. The colour of a
partly transparent pixel is the object's own, not its mix with a background, so a blend
over any picture leaves no halo. A reader that knows only format 0 refuses a format 1
file, as it does any unknown `format`; every format 0 file reads exactly as before.
4 bits and not 1: icon edges are anti-aliased and a 1-bit mask turns the rounded
corners into a stair; the plane costs a quarter of the pixel data (a 64 px icon grows
from 8,200 to 10,248 bytes) where a 1-bit mask would cost an eighth. `duneos_image_t`
carries `alpha` (NULL for format 0); `duneos_image_blit_dr_over(gfx, x, y, path, under)`
streams an image that may have alpha, laying its transparent pixels over `under`
(`duneos_image_blit_dr()` is that with black, as a flattened PNG always meant;
`duneos_image_blit_dr_fd(gfx, x, y, fd, under)` streams from an open file positioned at the
image, which is how an icon inside an icon pack is drawn).

`dbt img convert` flattens a transparent PNG over `--background` by default, because
every other reader of format 0 (the wallpaper among them) expects an opaque picture;
`--alpha keep` writes format 1 instead, for a reader that blends. The icons dbt renders
into the SD cache are format 1: transparent outside the rounded tile.

Two ways to get it on screen:

```c
/* Whole bitmap in RAM — costs width*height*2 bytes on the heap. */
duneos_image_t logo;
if (duneos_image_load_dr("/sd/share/icons/logo.dr", &logo) == 0) {
    gfx_blit(ctx, x, y, logo.width, logo.height, logo.pixels);
    duneos_image_free(&logo);
}

/* Streamed — 4 KiB of heap while it draws. Ideal for full-screen boot art. */
duneos_image_blit_dr(ctx, x, y, "/sd/etc/splash/logo.dr");
```

Where images live: flash keeps only `/share/icons/dune/<size>/application.dr`;
every other `.dr` (app and category icons, the splash logo) is on the SD card,
written by `dbt system deploy`. An app that draws an image from the SD must cope
with the card being absent. Icons are pre-rendered per theme and size, and the
carousel blits them 1:1: `ui_icon_path()` (`<duneos/ui_carousel.h>`) resolves
`/sd/share/icons/<theme>/<size>/<name>.dr`, then the same path in flash, then the
`application` icon, and the `iconcache` bin renders what is missing (see
[ADR 023](../../docs/adr/023-app-icon-assets.md)).

`duneos_image_blit_dr` borrows a 4 KiB block from the heap for the duration of
the call, reads the file through it in runs of whole card sectors, and blits as
many whole rows at a time as the block holds, so a full-screen image costs 4 KiB
of heap while it is drawn and nothing after — the right choice on a low-RAM
board. Use
`duneos_image_load_dr` only when you need the pixels in memory (to blit the
same image repeatedly, or sample it). `duneos_image_info_dr(path, &w, &h)`
reads just the header, no allocation. All three share return codes: `0` success,
`-1` open failed, `-2` malformed header, `-3` malloc failed, `-4` short pixel
read.

> **Warning: Both forms need the manifest**
> `duneos_image_load_dr` mallocs `width × height × 2` bytes — declare a
> `heap_size:` large enough. `duneos_image_blit_dr` needs 4 KiB of free heap
> while it draws (`-3` when the heap cannot lend it) and refuses images wider
> than 480 pixels.

## Panel sizes

| Board | Panel | Resolution | Backend |
| --- | --- | --- | --- |
| M5Stack CardPuter | ST7789 | 240×135 | Tier A (`libst7789`, no PSRAM) |
| LilyGO T-Embed | ST7789 | 320×170 | Tier B (`/dev/fb0`, PSRAM) |

Never hard-code these. Call `gfx_get_info()` and lay out from the returned
`w`/`h` — it is the whole point of the SDK that the same app renders on both.

## A worked example

A STREAM-mode app that fills the screen, draws a centred label and a row of
bars, then flushes. This is the `gfx_demo` pattern condensed; its manifest
declares `capabilities: [display]`, `sources: [$SDK/display/gfx.c]`, and a small
`heap_size` (so it runs spawned, not captured).

```c
#include "duneos/gfx.h"

extern void duneos_exit(int code);
extern int  usleep(unsigned int usec);

void app_main(void)
{
    gfx_ctx_t *ctx = gfx_open_mode(GFX_MODE_STREAM);
    if (!ctx) { duneos_exit(10 + gfx_last_error()); return; }

    uint16_t w, h;
    gfx_get_info(ctx, &w, &h);          /* 240×135 or 320×170 — don't assume */

    gfx_fill(ctx, GFX_BLACK);
    gfx_text(ctx, 4, 4, "DuneOS libgfx", GFX_WHITE, GFX_BLACK);

    const uint16_t bars[5] = { GFX_RED, GFX_GREEN, GFX_BLUE, GFX_YELLOW, GFX_CYAN };
    uint16_t bw = w / 5;
    for (int i = 0; i < 5; i++)
        gfx_rect(ctx, i * bw, 20, bw, h - 20, bars[i]);

    gfx_flush(ctx);                     /* no-op in STREAM, but harmless */
    usleep(2000000);
    gfx_close(ctx);
}
```

## Backlight brightness

`/sys/class/backlight/backlight0/` (`FS_READ` to read; setting the level needs `FB` and `FS_WRITE`, and `backlight_open()` opens read-write, so an app that uses it declares all three) holds `brightness`,
`max_brightness` (100 on a dimmable panel, 1 on an on/off one) and `actual_brightness`, as on Linux;
`$SDK/display/backlight.c` and `<duneos/backlight.h>` wrap them as a percent, 0-100. `backlight_open()` returns the fd (or `-errno`),
`backlight_dimmable(fd)` is 1 only when the board can dim, `backlight_get()` and `backlight_set()` read
and set the level, and `backlight_apply_saved()` applies the `brightness` pref (a decimal 10-100, see
[ADR 054](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/054-persisted-system-preferences.md)) and
returns `-ENOENT` when there is nothing valid to apply. The level is the kernel's: it survives an app's
exit and a screen-off, and `libst7789`'s own BL writes light the panel at it. Saving the pref is the
caller's `duneos_pref_set(BACKLIGHT_PREF_KEY, ...)` and needs FS_WRITE.

## See also

- [The SDK](../../docs/dev/the-sdk.md) — the full library surface, manifest and capabilities
- [Writing an app](../../docs/dev/writing-an-app.md) — the hands-on walkthrough
- [Adding a driver](../../docs/dev/adding-a-driver.md) — the kernel/userspace boundary
- [ADR 009](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/009-driver-boundary.md) — why display chips are userspace
