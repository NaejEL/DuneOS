/*
 * apps/user/settings/settings_model.c — the Settings app's pure half, compiled
 * from the shipped source: board.info lookup, panel visibility, formatting.
 */

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "duneos/sd_ioctl.h"
#include "duneos/ui_themes.h"
#include "theme_model.h"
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
    sm_caps_t none = { 0 };
    sm_caps_t all  = { .battery = true, .sd_available = true, .wifi_state = true,
                       .wifi_app = true, .sdctl = true,
                       .backlight_dimmable = true, .can_sleep = true, .led_ring = true };

    CHECK(!sm_panel_visible(SM_BATTERY, &none));
    CHECK(sm_panel_visible(SM_BATTERY, &all));

    CHECK(!sm_mount_visible("/sd", &none));
    CHECK(sm_mount_visible("/sd", &all));
    CHECK(sm_mount_visible("/", &none));
    CHECK(sm_mount_visible("/data", &none));
    CHECK(sm_mount_visible("/sdx", &none));
    CHECK(sm_mount_visible("/tmp", &none));

    CHECK(!sm_panel_visible(SM_NETWORK, &none));
    sm_caps_t state_only = { .wifi_state = true };
    sm_caps_t app_only   = { .wifi_app = true };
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
    CHECK_INT(sm_visible_panels(&none, ids), SM_PANEL_COUNT - 7);
    CHECK_INT(ids[3], SM_THEME);
    CHECK_INT(count_visible(&none, SM_BATTERY), 0);
    CHECK_INT(count_visible(&none, SM_NETWORK), 0);
    CHECK_INT(count_visible(&none, SM_BRIGHTNESS), 0);
    CHECK_INT(count_visible(&all, SM_BRIGHTNESS), 1);
    CHECK_INT(count_visible(&none, SM_SDCARD), 0);
    CHECK_INT(count_visible(&none, SM_SLEEP), 0);
    CHECK_INT(count_visible(&all, SM_SLEEP), 1);
    CHECK_INT(count_visible(&all, SM_SDCARD), 1);
    CHECK_INT(count_visible(&none, SM_ABOUT), 1);
    CHECK_INT(count_visible(&none, SM_INPUT), 1);
}

static const char k_caps_on[] =
    "board: b\nversion: 0.5.0\nsd_slot: true\nbattery: true\nwifi: true\n"
    "backlight: true\n";
static const char k_caps_off[] =
    "board: b\nsd_slot: false\nbattery: false\nwifi: false\nbacklight: false\n";

static void test_facts_parse(void)
{
    sm_caps_t c = { 0 };
    CHECK_INT(sm_fact_get(k_caps_on, "wifi"), SM_FACT_TRUE);
    CHECK_INT(sm_fact_get(k_caps_off, "wifi"), SM_FACT_FALSE);
    CHECK_INT(sm_fact_get(k_info, "wifi"), SM_FACT_ABSENT);
    CHECK_INT(sm_fact_get("wifi: maybe\n", "wifi"), SM_FACT_ABSENT);
    sm_caps_facts(k_caps_on, &c);
    CHECK_INT(c.battery_fact, SM_FACT_TRUE);
    CHECK_INT(c.sd_fact, SM_FACT_TRUE);
    CHECK_INT(c.wifi_fact, SM_FACT_TRUE);
    sm_caps_facts(k_caps_off, &c);
    CHECK_INT(c.battery_fact, SM_FACT_FALSE);
    CHECK_INT(c.sd_fact, SM_FACT_FALSE);
    CHECK_STR(sm_fact_word(sm_fact_get(k_caps_on, "backlight")), "yes");
    CHECK_STR(sm_fact_word(sm_fact_get(k_caps_off, "backlight")), "no");
    CHECK_STR(sm_fact_word(SM_FACT_ABSENT), "unknown");
}

static void test_capability_rules(void)
{
    sm_caps_t c = { .battery_fact = SM_FACT_FALSE };
    CHECK(!sm_panel_visible(SM_BATTERY, &c));
    c.battery_fact = SM_FACT_TRUE;
    CHECK(sm_panel_visible(SM_BATTERY, &c));
    CHECK(sm_battery_service_off(&c));
    c.battery = true;
    CHECK(sm_panel_visible(SM_BATTERY, &c));
    CHECK(!sm_battery_service_off(&c));
    c.battery_fact = SM_FACT_FALSE;
    CHECK(sm_panel_visible(SM_BATTERY, &c));

    sm_caps_t n = { .wifi_fact = SM_FACT_FALSE, .wifi_app = true };
    CHECK(!sm_panel_visible(SM_NETWORK, &n));
    n.wifi_state = true;
    CHECK(sm_panel_visible(SM_NETWORK, &n));
    sm_caps_t t = { .wifi_fact = SM_FACT_TRUE };
    CHECK(sm_panel_visible(SM_NETWORK, &t));

    sm_caps_t s = { .sd_fact = SM_FACT_FALSE };
    CHECK(!sm_mount_visible("/sd", &s));
    CHECK_INT(sm_sd_state(&s), SM_SD_HIDDEN);
    s.sd_fact = SM_FACT_TRUE;
    CHECK(sm_mount_visible("/sd", &s));
    CHECK_INT(sm_sd_state(&s), SM_SD_NO_CARD);
    s.sd_available = true;
    CHECK_INT(sm_sd_state(&s), SM_SD_MOUNTED);

    sm_caps_t absent = { 0 };
    CHECK_INT(sm_sd_state(&absent), SM_SD_HIDDEN);
    CHECK(!sm_panel_visible(SM_BATTERY, &absent));
}

static void test_psram_text(void)
{
    char s[16];
    sm_fmt_psram("psram: 8\nheap: 1\n", s, sizeof(s));  CHECK_STR(s, "8 MiB");
    sm_fmt_psram("psram: 0\n", s, sizeof(s));            CHECK_STR(s, "none");
    sm_fmt_psram("board: x\n", s, sizeof(s));            CHECK_STR(s, "unknown");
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

/* SETTINGS-05: the SD card panel is shown if and only if /dev/sdctl exists, and
 * whatever the card's state: an ejected or absent card still offers Remount. */
static void test_sd_panel_follows_the_sdctl_capability(void)
{
    sm_caps_t none = { 0 };
    for (int mask = 1; mask < 16; mask++) {
        sm_caps_t c = { .battery = (mask & 1) != 0, .sd_available = (mask & 2) != 0,
                        .wifi_state = (mask & 4) != 0, .wifi_app = (mask & 8) != 0 };
        CHECK(!sm_panel_visible(SM_SDCARD, &c));
        c.sdctl = true;
        CHECK(sm_panel_visible(SM_SDCARD, &c));
    }
    CHECK(!sm_panel_visible(SM_SDCARD, &none));
    sm_caps_t only = { .sdctl = true };
    CHECK(sm_panel_visible(SM_SDCARD, &only));
    CHECK_STR(sm_panel_title(SM_SDCARD), "SD card");

    int ids[SM_PANEL_COUNT];
    int n = sm_visible_panels(&only, ids);
    int at = -1;
    for (int i = 0; i < n; i++)
        if (ids[i] == SM_SDCARD) at = i;
    CHECK(at > 0);
    CHECK_INT(ids[at - 1], SM_STORAGE);
}

static void test_sd_actions_per_state(void)
{
    int a[2] = { -1, -1 };
    CHECK_INT(sm_sd_actions(SDCTL_STATE_MOUNTED, a), 2);
    CHECK_INT(a[0], SM_SD_EJECT);
    CHECK_INT(a[1], SM_SD_FORMAT);

    a[0] = a[1] = -1;
    CHECK_INT(sm_sd_actions(SDCTL_STATE_EJECTED, a), 1);
    CHECK_INT(a[0], SM_SD_REMOUNT);
    CHECK_INT(a[1], -1);

    a[0] = -1;
    CHECK_INT(sm_sd_actions(SDCTL_STATE_NO_CARD, a), 1);
    CHECK_INT(a[0], SM_SD_REMOUNT);

    a[0] = a[1] = -1;
    CHECK_INT(sm_sd_actions(SDCTL_STATE_UNMOUNTABLE, a), 2);
    CHECK_INT(a[0], SM_SD_REMOUNT);
    CHECK_INT(a[1], SM_SD_FORMAT);
    CHECK_STR(sm_sd_state_text(SDCTL_STATE_UNMOUNTABLE), "unmountable");

    CHECK_STR(sm_sd_action_label(SM_SD_EJECT), "Eject");
    CHECK_STR(sm_sd_action_label(SM_SD_FORMAT), "Format...");
    CHECK_STR(sm_sd_action_label(SM_SD_REMOUNT), "Remount");

    CHECK_STR(sm_sd_state_text(SDCTL_STATE_MOUNTED), "mounted");
    CHECK_STR(sm_sd_state_text(SDCTL_STATE_EJECTED), "ejected");
    CHECK_STR(sm_sd_state_text(SDCTL_STATE_NO_CARD), "no card");

    CHECK_STR(sm_sd_usb_text(0), "idle");
    CHECK_STR(sm_sd_usb_text(SDCTL_USB_MTP_SESSION), "MTP session");
    CHECK_STR(sm_sd_usb_text(SDCTL_USB_MSC_OWNS), "host owns");
    CHECK_STR(sm_sd_usb_text(SDCTL_USB_MSC_OWNS | SDCTL_USB_MTP_SESSION), "host owns");
    CHECK_STR(sm_sd_usb_text(SDCTL_USB_MSC_BUILT), "idle");
}

static void test_fat_type_text(void)
{
    CHECK_STR(sm_fat_text(12), "FAT12");
    CHECK_STR(sm_fat_text(16), "FAT16");
    CHECK_STR(sm_fat_text(32), "FAT32");
    CHECK_STR(sm_fat_text(0), "?");
    CHECK_STR(sm_fat_text(64), "?");
}

static void test_sd_failure_message(void)
{
    char m[80];

    sm_sd_fail_msg("Eject", EBUSY, strerror(EBUSY), 1, m, sizeof(m));
    CHECK_STR(m, "Eject failed: Device or resource busy (1 files open)");

    sm_sd_fail_msg("Format", EBUSY, strerror(EBUSY), 12, m, sizeof(m));
    CHECK_STR(m, "Format failed: Device or resource busy (12 files open)");

    sm_sd_fail_msg("Eject", EBUSY, strerror(EBUSY), 0, m, sizeof(m));
    CHECK_STR(m, "Eject failed: Device or resource busy");

    sm_sd_fail_msg("Remount", EACCES, strerror(EACCES), 3, m, sizeof(m));
    CHECK_STR(m, "Remount failed: Permission denied");

    sm_sd_fail_msg("Eject", EBUSY, strerror(EBUSY), 1, m, 20);
    CHECK_INT(strlen(m), 19);

    char t[48];
    sm_sd_format_title(31914983424ull, t, sizeof(t));
    CHECK_STR(t, "29.7 GiB: erases everything");
    sm_sd_format_title(0, t, sizeof(t));
    CHECK_STR(t, "Erases everything");
}

/* SETTINGS-02: the Theme panel is always there, right after Display, and
 * lists the system themes in table order. */
static void test_theme_panel(void)
{
    sm_caps_t none = { 0 };
    sm_caps_t all  = { .battery = true, .sd_available = true, .wifi_state = true, .wifi_app = true };
    sm_caps_t some = { .battery = true, .wifi_app = true };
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

    theme_model_use_table();
    char row[64], want[64];
    CHECK_INT(ui_theme_count(), 11);
    for (int i = 0; i < ui_theme_count(); i++) {
        ui_theme_def_t def;
        CHECK_INT(ui_theme_def_at(i, &def), 0);
        snprintf(want, sizeof want, "* %s", def.name);
        sm_theme_row(i, def.name, row, sizeof(row));
        CHECK_STR(row, want);
        CHECK_INT(sm_theme_index(def.name), i);
    }
    CHECK_INT(sm_theme_index("nord-dark"), 5);
    CHECK_INT(sm_theme_index("no-such"), -1);
    CHECK_INT(sm_theme_index(NULL), -1);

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

    theme_model_set(NULL, 0);
    CHECK_INT(ui_theme_count(), 0);
    CHECK_INT(sm_theme_index("dune"), -1);
    sm_theme_row(0, "dune", row, sizeof(row));
    CHECK_STR(row, "  ");
    theme_model_use_table();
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

static void test_input_choices(void)
{
    char s[40];

    CHECK_STR(sm_in_key(SM_IN_WHEEL), "input.encoder_invert");
    CHECK_STR(sm_in_key(SM_IN_HOLD), "input.long_ms");
    CHECK_INT(sm_in_count(SM_IN_WHEEL), 2);
    CHECK_INT(sm_in_count(SM_IN_HOLD), 6);
    CHECK_STR(sm_in_value(SM_IN_WHEEL, 0), "");
    CHECK_STR(sm_in_value(SM_IN_WHEEL, 1), "1");
    CHECK_STR(sm_in_value(SM_IN_HOLD, 0), "");
    CHECK_STR(sm_in_value(SM_IN_HOLD, 1), "400");
    CHECK_STR(sm_in_value(SM_IN_HOLD, 5), "1500");
    CHECK_STR(sm_in_value(SM_IN_HOLD, 6), "");
    CHECK_STR(sm_in_value(SM_IN_HOLD, -1), "");

    CHECK_INT(sm_in_index(SM_IN_HOLD, "800"), 3);
    CHECK_INT(sm_in_index(SM_IN_HOLD, "1000"), 4);
    CHECK_INT(sm_in_index(SM_IN_HOLD, ""), 0);
    CHECK_INT(sm_in_index(SM_IN_HOLD, "750"), 0);
    CHECK_INT(sm_in_index(SM_IN_HOLD, "abc"), 0);
    CHECK_INT(sm_in_index(SM_IN_HOLD, NULL), 0);
    CHECK_INT(sm_in_index(SM_IN_WHEEL, "1"), 1);
    CHECK_INT(sm_in_index(SM_IN_WHEEL, "0"), 0);
    CHECK_INT(sm_in_index(SM_IN_WHEEL, ""), 0);

    for (int g = 0; g < SM_IN_GROUPS; g++)
        for (int c = 0; c < sm_in_count(g); c++)
            CHECK_INT(sm_in_index(g, sm_in_value(g, c)), c);

    sm_in_row(SM_IN_HOLD, 0, 0, 600, s, sizeof(s));
    CHECK_STR(s, "* hold: board 600 ms");
    sm_in_row(SM_IN_HOLD, 2, 0, 600, s, sizeof(s));
    CHECK_STR(s, "  hold: 600 ms");
    sm_in_row(SM_IN_HOLD, 4, 4, 600, s, sizeof(s));
    CHECK_STR(s, "* hold: 1000 ms");
    sm_in_row(SM_IN_WHEEL, 0, 1, 600, s, sizeof(s));
    CHECK_STR(s, "  wheel: board");
    sm_in_row(SM_IN_WHEEL, 1, 1, 600, s, sizeof(s));
    CHECK_STR(s, "* wheel: inverted");
}

/* SETTINGS-08: the Wallpaper panel follows Theme, needs the card, and lists
 * "None" then the .dr files sorted without regard to case. */
static void test_wallpaper_panel(void)
{
    sm_caps_t no_sd = { .battery = true, .wifi_state = true, .wifi_app = true };
    sm_caps_t sd    = { .sd_available = true };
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

/* SETTINGS-04: Brightness is listed only when the board reports dimming, sits
 * after Theme, and steps 10..100 by 10 without leaving the range. */
static void test_brightness_panel(void)
{
    sm_caps_t off = { .battery = true, .sd_available = true, .wifi_state = true, .wifi_app = true };
    sm_caps_t on  = { .battery = true, .sd_available = true, .wifi_state = true, .wifi_app = true,
                      .backlight_dimmable = true };
    CHECK(!sm_panel_visible(SM_BRIGHTNESS, &off));
    CHECK(sm_panel_visible(SM_BRIGHTNESS, &on));
    CHECK_STR(sm_panel_title(SM_BRIGHTNESS), "Brightness");
    CHECK_INT(SM_BRIGHTNESS, SM_WALLPAPER + 1);

    int ids[SM_PANEL_COUNT];
    CHECK_INT(sm_visible_panels(&off, ids), SM_PANEL_COUNT - 4);
    CHECK_INT(sm_visible_panels(&on, ids), SM_PANEL_COUNT - 3);

    CHECK_INT(sm_brightness_snap(0), 10);
    CHECK_INT(sm_brightness_snap(9), 10);
    CHECK_INT(sm_brightness_snap(10), 10);
    CHECK_INT(sm_brightness_snap(14), 10);
    CHECK_INT(sm_brightness_snap(15), 20);
    CHECK_INT(sm_brightness_snap(95), 100);
    CHECK_INT(sm_brightness_snap(100), 100);
    CHECK_INT(sm_brightness_snap(4000), 100);

    CHECK_INT(sm_brightness_step(50, +1), 60);
    CHECK_INT(sm_brightness_step(50, -1), 40);
    CHECK_INT(sm_brightness_step(100, +1), 100);
    CHECK_INT(sm_brightness_step(10, -1), 10);
    CHECK_INT(sm_brightness_step(10, +1), 20);
    CHECK_INT(sm_brightness_step(0, -1), 10);
    CHECK_INT(sm_brightness_step(33, 0), 30);
    uint32_t v = 10;
    for (int i = 0; i < 20; i++) v = sm_brightness_step(v, +1);
    CHECK_INT(v, 100);
    for (int i = 0; i < 20; i++) v = sm_brightness_step(v, -1);
    CHECK_INT(v, 10);

    char row[32];
    sm_brightness_row(60, row, sizeof(row));
    CHECK_STR(row, "60%  [######....]");
    sm_brightness_row(100, row, sizeof(row));
    CHECK_STR(row, "100%  [##########]");
    sm_brightness_row(10, row, sizeof(row));
    CHECK_STR(row, "10%  [#.........]");
    sm_brightness_value(30, row, sizeof(row));
    CHECK_STR(row, "30");
}

/* LED-RING-01: the LED ring panel exists only where _board.h declares a ring, and every row
 * steps through its values and names the pref it stores in. */
static void test_led_ring_panel(void)
{
    sm_caps_t ring = { .led_ring = true };
    sm_caps_t none = { 0 };
    int ids[SM_PANEL_COUNT];

    CHECK(sm_panel_visible(SM_LEDRING, &ring));
    CHECK(!sm_panel_visible(SM_LEDRING, &none));
    CHECK_INT(count_visible(&ring, SM_LEDRING), 1);
    CHECK_INT(count_visible(&none, SM_LEDRING), 0);
    CHECK_STR(sm_panel_title(SM_LEDRING), "LED ring");
    CHECK_INT(SM_LEDRING, SM_INPUT + 1);
    int n = sm_visible_panels(&ring, ids);
    int at = -1;
    for (int i = 0; i < n; i++)
        if (ids[i] == SM_LEDRING) at = i;
    CHECK(at > 0);
    CHECK_INT(ids[at - 1], SM_INPUT);

    led_ring_cfg_t cfg;
    led_ring_cfg_parse(&cfg, NULL, NULL, NULL, NULL, NULL, NULL);
    int rows[SM_LR_ROWS];
    CHECK_INT(sm_lr_rows(&cfg, rows), 4);
    char text[40], val[24];
    sm_lr_row(SM_LR_ON, &cfg, text, sizeof(text));
    CHECK_STR(text, "light: on");

    sm_lr_step(SM_LR_ON, &cfg);
    CHECK_INT(cfg.enabled, 0);
    CHECK_STR(sm_lr_pref(SM_LR_ON, &cfg, val, sizeof(val)), "led.ring");
    CHECK_STR(val, "0");
    sm_lr_step(SM_LR_ON, &cfg);
    CHECK_STR(sm_lr_pref(SM_LR_ON, &cfg, val, sizeof(val)), "led.ring");
    CHECK_STR(val, "1");

    /* the mode walks comet .. ambient and wraps; the effect row shows only for ambient */
    for (int i = 0; i < 4; i++) sm_lr_step(SM_LR_MODE, &cfg);
    CHECK_INT(cfg.mode, LEDSTRIP_TRIG_AMBIENT);
    CHECK_INT(sm_lr_rows(&cfg, rows), 5);
    CHECK_INT(rows[4], SM_LR_FX);
    CHECK_STR(sm_lr_pref(SM_LR_MODE, &cfg, val, sizeof(val)), "led.ring.mode");
    CHECK_STR(val, "5");
    CHECK_INT(led_ring_mode_parse(val), LEDSTRIP_TRIG_AMBIENT);
    sm_lr_step(SM_LR_MODE, &cfg);
    CHECK_INT(cfg.mode, LEDSTRIP_TRIG_COMET);
    CHECK_INT(sm_lr_rows(&cfg, rows), 4);

    /* the palette skips custom until there are stops, and wraps back to the theme */
    int seen_custom = 0;
    for (int i = 0; i < 12; i++) {
        sm_lr_step(SM_LR_PALETTE, &cfg);
        if (cfg.palette == LED_RING_PAL_CUSTOM) seen_custom = 1;
    }
    CHECK(!seen_custom);
    CHECK_STR(sm_lr_pref(SM_LR_PALETTE, &cfg, val, sizeof(val)), "led.ring.palette");
    cfg.nstops = 2;
    cfg.palette = LED_RING_PAL_HEAT;
    sm_lr_step(SM_LR_PALETTE, &cfg);
    CHECK_INT(cfg.palette, LED_RING_PAL_CUSTOM);

    /* the level rises through its list and wraps; the pref value round-trips the parser */
    cfg.level = 255;
    sm_lr_step(SM_LR_LEVEL, &cfg);
    CHECK_INT(cfg.level, 16);
    for (int i = 0; i < 20; i++) {
        sm_lr_step(SM_LR_LEVEL, &cfg);
        sm_lr_pref(SM_LR_LEVEL, &cfg, val, sizeof(val));
        CHECK_INT(led_ring_level_parse(val), cfg.level);
    }

    cfg.mode = LEDSTRIP_TRIG_AMBIENT;
    for (size_t i = 0; i < led_ring_fx_count(); i++) {
        sm_lr_step(SM_LR_FX, &cfg);
        sm_lr_pref(SM_LR_FX, &cfg, val, sizeof(val));
        CHECK_INT(led_ring_fx_parse(val), cfg.fx);
    }
    sm_lr_row(SM_LR_FX, &cfg, text, sizeof(text));
    CHECK(strncmp(text, "effect: ", 8) == 0);
}

#define PSK_SENTINEL "SENTINEL-PSK-not-a-secret"

static void ap_row_of(const char *state, bool installed, char *out, int cap)
{
    sm_ap_view_t v;
    sm_ap_parse(state, installed, true, &v);
    sm_ap_row(&v, out, cap);
}

static void test_ap_row(void)
{
    char row[96];

    ap_row_of(NULL, false, row, sizeof(row));
    CHECK_STR(row, "hostapd not installed");
    ap_row_of(NULL, true, row, sizeof(row));
    CHECK_STR(row, "off");
    ap_row_of("state=DISABLED\nerror=none\nssid=\nnum_sta=0\n", true, row, sizeof(row));
    CHECK_STR(row, "off");

    ap_row_of("state=ENABLED\nerror=none\nssid=duneos\nchannel=1\nwpa=2\nkey_mgmt=WPA-PSK\n"
              "pairwise=CCMP\nnum_sta=2\naddress=192.168.4.1\nowner=7\n",
              true, row, sizeof(row));
    CHECK_STR(row, "on: duneos 192.168.4.1 2 sta WPA-PSK CCMP");
    ap_row_of("state=ENABLED\nerror=none\nssid=open1\nwpa=0\nnum_sta=0\naddress=192.168.4.1\n",
              true, row, sizeof(row));
    CHECK_STR(row, "on: open1 192.168.4.1 0 sta open");

    ap_row_of("state=DISABLED\nerror=EBUSY\nowner=9\n", true, row, sizeof(row));
    CHECK_STR(row, "error: EBUSY");

    for (int i = 0; i < 4; i++) {
        ap_row_of("state=ENABLED\nerror=none\nssid=duneos\nwpa=2\nkey_mgmt=WPA-PSK\n"
                  "pairwise=CCMP\nnum_sta=1\naddress=192.168.4.1\n", true, row, 12 + i);
        CHECK((int)strlen(row) < 12 + i);
    }
}

static void test_ap_checks(void)
{
    CHECK_INT(sm_ap_check_psk("1234567"), -EINVAL);
    CHECK_INT(sm_ap_check_psk("12345678"), 0);
    char sixty3[64], sixty4[65];
    memset(sixty3, 'a', 63);
    sixty3[63] = '\0';
    memset(sixty4, 'a', 64);
    sixty4[64] = '\0';
    CHECK_INT(sm_ap_check_psk(sixty3), 0);
    CHECK_INT(sm_ap_check_psk(sixty4), -EINVAL);
    CHECK_INT(sm_ap_check_psk("line\nbreak!"), -EINVAL);
    CHECK_INT(sm_ap_check_ssid(""), -EINVAL);
    CHECK_INT(sm_ap_check_ssid("duneos"), 0);
    CHECK_INT(sm_ap_check_ssid("bad\nssid"), -EINVAL);
}

static void test_ap_rewrite(void)
{
    char out[SM_AP_CONF_CAP];

    const char *old =
        "# my access point\n"
        "interface=ap0\n"
        "ssid=old\n"
        "channel=6\n"
        "wpa=1\n"
        "something_unknown=yes\n"
        "wpa_passphrase=oldoldold\n"
        "ssid=duplicate\n";
    int n = sm_ap_conf_rewrite(old, "new net", PSK_SENTINEL, out, sizeof(out));
    CHECK(n > 0);
    CHECK_INT(n, (int)strlen(out));
    CHECK_STR(out,
              "# my access point\n"
              "interface=ap0\n"
              "ssid=new net\n"
              "channel=6\n"
              "wpa=2\n"
              "something_unknown=yes\n"
              "wpa_passphrase=" PSK_SENTINEL "\n"
              "wpa_key_mgmt=WPA-PSK\n"
              "rsn_pairwise=CCMP\n");

    n = sm_ap_conf_rewrite(NULL, "duneos", "passphrase1", out, sizeof(out));
    CHECK(n > 0);
    CHECK_STR(out,
              "interface=ap0\nhw_mode=g\nchannel=1\n"
              "ssid=duneos\nwpa=2\nwpa_key_mgmt=WPA-PSK\nrsn_pairwise=CCMP\n"
              "wpa_passphrase=passphrase1\n");

    CHECK_INT(sm_ap_conf_rewrite("channel=6\n", "x", "short", out, sizeof(out)), -EINVAL);
    CHECK_INT(sm_ap_conf_rewrite("channel=6\n", "x", "passphrase1", out, 20), -ENOSPC);
    CHECK_INT(sm_ap_conf_rewrite("channel=6", "x", "passphrase1", out, sizeof(out)) > 0, 1);
    CHECK(strncmp(out, "channel=6\n", 10) == 0);
}

static void test_ap_toggle(void)
{
    sm_ap_view_t v;
    sm_ap_parse(NULL, true, true, &v);
    CHECK_INT(sm_ap_toggle(&v), SM_AP_START);
    sm_ap_parse("state=DISABLED\nerror=none\n", true, true, &v);
    CHECK_INT(sm_ap_toggle(&v), SM_AP_ENABLE);
    sm_ap_parse("state=ENABLED\nerror=none\n", true, true, &v);
    CHECK_INT(sm_ap_toggle(&v), SM_AP_DISABLE);

    /* a killed hostapd leaves its state file: it is not running, and the row says off */
    sm_ap_parse("state=ENABLED\nerror=none\nssid=x\n", true, false, &v);
    CHECK(!v.running);
    CHECK_INT(sm_ap_toggle(&v), SM_AP_START);
    char row[96];
    ap_row_of(NULL, true, row, sizeof(row));
    CHECK_STR(row, "off");
    sm_ap_row(&v, row, sizeof(row));
    CHECK_STR(row, "off");
}

static void test_ap_off_frees_the_room_and_reads_off(void)
{
    sm_ap_view_t v;
    char row[96];
    /* after AP: turn off with the daemon stopped, its state file is still on /tmp */
    sm_ap_parse("state=ENABLED\nerror=none\nssid=bench\n", true, false, &v);
    CHECK(!v.running);
    sm_ap_row(&v, row, sizeof(row));
    CHECK_STR(row, "off");
    CHECK_INT(sm_ap_toggle(&v), SM_AP_START);
}

static void test_ap_asks_the_name_first(void)
{
    sm_ap_view_t v;
    sm_ap_parse(NULL, true, false, &v);
    CHECK_INT(sm_ap_toggle_named(&v, false), SM_AP_ASK_NAME);
    CHECK_INT(sm_ap_toggle_named(&v, true), SM_AP_START);

    sm_ap_parse("state=ENABLED\nerror=none\n", true, true, &v);
    CHECK_INT(sm_ap_toggle_named(&v, false), SM_AP_DISABLE);

    CHECK(!sm_ap_has_name(NULL, NULL));
    CHECK(!sm_ap_has_name("channel=1\n", "interface=ap0\n"));
    CHECK(!sm_ap_has_name("ssid=\n", NULL));
    CHECK(sm_ap_has_name("channel=1\nssid=bench\n", NULL));
    CHECK(sm_ap_has_name(NULL, "ssid=etcnet\nwpa=2\n"));
    CHECK(sm_ap_has_name("channel=1\n", "ssid=etcnet\n"));
}

static void test_ap_name_then_passphrase_then_start(void)
{
    sm_apf_t f;
    char ssid[SM_AP_SSID_MAX + 1], psk[64];
    sm_apf_begin(&f, SM_APF_SSID, true);

    CHECK_INT(sm_apf_submit(&f, "", "", ssid, psk, sizeof(psk)), SM_APF_REJECT);
    CHECK_INT(f.step, SM_APF_SSID);
    CHECK_INT(sm_apf_submit(&f, "benchnet", "", ssid, psk, sizeof(psk)), SM_APF_NEXT);
    CHECK_INT(f.step, SM_APF_PSK);
    CHECK_INT(sm_apf_submit(&f, "short", "", ssid, psk, sizeof(psk)), SM_APF_REJECT);
    CHECK_INT(f.step, SM_APF_PSK);
    CHECK_INT(sm_apf_submit(&f, "correct horse", "", ssid, psk, sizeof(psk)), SM_APF_SAVE);
    CHECK_STR(ssid, "benchnet");
    CHECK_STR(psk, "correct horse");
    CHECK_INT(f.step, SM_APF_IDLE);
    CHECK(sm_apf_saved(&f, 0));
    CHECK(!sm_apf_saved(&f, 0));
}

static void test_ap_saved_passphrase_skips_its_entry(void)
{
    sm_apf_t f;
    char ssid[SM_AP_SSID_MAX + 1], psk[64];
    sm_apf_begin(&f, SM_APF_SSID, true);
    CHECK_INT(sm_apf_submit(&f, "benchnet", "kept passphrase", ssid, psk, sizeof(psk)),
              SM_APF_SAVE);
    CHECK_STR(psk, "kept passphrase");
    CHECK(sm_apf_saved(&f, 0));
}

static void test_ap_failed_write_starts_nothing(void)
{
    sm_apf_t f;
    sm_apf_begin(&f, SM_APF_SSID, true);
    CHECK(!sm_apf_saved(&f, -5));
    CHECK(!f.start_after_save);
}

static void test_ap_cancelling_an_entry_starts_and_writes_nothing(void)
{
    char ssid[SM_AP_SSID_MAX + 1] = "untouched", psk[64] = "untouched";
    sm_apf_t f;

    sm_apf_begin(&f, SM_APF_SSID, true);
    sm_apf_cancel(&f);
    CHECK_INT(f.step, SM_APF_IDLE);
    CHECK(!sm_apf_saved(&f, 0));
    CHECK_INT(sm_apf_submit(&f, "benchnet", "", ssid, psk, sizeof(psk)), SM_APF_REJECT);

    sm_apf_begin(&f, SM_APF_SSID, true);
    CHECK_INT(sm_apf_submit(&f, "benchnet", "", ssid, psk, sizeof(psk)), SM_APF_NEXT);
    sm_apf_cancel(&f);
    CHECK(!sm_apf_saved(&f, 0));
    CHECK_INT(sm_apf_submit(&f, "correct horse", "", ssid, psk, sizeof(psk)), SM_APF_REJECT);
    CHECK_STR(ssid, "untouched");
    CHECK_STR(psk, "untouched");
}

static void test_ap_passphrase_alone_needs_a_saved_name(void)
{
    sm_apf_t f;
    char ssid[SM_AP_SSID_MAX + 1], psk[64];
    sm_apf_begin(&f, SM_APF_PSK, false);
    CHECK_INT(sm_apf_submit(&f, "correct horse", "", ssid, psk, sizeof(psk)), SM_APF_NO_NAME);
    sm_apf_begin(&f, SM_APF_PSK, false);
    CHECK_INT(sm_apf_submit(&f, "correct horse", "etcnet", ssid, psk, sizeof(psk)), SM_APF_SAVE);
    CHECK_STR(ssid, "etcnet");
    CHECK(!sm_apf_saved(&f, 0));
}

static void test_ap_shows_the_reason(void)
{
    sm_ap_view_t v;
    char row[96];
    sm_ap_parse("state=DISABLED\nerror=ENOENT\ndetail=hostapd: no configuration file\n",
                true, true, &v);
    sm_ap_row(&v, row, sizeof(row));
    CHECK(strstr(row, "hostapd: no configuration file") != NULL);

    sm_ap_parse("state=DISABLED\nerror=ENOENT\ndetail=\n", true, true, &v);
    sm_ap_row(&v, row, sizeof(row));
    CHECK_STR(row, "error: ENOENT");

    sm_ap_parse("state=ENABLED\nerror=none\ndetail=old text\nssid=x\naddress=1.2.3.4\n",
                true, true, &v);
    sm_ap_row(&v, row, sizeof(row));
    CHECK(strstr(row, "error") == NULL);
    CHECK(strstr(row, "old text") == NULL);
}

static void test_ap_start_status_never_outlives_its_outcome(void)
{
    sm_ap_view_t v;
    char line[64];
    sm_ap_parse(NULL, true, true, &v);
    CHECK(sm_ap_start_status(&v, 0, line, sizeof(line)));
    CHECK_STR(line, "Access point starting");
    CHECK(sm_ap_start_status(&v, SM_AP_START_WAIT_S - 1, line, sizeof(line)));

    CHECK(!sm_ap_start_status(&v, SM_AP_START_WAIT_S, line, sizeof(line)));
    CHECK_STR(line, "hostapd did not start the access point");

    sm_ap_parse("state=ENABLED\nerror=none\nssid=x\n", true, true, &v);
    CHECK(!sm_ap_start_status(&v, 3, line, sizeof(line)));
    CHECK_STR(line, "");

    sm_ap_parse("state=DISABLED\nerror=ENOENT\ndetail=hostapd: no configuration file\n",
                true, true, &v);
    CHECK(!sm_ap_start_status(&v, 3, line, sizeof(line)));
    CHECK_STR(line, "");

    sm_ap_parse("state=DISABLED\nerror=none\nwpa_passphrase=secret-phrase\n", true, true, &v);
    sm_ap_start_status(&v, SM_AP_START_WAIT_S, line, sizeof(line));
    CHECK(strstr(line, "secret") == NULL);
}

static void test_sleep_failure_messages(void)
{
    char m[48];
    sm_sleep_fail_msg(EBUSY, false, 2, "Device busy", m, sizeof(m));
    CHECK_STR(m, "Busy: audio or a USB transfer");
    CHECK(sm_sleep_can_force(EBUSY, false, 2));
    sm_sleep_fail_msg(EBUSY, false, 0, "Device busy", m, sizeof(m));
    CHECK_STR(m, "Busy: wake key held");
    CHECK(!sm_sleep_can_force(EBUSY, false, 0));
    sm_sleep_fail_msg(EBUSY, true, 2, "Device busy", m, sizeof(m));
    CHECK_STR(m, "Busy: wake key held");
    CHECK(!sm_sleep_can_force(EBUSY, true, 2));
    sm_sleep_fail_msg(EBUSY, true, 0, "Device busy", m, sizeof(m));
    CHECK_STR(m, "Busy: wake key held");
    CHECK(!sm_sleep_can_force(EBUSY, true, 0));
    sm_sleep_fail_msg(EAGAIN, false, 0, "x", m, sizeof(m));
    CHECK_STR(m, "Busy: SD card in use");
    CHECK(sm_sleep_can_force(EAGAIN, false, 0));
    CHECK(sm_sleep_can_force(EAGAIN, false, 3));
    CHECK(!sm_sleep_can_force(EAGAIN, true, 0));
    sm_sleep_fail_msg(ENOTSUP, false, 0, "x", m, sizeof(m));
    CHECK_STR(m, "No wake key on this board");
    sm_sleep_fail_msg(EACCES, false, 0, "x", m, sizeof(m));
    CHECK_STR(m, "Sleep not permitted");
    sm_sleep_fail_msg(EIO, false, 0, "I/O error", m, sizeof(m));
    CHECK_STR(m, "Sleep failed: I/O error");
    CHECK(!sm_sleep_can_force(ENOTSUP, false, 0));
    CHECK(!sm_sleep_can_force(EACCES, false, 0));
    CHECK(!sm_sleep_can_force(EIO, false, 0));
    CHECK_STR(sm_panel_title(SM_SLEEP), "Sleep");
}

int main(void)
{
    test_ap_off_frees_the_room_and_reads_off();
    test_ap_asks_the_name_first();
    test_ap_name_then_passphrase_then_start();
    test_ap_saved_passphrase_skips_its_entry();
    test_ap_failed_write_starts_nothing();
    test_ap_cancelling_an_entry_starts_and_writes_nothing();
    test_ap_passphrase_alone_needs_a_saved_name();
    test_ap_shows_the_reason();
    test_ap_start_status_never_outlives_its_outcome();
    test_ap_row();
    test_ap_checks();
    test_ap_rewrite();
    test_ap_toggle();
    test_led_ring_panel();
    test_info_lookup();
    test_visibility();
    test_facts_parse();
    test_capability_rules();
    test_psram_text();
    test_bytes();
    test_uptime();
    test_time();
    test_window();
    test_theme_panel();
    test_wallpaper_panel();
    test_wallpaper_rows_are_capped();
    test_brightness_panel();
    test_save_status();
    test_input_choices();
    test_version_matches_manifest();
    test_sd_panel_follows_the_sdctl_capability();
    test_sd_actions_per_state();
    test_fat_type_text();
    test_sd_failure_message();
    test_sleep_failure_messages();
    return t_report("test_settings_model");
}
