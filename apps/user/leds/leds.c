/*
 * leds — a demo of the colour-maths SDK on the board's addressable strip.
 *
 * One list of settings (effect, palette, speed, intensity, brightness) drives
 * sdk/led's effect engine; the frame goes to /dev/ledstrip0 through led_strip_show()
 * and a row of cells on screen previews it. The last effect is a test pattern:
 * pixels 0..3 are red, green, blue and white, the rest off; on a one-pixel strip
 * it steps through the four colours, one second each, naming the one shown.
 *
 * Portable input only: every control is an INPUT_INTENT_*. PREV/NEXT move the
 * cursor, or change the value while the row is being edited (VALIDATE toggles);
 * ALT_PREV/ALT_NEXT change the value of the row under the cursor directly.
 * BACK leaves the edit, then the app, and closing the strip blanks it.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <time.h>

#include "duneos/board.h"
#include "duneos/gfx.h"
#include "duneos/input.h"
#include "duneos/led.h"
#include "duneos/led_fx.h"
#include "duneos/led_strip.h"
#include "duneos/ui.h"

extern void duneos_exit(int code);

#ifndef DUNEOS_LEDSTRIP_DEV
#error "leds needs the ledstrip capability (a board with a ws2812 or sk6812 entry in leds:)"
#endif

#define EFFECT_TEST   LED_FX_COUNT
#define EFFECTS       (LED_FX_COUNT + 1)
#define PREVIEW_CELLS 64
#define PREVIEW_H     18
#define ROW_H         11
#define FRAME_US      16000L
#define STEP          8

static const char *const k_effect[EFFECTS] = {
    "solid", "breathe", "blink", "rainbow", "rainbow cycle", "wipe", "theater chase",
    "scanner", "comet", "twinkle", "sparkle", "fire", "meteor", "gradient",
    "palette flow", "level", "status", "test pattern",
};
static const char *const k_palette[LED_PALETTE_COUNT] = {
    "rainbow", "party", "ocean", "forest", "cloud", "lava", "heat", "dune", "aurora",
};
static const char *const k_row[] = { "Effect", "Palette", "Speed", "Intensity", "Brightness" };
static const char *const k_test_name[4] = { "red", "green", "blue", "white" };

enum { ROW_EFFECT, ROW_PALETTE, ROW_SPEED, ROW_INTENSITY, ROW_BRIGHT, ROWS };

typedef struct {
    int      effect, palette;
    uint8_t  speed, intensity, bright;
    int      row;
    bool     editing;
} sel_t;

static sel_t           s_sel = { LED_FX_RAINBOW_CYCLE, LED_PALETTE_RAINBOW, 128, 128, 96, 0, false };
static led_strip_t     s_strip;
static led_rgb16_t     s_frame[LED_STRIP_MAX_PIXELS];
static uint32_t        s_state[(16 + 2 * LED_STRIP_MAX_PIXELS) / 4 + 2];
static led_palette16_t s_pal;
static ui_t           *s_ui;
static int             s_w;

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint32_t)ts.tv_sec * 1000u + (uint32_t)ts.tv_nsec / 1000000u);
}

static uint8_t step_u8(uint8_t v, int dir)
{
    int n = (int)v + dir * STEP;
    return (uint8_t)(n < 0 ? 0 : n > 255 ? 255 : n);
}

static int wrap(int v, int dir, int n)
{
    return (v + dir + n) % n;
}

static void effect_changed(void)
{
    if (s_sel.effect == EFFECT_TEST) return;
    led_fx_reset((led_fx_id_t)s_sel.effect, s_state, s_strip.info.count);
}

static void palette_changed(void)
{
    led_palette16_builtin(&s_pal, (led_palette_id_t)s_sel.palette);
}

static void change(int dir)
{
    switch (s_sel.row) {
    case ROW_EFFECT:    s_sel.effect = wrap(s_sel.effect, dir, EFFECTS); effect_changed(); break;
    case ROW_PALETTE:   s_sel.palette = wrap(s_sel.palette, dir, LED_PALETTE_COUNT); palette_changed(); break;
    case ROW_SPEED:     s_sel.speed = step_u8(s_sel.speed, dir); break;
    case ROW_INTENSITY: s_sel.intensity = step_u8(s_sel.intensity, dir); break;
    case ROW_BRIGHT:    s_sel.bright = step_u8(s_sel.bright, dir);
                        s_strip.brightness16 = (uint16_t)(s_sel.bright * 257u); break;
    default: break;
    }
}

/* *shown is the test colour on show, or -1 when the strip shows all four at once. */
static void render_test(uint32_t now, int *shown)
{
    static const led_rgb16_t k_col[4] = {
        { 65535, 0, 0 }, { 0, 65535, 0 }, { 0, 0, 65535 }, { 65535, 65535, 65535 },
    };
    uint16_t n = s_strip.info.count;
    memset(s_frame, 0, sizeof(s_frame[0]) * n);
    if (n == 1) {
        *shown = (int)((now / 1000u) % 4u);
        s_frame[0] = k_col[*shown];
    } else {
        *shown = -1;
        for (uint16_t i = 0; i < 4 && i < n; i++) s_frame[i] = k_col[i];
    }
}

static void render_fx(uint32_t now)
{
    led_fx_params_t p;
    led_fx_params_default(&p);
    p.speed = s_sel.speed;
    p.intensity = s_sel.intensity;
    p.ncolors = 3;
    p.palette = &s_pal;
    p.color[0] = led_palette16_get(&s_pal, 0, 255, LED_PAL_CLAMP);
    p.color[1] = led_palette16_get(&s_pal, 128, 255, LED_PAL_CLAMP);
    p.color[2] = led_palette16_get(&s_pal, 255, 255, LED_PAL_CLAMP);
    p.arg = s_sel.effect == LED_FX_STATUS ? (uint16_t)((s_sel.intensity * 5u) >> 8)
                                          : (uint16_t)(s_sel.intensity * 257u);
    led_segment_t all = { 0, s_strip.info.count, 0 };
    led_fx_render((led_fx_id_t)s_sel.effect, &all, &p, now, s_state, s_frame);
}

static uint16_t cell_color(led_rgb16_t px)
{
    uint16_t b = s_strip.brightness16;
    return GFX_RGB(led_linear16_to_srgb8(led_apply_brightness16(px.r, b)),
                   led_linear16_to_srgb8(led_apply_brightness16(px.g, b)),
                   led_linear16_to_srgb8(led_apply_brightness16(px.b, b)));
}

static void draw_preview(int y)
{
    int n = s_strip.info.count;
    int cells = n < PREVIEW_CELLS ? n : PREVIEW_CELLS;
    int cw = s_w / cells;
    int x0 = (s_w - cw * cells) / 2;
    for (int i = 0; i < cells; i++)
        gfx_rect(ui_gfx(s_ui), x0 + i * cw, y, cw, PREVIEW_H, cell_color(s_frame[i * n / cells]));
}

static void draw_menu(int y, int test_shown)
{
    const ui_theme_t *t = ui_theme(s_ui);
    char val[40];
    for (int r = 0; r < ROWS; r++) {
        switch (r) {
        case ROW_EFFECT:    snprintf(val, sizeof(val), "%s", k_effect[s_sel.effect]); break;
        case ROW_PALETTE:   snprintf(val, sizeof(val), "%s", k_palette[s_sel.palette]); break;
        case ROW_SPEED:     snprintf(val, sizeof(val), "%u", (unsigned)s_sel.speed); break;
        case ROW_INTENSITY: snprintf(val, sizeof(val), "%u", (unsigned)s_sel.intensity); break;
        default:            snprintf(val, sizeof(val), "%u", (unsigned)s_sel.bright); break;
        }
        char line[64];
        snprintf(line, sizeof(line), "%-10s %c%s%c", k_row[r],
                 r == s_sel.row && s_sel.editing ? '<' : ' ', val,
                 r == s_sel.row && s_sel.editing ? '>' : ' ');
        bool on = r == s_sel.row;
        ui_label(s_ui, 4, y + r * ROW_H, s_w - 8, line, UI_ALIGN_LEFT,
                 on ? t->accent_fg : t->fg, on ? t->accent : t->bg);
    }
    char note[40] = "";
    if (s_sel.effect == EFFECT_TEST)
        snprintf(note, sizeof(note), "%s", test_shown >= 0 ? k_test_name[test_shown]
                                                           : "red green blue white");
    ui_label(s_ui, 4, y + ROWS * ROW_H + 2, s_w - 8, note, UI_ALIGN_LEFT, t->fg, t->bg);
}

static void draw_hint(const duneos_input_t *in)
{
    const char *ok = duneos_input_intent_label(&in->topo, INPUT_INTENT_VALIDATE);
    const char *back = duneos_input_intent_label(&in->topo, INPUT_INTENT_BACK);
    char hint[64];
    snprintf(hint, sizeof(hint), "%s edit  %s %s", ok ? ok : "", back ? back : "",
             s_sel.editing ? "done" : "exit");
    ui_statusbar(s_ui, hint);
}

/* Returns 1 to quit. */
static int on_intent(uint8_t kind)
{
    switch (kind) {
    case INPUT_INTENT_PREV:     if (s_sel.editing) change(-1); else s_sel.row = wrap(s_sel.row, -1, ROWS); break;
    case INPUT_INTENT_NEXT:     if (s_sel.editing) change(1);  else s_sel.row = wrap(s_sel.row, 1, ROWS);  break;
    case INPUT_INTENT_ALT_PREV: change(-1); break;
    case INPUT_INTENT_ALT_NEXT: change(1);  break;
    case INPUT_INTENT_VALIDATE: s_sel.editing = !s_sel.editing; break;
    case INPUT_INTENT_BACK:
        if (s_sel.editing) { s_sel.editing = false; break; }
        return 1;
    default: break;
    }
    return 0;
}

void app_main(void)
{
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) duneos_exit(10);
    s_ui = ui_create(g);
    duneos_input_t in;
    if (!s_ui || duneos_input_open(&in) != 0) {
        if (s_ui) ui_destroy(s_ui);
        gfx_close(g);
        duneos_exit(11);
    }
    int rc = led_strip_open(DUNEOS_LEDSTRIP_DEV, &s_strip);
    if (rc < 0) {
        ui_message(s_ui, "leds", rc == -EBUSY ? "The strip is in use." : "No LED strip.");
        ui_flush(s_ui);
        duneos_input_close(&in);
        ui_destroy(s_ui);
        gfx_close(g);
        duneos_exit(12);
    }
    s_strip.brightness16 = (uint16_t)(s_sel.bright * 257u);
    palette_changed();
    effect_changed();
    s_w = ui_screen_w(s_ui);

    const int bar_h = 8 + 2 * ui_theme(s_ui)->pad;
    const int preview_y = bar_h + 3;
    const int menu_y = preview_y + PREVIEW_H + 4;
    bool dirty = true;
    int frames = 0, test_shown = -1, last_shown = -2;

    int ifd = duneos_input_fd(&in);
    for (;;) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ifd, &rf);
        struct timeval tv = { 0, FRAME_US };
        if (duneos_input_select(ifd + 1, &rf, &tv) > 0) {
            duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
            int n = duneos_input_read(&in, it, INPUT_INTENT_BATCH_MAX);
            if (n < 0) break;
            int quit = 0;
            for (int i = 0; i < n && !quit; i++) quit = on_intent(it[i].kind);
            if (quit) break;
            dirty = true;
        }

        uint32_t now = now_ms();
        if (s_sel.effect == EFFECT_TEST) render_test(now, &test_shown);
        else render_fx(now);
        led_strip_show(&s_strip, s_frame, now);

        if (dirty) {
            ui_clear(s_ui);
            ui_titlebar(s_ui, "LED strip");
            draw_hint(&in);
        }
        if (dirty || (frames & 3) == 0) draw_preview(preview_y);
        if (dirty || test_shown != last_shown) {
            draw_menu(menu_y, test_shown);
            last_shown = test_shown;
        }
        dirty = false;
        frames++;
    }

    led_strip_close(&s_strip);
    duneos_input_close(&in);
    ui_destroy(s_ui);
    gfx_close(g);
    duneos_exit(0);
}
