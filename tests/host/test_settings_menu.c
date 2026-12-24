/*
 * BENCH-FIX-01: a Settings action menu repaints when its highlight moves.
 * The shipped settings_menu.c, ui_action_menu.c and ui_action_menu_draw.c run
 * against a recording display: only the pixel primitives are replaced.
 */
#include <stdbool.h>
#include <stdint.h>

#include "duneos/ui.h"
#include "duneos/ui_action_menu.h"
#include "../../apps/user/settings/settings_menu.h"
#include "tassert.h"

#define ACCENT 0xF81F
#define PANEL  0x1111
#define ROWS   8

struct ui { int unused; };

static ui_theme_t s_theme = { .bg = 0x0001, .fg = 0xFFFF, .accent = ACCENT,
                              .accent_fg = 0x0000, .panel_bg = PANEL, .pad = 2 };
static struct ui s_ui;
static int s_rect_y[64];
static uint16_t s_rect_c[64];
static int s_nrect;

const ui_theme_t *ui_theme(const ui_t *ui) { (void)ui; return &s_theme; }
gfx_ctx_t *ui_gfx(const ui_t *ui) { (void)ui; return NULL; }
void ui_panel(ui_t *ui, int x, int y, int w, int h, bool border)
{ (void)ui; (void)x; (void)y; (void)w; (void)h; (void)border; }
void ui_label(ui_t *ui, int x, int y, int w, const char *s, ui_align_t align,
              uint16_t fg, uint16_t bg)
{ (void)ui; (void)x; (void)y; (void)w; (void)s; (void)align; (void)fg; (void)bg; }
void gfx_rect(gfx_ctx_t *ctx, int x, int y, int w, int h, uint16_t color)
{
    (void)ctx; (void)x; (void)w; (void)h;
    if (s_nrect < 64) { s_rect_y[s_nrect] = y; s_rect_c[s_nrect] = color; s_nrect++; }
}

static ui_action_t s_items[4] = {
    { 1, "Open Wi-Fi" }, { 2, "AP: turn on" }, { 3, "SSID" }, { 4, "Passphrase" },
};

static int accent_row(const ui_action_menu_t *m)
{
    int found = -1;
    for (int i = 0; i < s_nrect; i++)
        if (s_rect_c[i] == ACCENT) found = (s_rect_y[i] - (m->y + s_theme.pad)) / UI_ACTION_MENU_ROW_H;
    return found;
}

static int accent_count(void)
{
    int n = 0;
    for (int i = 0; i < s_nrect; i++) if (s_rect_c[i] == ACCENT) n++;
    return n;
}

static int feed_and_draw(ui_action_menu_t *m, int kind)
{
    duneos_intent_t it = { kind, 0, 0 };
    bool redraw = false;
    sm_menu_feed(m, &it, &redraw);
    s_nrect = 0;
    if (redraw) ui_action_menu_draw(&s_ui, m);
    return redraw;
}

static void run_menu(int count)
{
    ui_action_menu_t m;
    ui_action_menu_init(&m, 0, 0, 120, count * UI_ACTION_MENU_ROW_H + 2 * s_theme.pad,
                        NULL, s_items, count);
    s_nrect = 0;
    ui_action_menu_draw(&s_ui, &m);
    CHECK_INT(accent_row(&m), 0);

    CHECK(feed_and_draw(&m, INPUT_INTENT_NEXT));
    CHECK_INT(accent_count(), 1);
    CHECK_INT(accent_row(&m), 1);

    CHECK(feed_and_draw(&m, INPUT_INTENT_PREV));
    CHECK_INT(accent_row(&m), 0);

    CHECK(!feed_and_draw(&m, INPUT_INTENT_PREV));
    CHECK_INT(s_nrect, 0);
}

static void test_the_network_menu_highlight_follows(void) { run_menu(4); }
static void test_the_sd_card_menu_highlight_follows(void) { run_menu(2); }

static void test_a_chosen_item_is_not_a_redraw(void)
{
    ui_action_menu_t m;
    bool redraw = true;
    ui_action_menu_init(&m, 0, 0, 120, 60, NULL, s_items, 4);
    duneos_intent_t it = { INPUT_INTENT_VALIDATE, 0, 0 };
    CHECK_INT(sm_menu_feed(&m, &it, &redraw), 1);
    CHECK(!redraw);
}

int main(void)
{
    (void)ROWS;
    test_the_network_menu_highlight_follows();
    test_the_sd_card_menu_highlight_follows();
    test_a_chosen_item_is_not_a_redraw();
    return t_report("test_settings_menu");
}
