/*
 * apps/user/settings/settings_model.c — the Settings app's pure half, compiled
 * from the shipped source: board.info lookup, panel visibility, formatting.
 */

#include <errno.h>
#include <string.h>

#include "duneos/sd_ioctl.h"
#include "settings_model.h"
#include "tassert.h"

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
    sm_caps_t none = { false, false, false, false, false };
    sm_caps_t all  = { true, true, true, true, true };

    CHECK(!sm_panel_visible(SM_BATTERY, &none));
    CHECK(sm_panel_visible(SM_BATTERY, &all));

    CHECK(!sm_mount_visible("/sd", &none));
    CHECK(sm_mount_visible("/sd", &all));
    CHECK(sm_mount_visible("/", &none));
    CHECK(sm_mount_visible("/data", &none));
    CHECK(sm_mount_visible("/sdx", &none));
    CHECK(sm_mount_visible("/tmp", &none));

    CHECK(!sm_panel_visible(SM_NETWORK, &none));
    sm_caps_t state_only = { false, false, true, false, false };
    sm_caps_t app_only   = { false, false, false, true, false };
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
    CHECK_INT(count_visible(&none, SM_BATTERY), 0);
    CHECK_INT(count_visible(&none, SM_NETWORK), 0);
    CHECK_INT(count_visible(&none, SM_SDCARD), 0);
    CHECK_INT(count_visible(&all, SM_SDCARD), 1);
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

/* SETTINGS-05: the SD card panel is shown if and only if /dev/sdctl exists, and
 * whatever the card's state: an ejected or absent card still offers Remount. */
static void test_sd_panel_follows_the_sdctl_capability(void)
{
    sm_caps_t none = { false, false, false, false, false };
    for (int mask = 1; mask < 16; mask++) {
        sm_caps_t c = { (mask & 1) != 0, (mask & 2) != 0, (mask & 4) != 0,
                        (mask & 8) != 0, false };
        CHECK(!sm_panel_visible(SM_SDCARD, &c));
        c.sdctl = true;
        CHECK(sm_panel_visible(SM_SDCARD, &c));
    }
    CHECK(!sm_panel_visible(SM_SDCARD, &none));
    sm_caps_t only = { false, false, false, false, true };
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

    CHECK_STR(sm_sd_action_label(SM_SD_EJECT), "Eject");
    CHECK_STR(sm_sd_action_label(SM_SD_FORMAT), "Format...");
    CHECK_STR(sm_sd_action_label(SM_SD_REMOUNT), "Remount");

    CHECK_STR(sm_sd_state_text(SDCTL_STATE_MOUNTED), "mounted");
    CHECK_STR(sm_sd_state_text(SDCTL_STATE_EJECTED), "ejected");
    CHECK_STR(sm_sd_state_text(SDCTL_STATE_NO_CARD), "no card");

    CHECK_STR(sm_sd_usb_text(0), "idle");
    CHECK_STR(sm_sd_usb_text(SDCTL_USB_MTP_SESSION), "MTP session");
    CHECK_STR(sm_sd_usb_text(SDCTL_USB_MSC_HOST), "host owns");
    CHECK_STR(sm_sd_usb_text(SDCTL_USB_MSC_HOST | SDCTL_USB_MTP_SESSION), "host owns");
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
}

int main(void)
{
    test_info_lookup();
    test_visibility();
    test_bytes();
    test_uptime();
    test_time();
    test_window();
    test_version_matches_manifest();
    test_sd_panel_follows_the_sdctl_capability();
    test_sd_actions_per_state();
    test_fat_type_text();
    test_sd_failure_message();
    return t_report("test_settings_model");
}
