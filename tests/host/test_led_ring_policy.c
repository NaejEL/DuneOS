/* LED-RING-01 AC11 and amendments A3, A7, B2, B3: the ring's policy helper (sdk/led/led_ring.c):
 * the pref strings, what reaches the node, and the build-time table of theme palettes the kernel
 * holds (tools/dbt/board_facts.py, which the Makefile runs into ledring_theme_table.gen.h)
 * compared with lib/ledfx byte for byte for every system theme of the shipped ui_themes_table.h. */
#include "tassert.h"
#include "duneos/led_ring.h"
#include "duneos/ledring.h"
#include "duneos/ui_themes.h"
#include "ledring_theme_table.gen.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern duneos_ledstrip_trigger_t led_test_trigger;
extern int led_test_trigger_calls;
extern int led_test_has_ring;

/* The prefs the loader reads, served from a table. */
static const char *s_pref[6];
static char s_fire[8];
#define FIRE ((const char *)s_fire)
static const char *const k_pref_keys[6] = {
    "led.ring", "led.ring.mode", "led.ring.palette", "led.ring.level", "led.ring.fx", "led.ring.stops",
};

int duneos_pref_get(const char *key, char *out, size_t outsz);
int duneos_pref_get(const char *key, char *out, size_t outsz)
{
    for (int i = 0; i < 6; i++)
        if (strcmp(key, k_pref_keys[i]) == 0) {
            if (!s_pref[i]) return -ENOENT;
            snprintf(out, outsz, "%s", s_pref[i]);
            return 0;
        }
    return -ENOENT;
}

typedef struct { const char *name; uint32_t accent, vif; uint32_t cat[8]; } theme_t;

#define UI_THEME_ROW(n, bg, panel, fg, fgm, acc, line, vif, bar, bpct, shadow, c0, c1, c2, c3, c4, c5, c6, c7) \
    { n, acc, vif, { c0, c1, c2, c3, c4, c5, c6, c7 } },
static const theme_t k_themes[] = {
#include "duneos/ui_themes_table.h"
};
#undef UI_THEME_ROW

static void test_enabled(void)
{
    CHECK_INT(led_ring_enabled("0"), 0);
    CHECK_INT(led_ring_enabled(NULL), 1);
    CHECK_INT(led_ring_enabled(""), 1);
    CHECK_INT(led_ring_enabled("1"), 1);
    CHECK_INT(led_ring_enabled("00"), 1);
    CHECK_INT(led_ring_enabled("off"), 1);
    CHECK_INT(led_ring_enabled("x"), 1);
}

static void test_stops_parse_wants_six_hex_digits(void)
{
    uint32_t st[4];
    CHECK_INT(led_ring_stops_parse("0xFFFF,000000", st), 0);
    CHECK_INT(led_ring_stops_parse("+FFFFF,000000", st), 0);
    CHECK_INT(led_ring_stops_parse(" FFFFF,000000", st), 0);
    CHECK_INT(led_ring_stops_parse("-FFFFF,000000", st), 0);
    CHECK_INT(led_ring_stops_parse("ff00GG,000000", st), 0);
    CHECK_INT(led_ring_stops_parse("000000,0xFFFF", st), 0);
    CHECK_INT(led_ring_stops_parse("000000,ffffff ", st), 0);
    CHECK_INT(led_ring_stops_parse("ABCDEF,012345", st), 2);
    CHECK_INT(st[0], 0xABCDEF);
    CHECK_INT(st[1], 0x012345);
    CHECK_INT(led_ring_stops_parse("abcdef,012345", st), 2);
    CHECK_INT(st[0], 0xabcdef);
}

static void test_parse(void)
{
    CHECK_INT(led_ring_mode_parse(NULL), LEDSTRIP_TRIG_COMET);
    CHECK_INT(led_ring_mode_parse("2"), LEDSTRIP_TRIG_WHEEL);
    CHECK_INT(led_ring_mode_parse("3"), LEDSTRIP_TRIG_GAUGE);
    CHECK_INT(led_ring_mode_parse("4"), LEDSTRIP_TRIG_RAINBOW);
    CHECK_INT(led_ring_mode_parse("5"), LEDSTRIP_TRIG_AMBIENT);
    CHECK_INT(led_ring_mode_parse("0"), LEDSTRIP_TRIG_COMET);
    CHECK_INT(led_ring_mode_parse("6"), LEDSTRIP_TRIG_COMET);
    CHECK_INT(led_ring_mode_parse("wheel"), LEDSTRIP_TRIG_COMET);
    CHECK_INT(led_ring_mode_parse("3x"), LEDSTRIP_TRIG_COMET);
    for (uint8_t m = LEDSTRIP_TRIG_COMET; m <= LEDSTRIP_TRIG_AMBIENT; m++) {
        char v[8];
        snprintf(v, sizeof(v), "%u", (unsigned)m);
        CHECK_INT(led_ring_mode_parse(v), m);
        CHECK(led_ring_mode_name(m)[0] != '?');
    }

    for (uint8_t p = 0; p < LED_RING_PAL_COUNT; p++) {
        char v[8];
        snprintf(v, sizeof(v), "%u", (unsigned)p);
        CHECK_INT(led_ring_palette_parse(v), p);
        CHECK(led_ring_palette_name(p)[0] != '?');
    }
    CHECK_INT(led_ring_palette_parse(NULL), LED_RING_PAL_THEME);
    CHECK_INT(led_ring_palette_parse("neon"), LED_RING_PAL_THEME);
    CHECK_INT(led_ring_palette_parse("9"), LED_RING_PAL_THEME);

    CHECK_INT(led_ring_level_parse(NULL), LED_RING_LEVEL_DEFAULT);
    CHECK_INT(led_ring_level_parse("128"), 128);
    CHECK_INT(led_ring_level_parse("255"), 255);
    CHECK_INT(led_ring_level_parse("256"), LED_RING_LEVEL_DEFAULT);
    CHECK_INT(led_ring_level_parse("1"), LED_RING_LEVEL_MIN);
    CHECK_INT(led_ring_level_parse("12x"), LED_RING_LEVEL_DEFAULT);
    CHECK_INT(led_ring_level_parse("99999999999"), LED_RING_LEVEL_DEFAULT);

    for (size_t i = 0; i < led_ring_fx_count(); i++) {
        char v[8];
        snprintf(v, sizeof(v), "%u", (unsigned)led_ring_fx_at(i));
        CHECK_INT(led_ring_fx_parse(v), led_ring_fx_at(i));
        CHECK(led_ring_fx_name(led_ring_fx_at(i))[0] != '?');
    }
    CHECK_INT(led_ring_fx_parse("nope"), LED_FX_BREATHE);
    CHECK_INT(led_ring_fx_parse(NULL), LED_FX_BREATHE);
    CHECK_INT(led_ring_fx_parse("255"), LED_FX_BREATHE);

    uint32_t st[4];
    CHECK_INT(led_ring_stops_parse("ff0000,00ff00", st), 2);
    CHECK_INT(st[0], 0xff0000);
    CHECK_INT(st[1], 0x00ff00);
    CHECK_INT(led_ring_stops_parse("ff0000,00ff00,0000ff,ffffff", st), 4);
    CHECK_INT(led_ring_stops_parse("ff0000", st), 0);
    CHECK_INT(led_ring_stops_parse("ff0000,00ff00,0000ff,ffffff,000000", st), 0);
    CHECK_INT(led_ring_stops_parse("ff0000,00ff0", st), 0);
    CHECK_INT(led_ring_stops_parse("ff0000;00ff00", st), 0);
    CHECK_INT(led_ring_stops_parse(NULL, st), 0);

    /* every key is [a-z0-9_.] and at most 31 characters */
    const char *keys[] = { LED_RING_PREF_ON, LED_RING_PREF_MODE, LED_RING_PREF_PALETTE,
                           LED_RING_PREF_LEVEL, LED_RING_PREF_FX, LED_RING_PREF_STOPS };
    for (size_t i = 0; i < 6; i++) {
        CHECK(strlen(keys[i]) <= 31);
        for (const char *c = keys[i]; *c; c++)
            CHECK((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '.');
    }

    led_ring_cfg_t cfg;
    led_ring_cfg_parse(&cfg, "0", "3", "8", "200", FIRE, "ff0000,0000ff");
    CHECK_INT(cfg.enabled, 0);
    CHECK_INT(cfg.mode, LEDSTRIP_TRIG_GAUGE);
    CHECK_INT(cfg.palette, LED_RING_PAL_CUSTOM);
    CHECK_INT(cfg.level, 200);
    CHECK_INT(cfg.fx, LED_FX_FIRE);
    CHECK_INT(cfg.nstops, 2);
    led_ring_cfg_parse(&cfg, NULL, NULL, "8", NULL, NULL, "zz");
    CHECK_INT(cfg.enabled, 1);
    CHECK_INT(cfg.palette, LED_RING_PAL_THEME);
}

static unsigned luma(uint32_t c)
{
    return (54u * ((c >> 16) & 255u) + 183u * ((c >> 8) & 255u) + 19u * (c & 255u)) >> 8;
}

static const uint16_t k_table[DUNEOS_LEDRING_THEME_COUNT][LEDRING_PAL_WORDS] = DUNEOS_LEDRING_THEME_PALS;

static size_t theme_colours(const theme_t *t, uint32_t *col)
{
    col[0] = t->accent;
    col[1] = t->vif;
    memcpy(&col[2], t->cat, sizeof(t->cat));
    return 10;
}

/* B2: the table dbt builds is, for every theme, the 16 entries lib/ledfx makes of the colours
 * the luminance floor keeps, to the byte. */
static void test_theme_table_matches_ledfx_for_every_theme(void)
{
    size_t n_themes = sizeof(k_themes) / sizeof(k_themes[0]);
    CHECK(n_themes >= 11);
    CHECK_INT(DUNEOS_LEDRING_THEME_COUNT, (int)n_themes);
    for (size_t i = 0; i < n_themes; i++) {
        uint32_t col[10], st[LEDSTRIP_STOPS_MAX];
        size_t n = theme_colours(&k_themes[i], col);
        size_t kept = ledring_theme_stops(col, n, st, LEDSTRIP_STOPS_MAX);
        CHECK(kept >= 2);
        int distinct = 0;
        for (size_t k = 0; k < kept; k++) {
            CHECK(luma(st[k]) >= LEDRING_LUMA_FLOOR);
            if (st[k] != st[0]) distinct = 1;
        }
        CHECK(distinct);

        led_palette16_t ref;
        ledring_theme_palette(&ref, col, n);
        CHECK(memcmp(&ref, k_table[i], sizeof(ref)) == 0);
        CHECK(memcmp(&ref.e[0], &ref.e[15], sizeof(ref.e[0])) != 0);
    }
}

static void test_default_theme_row(void)
{
    CHECK(DUNEOS_LEDRING_THEME_DEFAULT >= 0 && DUNEOS_LEDRING_THEME_DEFAULT < DUNEOS_LEDRING_THEME_COUNT);
    CHECK(strcmp(k_themes[DUNEOS_LEDRING_THEME_DEFAULT].name, UI_THEME_DEFAULT) == 0);
}

static void test_theme_stops_floor(void)
{
    uint32_t st[LEDSTRIP_STOPS_MAX];
    const uint32_t dark[4] = { 0xFF8000, 0x050505, 0x101010, 0x202020 };
    CHECK_INT(ledring_theme_stops(dark, 4, st, LEDSTRIP_STOPS_MAX), 2);
    CHECK_INT(st[0], 0xFF8000);
    CHECK_INT(st[1], 0xFFFFFF);
    const uint32_t black[2] = { 0, 0 };
    CHECK_INT(ledring_theme_stops(black, 2, st, LEDSTRIP_STOPS_MAX), 2);
    CHECK_INT(st[0], 0xFFFFFF);
    const uint32_t white[2] = { 0xFFFFFF, 0xFFFFFF };
    CHECK_INT(ledring_theme_stops(white, 2, st, LEDSTRIP_STOPS_MAX), 2);
    CHECK_INT(st[1], 0xFFD080);
}

/* What the kernel ends up with for a helper's trigger. */
static int palette_of(const led_ring_cfg_t *cfg, int theme, led_palette16_t *out)
{
    duneos_ledstrip_trigger_t t;
    led_ring_trigger(cfg, theme, &t);
    return ledring_palette_resolve(out, &t, k_table, DUNEOS_LEDRING_THEME_COUNT);
}

static void test_builtin_and_custom_palettes(void)
{
    led_ring_cfg_t cfg;
    led_palette16_t pal, again, ref;
    for (uint8_t p = LED_RING_PAL_RAINBOW; p <= LED_RING_PAL_HEAT; p++) {
        char pv[8];
        snprintf(pv, sizeof(pv), "%u", (unsigned)p);
        led_ring_cfg_parse(&cfg, NULL, NULL, pv, NULL, NULL, NULL);
        CHECK_INT(palette_of(&cfg, 0, &pal), 0);
        CHECK_INT(palette_of(&cfg, 5, &again), 0);
        CHECK(memcmp(&pal, &again, sizeof(pal)) == 0);
        led_palette16_builtin(&ref, (led_palette_id_t)(p - LED_RING_PAL_RAINBOW));
        CHECK(memcmp(&pal, &ref, sizeof(pal)) == 0);
    }
    led_ring_cfg_parse(&cfg, NULL, NULL, "8", NULL, NULL, "ff0000,0000ff");
    CHECK_INT(palette_of(&cfg, 0, &pal), 0);
    led_gradient_stop_t gs[2] = { { 0, 255, 0, 0 }, { 240, 0, 0, 255 } };
    led_palette16_from_stops(&ref, gs, 2, LED_SPACE_OKLAB, LED_HUE_SHORTEST);
    CHECK(memcmp(&pal, &ref, sizeof(pal)) == 0);
    CHECK_INT(pal.e[0].r, led_srgb8_to_linear16(0xff));
    CHECK_INT(pal.e[15].b, led_srgb8_to_linear16(0xff));
}

static void test_kernel_resolver_edges(void)
{
    duneos_ledstrip_trigger_t t;
    led_palette16_t pal;
    memset(&t, 0, sizeof(t));
    t.pal[3][1] = 1234;
    CHECK_INT(ledring_palette_resolve(&pal, &t, k_table, DUNEOS_LEDRING_THEME_COUNT), 0);
    CHECK_INT(pal.e[3].g, 1234);

    t.pal_src = LEDSTRIP_PAL_STOPS;
    for (unsigned n = 0; n <= LEDSTRIP_STOPS_MAX + 1; n++) {
        t.pal_arg = (uint8_t)n;
        CHECK_INT(ledring_palette_resolve(&pal, &t, k_table, DUNEOS_LEDRING_THEME_COUNT),
                  (n < 2 || n > LEDSTRIP_STOPS_MAX) ? -EINVAL : 0);
    }
    t.pal_src = LEDSTRIP_PAL_THEME;
    for (unsigned n = 0; n < DUNEOS_LEDRING_THEME_COUNT + 3u; n++) {
        t.pal_arg = (uint8_t)n;
        int rc = ledring_palette_resolve(&pal, &t, k_table, DUNEOS_LEDRING_THEME_COUNT);
        CHECK_INT(rc, n >= DUNEOS_LEDRING_THEME_COUNT ? -EINVAL : 0);
        if (rc == 0) CHECK(memcmp(&pal, k_table[n], sizeof(pal)) == 0);
    }
    t.pal_src = LEDSTRIP_PAL_BUILTIN;
    t.pal_arg = LED_PALETTE_COUNT;
    CHECK_INT(ledring_palette_resolve(&pal, &t, k_table, DUNEOS_LEDRING_THEME_COUNT), -EINVAL);
    t.pal_arg = LED_PALETTE_COUNT - 1;
    CHECK_INT(ledring_palette_resolve(&pal, &t, k_table, DUNEOS_LEDRING_THEME_COUNT), 0);
    t.pal_src = 9;
    CHECK_INT(ledring_palette_resolve(&pal, &t, k_table, DUNEOS_LEDRING_THEME_COUNT), -EINVAL);
}

static void test_trigger_and_apply(void)
{
    led_ring_cfg_t cfg;
    duneos_ledstrip_trigger_t t;

    led_ring_cfg_parse(&cfg, "0", NULL, NULL, NULL, NULL, NULL);
    led_ring_trigger(&cfg, 3, &t);
    CHECK_INT(t.mode, LEDSTRIP_TRIG_NONE);

    led_ring_cfg_parse(&cfg, "1", "2", NULL, "100", NULL, NULL);
    led_ring_trigger(&cfg, 3, &t);
    CHECK_INT(t.mode, LEDSTRIP_TRIG_WHEEL);
    CHECK_INT(t.level, 100);
    CHECK_INT(t.frames, 0);
    CHECK_INT(t.pal_src, LEDSTRIP_PAL_THEME);
    CHECK_INT(t.pal_arg, 3);

    led_ring_cfg_parse(&cfg, "1", "2", "8", "100", NULL, "ff0000,0000ff");
    led_ring_trigger(&cfg, 3, &t);
    CHECK_INT(t.pal_src, LEDSTRIP_PAL_STOPS);
    CHECK_INT(t.pal_arg, 2);
    CHECK_INT(t.stops[0], 0xff0000);
    CHECK_INT(t.stops[1], 0x0000ff);

    led_ring_cfg_parse(&cfg, "1", "2", "3", "100", NULL, NULL);
    led_ring_trigger(&cfg, 3, &t);
    CHECK_INT(t.pal_src, LEDSTRIP_PAL_BUILTIN);
    CHECK_INT(t.pal_arg, LED_PALETTE_OCEAN);

    led_test_trigger_calls = 0;
    led_test_has_ring = 1;
    CHECK_INT(led_ring_apply("/dev/null", &cfg, 3), 0);
    CHECK_INT(led_test_trigger_calls, 1);
    CHECK_INT(led_test_trigger.mode, LEDSTRIP_TRIG_WHEEL);
    CHECK_INT(led_test_trigger.pal_arg, LED_PALETTE_OCEAN);

    led_test_has_ring = 0;
    led_test_trigger_calls = 0;
    CHECK_INT(led_ring_apply("/dev/null", &cfg, 3), -ENOTSUP);
    CHECK_INT(led_test_trigger_calls, 0);
    CHECK_INT(led_ring_apply("/dev/null/x", &cfg, 3), -ENOTDIR);
    led_ring_cfg_parse(&cfg, "0", NULL, NULL, NULL, NULL, NULL);
    CHECK_INT(led_ring_apply("/dev/null", &cfg, 0), 0);
    led_test_has_ring = 1;
}

static void test_cfg_load(void)
{
    led_ring_cfg_t cfg;
    led_ring_cfg_load(&cfg);
    CHECK_INT(cfg.enabled, 1);
    CHECK_INT(cfg.mode, LEDSTRIP_TRIG_COMET);
    CHECK_INT(cfg.palette, LED_RING_PAL_THEME);
    s_pref[0] = "0";
    s_pref[1] = "3";
    s_pref[2] = "6";
    s_pref[3] = "90";
    s_pref[4] = FIRE;
    s_pref[5] = "ff0000,0000ff";
    led_ring_cfg_load(&cfg);
    CHECK_INT(cfg.enabled, 0);
    CHECK_INT(cfg.mode, LEDSTRIP_TRIG_GAUGE);
    CHECK_INT(cfg.palette, LED_RING_PAL_LAVA);
    CHECK_INT(cfg.level, 90);
    CHECK_INT(cfg.fx, LED_FX_FIRE);
    CHECK_INT(cfg.nstops, 2);
    memset(s_pref, 0, sizeof(s_pref));
}

static int apply_theme(const led_ring_cfg_t *cfg, int index)
{
    return led_ring_apply("/dev/null", cfg, index);
}

/* The launcher's whole policy at start: prefs and theme in, one ioctl out, whatever was set
 * before (a pref changed outside Settings is picked up, none set gives comet in the theme's
 * palette), and what the kernel then holds is that theme's row of the table. */
static void test_launcher_policy_at_start(void)
{
    const int theme = 4;
    led_ring_cfg_t cfg;
    led_palette16_t pal;

    memset(s_pref, 0, sizeof(s_pref));
    led_test_has_ring = 1;
    led_test_trigger_calls = 0;
    led_ring_cfg_load(&cfg);
    CHECK_INT(apply_theme(&cfg, theme), 0);
    CHECK_INT(led_test_trigger_calls, 1);
    CHECK_INT(led_test_trigger.mode, LEDSTRIP_TRIG_COMET);
    CHECK_INT(led_test_trigger.pal_src, LEDSTRIP_PAL_THEME);
    CHECK_INT(led_test_trigger.pal_arg, theme);
    CHECK_INT(ledring_palette_resolve(&pal, &led_test_trigger, k_table, DUNEOS_LEDRING_THEME_COUNT), 0);
    CHECK(memcmp(&pal, k_table[theme], sizeof(pal)) == 0);

    s_pref[0] = "0";
    led_ring_cfg_load(&cfg);
    CHECK_INT(apply_theme(&cfg, theme), 0);
    CHECK_INT(led_test_trigger.mode, LEDSTRIP_TRIG_NONE);

    s_pref[0] = NULL;
    s_pref[1] = "3";
    s_pref[2] = "7";
    led_ring_cfg_load(&cfg);
    CHECK_INT(apply_theme(&cfg, theme), 0);
    CHECK_INT(led_test_trigger.mode, LEDSTRIP_TRIG_GAUGE);
    CHECK_INT(led_test_trigger.pal_src, LEDSTRIP_PAL_BUILTIN);
    CHECK_INT(led_test_trigger.pal_arg, LED_PALETTE_HEAT);
    memset(s_pref, 0, sizeof(s_pref));

    led_test_has_ring = 0;
    led_ring_cfg_load(&cfg);
    CHECK_INT(apply_theme(&cfg, theme), -ENOTSUP);
    led_test_has_ring = 1;
}

int main(void)
{
    snprintf(s_fire, sizeof(s_fire), "%u", (unsigned)LED_FX_FIRE);
    test_cfg_load();
    test_enabled();
    test_parse();
    test_theme_table_matches_ledfx_for_every_theme();
    test_default_theme_row();
    test_theme_stops_floor();
    test_stops_parse_wants_six_hex_digits();
    test_builtin_and_custom_palettes();
    test_kernel_resolver_edges();
    test_trigger_and_apply();
    test_launcher_policy_at_start();
    return t_report("test_led_ring_policy");
}
