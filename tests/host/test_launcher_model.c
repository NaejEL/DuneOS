/*
 * apps/user/launcher/launcher_model.c — the carousel front's pure half, compiled
 * from the shipped source: the category screen / carousel navigation driven by
 * intents, the drain of a spin into one redraw, and the reopen on a saved app. The
 * grouping it navigates is the core's (lm_build); no gfx, no ui, no fd.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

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


static const char k_names[][NAME_W] = { "tetris", "wifiscan", "snake", "wifi",
                                       "files" };
static const uint8_t k_cats[] = { APPMETA_CAT_GAMES, APPMETA_CAT_WIFI,
                                  APPMETA_CAT_GAMES, APPMETA_CAT_WIFI,
                                  APPMETA_CAT_UTILITIES };
/* Visible: 0 WiFi {wifi, wifiscan}, 1 Games {snake, tetris}, 2 Utilities {files} */

static void test_category_screen(void)
{
    lm_t m = { 0 };
    lm_nav_open(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));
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
    lm_t m = { 0 };
    lm_nav_open(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));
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

/* The catalogue index of `name`, as lc_sel_load answers it from the selection file;
 * -1 for a name that is not listed. */
static int index_of(const char *name)
{
    for (int i = 0; name && i < N_ELEMS(k_names); i++)
        if (strcmp(k_names[i], name) == 0) return i;
    return -1;
}

/* ----- TEMBED-UI-01: one redraw for everything the knob queued ----------- */

typedef struct {
    const uint8_t *kinds;
    int            total;
    int            at;
    int            reads;
} queue_t;

static int queue_read(void *ctx, duneos_intent_t *it, int cap)
{
    queue_t *q = ctx;
    int n = 0;
    q->reads++;
    while (n < cap && q->at < q->total) it[n++] = intent(q->kinds[q->at++]);
    return n;
}

static void test_drain_coalesces_a_spin_into_one_redraw(void)
{
    uint8_t kinds[3 * INPUT_INTENT_BATCH_MAX + 2];
    int total = N_ELEMS(kinds);
    for (int i = 0; i < total; i++) kinds[i] = INPUT_INTENT_NEXT;
    queue_t q = { kinds, total, 0, 0 };
    lm_input_t in = { &q, queue_read };

    lm_t m = { 0 };
    lm_nav_open(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));
    lm_t ref = m;
    for (int i = 0; i < total; i++) feed(&ref, INPUT_INTENT_NEXT);

    lm_drain_t d;
    lm_drain(&m, &in, &d);
    CHECK(d.moved);
    CHECK(!d.launch);
    CHECK_INT(d.intents, total);
    CHECK_INT(d.reads, 4);
    CHECK_INT(m.cat, ref.cat);
    CHECK_INT(q.at, total);
}

static void test_drain_with_nothing_queued_does_not_move(void)
{
    queue_t q = { NULL, 0, 0, 0 };
    lm_input_t in = { &q, queue_read };
    lm_t m = { 0 };
    lm_nav_open(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));

    lm_drain_t d;
    lm_drain(&m, &in, &d);
    CHECK(!d.moved);
    CHECK(!d.launch);
    CHECK_INT(d.intents, 0);
    CHECK_INT(d.reads, 0);
}

static void test_drain_stops_at_a_launch_and_leaves_the_rest_queued(void)
{
    static const uint8_t kinds[] = {
        INPUT_INTENT_NEXT, INPUT_INTENT_VALIDATE,        /* into Games   */
        INPUT_INTENT_NEXT, INPUT_INTENT_VALIDATE,        /* launch       */
        INPUT_INTENT_NEXT,                               /* after it     */
    };
    queue_t q = { kinds, N_ELEMS(kinds), 0, 0 };
    lm_input_t in = { &q, queue_read };
    lm_t m = { 0 };
    lm_nav_open(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));

    lm_drain_t d;
    lm_drain(&m, &in, &d);
    CHECK(d.moved);
    CHECK(d.launch);
    CHECK_INT(d.intents, 4);
    CHECK_STR(k_names[lm_selected_app(&m)], "tetris");
}

static void test_drain_is_bounded_when_the_knob_never_stops(void)
{
    uint8_t kinds[LM_DRAIN_MAX_READS * INPUT_INTENT_BATCH_MAX + 1];
    for (int i = 0; i < N_ELEMS(kinds); i++) kinds[i] = INPUT_INTENT_NEXT;
    queue_t q = { kinds, N_ELEMS(kinds), 0, 0 };
    lm_input_t in = { &q, queue_read };
    lm_t m = { 0 };
    lm_nav_open(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));

    lm_drain_t d;
    lm_drain(&m, &in, &d);
    CHECK_INT(d.reads, LM_DRAIN_MAX_READS);
    CHECK_INT(q.at, N_ELEMS(kinds) - 1);
}

static int dead_read(void *ctx, duneos_intent_t *it, int cap)
{
    (void)ctx; (void)it; (void)cap;
    return -1;
}

static void test_drain_ends_on_a_dead_input(void)
{
    lm_input_t in = { NULL, dead_read };
    lm_t m = { 0 };
    lm_nav_open(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));
    lm_drain_t d;
    lm_drain(&m, &in, &d);
    CHECK(!d.moved);
    CHECK_INT(d.reads, 0);
}

static void test_empty_catalogue_navigation(void)
{
    lm_t m = { 0 };
    lm_nav_open(&m, NULL, NAME_W, NULL, 0);
    CHECK_INT(lm_selected_app(&m), -1);
    CHECK_INT(feed(&m, INPUT_INTENT_NEXT), LM_NONE);
    CHECK_INT(feed(&m, INPUT_INTENT_VALIDATE), LM_NONE);
    CHECK_INT(m.screen, LM_SCREEN_CATS);
    lm_restore(&m, 0);
    CHECK_INT(m.screen, LM_SCREEN_CATS);
    CHECK_INT(lm_intent(&m, NULL), LM_NONE);
}

static void test_restore(void)
{
    lm_t m = { 0 };
    lm_nav_open(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));

    lm_restore(&m, index_of("wifiscan"));
    CHECK_INT(m.screen, LM_SCREEN_APPS);
    CHECK_INT(m.cat, 0);
    CHECK_INT(m.app, 1);
    CHECK_STR(lm_cat_label(m.g.cat_id[m.cat]), "WiFi");
    CHECK_STR(k_names[lm_selected_app(&m)], "wifiscan");

    lm_restore(&m, index_of("tetris"));
    CHECK_INT(m.cat, 1);
    CHECK_INT(m.app, 1);

    /* Back from a restored carousel lands on its category. */
    CHECK_INT(feed(&m, INPUT_INTENT_BACK), LM_SCREEN);
    CHECK_INT(m.cat, 1);

    /* Renamed or removed since: the category screen, first category. */
    lm_restore(&m, index_of("tetris2"));
    CHECK_INT(m.screen, LM_SCREEN_CATS);
    CHECK_INT(m.cat, 0);
    lm_restore(&m, index_of(""));
    CHECK_INT(m.screen, LM_SCREEN_CATS);
    lm_restore(&m, index_of(NULL));
    CHECK_INT(m.screen, LM_SCREEN_CATS);
    CHECK_INT(m.cat, 0);
}

static void test_restore_reopens_the_last_app_of_a_full_catalogue(void)
{
    static char names[LM_MAX_APPS][NAME_W];
    uint8_t cats[LM_MAX_APPS];
    for (int i = 0; i < LM_MAX_APPS; i++) {
        snprintf(names[i], sizeof(names[i]), "a%02d", LM_MAX_APPS - 1 - i);
        cats[i] = (uint8_t)(i % APPMETA_CAT_COUNT);
    }
    lm_t m = { 0 };
    lm_nav_open(&m, TABLE(names), cats, LM_MAX_APPS);

    /* Restoring the last scanned app reopens its carousel with it focused. */
    lm_restore(&m, LM_MAX_APPS - 1);
    CHECK_INT(m.screen, LM_SCREEN_APPS);
    CHECK_INT(lm_selected_app(&m), LM_MAX_APPS - 1);
}

int main(void)
{
    test_category_screen();
    test_carousel();
    test_empty_catalogue_navigation();
    test_drain_coalesces_a_spin_into_one_redraw();
    test_drain_with_nothing_queued_does_not_move();
    test_drain_stops_at_a_launch_and_leaves_the_rest_queued();
    test_drain_is_bounded_when_the_knob_never_stops();
    test_drain_ends_on_a_dead_input();
    test_restore();
    test_restore_reopens_the_last_app_of_a_full_catalogue();
    return t_report("test_launcher_model");
}
