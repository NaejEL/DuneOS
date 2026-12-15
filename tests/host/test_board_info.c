/*
 * SETTINGS-03 — the text of /board.info, compiled from the shipped formatter
 * (kernel/duneos_kernel/src/board_info.h). Covers the head the launcher reads,
 * the version from abi.h, the capability keys, the display-less path with its
 * 128 B buffer, and Settings' 768 B read cap.
 */

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "board_info.h"
#include "duneos/abi.h"
#include "duneos/appmeta.h"
#include "tassert.h"

#define SETTINGS_INFO_CAP 768
#define LAUNCHER_HEAD     160

static char   g_out[2048];
static size_t g_len;
static int    g_chunks;

static void collect(void *ctx, const char *buf, int n)
{
    (void)ctx;
    memcpy(g_out + g_len, buf, (size_t)n);
    g_len += (size_t)n;
    g_out[g_len] = '\0';
    g_chunks++;
}

static int run(const board_info_facts_t *f, unsigned heap, size_t cap)
{
    char buf[SETTINGS_INFO_CAP];
    g_len = 0;
    g_chunks = 0;
    g_out[0] = '\0';
    return board_info_format(f, heap, buf, cap, collect, NULL);
}

static int count_lines(const char *text, const char *prefix)
{
    int hits = 0;
    size_t pn = strlen(prefix);
    for (const char *l = text; l && *l; ) {
        if (strncmp(l, prefix, pn) == 0) hits++;
        l = strchr(l, '\n');
        if (l) l++;
    }
    return hits;
}

static const board_info_display_t k_tembed_display = {
    .width = 170, .height = 320, .fb = true,
    .spi_host = 1, .mosi = 11, .clk = 12, .cs = 41, .dc = 16, .rst = 40, .bl = 21,
    .freq_hz = 40000000, .rotation = 1, .madctl = 96, .swap_xy = 1,
    .col_offset = 35, .row_offset = 0, .bus_shared = true,
};

static const board_info_facts_t k_tembed = {
    .board = "lilygo-t-embed-cc1101", .psram_mb = 8,
    .sd_slot = true, .battery = true, .wifi = true, .backlight = true,
    .display = &k_tembed_display,
    .has_i2c0 = true, .i2c0_scl = 18, .i2c0_sda = 8,
};

static const board_info_facts_t k_bare = {
    .board = "lilygo-t-embed-cc1101", .psram_mb = 0,
    .sd_slot = false, .battery = false, .wifi = true, .backlight = false,
    .has_i2c0 = true, .i2c0_scl = 18, .i2c0_sda = 8,
};

static void test_head_preserved(void)
{
    CHECK_INT(run(&k_tembed, 4294967295u, SETTINGS_INFO_CAP), 0);
    CHECK(strncmp(g_out, "board: lilygo-t-embed-cc1101\npsram: 8\nheap: 4294967295\n",
                  strlen("board: lilygo-t-embed-cc1101\npsram: 8\nheap: 4294967295\n")) == 0);

    const char *l2 = strchr(g_out, '\n') + 1;
    const char *l3 = strchr(l2, '\n') + 1;
    CHECK(strncmp(l2, "psram: ", 7) == 0);
    CHECK(strncmp(l3, "heap: ", 6) == 0);

    const char *head_end = strchr(l3, '\n') + 1;
    CHECK((size_t)(head_end - g_out) <= LAUNCHER_HEAD);

    uint32_t v = 0;
    CHECK_INT(appmeta_board_fact(g_out, "psram", &v), 0);
    CHECK_INT((int)v, 8);
    CHECK_INT(appmeta_board_fact(g_out, "heap", &v), 0);
    CHECK(v == 4294967295u);
}

static void test_version_single_source(void)
{
    CHECK_INT(run(&k_tembed, 1, SETTINGS_INFO_CAP), 0);
    CHECK_INT(count_lines(g_out, "version:"), 1);
    CHECK(strstr(g_out, "\nversion: " DUNEOS_VERSION_STRING "\n") != NULL);
}

static void test_capability_keys_both_values(void)
{
    CHECK_INT(run(&k_tembed, 1, SETTINGS_INFO_CAP), 0);
    const char *keys[] = { "sd_slot", "battery", "wifi", "backlight" };
    for (int i = 0; i < 4; i++) {
        char p[24];
        snprintf(p, sizeof(p), "%s:", keys[i]);
        CHECK_INT(count_lines(g_out, p), 1);
    }
    CHECK(strstr(g_out, "sd_slot: true\nbattery: true\nwifi: true\nbacklight: true\n"));

    CHECK_INT(run(&k_bare, 1, 128), 0);
    CHECK(strstr(g_out, "sd_slot: false\nbattery: false\nwifi: true\nbacklight: false\n"));
}

static void test_display_less_full_text(void)
{
    CHECK_INT(run(&k_bare, 123456, 128), 0);
    CHECK_STR(g_out,
        "board: lilygo-t-embed-cc1101\n"
        "psram: 0\n"
        "heap: 123456\n"
        "version: " DUNEOS_VERSION_STRING "\n"
        "sd_slot: false\n"
        "battery: false\n"
        "wifi: true\n"
        "backlight: false\n"
        "i2c0_scl: 18\n"
        "i2c0_sda: 8\n");
    CHECK(strstr(g_out, "display:") == NULL);
}

static void test_fits_settings_buffer(void)
{
    CHECK_INT(run(&k_tembed, 4294967295u, SETTINGS_INFO_CAP), 0);
    CHECK(g_len < SETTINGS_INFO_CAP);
    CHECK_INT(count_lines(g_out, "display_bus_shared: true"), 1);
    CHECK_INT(count_lines(g_out, "i2c0_sda: 8"), 1);
}

static void test_no_silent_truncation(void)
{
    CHECK_INT(run(&k_bare, 1, 40), -EMSGSIZE);
    CHECK(g_len < 40);
    CHECK_INT(run(&k_tembed, 1, 128), -EMSGSIZE);
    CHECK(strstr(g_out, "display:") == NULL);
}

int main(void)
{
    test_head_preserved();
    test_version_single_source();
    test_capability_keys_both_values();
    test_display_less_full_text();
    test_fits_settings_buffer();
    test_no_silent_truncation();
    return t_report("test_board_info");
}
