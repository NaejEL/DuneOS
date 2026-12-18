# ADR 075 — A rotated MIPI-DSI `/dev/fb0`, and drawing on a screen wider than 320 px

**Status:** Proposed · 2026-12-18 — accepted once the Guition JC4880P443C display board run passes (`specs/SPEC-port-p4-03-dsi-display.md`, AC16 and AC17) and the two-board run on the CardPuter and the T-Embed passes.

Amends [058](058-gfx-drawing-models.md) (the 320 px row limit) and [024](024-board-driven-responsive-views.md) (the fixed glyph and the 64 px icon cap). Builds on [072](072-riscv32-arch-layer.md) and [019](019-linux-device-interface-semantics.md).

## Context

The Guition JC4880P443C's panel is an ST7701S, 480 wide and 800 high, on a two-lane MIPI-DSI link. Until now every display DuneOS drove was an ST7789 on SPI, 320 px wide at most, and three places had that number built in: `GFX_MAX_ROW_PX` (the per-row stack buffers of libgfx, `ui_wallpaper`, `splash` and `gfx_demo`), the 8 px glyph that was the only text size, and the 64 px cap of the carousel's focused icon.

## Decision

**1. fb0 is 800x480, the panel turned.** The owner chose a native landscape screen at scale 1 (2026-12-18). `board.yaml` declares the panel's own size (`panel_width`, `panel_height`) and the size of `/dev/fb0` after `rotation` clockwise quarter turns (`width`, `height`), as the ST7789 boards do; bspgen refuses a pair that is not the panel turned. `fb_info_t` already carries 16-bit width and stride, so `fb_ioctl.h`, `abi.h` and the export table do not change; `DUNEOS_ABI_VERSION` is not bumped.

**2. One rotation fact, one transform unit.** `display.rotation` is the only declaration of the panel-to-screen transform. `lib/fb_xform` is the pure C unit that holds the arithmetic: a logical point or rectangle to the panel and back, and the counter-clockwise angle a rotating engine takes. The display driver passes `DUNEOS_DISPLAY_ROTATION` to it and does no other rotation arithmetic; a test greps for that. The touch slice maps raw coordinates through `fbx_point_to_logical()`, the inverse, after its own swap and mirror.

**3. Two buffers, the PPA turns between them.** The back-buffer is the logical screen, 768000 B of PSRAM aligned to both cache lines. `FB_FLUSH` and `FB_FLUSH_RECT` turn the flushed rectangle onto the DPI scan-out buffer (768000 B, allocated by esp_lcd) with the PPA, which writes back the source and invalidates the destination rows itself. If the PPA is absent or a transaction fails the driver logs it once and copies with the CPU through `fbx_copy_rect()` and a cache write-back of the touched rows. The scan-out is one buffer, so an animated app can tear; double buffering on vsync is a follow-up if a board run shows it.

**4. The init table is DuneOS's own.** `lib/st7701` is the ST7701S table from ESPHome PR #12068 (commit b4b98505), 37 commands plus sleep-out (120 ms) and display-on (20 ms), run through a two-function transport. It is held byte for byte to `tools/dbt/tests/fixtures/st7701_guition_init.txt`. No managed component joins the build and no `dependencies.lock` changes. After the table the driver reads RDDPM and logs it; a failed read is a warning and the boot goes on.

**5. Kconfig and HAL.** `CONFIG_DUNEOS_DRV_FB` keeps meaning "a kernel `/dev/fb0` exists"; `CONFIG_DUNEOS_DRV_FB_DSI` (P4 only) picks the panel behind it, so no Xtensa `sdkconfig` changes. The ESP-IDF side (PHY LDO, DSI bus, DBI command channel, DPI panel, PPA) is `duneos/hal_dsi_display.h` implemented in `arch/riscv32/hal/hal_dsi_display.c`. Every failure there is an `-errno`; none aborts, and a failed bring-up leaves `/dev/fb0` unregistered with one `klog_e` naming the step. `/dev/backlight0` registers after the panel (driver priority 8) and the backlight is lit by the panel driver once the scan-out runs. The panel driver asks for light before the backlight driver exists, so the driver keeps that request and applies it when its PWM comes up (a request lost there leaves the panel dark at any level), and logs its pin, mode, frequency, steps and polarity at bring-up.

**6. A row piece, not a widest screen (amends 058).** `GFX_MAX_ROW_PX` is gone. `GFX_ROW_PIECE_PX` (320) is the size of a per-row stack buffer, and a wider row is drawn in pieces of that size: `gfx_rect`, `blit_alpha`, `ui_wallpaper`, `splash` and `gfx_demo` loop over the pieces. No buffer grows with the screen, so the stack of a CardPuter or T-Embed app does not change. A STREAM context on `/dev/fb0` pays one `FB_SET_POS` and `write` per piece.

**7. Text and icons scale with the height (amends 024).** The glyph scale is `max(1, height / 240)`, capped at 4: 1 on 135 and 170 px screens, 2 on 480. `ui_text_scale()` computes it, `gfx_text_scaled()` draws it, and the launcher's statusbar, labels and carousel use it. The carousel's focused-icon cap is `64 x scale`. `board_facts.icon_sizes_for_height()` mirrors the rule so the flash generic icons are rendered at the sizes the launcher asks for. On a screen shorter than 480 px `UI_TEXT_SCALE_FIXED_ONE` compiles the scaled paths out of the app, so the CardPuter and T-Embed `.dap` files keep their bytes and their RAM.

## Not decided here

Panel sleep and screen idle on this board (no input source yet), `shot` capture of the DSI framebuffer (needs `/sd`), a launcher memory budget sized for 800x480, and the layout of every display app but the launcher and the splash. The lane rate (500 Mbps with a 34 MHz pixel clock) is a `board.yaml` key; the alternative 750 Mbps / 28 MHz is a YAML edit if the first run shows no picture.

## Consequences

Four host tests (`test_fb_xform`, `test_st7701_init`, `test_gfx_wide`, and the widened `test_ui_wallpaper`/`test_splash_geom`) run the pure and SDK units against an 800x480 canvas; the board run measures the flush times (budget 100 ms full screen, 10 ms for an 80x48 rectangle), the scan-out rate (57 to 64 Hz) and the pattern a person looks at.
