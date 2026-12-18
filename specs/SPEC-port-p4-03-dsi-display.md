# SPEC — PORT-P4-03: Guition JC4880P443C MIPI-DSI display as `/dev/fb0` + `/dev/backlight0`, portrait 480x800

Status: APPROVED (owner answered Q2; other defaults delegated, 2026-12-18)
Blocking questions: none
Files scope: boards/guition-jc4880p443c/**, profiles/guition-jc4880p443c-default/**, tools/duneos-bspgen.py, tools/dbt/board_facts.py, tools/dbt/boardgen.py, tools/dbt/capability_map.py, tools/dbt/tests/**, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/src/drivers/display/**, kernel/duneos_kernel/src/board_info.h, kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/include/duneos/hal_*.h, kernel/duneos_kernel/include/duneos/fb_ioctl.h, arch/riscv32/**, lib/st7701/**, lib/fb_xform/**, sdk/display/**, sdk/ui/**, apps/user/gfx_demo/**, apps/user/splash/**, apps/user/launcher/**, apps/user/launcher_core/**, apps/user/test_fb/**, tests/host/**, docs/adr/**, docs/dev/**, ROADMAP.md, project/port-inventory.md, CLAUDE.md, specs/SPEC-port-p4-03-dsi-display.md
Delivered when: the headless board run (AC16) passes on the Guition at USB path 3-1; the owner confirms the human checks (AC17); and the LEG-37 two-board run passes, which is **mandatory** because the SDK change alters Xtensa `.dap` bytes. That run is CardPuter (USB 3-2) + T-Embed (USB 3-4): three boots to the launcher; `gfx_demo`, `splash`, `launcher`, `settings`, `snake` and `tetris` draw as on `main`; `run test_crash` returns to the prompt; no canary, end-of-stack or watchdog report.

## Context

- **Base.** Branch `factory/port-p4-01` (not yet on `main`). The board is declared headless in `boards/guition-jc4880p443c/board.yaml`, with no `display:` block. Its trailing comment lists "display ST7701S 480x800 MIPI-DSI, 2 lanes, reset GPIO5, backlight EN GPIO23". ADR 072 (Proposed) puts loaded code in the PSRAM data pool and gives RISC-V no crash containment: an app fault reboots the board. The Xtensa kernel was unchanged apart from line numbers.
- **Owner decision 2026-12-18 (Q2), revised the same day.** `/dev/fb0` is the panel as it is held, portrait 480x800 camera up like a phone, `display.rotation: 0`, scale 2 (the earlier 800x480 landscape choice is withdrawn). The owner confirmed on the board that the first draft's `rotation: 1` shows the pattern turned 90 degrees when the board is held camera up; `fbx_geom_init()` makes rotation 0 the identity, so 0 is the upright value. With rotation 0 there is no rotation and no PPA copy: the DPI controller's two frame buffers are flipped on vsync at `FB_FLUSH` (owner decision: no visible redraw tearing, 2 x 768000 B of PSRAM). Rotation stays a `board.yaml` value, so a board or orientation that needs it keeps `lib/fb_xform` and the PPA path; a runtime orientation switch is a follow-up (ROADMAP), not part of this spec. The text scale and icon sizes derive from `min(width, height)`.
- **Display stack today: ST7789 on SPI only.**
  - `drv_fb_st7789.c` keeps a whole-screen RGB565 back-buffer in PSRAM (`OSAL_MEM_EXTERNAL`). `FB_FLUSH`/`FB_FLUSH_RECT` byte-swap it to the panel over SPI.
  - It exports `drv_fb_st7789_set_sleep/present/capture`: `screen_power.c` calls the first under `CONFIG_DUNEOS_DRV_FB`, and `drv_shot.c` uses the other two through weak references.
  - `st7789_hw.c` includes `driver/spi_master.h` directly (listed in `project/port-inventory.md`).
  - bspgen emits `CONFIG_DUNEOS_DRV_FB=y` for any `display:` on a PSRAM board (`duneos-bspgen.py` ~1422) and assumes SPI keys.
  - `board_info.h` writes `display: st7789` followed by SPI fields.
- **fb ioctl ABI** (`kernel/duneos_kernel/include/duneos/fb_ioctl.h`): `FB_GET_INFO/SET_POS/FLUSH/FLUSH_RECT`. `fb_info_t` has `uint16_t width, height, stride` and `uint8_t bpp`, so 800x480 with stride 1600 fits without an ABI change. The pixel format is host-endian RGB565. The header comment says "the panel is on SPI" (F3).
- **Backlight.** `drv_backlight.c` provides `/dev/backlight0` (ADR 056), with `pwm` mode over `hal_pwm.c` (LEDC, portable). `CONFIG_DUNEOS_DRV_BACKLIGHT=y` is emitted for any display with a `bl_pin`. `arch/riscv32/arch.cmake` does not compile `hal_pwm.c` yet.
- **libgfx and the 320 px limit.** `GFX_MAX_ROW_PX` is 320 (`sdk/display/include/duneos/gfx.h:55`, "widest row any board supports"). Its users and the fixed per-row buffers:
  - `sdk/display/gfx.c:347-369`: `gfx_rect` STREAM path, `uint16_t row[320]`. A row wider than 320 **returns without drawing**, so `gfx_fill` paints nothing on an 800-px screen.
  - `sdk/display/gfx_alpha.c:31-33`: returns when wider than 320.
  - `sdk/ui/ui_wallpaper.c:114,143`: row buffer; refuses a wallpaper wider than 320.
  - `apps/user/splash/splash.c:154-155,193,199`: the gradient is clamped to 320 px; the procedural logo is skipped if its box is wider than 320.
  - `apps/user/gfx_demo/gfx_demo.c:55-61`: fills `row[GFX_MAX_ROW_PX]` for `x < w`. On any screen wider than 320 this **writes past the stack buffer**, and on RISC-V it reboots the board.
  - `sdk/ui/ui_icon_cache.c:25,154`: `ROW_BYTES_MAX` is sized from `UI_ICON_SIZE_MAX` (64), not the screen.
  - `sdk/display/libst7789.c:165,205`: `[320]` buffers. Only the no-PSRAM userspace ST7789 path, where 320 is the panel's own limit.
  - `kernel/.../st7789_hw.c:21`: `s_clear_line[320]` (ST7789 kernel path).
  - Host test `tests/host/test_ui_wallpaper.c:277` asserts blits are at most `GFX_MAX_ROW_PX` wide.
- **Layout at 480x800 (ADR 024).**
  - Apps size themselves from `ui_size()`/`/board.info`. The 8 px glyph is the only text size (`gfx_text`, no scaling), and on this 4.3" panel it is about 0.9 mm high.
  - Carousel icons: `ui_themes.c:92` clamps to `[40, UI_ICON_SIZE_MAX=64]`, and `board_facts.icon_sizes_for_height()` mirrors that with `ICON_SIZE_MAX = 64`. At 480 px high the focused icon is therefore capped at 64 px.
  - The launcher's `heap_size_psram: 917504` was sized for 320x170. Its wallpaper and back-buffer alone would be 768000 B each at 480x800. When the pool refuses, it falls back to STREAM and shrinks its icon cache (TEMBED-UI-02, UI-ALPHA-01 comments in its `duneos.yaml`).
  - In-tree apps declaring `display` (22): gfx_demo, files, audio_player, g_shell, launcher, nfc_read, i2cscope, settings, radar, splash, snake, tetris, tvbgone, wifiscan, tone, drview, ir_remote, subghz_replay, subghz_scan, test_requires_psram, ir_read, waves, wifi.
- **PWR-01 and SHOTS-01 are not available here.** PWR-01 (ADR 051) is compiled in only with `CONFIG_DUNEOS_DRV_INPUT`, and the Guition declares no input source. SHOTS-01 (ADR 061) `drv_shot.c` is compiled only under `DUNEOS_HAS_SD`, and the Guition has `has_sd: false`.
- **ESP-IDF v6.0.1.**
  - `components/esp_lcd/dsi/`: `esp_lcd_new_dsi_bus`, `esp_lcd_new_panel_io_dbi` (command path), `esp_lcd_new_panel_dpi`. The DPI driver allocates the scan-out buffer in `MALLOC_CAP_SPIRAM|DMA` (`esp_lcd_panel_dpi.c:227`). `draw_bitmap` writes the cache back with `esp_cache_msync` C2M.
  - `esp_ldo_regulator.h` powers the DSI PHY.
  - `components/esp_driver_ppa` (`driver/ppa.h`) offers SRM operations with `rotation_angle` (0/90/180/270, counter-clockwise), `scale_x/y` and RGB565 in/out through DMA2D.
- **Research** (`/tmp/claude-1000/s/911370605756/scratchpad/guition/`: `drivers-gap.md`, `sources.md`, `dl/03_display_touch.md`).
  - Panel: ST7701S 480x800 portrait, RGB565, 2 lanes, RST GPIO5, BL GPIO23 to the MP3202 EN (10k pull-down, active high), PHY LDO channel 3 at 2500 mV. Timing h 12/42/42, v 2/8/166.
  - Full init table: ESPHome PR #12068 (`esphome/components/mipi_dsi/models/guition.py`, merged); the SBS docs carry the same table.
  - Lane rate: the sources disagree, 500 Mbps / DPI 34 MHz (EPH, UMP "verified on hardware", Arduino, xiaozhi) against 750 / 28 (TMS, one BSP path).
  - The research's "48.4 Hz" is wrong: 34 MHz / (576 × 976) = **60.5 Hz**. 34 MHz × 16 bit / 2 lanes = 272 Mbps per lane.
  - A vendor LVGL v9 example rotates 90° with the PPA.
- **Measured** (ROADMAP §6, PORT-P4-01 row): INTERNAL free at kernel ready 547607 B; 32 MB PSRAM. Partitions: kernel 0x180000, sysbin 0x100000.
- The rgkb index tracks the main checkout, not the worktree; the worktree was read directly.

## Scope

1. **Board declaration.** A `display:` block in `boards/guition-jc4880p443c/board.yaml`, every pin, size and timing with a `# source:` comment:
   - bus MIPI-DSI, panel ST7701S, panel native 480x800;
   - fb0 `width: 800`, `height: 480` (post-rotation, the convention of the ST7789 boards), `rotation` as quarter turns (Q3);
   - lanes, lane rate, DPI clock, h/v timing, PHY LDO channel and mV;
   - `rst_pin: 5`, `bl_pin: 23`, `backlight: {mode: pwm}`.

   The rotation is declared **once** here and consumed by the display driver now and by the touch slice later (AC18).
2. **bspgen.** Validates the new keys and emits the kernel `board_config.h` macros and `sdkconfig.board` symbols for a DSI display. SPI-display emission stays byte-identical for existing boards.
3. **Kernel `/dev/fb0` for the DSI panel.**
   - The `fb_ioctl.h` contract is unchanged.
   - With `rotation: 0` the 480x800 RGB565 `/dev/fb0` draws into the DPI controller's back buffer of two (2 x 768000 B, PSRAM): `FB_FLUSH`/`FB_FLUSH_RECT` write back the touched rows, swap the scanned buffer at a frame boundary and copy the rows into the buffer just left (Q4). Any other rotation keeps a logical back-buffer (768000 B) and presents the rotated rectangle onto the scan-out.
   - ESP-IDF APIs (`esp_lcd`, `esp_ldo`, PPA, reset GPIO) are reached only through `duneos/hal_*.h`.
   - The logical-to-panel coordinate transform is a pure C unit.
4. **ST7701S init table.** A pure C unit from the cited source, plus a readback after init.
5. **`/dev/backlight0` on the P4.** The arch compiles the PWM HAL; the backlight stays dark until the panel is initialised.
6. **libgfx/ui without the 320 px limit** (Q15).
   - Every primitive and helper draws rows of any width up to the fb0 width.
   - No stack buffer is sized by the widest screen: per-row stack buffers stay bounded at today's size and wider rows are drawn in pieces.
   - `gfx_demo` and `splash` are fixed the same way, and `ui_wallpaper` accepts a wallpaper as wide as the screen.
   - CardPuter and T-Embed app RAM does not grow.
7. **Layout work for the launcher path at 480x800** (Q16): launcher and its statusbar/carousel, and splash.
   - Text is drawn at an integer glyph scale derived from the screen height.
   - The carousel's focused icon may grow beyond 64 px on tall screens.
   - Both rules give exactly today's sizes on 135 px and 170 px screens.

   Other display apps only have to not crash or overrun.
8. **`/board.info`.** Reports the panel and fb0 size on the Guition; byte-identical text on Xtensa boards.
9. **Headless self-check app** `apps/user/test_fb`, and a profile update putting display apps in flash (Q12).
10. **Docs.** A new ADR, `docs/dev/` display, board and SDK pages, the `fb_ioctl.h` and `gfx.h` comments, port-inventory rows, a ROADMAP row, and the CLAUDE.md driver list.

## Acceptance criteria

- [ ] **AC1 — Board facts cited.** `boards/guition-jc4880p443c/board.yaml` declares the `display:` block above. `pytest tools/dbt/tests/test_board_facts_cited.py` passes: every pin, size and timing value has a `# source:` tag (EPH, UMP, SBS, SCH-3 or `bench <date>`). A comment states that `width`/`height` are the panel's 480x800 after `rotation`.
- [ ] **AC2 — bspgen emits a DSI display.** A new pytest (e.g. `tools/dbt/tests/test_bspgen_dsi_display.py`) regenerates the Guition outputs into `tmp_path` and never reads a gitignored file (LEG-38). It asserts:
  - (a) `board_config.h` defines `DUNEOS_HAVE_DISPLAY`, `DUNEOS_DISPLAY_WIDTH 800`, `DUNEOS_DISPLAY_HEIGHT 480`, the panel native size, the rotation, lane count, lane rate, DPI clock, the six porch/pulse values, the reset pin, LDO channel and mV, `DUNEOS_DISPLAY_BL_PIN 23` and `DUNEOS_DISPLAY_BL_MODE_PWM`;
  - (b) `sdkconfig.board` enables the kernel fb0 for the DSI backend and `CONFIG_DUNEOS_DRV_BACKLIGHT=y`, and does **not** enable the ST7789 backend;
  - (c) boardgen's `<duneos/board.h>` defines `DUNEOS_DISPLAY_DEV "/dev/fb0"` and no `DUNEOS_DISPLAY_SPI_DEV`.
- [ ] **AC3 — bspgen refuses bad DSI declarations.** One pytest per case; bspgen exits non-zero with a message naming the key:
  - `bus: mipi_dsi` on a non-P4 `cpu`;
  - a lane count not in {1, 2};
  - an unknown key under the DSI block (did-you-mean, as for `display.backlight`);
  - a missing PHY LDO channel or mV;
  - `width`/`height` that are not the panel size after `rotation`;
  - a `rotation` outside 0..3;
  - a `width` above 65535 / 2 (the `uint16_t stride` bound of `fb_info_t`), read from a named constant, not a copied literal.

  The former 320 px bound no longer exists anywhere in bspgen.
- [ ] **AC4 — Existing boards' generated files unchanged.** For `m5stack-cardputer`, `lilygo-t-embed-cc1101`, `esp32s3-devkitc`, `kincony-A16`, `esp32p4-devkitm` and `esp32c3-devkitc`, regenerated `board_config.h` (minus its `Generated by` line), `sdkconfig.board`, `partitions.csv` and `idf_target.txt` are byte-identical to the merge-base. A pytest re-asserts that no DSI macro or symbol appears in an Xtensa board's output.
- [ ] **AC5 — Rotation transform host-tested; single source.** A host C test (e.g. `tests/host/test_fb_xform.c`, run by `make -C tests/host test`) exercises the pure transform unit: logical rect to panel rect and the inverse point mapping, for every `rotation` 0..3, on the 480x800 panel and for the 800x480 landscape of it. Expected positions are hand-computed and cover:
  - a full-screen rect, and a 1x1 rect at each corner;
  - a rect touching the right and bottom edges;
  - an odd-sized rect;
  - a round trip, with `inverse(forward(p)) == p` for the four corners and the centre.

  A software reference copy through the unit lands no byte outside the panel buffer (canaries). Both the flush path and any hardware (PPA) programming take their geometry from this unit: a pytest greps that the driver contains no other rotation arithmetic.
- [ ] **AC6 — Init table proven against its source.**
  - The ST7701S table is a pure C unit with no SDK header, citing EPH (URL and commit) and SBS.
  - A pytest compares the encoded table (command, parameters, delay) byte-for-byte with a fixture `tools/dbt/tests/fixtures/st7701_guition_init.txt` transcribed from EPH at that commit.
  - A check asserts the order: the last page-select is `FF 77 01 00 00 00`, then `0x11` with a delay of at least 120 ms, then `0x29` with at least 20 ms, and there is no `0x3A` entry.
- [ ] **AC7 — fb ioctl ABI unchanged.**
  - `git diff <merge-base> -- kernel/duneos_kernel/include/duneos/abi.h kernel/duneos_kernel/src/symbols.c` is empty.
  - `fb_ioctl.h` changes only in comments: the `FB_*` values and the `fb_info_t`/`fb_pos_t`/`fb_rect_t` layouts are unchanged (checked by `_Static_assert` or pytest).
  - `DUNEOS_ABI_VERSION` is not bumped.
- [ ] **AC8 — HAL boundary (DHI).** A pytest fails if the new display driver sources under `kernel/duneos_kernel/src/drivers/display/` include `driver/`, `esp_lcd`, `esp_ldo`, `hal/`, `soc/` or `freertos/`. It also fails if the new driver or HAL files contain `ESP_ERROR_CHECK` or `abort(`. Every ESP-IDF error is mapped to `-errno` (ADR 001). An init failure logs one `klog_e` naming the step and leaves `/dev/fb0` unregistered; boot continues to `jtag_shell`.
- [ ] **AC9 — libgfx and ui draw any width up to fb0.** Host tests (`tests/host`, `make -C tests/host test`) run the SDK units against a fake 480x800 fb0, its 800x480 turn and an 800-px canvas:
  - `gfx_fill` and `gfx_rect` cover all 800 columns in STREAM, BUFFERED, BANDED and AUTO;
  - `gfx_blit`, `gfx_blit_alpha`, `gfx_rect_alpha`, `gfx_text` and `gfx_text_over` render rows reaching x = 799;
  - `ui_wallpaper` accepts and streams an 800-px-wide wallpaper (`test_ui_wallpaper.c` updated, no `<= GFX_MAX_ROW_PX` width assertion left);
  - `splash`'s gradient and logo geometry fill 480x800 and 800x480 (`test_splash_geom.c` extended);
  - a stack canary around the row path proves no write past any buffer.

  `test_gfx_band.c` and `test_gfx_alpha.c` still pass unchanged.
- [ ] **AC10 — No stack buffer sized by the widest screen.** A pytest scans `sdk/` and `apps/` (excluding `sdk/display/libst7789.c`, whose 320 is the ST7789's own limit) and fails on any automatic array whose size comes from a screen-width constant, or on any width limit at or below 800 that silently drops a draw. `gfx_demo.c:55` no longer writes past its buffer for any `w` up to 800.
- [ ] **AC11 — Existing screens look the same.**
  - `board_facts.icon_sizes_for_height(135)` and `(170)`, and the C `ui_icon_sizes` for the same heights, return exactly the merge-base lists (pytest and host test).
  - The text scale derived from the short side of 135 and 170 is 1, and 2 for 480, whichever way the screen is held: 480x800 gives 2, not the 3 its height would (host and pytest tests).
  - The launcher, statusbar and carousel host tests (`test_ui_*`) pass unchanged for 240x135 and 320x170.
- [ ] **AC12 — CardPuter and T-Embed app RAM not above `main`.**
  - For `cardputer-release` and `t-embed-release`, `python3 tools/dbt.py system size` on this branch reports, for every libgfx app, data, heap and stack not above the merge-base figures, and the board totals not above them.
  - The stack `dbt build` computes (`stackusage.py`) for `gfx_demo`, `splash`, `launcher`, `settings`, `snake`, `tetris`, `files`, `waves` and `g_shell` on `m5stack-cardputer` is not above the merge-base value.
  - The PR records both tables (merge-base against branch).
- [ ] **AC13 — Kernel builds for the P4 with no new warning.** With `.duneos_board` = `guition-jc4880p443c`, `python3 tools/dbt.py flash kernel --build-only` exits 0 with the merge-base warning set. The PR records the kernel image size, which must stay under the 0x180000 `factory` partition.
- [ ] **AC14 — Xtensa kernels unaffected; Xtensa apps listed.** The PR records, for `m5stack-cardputer`, `lilygo-t-embed-cc1101`, `esp32s3-devkitc` and `kincony-A16` against the merge-base, with the commands used:
  - (a) the final `build-<board>/sdkconfig` and the `compile_commands.json` file set are identical;
  - (b) every loadable kernel ELF section except `.flash.appdesc` has the same SHA-256 (any difference is listed by section and file, and either fixed or justified in the ADR);
  - (c) the `.dap` files whose bytes differ.

  The two-board run in *Delivered when* is mandatory regardless.
- [ ] **AC15 — Apps, image, board.info, rows.**
  - `python3 tools/dbt.py buildall` passes.
  - `dbt system check` and `system size` pass for `guition-jc4880p443c-default` with the apps of Q12 in `apps_flash`, with no FB capability warning for them (`capability_map.py` maps FB to the DSI backend too). `init_flash` still starts only `jtag_shell`.
  - A host test in `tests/host/test_board_info.c` asserts that the Guition fact set prints `display: st7701s`, `width: 800`, `height: 480` and `fb: true`, and no SPI line. It also asserts that an ST7789 fact set prints text byte-identical to the merge-base output.
  - `dbt port-inventory --check` passes with rows for every new kernel, arch and lib file.
  - `test_devfs_rows.py` and `test_one_st7789_layer.py` pass.
- [x] **AC16 — Headless board run, USB 3-1, no physical action.** The port is resolved by `/dev/serial/by-path/*-usb-0:1:*`, and the transcript goes into ROADMAP §6 "Pending board runs".
  - **R1:** `dbt flash kernel` and `dbt system flash` exit 0.
  - **R2:** `klog` shows, with no panic, canary, end-of-stack or watchdog line:
    - the PHY LDO acquired (channel 3, 2500 mV);
    - one `/dev/fb0 ready` line giving fb0 480x800, panel 480x800, rotation 0, lane rate, DPI clock, the present path (vsync buffer flip, PPA or software) and the PSRAM bytes of both buffers (768000 + 768000);
    - a panel readback with RDDPM (0x0A) bits 0x10 (sleep out) and 0x04 (display on) set (Q14);
    - a measured DPI refresh rate in 57..64 Hz;
    - `/dev/backlight0` registered after the panel init line.
  - **R3:** `run test_fb` prints the following, then exits 0:
    - `FB_GET_INFO` = 480x800, bpp 16, stride 960;
    - `FB_SET_POS (800,0)` gives `EINVAL`; `FB_FLUSH_RECT` past the edge gives `EINVAL`; an unknown ioctl gives `ENOTTY`;
    - `BACKLIGHT_GET_INFO` reports `dimmable` = 1; `BACKLIGHT_SET` 0/50/100 each read back identically; 101 gives `EINVAL`;
    - measured times: full-screen `FB_FLUSH` (min/avg/max of 20) at or under 20 ms, and an 80x48 `FB_FLUSH_RECT` at or under 10 ms (Q13), each 40 ms apart because a flush only requests the swap and the next write or flush waits for it; the back-to-back figures are printed, not checked.
  - **R4:** every app of Q12 is started with `run` from `jtag_shell`, and either completes or is stopped with `stop <name>` after 5 s. No reset occurs. The launcher's effective gfx mode and icon cache size are recorded from its `klog` or `gfx_describe` output.
  - **R5:** `free` at kernel ready is recorded against the PORT-P4-01 figure (547607 B). `boards/guition-jc4880p443c/ram_budget.yaml` is updated, and `dbt system size` passes.
  - **R6:** three `reboot` cycles reach the prompt, each with the same `/dev/fb0 ready` line.
  - **Board run 2026-12-18 (headless, USB 3-1, head of this branch; R1-R6 passed):**
    - R1: `flash kernel --port` and `system flash` exit 0.
    - R2: PHY LDO channel 3 at 2500 mV; `/dev/fb0 ready: 480x800, panel 480x800 rotation 0, 500 Mbps x2 lanes, DPI 34000000 Hz, present by vsync buffer flip, PSRAM 768000 + 768000`; RDDPM 0x9c; scan-out 60.06 Hz; `/dev/backlight0` after the panel; no panic, canary or watchdog line.
    - R3: `test_fb` PASS, 0 failed, with the deferred flip (a flush requests the swap and returns; the next write or flush waits one refresh, then copies the shown rows into the buffer left). 40 ms apart: full-screen `FB_FLUSH` min 16.7 / avg 16.8 / max 17.7 ms, 80x48 `FB_FLUSH_RECT` min 0.4 / avg 1.4 / max 19.5 ms (the max is the settle of the preceding full flush). Back to back: full avg 23.3 ms, rect avg 16.5 ms (one swap a refresh). A first version that waited two refreshes inside the flush measured 49 / 33 ms and was refused as a UI regression. `test_fb` also had its last 200 px piece overrun the row (480 is not a multiple of 200), now clipped.
    - R4: gfx_demo and splash exit 0; launcher, settings and waves exit 11 and snake and tetris exit 10, the input-less exits (no input device on this board yet); no reset. Launcher heap 917504 B (PSRAM).
    - R5: `free` INTERNAL total 609291, kernel-ready free 542127 B (PORT-P4-01: 547607 B, 5480 B lower: the second buffer's controller state), `ram_budget.yaml` updated.
    - R6: three `reboot` cycles (the command times out because the board resets under it) each reached the prompt with the same `/dev/fb0 ready` line and 60.06 Hz.
- [ ] **AC17 — Human checks (owner, looking at the panel).**
  - **H1:** `test_fb`'s pattern is upright, camera up, and fills 480x800: red, green and blue bars in the printed order, a marker in the logical top-left corner, a 1-px border on all four edges. Nothing is shifted, wrapped, torn mid-pattern or flickering, and no colour is swapped.
  - **H2:** `gfx_demo` frames fill the screen, the gradient spans the full width.
  - **H3:** `splash` shows its gradient and logo across the full screen.
  - **H4:** the launcher carousel and statusbar are upright and readable at arm's length (text scale 2).
  - **H5:** backlight 0 is dark, and 50 is visibly dimmer than 100.
  - **H6:** each other app started in R4 draws something legible or centred, and nothing garbled.

  The confirmed `rotation` is written into `board.yaml` with a `bench <date>` citation.
- [ ] **AC18 — Rotation is one board fact.** The ADR and `docs/dev/` state that `display.rotation` in `board.yaml` is the only source of the panel-to-fb0 transform. The touch slice maps raw touch coordinates through the same transform unit (AC5's inverse mapping). A pytest asserts that bspgen emits one rotation macro and that the transform unit is the only consumer in the kernel.
- [ ] **AC19 — Docs in the same change.**
  - A new ADR (next free number on `main`) records Q2 (owner), Q4, Q6, Q7, Q15 and Q16, and amends ADR 058 and ADR 024 where `GFX_MAX_ROW_PX` and the fixed glyph and icon caps are described.
  - The `docs/dev/` board, display and SDK pages describe the DSI keys, the rotation, and drawing wide rows. They carry no ticket IDs: `test_wiki_is_product_docs.py` passes.
  - The `fb_ioctl.h` comment no longer says the panel is always on SPI or always byte-swapped, and the `gfx.h` comment no longer claims a 320 px widest row.
  - ROADMAP has a PORT-P4-03 row, and the CLAUDE.md driver list names the new driver.
- [ ] **AC20 — Gates.** After committing, `python3 tools/dbt.py test` passes, and the CI count floor is raised by the number of tests added.

## Out of scope

- **Generated files.** bspgen-generated files are never hand-edited.
- **Other device slices.** Touch (GT911) itself, beyond AC18's single-source note. The ESP32-C6 WiFi, audio and camera.
- **Screen idle.** PWR-01 screen-idle and panel sleep on this board, which has no input source.
- **Capture.** `shot`/`dbt screenshot`, which needs `/sd` (SDMMC slice).
- **SD-dependent assets.** Wallpapers and SD icon caches on this board.
- **Launcher manifest.** Changes to the `heap_size_psram` budget (Q16).
- **Display variants.** Scaled or fractional fb0 sizes. Double-buffered or vsync-synchronised scan-out.
- **Other apps' layout.** Layout work in display apps other than launcher (with launcher_core, statusbar, carousel) and splash. They only must not crash or overrun.
- **ST7789 code.** `drv_fb_st7789.c`, `st7789_hw.c`, `lib/st7789/` and `sdk/display/libst7789.c` behaviour.
- **ABI and HAL directory.** ABI and export-table changes. The `arch/xtensa_esp32s3/hal/` rename.
- **Managed components.** Adding `espressif/esp_lcd_st7701`, or committing `dependencies.lock` churn that affects Xtensa (Q6).

## Risks

- **Lane rate unresolved** (500/34 against 750/28). A wrong value gives a black or garbled panel that the headless checks cannot see; RDDPM only proves the command path. Mitigation: the values are board.yaml keys, so the second run tries the alternative (Q1).
- **Silicon v1.3 (engineering sample, end of life).** DSI, DPI and PPA errata on v1.x under ESP-IDF v6.0.1 are unverified. The board needs `chip_rev_min: "1.0"`.
- **PSRAM bandwidth.**
  - DPI scan-out reads about 46 MB/s continuously (480 × 800 × 2 × 60.5).
  - A full flush reads 768000 B and writes 768000 B, while app code also runs from PSRAM (ADR 072).
  - A DPI underrun shows only to a human (H1).
  - A software 90° rotation is cache-hostile: column-wise writes thrash the cache and may miss Q13. This is why Q4 picks the PPA.
- **PPA constraints.** The DMA2D needs cache-line-aligned buffers and sizes, and a partial-rect rotation needs correct block offsets: a mistake gives stripes only a human sees. ADR 072 already records that an invalidation discards whole cache lines.
- **Cache coherence.** CPU writes to the back-buffer must be written back before PPA or DMA reads them, and the CPU must never read the scan-out through a stale cache line.
- **Tearing.** A single scan-out buffer updated during scan-out tears animated apps (Q5).
- **Xtensa app regression.** The SDK change alters every libgfx `.dap` on the CardPuter and T-Embed. More call frames or wider loops on the drawing path can exhaust a tight app stack (LEG-37). AC12 measures RAM and stack, and the two-board run is mandatory.
- **Small layout.** At 480x800 the 8 px glyph is about 0.9 mm. Apps outside the layout-work set will be small, though functional; the ones the Guition profile ships were read for landscape assumptions (snake, waves, gfx_demo and settings size themselves from `FB_GET_INFO`; tetris shrinks its well until it fits its heap pool); H6 records the rest.
- **Launcher memory.** Its PSRAM pool was sized for 320x170. At 480x800 the back-buffer and wallpaper no longer fit beside the icon cache, so it degrades to STREAM or a smaller cache. On fb0, STREAM costs one `SET_POS` + `write` per drawn row (ADR 058 addendum), which may be visibly slow; R4 records the result.
- **Image sizes and RAM.** `esp_lcd`, PPA and DMA2D cost kernel image space (1.5 MB partition) and internal RAM for descriptors. More apps in a 1 MB sysbin may not fit (AC13, AC15, R5).
- **LDO conflicts.** Channel 3 must not be claimed elsewhere (the SDMMC slice takes channel 4). An acquire failure must refuse `/dev/fb0` with an errno, never abort.
- **Shared files.** Touching `board_info.h`, `vfs.c`, `CMakeLists.txt`, `Kconfig`, `screen_power.c` or `drv_shot.c` can shift Xtensa kernel bytes (AC14(b)).
- **No crash containment on RISC-V.** Any fault in the driver, `test_fb` or an app at 800 px reboots the board.
- **Research error.** The research's 48.4 Hz refresh figure is wrong; R2 uses 60.5 Hz.

## Open questions

- Q1 — DSI lane rate and DPI clock: (a) 500 Mbps / 34 MHz (EPH merged upstream, UMP "verified on hardware", Arduino and xiaozhi agree); (b) 750 / 28 (TMS, one BSP path).
  Default: (a), as board.yaml keys. If H1 shows no picture, a second run with (b) is a YAML edit only.
- Q2 — fb0 geometry. **Answered by the owner 2026-12-18:** revised the same day to portrait 480x800, rotation 0, scale 2 by the short side (the landscape choice is withdrawn).
- Q3 — Rotation direction: quarter turn 1 or 3.
  Default: `rotation: 0`, the same 0..3 convention as the ST7789 boards, owner bench check 2026-12-18 (1 showed the pattern turned). H1 confirms it on the new build.
- Q4 — Where the rotation happens and how buffers are placed:
  - (a) Rotation 0: the app buffer is the back one of the controller's two ESP-IDF DPI frame buffers (2 x 768000 B, PSRAM), swapped on vsync at `FB_FLUSH`. Other rotations: a logical back-buffer in PSRAM (768000 B, cache-line aligned) and the PPA rotating the flushed rect into the scan-out, after a write-back of that rect; nothing is visible before `FB_FLUSH`.
  - (b) The same buffers, but rotated by a CPU copy at flush.
  - (c) Two scan-out buffers swapped on vsync (+768000 B).

  Default: (a). The rotation is hardware work the P4 provides, avoids the cache-hostile column writes, and leaves the CPU free. (b) is accepted only if the PR's measurements show it within Q13 and the PPA path fails on v1.3 silicon. The choice and figures go in the ADR.
- Q5 — Is tearing acceptable in this slice?
  Default: yes. Q4(c) is the follow-up if animated apps show it.
- Q6 — Init sequence: (a) DuneOS's own pure-C table from EPH, sent through the `esp_lcd` DBI IO behind the HAL; (b) the `espressif/esp_lcd_st7701` managed component.
  Default: (a). The table is host-tested against its cited source (AC6), with no new managed component.
- Q7 — Kconfig gating: (a) `CONFIG_DUNEOS_DRV_FB` keeps meaning "a kernel `/dev/fb0` exists" (`capability_map`, `/board.info` `fb:`, ADR 047), plus a panel-backend choice visible only on the P4, so the Xtensa `sdkconfig` stays identical; (b) a separate top-level symbol.
  Default: (a), provided AC14(a) holds. `screen_power.c` and `drv_shot.c` must either build or compile out on the Guition.
- Q8 — Where the ESP-IDF DSI and PPA calls live.
  Default: a new `duneos/hal_*.h` with its implementation under `arch/riscv32/hal/`, compiled only for the DSI backend (ADR 072 decision 2). DSI and the PPA exist only on the P4 among the supported chips.
- Q9 — Backlight PWM frequency for the MP3202 EN.
  Default: the `board_facts` default (1000 Hz, `mode: pwm`, active high per SCH-3's pull-down). The luminance curve is not measured here.
- Q10 — Screen idle (PWR-01) on this board.
  Default: not in this slice. It is compiled out with no input source; the touch slice adds panel off/on for the DSI backend.
- Q11 — `shot` capture of `/dev/fb0`.
  Default: deferred to the SDMMC slice, and recorded as an open ROADMAP item.
- Q12 — Apps in flash (the board has no SD).
  Default: `test_fb`, `gfx_demo`, `splash`, `launcher`, `settings`, `snake`, `tetris` and `waves` in `apps_flash` of `guition-jc4880p443c-default`, as far as `dbt system size` allows; the most recently listed are dropped first if the sysbin margin is exceeded. `init_flash` stays `jtag_shell` only, because the launcher has nothing to navigate with. The other display apps are covered by AC9, AC10 and `buildall`.
- Q13 — Flush time budget.
  Default: a full-screen `FB_FLUSH` at or under 20 ms and an 80x48 rect at or under 10 ms (spaced flushes; the flip is deferred), measured in R3. A miss fails the slice unless the ADR justifies it with the measured PPA and software figures.
- Q14 — If the panel does not answer the RDDPM read over DSI.
  Default: the driver logs the read error and continues. The RDDPM part of R2 is waived, H1 is then the only proof of the command path, and the waiver goes in the ROADMAP row.
- Q15 — How libgfx and ui lift the 320 px limit without growing CardPuter RAM: (a) bounded stack row pieces (the current 640 B), with wider rows drawn piece by piece; (b) a per-context row buffer malloc'd at open from the `FB_GET_INFO` width; (c) raising `GFX_MAX_ROW_PX` to 800, which adds 960 B of stack per row buffer on every board.
  Default: (a). It adds no heap or stack on any board (AC12), keeps no-PSRAM apps' pools unchanged, and needs no allocation-failure path. `GFX_MAX_ROW_PX` is either renamed to a piece size or kept, with its comment no longer claiming to be the widest screen. (b) is the fallback only if measurements show (a) too slow at 800 px.
- Q16 — Layout work for the launcher path at 480x800.
  Default:
  - Text in the launcher, statusbar, carousel labels and splash is drawn at an integer glyph scale of `max(1, min(width, height) / 240)`: 1 on 135 and 170, 2 on 480. It comes from a ui helper, not a per-app constant.
  - The carousel's focused-icon cap grows with height (e.g. 128 px at 480) while giving exactly today's sizes at 135 and 170 (AC11). `board_facts.icon_sizes_for_height()` is changed the same way, so the flash generic icon sizes match.
  - The launcher manifest stays as it is. It degrades to its existing fallbacks (smaller cache, STREAM) and the board run records which (R4). A screen-sized launcher pool is a follow-up.
