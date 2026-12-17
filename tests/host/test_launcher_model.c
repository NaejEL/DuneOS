/*
 * apps/user/launcher/launcher_model.c — the launcher's pure half (LAUNCH-01
 * categories), compiled from the shipped source: grouping, ordering, the
 * category screen / carousel navigation, and the reopen from the selection file.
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

    lm_t m;
    lm_build(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));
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
    lm_t m;
    lm_build(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));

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
    lm_t m;
    lm_build(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));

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
    lm_t m;
    lm_build(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));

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
    lm_t m;
    lm_build(&m, TABLE(k_names), k_cats, N_ELEMS(k_names));
    lm_drain_t d;
    lm_drain(&m, &in, &d);
    CHECK(!d.moved);
    CHECK_INT(d.reads, 0);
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

/* ---------------------------------------------------------- discovery (ASSETS-01) */

#define MAX_FILES 16

typedef struct {
    const char *dir;
    const char *files[MAX_FILES + 1];   /* NULL-terminated */
} mock_dir_t;

typedef struct {
    const char *path;
    lm_probe_t  probe;
} mock_app_t;

static const mock_dir_t *g_dirs;
static int               g_ndirs;
static const mock_dir_t *g_open;
static int               g_next;
static const mock_app_t *g_apps;
static int               g_napps;
static int               g_open_calls;

static int mock_open(void *ctx, const char *dir)
{
    (void)ctx;
    g_open_calls++;
    for (int i = 0; i < g_ndirs; i++) {
        if (strcmp(g_dirs[i].dir, dir) == 0) {
            g_open = &g_dirs[i];
            g_next = 0;
            return 0;
        }
    }
    return -1;   /* no card: the directory does not open */
}

static const char *mock_next(void *ctx)
{
    (void)ctx;
    return g_open->files[g_next] ? g_open->files[g_next++] : NULL;
}

static void mock_close(void *ctx) { (void)ctx; g_open = NULL; }

static int mock_probe(void *ctx, const char *path, lm_probe_t *out)
{
    (void)ctx;
    for (int i = 0; i < g_napps; i++) {
        if (strcmp(g_apps[i].path, path) == 0) {
            *out = g_apps[i].probe;
            return 0;
        }
    }
    return -1;
}

static lm_probe_t gui(const char *name)
{
    lm_probe_t p = { .has_display = true, .launchable = true,
                     .category = APPMETA_CAT_TOOLS };
    for (size_t i = 0; name[i] && i < sizeof(p.name) - 1; i++) p.name[i] = name[i];
    return p;
}

static char     g_names[LM_MAX_APPS][LM_NAME_LEN];
static uint8_t  g_dir_idx[LM_MAX_APPS];
static char     g_files[LM_MAX_APPS][LM_FILE_LEN];
static char     g_icons[LM_MAX_APPS][LM_NAME_LEN];
static uint8_t  g_cats[LM_MAX_APPS];

static void run_scan(lm_scan_t *s, const mock_dir_t *dirs, int ndirs,
                     const mock_app_t *apps, int napps)
{
    g_dirs = dirs; g_ndirs = ndirs; g_apps = apps; g_napps = napps;
    g_open_calls = 0;
    lm_fs_t fs = { .ctx = NULL, .open_dir = mock_open, .next = mock_next,
                   .close_dir = mock_close, .probe = mock_probe };
    memset(s, 0, sizeof(*s));
    s->names = g_names; s->dirs = g_dir_idx; s->files = g_files; s->icons = g_icons; s->cats = g_cats;
    lm_scan(s, &fs);
}

static bool listed(const lm_scan_t *s, const char *name)
{
    for (int i = 0; i < s->count; i++)
        if (strcmp(s->names[i], name) == 0) return true;
    return false;
}

static const char *path_of(const lm_scan_t *s, const char *name)
{
    static char out[LM_PATH_LEN];
    for (int i = 0; i < s->count; i++)
        if (strcmp(s->names[i], name) == 0 &&
            lm_app_path(s->dirs[i], s->files[i], out, sizeof(out)) == 0) return out;
    return "";
}

static void test_scan_merges_flash_and_sd(void)
{
    static const mock_dir_t dirs[] = {
        { "/bin",     { "settings.dap", "ls.dap", NULL } },
        { "/sd/apps", { "snake.dap", "WAVES.DAP", NULL } },
        { "/sd/bin",  { "tetris.dap", NULL } },
    };
    static const mock_app_t apps[] = {
        { "/bin/settings.dap",     { .has_display = true, .launchable = true,
                                     .name = "Settings" } },
        { "/bin/ls.dap",           { .has_display = false, .launchable = true,
                                     .name = "ls" } },
        { "/sd/apps/snake.dap",    { .has_display = true, .launchable = true,
                                     .name = "Snake" } },
        { "/sd/apps/WAVES.DAP",    { .has_display = true, .launchable = true,
                                     .name = "Waves" } },
        { "/sd/bin/tetris.dap",    { .has_display = true, .launchable = true,
                                     .name = "Tetris" } },
    };
    lm_scan_t s;
    run_scan(&s, dirs, N_ELEMS(dirs), apps, N_ELEMS(apps));

    CHECK_INT(s.count, 4);
    CHECK(listed(&s, "Settings"));
    CHECK(listed(&s, "Snake"));
    CHECK(listed(&s, "Waves"));
    CHECK(listed(&s, "Tetris"));
    CHECK(!listed(&s, "ls"));            /* no display capability */
    CHECK_INT(s.total_dap, 5);
    CHECK_INT(s.meta_ok, 5);
    CHECK(!s.capped);
    CHECK_INT(g_open_calls, 3);          /* /bin, /sd/bin, /sd/apps */
}

static void test_scan_lists_a_name_once_flash_wins(void)
{
    static const mock_dir_t dirs[] = {
        { "/bin",     { "snake.dap", NULL } },
        { "/sd/apps", { "snake.dap", NULL } },
    };
    static const mock_app_t apps[] = {
        { "/bin/snake.dap",     { .has_display = true, .launchable = true,
                                  .name = "Snake" } },
        { "/sd/apps/snake.dap", { .has_display = true, .launchable = true,
                                  .name = "Snake" } },
    };
    lm_scan_t s;
    run_scan(&s, dirs, N_ELEMS(dirs), apps, N_ELEMS(apps));

    CHECK_INT(s.count, 1);
    CHECK_STR(path_of(&s, "Snake"), "/bin/snake.dap");
    CHECK_INT(s.total_dap, 2);           /* both files were seen */
}

static void test_scan_without_a_card_lists_flash(void)
{
    static const mock_dir_t dirs[] = {
        { "/bin", { "settings.dap", "wifi.dap", NULL } },
    };
    static const mock_app_t apps[] = {
        { "/bin/settings.dap", { .has_display = true, .launchable = true,
                                 .name = "Settings" } },
        { "/bin/wifi.dap",     { .has_display = true, .launchable = true,
                                 .name = "WiFi" } },
    };
    lm_scan_t s;
    run_scan(&s, dirs, N_ELEMS(dirs), apps, N_ELEMS(apps));

    CHECK_INT(s.count, 2);
    CHECK(listed(&s, "Settings"));
    CHECK(listed(&s, "WiFi"));
    CHECK_INT(g_open_calls, 3);          /* the SD dirs were tried and skipped */
}

static void test_scan_never_lists_a_non_launchable_app(void)
{
    static const mock_dir_t dirs[] = {
        { "/bin",     { "splash.dap", "launcher.dap", NULL } },
        { "/sd/apps", { "hidden.dap", "shown.dap", NULL } },
    };
    static const mock_app_t apps[] = {
        { "/bin/splash.dap",      { .has_display = true, .launchable = false,
                                    .name = "Splash" } },
        { "/bin/launcher.dap",    { .has_display = true, .launchable = false,
                                    .name = "Launcher" } },
        { "/sd/apps/hidden.dap",  { .has_display = true, .launchable = false,
                                    .name = "Hidden" } },
        { "/sd/apps/shown.dap",   { .has_display = true, .launchable = true,
                                    .name = "Shown" } },
    };
    lm_scan_t s;
    run_scan(&s, dirs, N_ELEMS(dirs), apps, N_ELEMS(apps));

    CHECK_INT(s.count, 1);
    CHECK(listed(&s, "Shown"));
    CHECK(!listed(&s, "Splash"));
    CHECK(!listed(&s, "Launcher"));
    CHECK(!listed(&s, "Hidden"));
}

static void test_scan_falls_back_to_the_file_name_and_skips_junk(void)
{
    static const mock_dir_t dirs[] = {
        { "/sd/apps", { "NONAME.DAP", "notes.txt", "broken.dap", NULL } },
    };
    static const mock_app_t apps[] = {
        { "/sd/apps/NONAME.DAP", { .has_display = true, .launchable = true } },
    };
    lm_scan_t s;
    run_scan(&s, dirs, N_ELEMS(dirs), apps, N_ELEMS(apps));

    CHECK_INT(s.count, 1);
    CHECK_STR(s.names[0], "NONAME");
    CHECK_INT(s.total_dap, 2);           /* notes.txt is not a .dap */
    CHECK_INT(s.meta_ok, 1);             /* broken.dap would not read */
}

static void test_scan_reports_the_cap(void)
{
    enum { N_APPS = 3 * MAX_FILES };
    static const char *const where[] = { "/bin", "/sd/bin", "/sd/apps" };
    static char       files[N_APPS][12];
    static char       paths[N_APPS][32];
    static mock_app_t apps[N_APPS];
    static mock_dir_t dirs[3];

    for (int d = 0; d < 3; d++) {
        dirs[d].dir = where[d];
        for (int j = 0; j < MAX_FILES; j++) {
            int n = d * MAX_FILES + j;
            memcpy(files[n], "a00.dap", sizeof("a00.dap"));
            files[n][1] = (char)('0' + n / 10);
            files[n][2] = (char)('0' + n % 10);
            paths[n][0] = '\0';
            strcat(paths[n], where[d]);
            strcat(paths[n], "/");
            strcat(paths[n], files[n]);
            apps[n].path  = paths[n];
            apps[n].probe = gui(files[n]);
            dirs[d].files[j] = files[n];
        }
    }
    lm_scan_t s;
    run_scan(&s, dirs, N_ELEMS(dirs), apps, N_APPS);

    CHECK_INT(s.count, LM_MAX_APPS);
    CHECK(s.capped);
    CHECK_INT(s.total_dap, N_APPS);      /* the scan went on past the cap */
}

static void test_app_path_and_long_file_names(void)
{
    char out[LM_PATH_LEN];
    CHECK_INT(lm_app_path(0, "ls.dap", out, sizeof(out)), 0);
    CHECK_STR(out, "/bin/ls.dap");
    CHECK_INT(lm_app_path(2, "X.DAP", out, sizeof(out)), 0);
    CHECK_STR(out, "/sd/apps/X.DAP");
    CHECK(lm_app_path(3, "x.dap", out, sizeof(out)) < 0);
    CHECK(lm_app_path(0, "ls.dap", out, 5) < 0);

    /* The longest listed name still fits the path buffer the launcher uses. */
    char longest[LM_FILE_LEN];
    memset(longest, 'a', sizeof(longest) - 1);
    memcpy(longest + sizeof(longest) - 5, ".dap", 5);
    CHECK_INT(lm_app_path(2, longest, out, sizeof(out)), 0);

    /* One byte more is not listed, but is still counted as a .dap seen. */
    char toolong[LM_FILE_LEN + 2];
    memset(toolong, 'a', sizeof(toolong) - 1);
    memcpy(toolong + sizeof(toolong) - 5, ".dap", 5);
    const mock_dir_t dirs[] = { { "/bin", { toolong, NULL } } };
    char p1[64];
    snprintf(p1, sizeof(p1), "/bin/%s", toolong);
    const mock_app_t apps[] = { { p1, gui("Long") } };
    lm_scan_t s;
    run_scan(&s, dirs, N_ELEMS(dirs), apps, N_ELEMS(apps));
    CHECK_INT(s.count, 0);
    CHECK_INT(s.total_dap, 1);
}

int main(void)
{
    test_app_path_and_long_file_names();
    test_scan_merges_flash_and_sd();
    test_scan_lists_a_name_once_flash_wins();
    test_scan_without_a_card_lists_flash();
    test_scan_never_lists_a_non_launchable_app();
    test_scan_falls_back_to_the_file_name_and_skips_junk();
    test_scan_reports_the_cap();
    test_grouping();
    test_category_order();
    test_name_order();
    test_full_list();
    test_empty();
    test_category_screen();
    test_carousel();
    test_drain_coalesces_a_spin_into_one_redraw();
    test_drain_with_nothing_queued_does_not_move();
    test_drain_stops_at_a_launch_and_leaves_the_rest_queued();
    test_drain_is_bounded_when_the_knob_never_stops();
    test_drain_ends_on_a_dead_input();
    test_restore();
    test_cat_icon_name();
    return t_report("test_launcher_model");
}
