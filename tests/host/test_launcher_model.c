/*
 * apps/user/launcher/launcher_model.c — the launcher's pure half (LAUNCH-01
 * categories), compiled from the shipped source: grouping, ordering, the
 * category screen / carousel navigation, and the reopen from the selection file.
 */

#include <stdint.h>
#include <stdio.h>

#include "launcher_model.h"
#include "tassert.h"

#define N_ELEMS(a) ((int)(sizeof(a) / sizeof((a)[0])))

static duneos_intent_t intent(uint8_t kind)
{
    duneos_intent_t it = { .kind = kind, .ch = 0, .value = 0 };
    return it;
}

static lm_event_t feed(lm_t *m, uint8_t kind)
{
    duneos_intent_t it = intent(kind);
    return lm_intent(m, &it);
}

#define NAME_W 16
#define TABLE(t) &(t)[0][0], sizeof((t)[0])

/* Name of the app at position j of visible category k. */
static const char *app_at(const lm_t *m, const char names[][NAME_W], int k, int j)
{
    return names[m->order[lm_cat_first(m, k) + j]];
}

/* ---------------------------------------------------------------- AC3 (a)(d) */

static void test_grouping(void)
{
    static const char names[][NAME_W] = { "tetris", "wifi", "files", "mystery",
                                         "snake", "future" };
    const uint8_t cats[] = { APPMETA_CAT_GAMES, APPMETA_CAT_WIFI,
                             APPMETA_CAT_UTILITIES, APPMETA_CAT_OTHER,
                             APPMETA_CAT_GAMES, 200 /* a newer token's id */ };
    lm_t m;
    lm_build(&m, TABLE(names), cats, N_ELEMS(names));

    CHECK_INT(m.n_apps, 6);
    CHECK_INT(m.n_cats, 4);
    CHECK_INT(m.cat_id[0], APPMETA_CAT_WIFI);
    CHECK_INT(m.cat_id[1], APPMETA_CAT_GAMES);
    CHECK_INT(m.cat_id[2], APPMETA_CAT_UTILITIES);
    CHECK_INT(m.cat_id[3], APPMETA_CAT_OTHER);

    CHECK_INT(lm_cat_count(&m, 1), 2);
    CHECK_STR(app_at(&m, names, 1, 0), "snake");
    CHECK_STR(app_at(&m, names, 1, 1), "tetris");

    /* (d): untagged and unknown-id apps land together in Other. */
    CHECK_INT(lm_cat_count(&m, 3), 2);
    CHECK_STR(app_at(&m, names, 3, 0), "future");
    CHECK_STR(app_at(&m, names, 3, 1), "mystery");
    CHECK_STR(lm_cat_label(m.cat_id[3]), "Other");
    CHECK_STR(lm_cat_label(200), "Other");

    /* Every app appears exactly once across the groups. */
    int seen[N_ELEMS(names)] = { 0 };
    for (int k = 0; k < m.n_apps; k++) seen[m.order[k]]++;
    for (int i = 0; i < N_ELEMS(names); i++) CHECK_INT(seen[i], 1);
    CHECK_INT(lm_cat_first(&m, m.n_cats - 1) + lm_cat_count(&m, m.n_cats - 1),
              m.n_apps);
}

/* ------------------------------------------------------------------ AC3 (b) */

static void test_category_order(void)
{
    /* Scanned in reverse of the screen order, with nfc left empty. */
    static const char names[][NAME_W] = { "o", "s", "u", "g", "t", "w", "r" };
    const uint8_t cats[] = { APPMETA_CAT_OTHER, APPMETA_CAT_SYSTEM,
                             APPMETA_CAT_UTILITIES, APPMETA_CAT_GAMES,
                             APPMETA_CAT_TOOLS, APPMETA_CAT_WIFI,
                             APPMETA_CAT_RADIO };
    lm_t m;
    lm_build(&m, TABLE(names), cats, N_ELEMS(names));

    static const char *const want[] = { "Radio", "WiFi", "Tools", "Games",
                                        "Utilities", "System", "Other" };
    CHECK_INT(m.n_cats, N_ELEMS(want));
    for (int k = 0; k < N_ELEMS(want); k++) {
        CHECK_STR(lm_cat_label(m.cat_id[k]), want[k]);
        CHECK_INT(lm_cat_count(&m, k), 1);
        CHECK(m.cat_id[k] != APPMETA_CAT_NFC);
    }

    /* The labels of the full set, NFC included. */
    CHECK_STR(lm_cat_label(APPMETA_CAT_NFC), "NFC");
    CHECK_STR(lm_cat_label(APPMETA_CAT_OTHER), "Other");
}

/* ------------------------------------------------------------------ AC3 (c) */

static void test_name_order(void)
{
    static const char names[][NAME_W] = { "Tetris", "snake", "Pong", "pong",
                                         "PONG", "arkanoid" };
    const uint8_t cats[] = { APPMETA_CAT_GAMES, APPMETA_CAT_GAMES,
                             APPMETA_CAT_GAMES, APPMETA_CAT_GAMES,
                             APPMETA_CAT_GAMES, APPMETA_CAT_GAMES };
    lm_t m;
    lm_build(&m, TABLE(names), cats, N_ELEMS(names));

    CHECK_INT(m.n_cats, 1);
    /* The three spellings of pong compare equal: scan order is kept. */
    CHECK_INT(m.order[0], 5);   /* arkanoid */
    CHECK_INT(m.order[1], 2);   /* Pong     */
    CHECK_INT(m.order[2], 3);   /* pong     */
    CHECK_INT(m.order[3], 4);   /* PONG     */
    CHECK_INT(m.order[4], 1);   /* snake before Tetris, case ignored */
    CHECK_INT(m.order[5], 0);

    /* A prefix sorts first. */
    static const char pre[][NAME_W] = { "snakes", "snake" };
    const uint8_t pcats[] = { APPMETA_CAT_GAMES, APPMETA_CAT_GAMES };
    lm_build(&m, TABLE(pre), pcats, 2);
    CHECK_INT(m.order[0], 1);
    CHECK_INT(m.order[1], 0);
}

/* ------------------------------------------------------------------ AC3 (e) */

static void test_full_list(void)
{
    static char names[LM_MAX_APPS][NAME_W];
    uint8_t cats[LM_MAX_APPS];
    for (int i = 0; i < LM_MAX_APPS; i++) {
        snprintf(names[i], sizeof(names[i]), "a%02d", LM_MAX_APPS - 1 - i);
        cats[i] = (uint8_t)(i % APPMETA_CAT_COUNT);
    }
    lm_t m;
    lm_build(&m, TABLE(names), cats, LM_MAX_APPS);

    CHECK_INT(m.n_apps, LM_MAX_APPS);
    CHECK_INT(m.n_cats, APPMETA_CAT_COUNT);
    CHECK_INT(m.cat_id[APPMETA_CAT_COUNT - 1], APPMETA_CAT_OTHER);
    for (int k = 0; k < m.n_cats; k++)
        CHECK_INT(lm_cat_count(&m, k), LM_MAX_APPS / APPMETA_CAT_COUNT);
    CHECK_INT(m.cat_start[m.n_cats], LM_MAX_APPS);

    /* More than the cap is clamped, never written past order[]. */
    lm_build(&m, TABLE(names), cats, LM_MAX_APPS + 5);
    CHECK_INT(m.n_apps, LM_MAX_APPS);

    /* Restoring the last scanned app reopens its carousel with it focused. */
    lm_restore(&m, TABLE(names), names[LM_MAX_APPS - 1]);
    CHECK_INT(m.screen, LM_SCREEN_APPS);
    CHECK_INT(lm_selected_app(&m), LM_MAX_APPS - 1);
}

/* ------------------------------------------------------------------ AC3 (f) */

static void test_empty(void)
{
    lm_t m;
    lm_build(&m, NULL, NAME_W, NULL, 0);
    CHECK_INT(m.n_apps, 0);
    CHECK_INT(m.n_cats, 0);
    CHECK_INT(lm_selected_app(&m), -1);
    CHECK_INT(feed(&m, INPUT_INTENT_NEXT), LM_NONE);
    CHECK_INT(feed(&m, INPUT_INTENT_VALIDATE), LM_NONE);
    CHECK_INT(m.screen, LM_SCREEN_CATS);
    lm_restore(&m, NULL, NAME_W, "snake");
    CHECK_INT(m.screen, LM_SCREEN_CATS);
    CHECK_INT(lm_intent(&m, NULL), LM_NONE);
}

/* --------------------------------------------------------------------- AC4 */

static const char k_names[][NAME_W] = { "tetris", "wifiscan", "snake", "wifi",
                                       "files" };
static const uint8_t k_cats[] = { APPMETA_CAT_GAMES, APPMETA_CAT_WIFI,
                                  APPMETA_CAT_GAMES, APPMETA_CAT_WIFI,
                                  APPMETA_CAT_UTILITIES };
/* Visible: 0 WiFi {wifi, wifiscan}, 1 Games {snake, tetris}, 2 Utilities {files} */

static void test_category_screen(void)
{
    lm_t m;
    lm_build(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));
    CHECK_INT(m.screen, LM_SCREEN_CATS);
    CHECK_INT(m.cat, 0);

    CHECK_INT(feed(&m, INPUT_INTENT_NEXT), LM_MOVED);
    CHECK_INT(m.cat, 1);
    CHECK_INT(feed(&m, INPUT_INTENT_ALT_NEXT), LM_MOVED);
    CHECK_INT(m.cat, 2);
    CHECK_INT(feed(&m, INPUT_INTENT_NEXT), LM_MOVED);
    CHECK_INT(m.cat, 0);                      /* wraps forward */
    CHECK_INT(feed(&m, INPUT_INTENT_PREV), LM_MOVED);
    CHECK_INT(m.cat, 2);                      /* wraps back */
    CHECK_INT(feed(&m, INPUT_INTENT_ALT_PREV), LM_MOVED);
    CHECK_INT(m.cat, 1);

    /* BACK on home changes nothing; neither do intents the screen ignores. */
    lm_t before = m;
    CHECK_INT(feed(&m, INPUT_INTENT_BACK), LM_NONE);
    CHECK(memcmp(&before, &m, sizeof(m)) == 0);
    CHECK_INT(feed(&m, INPUT_INTENT_TEXT), LM_NONE);
    CHECK(memcmp(&before, &m, sizeof(m)) == 0);
    CHECK_INT(lm_selected_app(&m), -1);

    /* VALIDATE enters Games with its first app focused. */
    m.app = 1;
    CHECK_INT(feed(&m, INPUT_INTENT_VALIDATE), LM_SCREEN);
    CHECK_INT(m.screen, LM_SCREEN_APPS);
    CHECK_INT(m.cat, 1);
    CHECK_INT(m.app, 0);
    CHECK_STR(k_names[lm_selected_app(&m)], "snake");
}

static void test_carousel(void)
{
    lm_t m;
    lm_build(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));
    feed(&m, INPUT_INTENT_NEXT);
    feed(&m, INPUT_INTENT_VALIDATE);           /* into Games */

    CHECK_INT(feed(&m, INPUT_INTENT_NEXT), LM_MOVED);
    CHECK_STR(k_names[lm_selected_app(&m)], "tetris");
    CHECK_INT(feed(&m, INPUT_INTENT_ALT_NEXT), LM_MOVED);
    CHECK_STR(k_names[lm_selected_app(&m)], "snake");   /* wraps in-category */
    CHECK_INT(feed(&m, INPUT_INTENT_PREV), LM_MOVED);
    CHECK_STR(k_names[lm_selected_app(&m)], "tetris");

    CHECK_INT(feed(&m, INPUT_INTENT_VALIDATE), LM_LAUNCH);
    CHECK_STR(k_names[lm_selected_app(&m)], "tetris");
    CHECK_INT(m.screen, LM_SCREEN_APPS);

    /* BACK returns home with the category it came from focused. */
    CHECK_INT(feed(&m, INPUT_INTENT_BACK), LM_SCREEN);
    CHECK_INT(m.screen, LM_SCREEN_CATS);
    CHECK_INT(m.cat, 1);
    CHECK_INT(lm_selected_app(&m), -1);

    /* A one-app category still wraps onto itself. */
    feed(&m, INPUT_INTENT_NEXT);
    feed(&m, INPUT_INTENT_VALIDATE);           /* Utilities */
    CHECK_INT(feed(&m, INPUT_INTENT_NEXT), LM_MOVED);
    CHECK_STR(k_names[lm_selected_app(&m)], "files");
}

static void test_restore(void)
{
    lm_t m;
    lm_build(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));

    lm_restore(&m, TABLE(k_names), "wifiscan");
    CHECK_INT(m.screen, LM_SCREEN_APPS);
    CHECK_INT(m.cat, 0);
    CHECK_INT(m.app, 1);
    CHECK_STR(lm_cat_label(m.cat_id[m.cat]), "WiFi");
    CHECK_STR(k_names[lm_selected_app(&m)], "wifiscan");

    lm_restore(&m, TABLE(k_names), "tetris");
    CHECK_INT(m.cat, 1);
    CHECK_INT(m.app, 1);

    /* Back from a restored carousel lands on its category. */
    CHECK_INT(feed(&m, INPUT_INTENT_BACK), LM_SCREEN);
    CHECK_INT(m.cat, 1);

    /* Renamed or removed since: the category screen, first category. */
    lm_restore(&m, TABLE(k_names), "tetris2");
    CHECK_INT(m.screen, LM_SCREEN_CATS);
    CHECK_INT(m.cat, 0);
    lm_restore(&m, TABLE(k_names), "");
    CHECK_INT(m.screen, LM_SCREEN_CATS);
    lm_restore(&m, TABLE(k_names), NULL);
    CHECK_INT(m.screen, LM_SCREEN_CATS);
    CHECK_INT(m.cat, 0);
}

/* --------------------------------------------------------------------- AC4 */

/* Category → icon-asset name. The slugs must equal the canonical category
 * tokens (tools/dbt/manifest.py _CATEGORIES, sdk/app/libappmeta.c
 * k_cat_tokens[]), indexed by appmeta_category_t. */
static void test_cat_icon_name(void)
{
    CHECK_STR(lm_cat_icon_name(APPMETA_CAT_RADIO),     "cat_radio");
    CHECK_STR(lm_cat_icon_name(APPMETA_CAT_NFC),       "cat_nfc");
    CHECK_STR(lm_cat_icon_name(APPMETA_CAT_WIFI),      "cat_wifi");
    CHECK_STR(lm_cat_icon_name(APPMETA_CAT_TOOLS),     "cat_tools");
    CHECK_STR(lm_cat_icon_name(APPMETA_CAT_GAMES),     "cat_games");
    CHECK_STR(lm_cat_icon_name(APPMETA_CAT_UTILITIES), "cat_utilities");
    CHECK_STR(lm_cat_icon_name(APPMETA_CAT_SYSTEM),    "cat_system");

    /* OTHER and out-of-range yield no name → the carousel draws initials. */
    CHECK(lm_cat_icon_name(APPMETA_CAT_OTHER) == NULL);
    CHECK(lm_cat_icon_name(APPMETA_CAT_COUNT) == NULL);
    CHECK(lm_cat_icon_name(200) == NULL);
    CHECK(lm_cat_icon_name(-1) == NULL);
}

int main(void)
{
    test_grouping();
    test_category_order();
    test_name_order();
    test_full_list();
    test_empty();
    test_category_screen();
    test_carousel();
    test_restore();
    test_cat_icon_name();
    return t_report("test_launcher_model");
}
