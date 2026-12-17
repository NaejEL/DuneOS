/* Hint bars fit the screen: the keyboard hints of wifi and wifiscan on both
 * panels, with the longest label the keyboard map gives. */

#include <string.h>

#include "duneos/ui_hint.h"
#include "wifi_hint.h"
#include "wifiscan_hint.h"
#include "tassert.h"

#define PAD 3

static void test_cols_follow_width_and_font(void)
{
    CHECK_INT(ui_hint_cols(240, PAD), (240 - 2 * PAD) / GFX_FONT_W);
    CHECK_INT(ui_hint_cols(320, PAD), (320 - 2 * PAD) / GFX_FONT_W);
    CHECK_INT(ui_hint_cols(0, PAD), 0);
}

static void test_fit_picks_compact_only_when_needed(void)
{
    char out[32];
    ui_hint_fit(out, sizeof(out), 10, "abcdefghij", "short");
    CHECK(strcmp(out, "abcdefghij") == 0);
    ui_hint_fit(out, sizeof(out), 9, "abcdefghij", "short");
    CHECK(strcmp(out, "short") == 0);
}

static void test_wifi_hint_fits_both_panels(void)
{
    int widths[] = { 240, 320 };
    for (int i = 0; i < 2; i++) {
        int cols = ui_hint_cols(widths[i], PAD);
        char h[64];
        wifi_keys_hint(h, sizeof(h), cols, "Enter", 'r', 'd', 'f');
        CHECK((int)strlen(h) <= cols);
        CHECK(strstr(h, "forget") != NULL);
        CHECK(strstr(h, "scan") != NULL);
    }
}

static void test_wifiscan_hint_fits_both_panels(void)
{
    int widths[] = { 240, 320 };
    for (int i = 0; i < 2; i++) {
        int cols = ui_hint_cols(widths[i], PAD);
        char h[64];
        wifiscan_keys_hint(h, sizeof(h), cols, "Enter", 'm', 's', 'c');
        CHECK((int)strlen(h) <= cols);
        CHECK(strstr(h, "chan") != NULL);
    }
}

static void test_wide_panel_keeps_the_full_hint(void)
{
    char h[64];
    wifi_keys_hint(h, sizeof(h), ui_hint_cols(320, PAD), "Enter", 'r', 'd', 'f');
    CHECK(strstr(h, "Enter=join") != NULL);
}

int main(void)
{
    test_cols_follow_width_and_font();
    test_fit_picks_compact_only_when_needed();
    test_wifi_hint_fits_both_panels();
    test_wifiscan_hint_fits_both_panels();
    test_wide_panel_keeps_the_full_hint();
    return t_report("test_ui_hint");
}
