/*
 * apps/user/settings/settings_model.c — the Settings app's pure half, compiled
 * from the shipped source: board.info lookup, panel visibility, formatting.
 */

#include <errno.h>
#include <stddef.h>

#include "duneos/ui_themes.h"
#include "settings_model.h"
#include "tassert.h"

/* ui_themes.c, which supplies the palette names, asks libdune for the pref. */
int duneos_pref_get(const char *key, char *out, size_t outsz)
{ (void)key; (void)out; (void)outsz; return -ENOENT; }
int duneos_pref_set(const char *key, const char *value)
{ (void)key; (void)value; return -ENODEV; }

static const char k_info[] =
    "board: m5stack-cardputer\n"
    "display: st7789\n"
    "width: 240\n"
    "height: 135\n"
    "display_bl: 38\n"
    "display_rotation: 1\n"
    "i2c0_scl: 9";               /* truncated: no final newline */

static void test_info_lookup(void)
{
    char v[32];

    CHECK_INT(sm_info_get(k_info, "board", v, sizeof(v)), 17);
    CHECK_STR(v, "m5stack-cardputer");
    CHECK_INT(sm_info_get(k_info, "width", v, sizeof(v)), 3);
    CHECK_STR(v, "240");

    CHECK_INT(sm_info_get(k_info, "version", v, sizeof(v)), -1);
    CHECK_STR(v, "");

    CHECK_INT(sm_info_get(k_info, "display", v, sizeof(v)), 6);
    CHECK_STR(v, "st7789");
    CHECK_INT(sm_info_get(k_info, "display_bl", v, sizeof(v)), 2);
    CHECK_STR(v, "38");
    CHECK_INT(sm_info_get(k_info, "display_b", v, sizeof(v)), -1);
    CHECK_INT(sm_info_get(k_info, "rotation", v, sizeof(v)), -1);

    CHECK_INT(sm_info_get(k_info, "i2c0_scl", v, sizeof(v)), 1);
    CHECK_STR(v, "9");

    char small[4];
    CHECK_INT(sm_info_get(k_info, "board", small, sizeof(small)), 3);
    CHECK_STR(small, "m5s");

    CHECK_INT(sm_info_get("", "board", v, sizeof(v)), -1);
    CHECK_INT(sm_info_get("board:\n", "board", v, sizeof(v)), 0);
    CHECK_STR(v, "");
    CHECK_INT(sm_info_get("board: x\r\n", "board", v, sizeof(v)), 1);
    CHECK_STR(v, "x");
}

static int count_visible(const sm_caps_t *c, int panel)
{
    int ids[SM_PANEL_COUNT];
    int n = sm_visible_panels(c, ids);
    int hits = 0;
    for (int i = 0; i < n; i++)
        if (ids[i] == panel) hits++;
    return hits;
}

static void test_visibility(void)
{
    sm_caps_t none = { false, false, false, false };
    sm_caps_t all  = { true, true, true, true };

    CHECK(!sm_panel_visible(SM_BATTERY, &none));
    CHECK(sm_panel_visible(SM_BATTERY, &all));

    CHECK(!sm_mount_visible("/sd", &none));
    CHECK(sm_mount_visible("/sd", &all));
    CHECK(sm_mount_visible("/", &none));
    CHECK(sm_mount_visible("/data", &none));
    CHECK(sm_mount_visible("/sdx", &none));
    CHECK(sm_mount_visible("/tmp", &none));

    CHECK(!sm_panel_visible(SM_NETWORK, &none));
    sm_caps_t state_only = { false, false, true, false };
    sm_caps_t app_only   = { false, false, false, true };
    CHECK(sm_panel_visible(SM_NETWORK, &state_only));
    CHECK(sm_panel_visible(SM_NETWORK, &app_only));

    CHECK(sm_panel_visible(SM_INPUT, &none));
    CHECK(sm_panel_visible(SM_ABOUT, &none));
    CHECK(sm_panel_visible(SM_INPUT, &all));
    CHECK(sm_panel_visible(SM_ABOUT, &all));
    CHECK(!sm_panel_visible(SM_PANEL_COUNT, &all));
    CHECK(!sm_panel_visible(-1, &all));

    int ids[SM_PANEL_COUNT];
    CHECK_INT(sm_visible_panels(&all, ids), SM_PANEL_COUNT);
    CHECK_INT(ids[0], SM_ABOUT);
    CHECK_INT(ids[SM_PANEL_COUNT - 1], SM_RESTART);
    CHECK_INT(sm_visible_panels(&none, ids), SM_PANEL_COUNT - 3);
    CHECK_INT(ids[3], SM_THEME);
    CHECK_INT(count_visible(&none, SM_BATTERY), 0);
    CHECK_INT(count_visible(&none, SM_NETWORK), 0);
    CHECK_INT(count_visible(&none, SM_ABOUT), 1);
    CHECK_INT(count_visible(&none, SM_INPUT), 1);
}

static void test_bytes(void)
{
    char s[24];
    sm_fmt_bytes(0, s, sizeof(s));                       CHECK_STR(s, "0 B");
    sm_fmt_bytes(1023, s, sizeof(s));                    CHECK_STR(s, "1023 B");
    sm_fmt_bytes(1024, s, sizeof(s));                    CHECK_STR(s, "1.0 KiB");
    sm_fmt_bytes(1536, s, sizeof(s));                    CHECK_STR(s, "1.5 KiB");
    sm_fmt_bytes(1048575, s, sizeof(s));                 CHECK_STR(s, "1023.9 KiB");
    sm_fmt_bytes(1048576, s, sizeof(s));                 CHECK_STR(s, "1.0 MiB");
    sm_fmt_bytes(3u * 1048576u + 524288u, s, sizeof(s)); CHECK_STR(s, "3.5 MiB");
    sm_fmt_bytes(1073741824ull, s, sizeof(s));           CHECK_STR(s, "1.0 GiB");
    sm_fmt_bytes(32ull << 30, s, sizeof(s));             CHECK_STR(s, "32.0 GiB");
    sm_fmt_bytes(1ull << 40, s, sizeof(s));              CHECK_STR(s, "1024.0 GiB");
}

static void test_uptime(void)
{
    char s[24];
    sm_fmt_uptime(0, s, sizeof(s));       CHECK_STR(s, "0s");
    sm_fmt_uptime(59, s, sizeof(s));      CHECK_STR(s, "59s");
    sm_fmt_uptime(65, s, sizeof(s));      CHECK_STR(s, "1m 05s");
    sm_fmt_uptime(3600, s, sizeof(s));    CHECK_STR(s, "1h 00m");
    sm_fmt_uptime(86399, s, sizeof(s));   CHECK_STR(s, "23h 59m");
    sm_fmt_uptime(86400, s, sizeof(s));   CHECK_STR(s, "1d 00h 00m");
    sm_fmt_uptime(2 * 86400 + 3 * 3600 + 4 * 60 + 5, s, sizeof(s));
    CHECK_STR(s, "2d 03h 04m");
}

static void test_time(void)
{
    char s[24];
    CHECK(!sm_time_is_set(0));
    CHECK(!sm_time_is_set(SM_EPOCH_SET - 1));
    CHECK(sm_time_is_set(1700000000));

    sm_fmt_utc(0, s, sizeof(s));          CHECK_STR(s, "not set");
    sm_fmt_utc(12345, s, sizeof(s));      CHECK_STR(s, "not set");
    sm_fmt_utc(1700000000, s, sizeof(s)); CHECK_STR(s, "2023-11-14 22:13");
    sm_fmt_utc(1709210096, s, sizeof(s)); CHECK_STR(s, "2024-02-29 12:34");
    sm_fmt_utc(1798761599, s, sizeof(s)); CHECK_STR(s, "2026-12-31 23:59");
    sm_fmt_utc(4102444800LL, s, sizeof(s)); CHECK_STR(s, "2100-01-01 00:00");
    /* The unsigned 32-bit date arithmetic ends in 2106. */
    sm_fmt_utc(4294967296LL, s, sizeof(s)); CHECK_STR(s, "not set");
}

static void test_window(void)
{
    CHECK_INT(sm_window_top(0, 0, 9, 8), 0);
    CHECK_INT(sm_window_top(7, 0, 9, 8), 0);
    CHECK_INT(sm_window_top(8, 0, 9, 8), 1);
    CHECK_INT(sm_window_top(1, 1, 9, 8), 1);
    CHECK_INT(sm_window_top(0, 1, 9, 8), 0);
    CHECK_INT(sm_window_top(5, 0, 5, 8), 0);
    CHECK_INT(sm_window_top(3, 0, 9, 0), 0);
    CHECK_INT(sm_window_top(4, 7, 9, 3), 4);
    CHECK_INT(sm_window_top(8, 6, 9, 3), 6);
    /* A stale top past the last full window is pulled back to it. */
    CHECK_INT(sm_window_top(7, 7, 9, 3), 6);
    CHECK_INT(sm_window_top(8, 8, 9, 3), 6);
}

/* SM_APP_VERSION repeats the manifest's version: — read the tracked duneos.yaml
 * (path from the Makefile) and fail when the two part. */
static void test_version_matches_manifest(void)
{
    FILE *f = fopen(SETTINGS_MANIFEST, "r");
    CHECK(f != NULL);
    if (!f) return;
    char line[128], ver[32] = "";
    while (fgets(line, sizeof(line), f))
        if (strncmp(line, "version:", 8) == 0 &&
            sscanf(line + 8, " \"%31[^\"]\"", ver) == 1)
            break;
    fclose(f);
    CHECK_STR(ver, SM_APP_VERSION);
}

/* SETTINGS-02: the Theme panel is always there, right after Display, and
 * lists the system themes in table order. */
static void test_theme_panel(void)
{
    sm_caps_t none = { false, false, false, false };
    sm_caps_t all  = { true, true, true, true };
    sm_caps_t some = { true, false, false, true };
    const sm_caps_t *snaps[] = { &none, &all, &some };

    for (unsigned i = 0; i < sizeof(snaps) / sizeof(snaps[0]); i++) {
        int ids[SM_PANEL_COUNT];
        int n = sm_visible_panels(snaps[i], ids);
        int at = -1;
        for (int k = 0; k < n; k++)
            if (ids[k] == SM_THEME) at = k;
        CHECK(sm_panel_visible(SM_THEME, snaps[i]));
        CHECK(at > 0);
        if (at > 0) CHECK_INT(ids[at - 1], SM_DISPLAY);
    }
    CHECK_STR(sm_panel_title(SM_THEME), "Theme");
    CHECK_INT(SM_THEME, SM_DISPLAY + 1);

    CHECK_INT(sm_theme_count(), 11);
    for (int i = 0; i < sm_theme_count(); i++) {
        CHECK_STR(sm_theme_name(i), ui_theme_def_at(i)->name);
        CHECK_INT(sm_theme_index(sm_theme_name(i)), i);
    }
    CHECK(sm_theme_name(11) == NULL);
    CHECK(sm_theme_name(-1) == NULL);
    CHECK_INT(sm_theme_index("nord-dark"), 5);
    CHECK_INT(sm_theme_index("no-such"), -1);
    CHECK_INT(sm_theme_index(NULL), -1);

    char row[64];
    sm_theme_row(5, "nord-dark", row, sizeof(row));
    CHECK_STR(row, "* nord-dark");
    sm_theme_row(4, "nord-dark", row, sizeof(row));
    CHECK(row[0] == ' ' && row[1] == ' ');
    sm_theme_row(5, NULL, row, sizeof(row));
    CHECK(row[0] == ' ');
    sm_theme_row(5, "no-such", row, sizeof(row));
    CHECK(row[0] == ' ');
    sm_theme_row(99, "nord-dark", row, sizeof(row));
    CHECK_STR(row, "  ");
}

static void test_save_status(void)
{
    char s[32];

    sm_save_status(0, s, sizeof(s));
    CHECK_STR(s, "Saved");
    sm_save_status(-ENODEV, s, sizeof(s));
    CHECK_STR(s, "Not saved: no /data");
    sm_save_status(-ENOSPC, s, sizeof(s));
    CHECK_STR(s, "Not saved (28)");
    sm_save_status(-EIO, s, sizeof(s));
    CHECK_STR(s, "Not saved (5)");
    sm_save_status(-EINVAL, s, 8);
    CHECK_STR(s, "Not sav");
}

/* SETTINGS-08: the Wallpaper panel follows Theme, needs the card, and lists
 * "None" then the .dr files sorted without regard to case. */
static void test_wallpaper_panel(void)
{
    sm_caps_t no_sd = { true, false, true, true };
    sm_caps_t sd    = { false, true, false, false };
    int ids[SM_PANEL_COUNT];

    CHECK_STR(sm_panel_title(SM_WALLPAPER), "Wallpaper");
    CHECK_INT(SM_WALLPAPER, SM_THEME + 1);
    CHECK(!sm_panel_visible(SM_WALLPAPER, &no_sd));
    CHECK(sm_panel_visible(SM_WALLPAPER, &sd));
    CHECK_INT(count_visible(&no_sd, SM_WALLPAPER), 0);
    int n = sm_visible_panels(&sd, ids);
    int at = -1;
    for (int k = 0; k < n; k++)
        if (ids[k] == SM_WALLPAPER) at = k;
    CHECK(at > 0);
    if (at > 0) CHECK_INT(ids[at - 1], SM_THEME);

    char rows[SM_WALL_MAX][SM_WALL_NAME_MAX];
    char long_name[80];
    memset(long_name, 'x', sizeof(long_name));
    memcpy(long_name + 62, ".dr", 4);
    char ok63[80];
    memset(ok63, 'y', sizeof(ok63));
    memcpy(ok63 + 60, ".dr", 4);
    const char *entries[] = {
        "zebra.dr", ".", "..", "Beta.DR", "alpha.dr", "notes.txt", "a/b.dr",
        "x.png", ".dr", long_name, ok63, "Delta.Dr", "a..b.dr",
    };
    int cnt = sm_wall_build(rows, entries, (int)(sizeof(entries) / sizeof(entries[0])));
    CHECK_INT(cnt, 6);
    CHECK_STR(rows[0], "None");
    CHECK_STR(rows[1], "alpha.dr");
    CHECK_STR(rows[2], "Beta.DR");
    CHECK_STR(rows[3], "Delta.Dr");
    CHECK_STR(rows[4], ok63);
    CHECK_STR(rows[5], "zebra.dr");

    char line[SM_WALL_NAME_MAX + 2];
    sm_wall_row(rows, 0, "", line, sizeof(line));
    CHECK_STR(line, "* None");
    sm_wall_row(rows, 0, NULL, line, sizeof(line));
    CHECK_STR(line, "* None");
    sm_wall_row(rows, 0, "alpha.dr", line, sizeof(line));
    CHECK_STR(line, "  None");
    sm_wall_row(rows, 1, "alpha.dr", line, sizeof(line));
    CHECK_STR(line, "* alpha.dr");
    sm_wall_row(rows, 2, "alpha.dr", line, sizeof(line));
    CHECK_STR(line, "  Beta.DR");
    sm_wall_row(rows, 1, "", line, sizeof(line));
    CHECK_STR(line, "  alpha.dr");

    CHECK_INT(sm_wall_build(rows, entries, 0), 1);
    CHECK_INT(sm_wall_build(rows, entries, 1), 2);
}

static void test_wallpaper_rows_are_capped(void)
{
    char rows[SM_WALL_MAX][SM_WALL_NAME_MAX];
    char name[16];
    int n = sm_wall_init(rows);
    for (int i = 30; i >= 0; i--) {
        snprintf(name, sizeof(name), "w%02d.dr", i);
        n = sm_wall_add(rows, n, name);
    }
    CHECK_INT(n, SM_WALL_MAX);
    CHECK_STR(rows[0], "None");
    CHECK_STR(rows[1], "w00.dr");
    CHECK_STR(rows[SM_WALL_MAX - 1], "w08.dr");
}

int main(void)
{
    test_info_lookup();
    test_visibility();
    test_bytes();
    test_uptime();
    test_time();
    test_window();
    test_theme_panel();
    test_wallpaper_panel();
    test_wallpaper_rows_are_capped();
    test_save_status();
    test_version_matches_manifest();
    return t_report("test_settings_model");
}
