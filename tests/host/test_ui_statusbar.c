/*
 * sdk/ui/ui_statusbar.c: what the bar paints for each combination of ambient
 * blobs, pinned as a checksum of the pixels. The shipped gfx.c, gfx_alpha.c,
 * ui.c, ui_themes.c (through theme_model.c, which serves the theme file from
 * memory) and ui_statusbar.c draw into an offscreen canvas; only the
 * file reads (the ambient blobs), the clock and the prefs are replaced, so the
 * suite behaves the same on a clean checkout and where bspgen has run.
 */
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>

#include "duneos/ambient.h"
#include "tassert.h"

#define open           t_open
#define read           t_read
#define close          t_close
#define clock_gettime  t_clock_gettime
#define ioctl          t_ioctl
#define write          t_write

static int  t_open(const char *path, int flags, ...);
static long t_read(int fd, void *buf, unsigned long n);
static int  t_close(int fd);
static int  t_clock_gettime(clockid_t id, struct timespec *ts);
__attribute__((noipa)) static int t_ioctl(int fd, unsigned long req, ...) { (void)fd; (void)req; return -1; }
static long t_write(int fd, const void *buf, unsigned long n) { (void)fd; (void)buf; return (long)n; }

#include "duneos/battery_ioctl.h"

#include "../../sdk/display/gfx.c"
#include "../../sdk/display/gfx_alpha.c"
#include "theme_model.c"

#define open           t_open
#define read           t_read
#define close          t_close
#include "../../sdk/ui/ui.c"
#include "../../sdk/ui/ui_statusbar.c"

#define SCREEN_W 240
#define SCREEN_H 135

disp_ctx_t *disp_open(void) { return NULL; }
uint16_t disp_width(const disp_ctx_t *c)  { (void)c; return 0; }
uint16_t disp_height(const disp_ctx_t *c) { (void)c; return 0; }
void disp_close(disp_ctx_t *c) { (void)c; }
int disp_fill_area(disp_ctx_t *c, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                   uint16_t color)
{
    (void)c; (void)x; (void)y; (void)w; (void)h; (void)color;
    return -1;
}

void disp_write_area(disp_ctx_t *c, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                     const uint16_t *px) { (void)c; (void)x; (void)y; (void)w; (void)h; (void)px; }
int duneos_pref_get(const char *key, char *out, size_t outsz) { (void)key; (void)out; (void)outsz; return -ENOENT; }
int duneos_pref_set(const char *key, const char *value) { (void)key; (void)value; return 0; }

enum { FD_BASE = 100, BLOBS = 6, B_CAPACITY = 3, B_VOLTAGE = 4, B_PRESENT = 5 };

static struct { const char *path; unsigned char data[64]; size_t len; bool present; } s_blob[BLOBS] = {
    { BATTERY_SYS_DIR "status", { 0 }, 0, false },
    { AMBIENT_WIFI_PATH,    { 0 }, sizeof(ambient_wifi_t), false },
    { AMBIENT_KBD_PATH,     { 0 }, sizeof(ambient_kbd_t),  false },
    { BATTERY_SYS_DIR "capacity", { 0 }, 0, false },
    { BATTERY_SYS_DIR "voltage_now", { 0 }, 0, false },
    { BATTERY_SYS_DIR "present", { 0 }, 0, false },
};
static time_t s_now;

static int t_open(const char *path, int flags, ...)
{
    (void)flags;
    for (int i = 0; i < BLOBS; i++)
        if (strcmp(path, s_blob[i].path) == 0 && s_blob[i].present) return FD_BASE + i;
    return -1;
}

static long t_read(int fd, void *buf, unsigned long n)
{
    int i = fd - FD_BASE;
    if (i < 0 || i >= BLOBS) return -1;
    if (n > s_blob[i].len) n = s_blob[i].len;
    memcpy(buf, s_blob[i].data, n);
    return (long)n;
}

static int t_close(int fd) { (void)fd; return 0; }

static int t_clock_gettime(clockid_t id, struct timespec *ts)
{
    (void)id;
    ts->tv_sec = s_now;
    ts->tv_nsec = 0;
    return 0;
}

static void set_battery(int pct, int status)
{
    static const char *const names[] = { "Discharging\n", "Charging\n", "Full\n" };
    s_blob[0].len = strlen(names[status]);
    memcpy(s_blob[0].data, names[status], s_blob[0].len);
    s_blob[B_CAPACITY].len = (size_t)snprintf((char *)s_blob[B_CAPACITY].data, 64, "%d\n", pct);
    s_blob[B_VOLTAGE].len  = (size_t)snprintf((char *)s_blob[B_VOLTAGE].data, 64, "3900000\n");
    s_blob[B_PRESENT].len = (size_t)snprintf((char *)s_blob[B_PRESENT].data, 64, "1\n");
    for (int i = 0; i < BLOBS; i++)
        if (i == 0 || i >= B_CAPACITY) s_blob[i].present = true;
}

static void set_wifi(int state, int rssi)
{
    ambient_wifi_t w;
    memset(&w, 0, sizeof w);
    w.state = (uint8_t)state;
    w.rssi_dbm = (int8_t)rssi;
    memcpy(s_blob[1].data, &w, sizeof w);
    s_blob[1].present = true;
}

static void set_kbd(int locks, int oneshot)
{
    ambient_kbd_t k = { .locks = (uint8_t)locks, .oneshot = (uint8_t)oneshot };
    memcpy(s_blob[2].data, &k, sizeof k);
    s_blob[2].present = true;
}

static void clear_all(void)
{
    for (int i = 0; i < BLOBS; i++) s_blob[i].present = false;
    s_now = 0;
}

static uint32_t paint(const char *title, bool over)
{
    gfx_ctx_t *cv = gfx_canvas_new(SCREEN_W, SCREEN_H);
    ui_t *ui = ui_create(cv);
    gfx_rect(cv, 0, 0, SCREEN_W, SCREEN_H, 0x39E7);
    if (over) ui_set_blend(ui, &gfx_blend_ops, NULL, NULL), ui_set_over(ui, true);
    ui_statusbar_top(ui, title);
    uint32_t h = 2166136261u;
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
        h ^= cv->buf[i] & 0xFFu; h *= 16777619u;
        h ^= cv->buf[i] >> 8;    h *= 16777619u;
    }
    ui_destroy(ui);
    gfx_canvas_free(cv);
    return h;
}

/* Checksums of the 240x135 canvas (FNV-1a over the RGB565 pixels): the states
 * without a clock as drawn before SDK-SLIM-01, those with one since the clock
 * moved to the middle of the bar. */
static void test_the_bar_per_state(void)
{
    clear_all();
    CHECK_INT(paint(NULL, false), paint(NULL, false));
    uint32_t empty = paint("Home", false);

    set_battery(73, BATTERY_DISCHARGING);
    uint32_t batt = paint("Home", false);
    CHECK(batt != empty);

    s_now = 1700000000 + 13 * 3600 + 7 * 60;
    uint32_t clk = paint("Home", false);
    CHECK(clk != batt);

    set_wifi(AMBIENT_WIFI_UP, -60);
    set_kbd(AMBIENT_MOD_ALT | AMBIENT_MOD_SHIFT, AMBIENT_MOD_SHIFT);
    uint32_t full = paint("Settings", false);
    uint32_t full_over = paint("Settings", true);
    CHECK(full != clk);
    CHECK(full_over != full);

    set_battery(15, BATTERY_CHARGING);
    set_wifi(AMBIENT_WIFI_CONNECTING, 0);
    set_kbd(AMBIENT_MOD_FN | AMBIENT_MOD_CTRL | AMBIENT_MOD_ALT | AMBIENT_MOD_SHIFT, 0);
    uint32_t low = paint(NULL, false);
    uint32_t low_over = paint(NULL, true);

    set_battery(100, BATTERY_FULL);
    set_wifi(AMBIENT_WIFI_UP, -90);
    uint32_t topped = paint("A rather long title that cannot fit the bar", false);

    CHECK_INT(empty,     0xb8a1c934u);
    CHECK_INT(batt,      0xc49979edu);
    CHECK_INT(clk,       0x8dd328e4u);
    CHECK_INT(full,      0xe8a4342eu);
    CHECK_INT(full_over, 0x30a5a6bbu);
    CHECK_INT(low,       0x11d83810u);
    CHECK_INT(low_over,  0x8f2a65f8u);
    CHECK_INT(topped,    0xf4addbc5u);
}

/* The clock alone: its glyphs lie inside the 40 px box centred on the bar. */
static void test_the_clock_is_centred(void)
{
    clear_all();
    s_now = 1700000000 + 13 * 3600 + 7 * 60;
    gfx_ctx_t *cv = gfx_canvas_new(SCREEN_W, SCREEN_H);
    ui_t *ui = ui_create(cv);
    ui_statusbar_top(ui, NULL);
    int bar_h = ui_theme(ui)->pad * 2 + 8;
    uint16_t bg = cv->buf[0];
    int lo = SCREEN_W, hi = -1;
    for (int y = 0; y < bar_h; y++)
        for (int x = 0; x < SCREEN_W; x++)
            if (cv->buf[y * SCREEN_W + x] != bg) {
                if (x < lo) lo = x;
                if (x > hi) hi = x;
            }
    CHECK(hi >= 0);
    CHECK(lo >= (SCREEN_W - 40) / 2);
    CHECK(hi < (SCREEN_W + 40) / 2);
    CHECK(lo + hi >= SCREEN_W - 8 && lo + hi <= SCREEN_W + 8);
    ui_destroy(ui);
    gfx_canvas_free(cv);
}

static void test_poll_repaints_only_on_change(void)
{
    clear_all();
    gfx_ctx_t *cv = gfx_canvas_new(SCREEN_W, SCREEN_H);
    ui_t *ui = ui_create(cv);

    CHECK_INT(ui_statusbar_top_poll(ui, "x"), 1);
    CHECK_INT(ui_statusbar_top_poll(ui, "x"), 0);
    set_battery(50, BATTERY_DISCHARGING);
    CHECK_INT(ui_statusbar_top_poll(ui, "x"), 1);
    CHECK_INT(ui_statusbar_top_poll(ui, "x"), 0);
    set_kbd(AMBIENT_MOD_FN, 0);
    CHECK_INT(ui_statusbar_top_poll(ui, "x"), 1);
    s_now = 1700000000 + 60;
    CHECK_INT(ui_statusbar_top_poll(ui, "x"), 1);
    CHECK_INT(ui_statusbar_top_poll(ui, "x"), 0);

    ui_destroy(ui);
    gfx_canvas_free(cv);
}

#ifdef DUNEOS_DISPLAY_CORNER_RADIUS
/* How many pixels behind a rounded corner carry anything but the bar's colour. */
static int behind_a_corner(const gfx_ctx_t *cv, int w, int h, int bar_h)
{
    const int r = DUNEOS_DISPLAY_CORNER_RADIUS;
    int lost = 0;
    for (int y = 0; y < h; y++) {
        int ey = y < h - 1 - y ? y : h - 1 - y;
        if (ey >= bar_h) continue;
        for (int x = 0; x < w; x++) {
            int ex = x < w - 1 - x ? x : w - 1 - x;
            if (ex >= r || ey >= r || (r - ex) * (r - ex) + (r - ey) * (r - ey) <= r * r) continue;
            lost += cv->buf[y * w + x] != cv->buf[(y < bar_h ? 0 : h - 1) * w + w / 2];
        }
    }
    return lost;
}

static void test_no_bar_text_is_behind_a_corner(void)
{
    static const int k_size[][2] = { { 320, 172 }, { 172, 320 } };
    static const char k_long[] = "MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMM";
    clear_all();
    set_battery(50, BATTERY_DISCHARGING);
    for (int i = 0; i < 2; i++) {
        int w = k_size[i][0], h = k_size[i][1];
        gfx_ctx_t *cv = gfx_canvas_new(w, h);
        ui_t *ui = ui_create(cv);
        int bar_h = ui_theme(ui)->pad * 2 + 8;
        ui_statusbar_top(ui, k_long);
        ui_statusbar(ui, k_long);
        CHECK_INT(behind_a_corner(cv, w, h, bar_h), 0);
        CHECK(cv->buf[(h - 1) * w] == cv->buf[(h - 1) * w + w / 2]);     /* the colour goes to the edge */
        ui_titlebar(ui, k_long);
        CHECK_INT(behind_a_corner(cv, w, h, bar_h), 0);
        ui_destroy(ui);
        gfx_canvas_free(cv);
    }
}

int main(void)
{
    theme_model_use_table();
    test_no_bar_text_is_behind_a_corner();
    return t_report("test_ui_statusbar_round");
}
#else
int main(void)
{
    theme_model_use_table();
    test_the_bar_per_state();
    test_the_clock_is_centred();
    test_poll_repaints_only_on_change();
    return t_report("test_ui_statusbar");
}
#endif
