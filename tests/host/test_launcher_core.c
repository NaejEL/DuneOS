/*
 * apps/user/launcher_core — the front-end-neutral launcher core, compiled from the
 * shipped sources with no sdk/display and no sdk/ui file: the catalogue (grouping,
 * order, scan merge rules, paths), then the selection, requires verdict, launch and
 * iconcache trigger driven by catalogue index through test doubles for the card,
 * the manifest reader, tmpfs, the supervisor and /board.info. No gfx, no intent:
 * what a second front would have.
 */

#include <errno.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "launcher_core.h"
#include "lc_doubles.h"
#include "duneos/dlog.h"
#include "duneos/libdune.h"
#include "tassert.h"

#define N_ELEMS(a) ((int)(sizeof(a) / sizeof((a)[0])))

#define NAME_W 16
#define TABLE(t) &(t)[0][0], sizeof((t)[0])

/* Name of the app at position j of visible category k. */
static const char *app_at(const lm_groups_t *m, const char names[][NAME_W], int k, int j)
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
    lm_groups_t m;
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
    lm_groups_t m;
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
    lm_groups_t m;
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
    lm_groups_t m;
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
}

/* ------------------------------------------------------------------ AC3 (f) */

static void test_empty(void)
{
    lm_groups_t m;
    lm_build(&m, NULL, NAME_W, NULL, 0);
    CHECK_INT(m.n_apps, 0);
    CHECK_INT(m.n_cats, 0);
    CHECK_INT(lm_cat_count(&m, 0), 0);
}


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


/* ===================================================== the doubles (seam) ===== */

/* In-memory tmpfs, a few files; "present" files (iconcache.dap, /board.info) are
 * preloaded. Every write to the selection file is an event, in call order. */
#define F_MAX      8
#define F_CAP      256
#define FD_BASE    100
#define EV_MAX     16
#define EV_LEN     96

typedef struct {
    char   path[48];
    char   data[F_CAP];
    size_t len;
    bool   used;
} dfile_t;

static dfile_t g_tfiles[F_MAX];
static struct { int file; size_t pos; bool open; } g_fds[F_MAX];

static char g_events[EV_MAX][EV_LEN];
static int  g_nev;

static void ev(const char *fmt, ...)
{
    if (g_nev >= EV_MAX) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_events[g_nev++], EV_LEN, fmt, ap);
    va_end(ap);
}

static dfile_t *file_find(const char *path)
{
    for (int i = 0; i < F_MAX; i++)
        if (g_tfiles[i].used && strcmp(g_tfiles[i].path, path) == 0) return &g_tfiles[i];
    return NULL;
}

static dfile_t *file_make(const char *path)
{
    dfile_t *f = file_find(path);
    if (f) return f;
    for (int i = 0; i < F_MAX; i++) {
        if (g_tfiles[i].used) continue;
        memset(&g_tfiles[i], 0, sizeof(g_tfiles[i]));
        g_tfiles[i].used = true;
        snprintf(g_tfiles[i].path, sizeof(g_tfiles[i].path), "%s", path);
        return &g_tfiles[i];
    }
    return NULL;
}

static void put_file(const char *path, const char *text)
{
    dfile_t *f = file_make(path);
    f->len = strlen(text);
    memcpy(f->data, text, f->len);
}

int lcd_open(const char *path, int flags, ...)
{
    dfile_t *f = file_find(path);
    if (!f && (flags & O_CREAT)) f = file_make(path);
    if (!f) return -1;
    if (flags & O_TRUNC) f->len = 0;
    for (int i = 0; i < F_MAX; i++) {
        if (g_fds[i].open) continue;
        g_fds[i].open = true;
        g_fds[i].file = (int)(f - g_tfiles);
        g_fds[i].pos  = 0;
        return FD_BASE + i;
    }
    return -1;
}

long lcd_read(int fd, void *buf, size_t n)
{
    int i = fd - FD_BASE;
    if (i < 0 || i >= F_MAX || !g_fds[i].open) return -1;
    dfile_t *f = &g_tfiles[g_fds[i].file];
    size_t left = f->len - g_fds[i].pos;
    if (n > left) n = left;
    memcpy(buf, f->data + g_fds[i].pos, n);
    g_fds[i].pos += n;
    return (long)n;
}

long lcd_write(int fd, const void *buf, size_t n)
{
    int i = fd - FD_BASE;
    if (i < 0 || i >= F_MAX || !g_fds[i].open) return -1;
    dfile_t *f = &g_tfiles[g_fds[i].file];
    if (n > F_CAP - f->len) n = F_CAP - f->len;
    memcpy(f->data + f->len, buf, n);
    f->len += n;
    ev("write:%s:%.*s", f->path, (int)n, (const char *)buf);
    return (long)n;
}

int lcd_close(int fd)
{
    int i = fd - FD_BASE;
    if (i < 0 || i >= F_MAX) return -1;
    g_fds[i].open = false;
    return 0;
}

/* The card and flash directories, and the manifest of every .dap in them. */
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
static bool              g_sd_present;      /* opendir("/sd") answers   */
static int               g_tag;             /* what a DIR* points at    */
static appmeta_t         g_meta;            /* the manifest every read returns */
static bool              g_meta_ok;

DIR *lcd_opendir(const char *path)
{
    if (strcmp(path, "/sd") == 0) return g_sd_present ? (DIR *)&g_tag : NULL;
    g_open_calls++;
    for (int i = 0; i < g_ndirs; i++) {
        if (strcmp(g_dirs[i].dir, path) == 0) {
            g_open = &g_dirs[i];
            g_next = 0;
            return (DIR *)&g_tag;
        }
    }
    return NULL;
}

struct dirent *lcd_readdir(DIR *d)
{
    static struct dirent e;
    (void)d;
    if (!g_open || !g_open->files[g_next]) return NULL;
    snprintf(e.d_name, sizeof(e.d_name), "%s", g_open->files[g_next++]);
    return &e;
}

int lcd_closedir(DIR *d)
{
    (void)d;
    g_open = NULL;
    return 0;
}

int lcd_appmeta_read(const char *path, appmeta_t *out)
{
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < g_napps; i++) {
        if (strcmp(g_apps[i].path, path) != 0) continue;
        out->has_display = g_apps[i].probe.has_display;
        out->launchable  = g_apps[i].probe.launchable;
        out->category    = g_apps[i].probe.category;
        snprintf(out->name, sizeof(out->name), "%s", g_apps[i].probe.name);
        snprintf(out->icon, sizeof(out->icon), "%s", g_apps[i].probe.icon);
        out->req_keyboard = g_apps[i].probe.kb_unmet;
        return 0;
    }
    if (!g_meta_ok) return -1;
    *out = g_meta;
    return 0;
}

/* The supervisor, the log and the exit. */
static int  g_chain_rc;
static int  g_launch_rc;
static bool g_iconcache_slot;
static int  g_launch_calls;
static int  g_chain_calls;
static jmp_buf g_exit_jmp;

int duneos_supervisor_chain(const char *path)
{
    g_chain_calls++;
    ev("chain:%s", path);
    return g_chain_rc;
}

int duneos_supervisor_launch(const char *path)
{
    g_launch_calls++;
    ev("launch:%s", path);
    return g_launch_rc;
}

int duneos_supervisor_list_slots(duneos_slot_info_t *out, int count)
{
    if (count < 2) return 0;
    memset(out, 0, sizeof(out[0]) * 2);
    snprintf(out[0].name, sizeof(out[0].name), "settings");
    out[0].active = true;
    snprintf(out[1].name, sizeof(out[1].name), "iconcache");
    out[1].active = g_iconcache_slot;
    return 2;
}

void duneos_exit(int code)
{
    ev("exit:%d", code);
    longjmp(g_exit_jmp, 1);
}

int dlog_on_sd;

void dlog(dlog_level_t level, const char *fmt, ...)
{
    (void)level; (void)fmt;
}

static void world_reset(void)
{
    memset(g_tfiles, 0, sizeof(g_tfiles));
    memset(g_fds, 0, sizeof(g_fds));
    g_nev = 0;
    g_dirs = NULL; g_ndirs = 0; g_open = NULL; g_apps = NULL; g_napps = 0;
    g_open_calls = 0;
    g_sd_present = true;
    g_meta_ok = false;
    memset(&g_meta, 0, sizeof(g_meta));
    g_chain_rc = 0; g_launch_rc = 0; g_iconcache_slot = false;
    g_launch_calls = 0; g_chain_calls = 0;
}

/* ---------------------------------------------------------- discovery (ASSETS-01) */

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


/* ========================================== the stub front, by index only ===== */

#define BOARD_INFO "board: test\npsram: 0\nheap: 40000\n"

static const mock_dir_t k_dirs[] = {
    { "/bin",     { "settings.dap", "g_shell.dap", NULL } },
    { "/sd/apps", { "snake.dap", NULL } },
};
static const mock_app_t k_apps[] = {
    { "/bin/settings.dap",  { .has_display = true, .launchable = true,
                              .category = APPMETA_CAT_SYSTEM, .name = "Settings" } },
    { "/bin/g_shell.dap",   { .has_display = true, .launchable = true,
                              .kb_unmet = true, .category = APPMETA_CAT_TOOLS,
                              .name = "g_shell", .icon = "terminal" } },
    { "/sd/apps/snake.dap", { .has_display = true, .launchable = true,
                              .category = APPMETA_CAT_GAMES, .name = "Snake" } },
};

static lc_catalog_t g_cat;

static input_topology_t topo_with(uint16_t flags)
{
    input_topology_t t;
    memset(&t, 0, sizeof(t));
    t.version = INPUT_TOPOLOGY_VERSION;
    t.flags   = flags;
    return t;
}

static void scan_world(void)
{
    world_reset();
    g_dirs = k_dirs; g_ndirs = N_ELEMS(k_dirs);
    g_apps = k_apps; g_napps = N_ELEMS(k_apps);
    put_file("/board.info", BOARD_INFO);
    memset(&g_cat, 0, sizeof(g_cat));
    input_topology_t t = topo_with(0);
    lc_scan(&g_cat, &t);
}

static int index_named(const char *name)
{
    for (int i = 0; i < g_cat.count; i++)
        if (strcmp(g_cat.names[i], name) == 0) return i;
    return -1;
}

static void test_core_scan_fills_the_catalogue(void)
{
    scan_world();
    CHECK_INT(g_cat.count, 3);
    CHECK_INT(g_cat.total_dap, 3);
    CHECK_INT(g_cat.meta_ok, 3);
    CHECK(!g_cat.capped);
    int g = index_named("g_shell");
    CHECK(g >= 0);
    CHECK_STR(g_cat.icons[g], "terminal");
    CHECK_INT(g_cat.kb_unmet, 1u << g);   /* only g_shell needs a keyboard this board lacks */

    char body[LC_PROMPT_LEN];
    lc_empty_body(&g_cat, body, sizeof(body));
    CHECK_STR(body, "sd+flash: 3 dap, 3 read, 3 gui");
}

static void test_core_launch_saves_the_selection_before_the_chain_then_exits(void)
{
    scan_world();
    int k = index_named("Snake");
    CHECK(k >= 0);

    char path[LM_PATH_LEN], want[LM_PATH_LEN];
    CHECK_INT(lc_launch_begin(&g_cat, k, path, sizeof(path)), 0);
    CHECK_INT(lm_app_path(g_cat.dirs[k], g_cat.files[k], want, sizeof(want)), 0);
    CHECK_STR(path, want);
    CHECK_STR(path, "/sd/apps/snake.dap");

    /* The front releases its display and input here; the core has not chained. */
    CHECK_INT(g_chain_calls, 0);
    CHECK_INT(g_nev, 1);
    CHECK_STR(g_events[0], "write:/tmp/.launcher_sel:Snake");

    if (setjmp(g_exit_jmp) == 0) lc_launch_commit(path);
    CHECK_INT(g_nev, 3);
    CHECK_STR(g_events[1], "chain:/sd/apps/snake.dap");
    CHECK_STR(g_events[2], "exit:0");
}

static void test_core_launch_refuses_an_index_outside_the_catalogue(void)
{
    scan_world();
    char path[LM_PATH_LEN];
    CHECK_INT(lc_launch_begin(&g_cat, -1, path, sizeof(path)), -EINVAL);
    CHECK_INT(lc_launch_begin(&g_cat, g_cat.count, path, sizeof(path)), -EINVAL);
    CHECK_INT(g_nev, 0);
    CHECK_INT(lc_launch_begin(&g_cat, 0, path, 5), -ENAMETOOLONG);
    CHECK_INT(g_nev, 0);
}

static void test_core_selection_returns_a_catalogue_index(void)
{
    scan_world();
    CHECK_INT(lc_sel_load(&g_cat), -1);          /* no file */

    int k = index_named("Settings");
    lc_sel_save(&g_cat, k);
    CHECK_INT(lc_sel_load(&g_cat), k);

    put_file("/tmp/.launcher_sel", "Removed");   /* a name no longer listed */
    CHECK_INT(lc_sel_load(&g_cat), -1);
    put_file("/tmp/.launcher_sel", "");
    CHECK_INT(lc_sel_load(&g_cat), -1);

    g_nev = 0;
    lc_sel_save(&g_cat, -1);                      /* nothing selected: nothing written */
    lc_sel_save(&g_cat, g_cat.count);
    CHECK_INT(g_nev, 0);
}

static void verdict_of(const char *board_info, const appmeta_t *meta, uint16_t topo_flags,
                       lc_verdict_t *v)
{
    scan_world();
    if (board_info) put_file("/board.info", board_info);
    g_meta = *meta;
    g_meta_ok = true;
    /* The manifest read answers the same for any path the scan did not list. */
    static const mock_app_t none[1];
    g_apps = none; g_napps = 0;
    input_topology_t t = topo_with(topo_flags);
    CHECK_INT(lc_verdict(&g_cat, index_named("Snake"), &t, v), 0);
}

static void test_core_verdict_carries_the_flag_and_the_prompt_text(void)
{
    lc_verdict_t v;
    appmeta_t m;

    memset(&m, 0, sizeof(m));
    snprintf(m.name, sizeof(m.name), "radar");
    m.req_psram = true;
    verdict_of(BOARD_INFO, &m, 0, &v);
    CHECK_INT(v.unmet, APPMETA_UNMET_PSRAM);
    CHECK_STR(v.body, "radar needs PSRAM");

    memset(&m, 0, sizeof(m));
    snprintf(m.name, sizeof(m.name), "waves");
    m.req_min_heap = 64u * 1024u;
    verdict_of(BOARD_INFO, &m, 0, &v);
    CHECK_INT(v.unmet, APPMETA_UNMET_HEAP);
    CHECK_STR(v.body, "waves needs 64 KiB heap");

    memset(&m, 0, sizeof(m));
    snprintf(m.name, sizeof(m.name), "g_shell");
    m.req_keyboard = true;
    verdict_of(BOARD_INFO, &m, 0, &v);
    CHECK_INT(v.unmet, APPMETA_UNMET_KEYBOARD);
    CHECK_STR(v.body, "g_shell needs a keyboard");

    verdict_of(BOARD_INFO, &m, INPUT_TOPO_KEYBOARD, &v);   /* a keyboard: nothing to ask */
    CHECK_INT(v.unmet, 0);
    CHECK_STR(v.body, "");

    memset(&m, 0, sizeof(m));
    verdict_of(BOARD_INFO, &m, 0, &v);                      /* no requires */
    CHECK_INT(v.unmet, 0);
}

static void test_core_verdict_treats_an_unreadable_manifest_as_launchable(void)
{
    scan_world();
    static const mock_app_t none[1];
    g_apps = none; g_napps = 0;
    g_meta_ok = false;
    lc_verdict_t v;
    input_topology_t t = topo_with(0);
    CHECK_INT(lc_verdict(&g_cat, index_named("Snake"), &t, &v), 0);
    CHECK_INT(v.unmet, 0);
    CHECK_INT(lc_verdict(&g_cat, 99, &t, &v), -EINVAL);
}

static lc_iconcache_t g_ic;

static void ic_world(void)
{
    world_reset();
    memset(&g_ic, 0, sizeof(g_ic));
    put_file("/bin/iconcache.dap", "");
}

static void test_core_iconcache_starts_once_per_theme(void)
{
    ic_world();
    lc_iconcache_miss(&g_ic, "dune");
    CHECK_INT(g_launch_calls, 1);
    CHECK(g_ic.busy);
    CHECK(g_ic.handoff == NULL);
    CHECK_STR(g_events[g_nev - 1], "launch:/bin/iconcache.dap");

    lc_iconcache_miss(&g_ic, "dune");              /* running: no second start */
    CHECK_INT(g_launch_calls, 1);

    g_ic.busy = false;                             /* it exited, a front returned home */
    lc_iconcache_miss(&g_ic, "dune");              /* same mark: not again */
    CHECK_INT(g_launch_calls, 1);

    lc_iconcache_miss(&g_ic, "nord");              /* another theme: once more */
    CHECK_INT(g_launch_calls, 2);
}

static void test_core_iconcache_needs_a_card(void)
{
    ic_world();
    g_sd_present = false;
    lc_iconcache_miss(&g_ic, "dune");
    CHECK_INT(g_launch_calls, 0);
    CHECK(!g_ic.busy);
    CHECK(g_ic.handoff == NULL);
}

static void test_core_iconcache_without_the_bin_starts_nothing(void)
{
    ic_world();
    memset(g_tfiles, 0, sizeof(g_tfiles));
    lc_iconcache_miss(&g_ic, "dune");
    CHECK_INT(g_launch_calls, 0);
    CHECK(!g_ic.busy);
}

static void test_core_iconcache_failed_launch_hands_off_once(void)
{
    ic_world();
    g_launch_rc = -ENOMEM;
    lc_iconcache_miss(&g_ic, "dune");
    CHECK(!g_ic.busy);
    CHECK_STR(g_ic.handoff, "/bin/iconcache.dap");

    CHECK_INT(lc_iconcache_handoff(&g_ic), 0);
    CHECK_STR(g_events[g_nev - 1], "chain:/bin/iconcache.dap");
    CHECK(g_ic.handoff == NULL);
    CHECK_INT(lc_iconcache_handoff(&g_ic), -ENOENT);   /* nothing pending */

    /* A refused handoff does not retry: the pending path is gone and the mark
     * keeps the next miss from starting it again. */
    ic_world();
    g_launch_rc = -ENOMEM;
    g_chain_rc = -EBUSY;
    lc_iconcache_miss(&g_ic, "dune");
    CHECK_INT(lc_iconcache_handoff(&g_ic), -EBUSY);
    CHECK(g_ic.handoff == NULL);
    int chains = g_chain_calls;
    lc_iconcache_miss(&g_ic, "dune");
    CHECK(g_ic.handoff == NULL);
    CHECK_INT(lc_iconcache_handoff(&g_ic), -ENOENT);
    CHECK_INT(g_chain_calls, chains);
}

static void test_core_iconcache_reports_the_exit_once(void)
{
    ic_world();
    CHECK(!lc_iconcache_finished(&g_ic));          /* never started */

    lc_iconcache_miss(&g_ic, "dune");
    g_iconcache_slot = true;
    CHECK(!lc_iconcache_finished(&g_ic));          /* still running */
    CHECK(!lc_iconcache_finished(&g_ic));
    g_iconcache_slot = false;
    CHECK(lc_iconcache_finished(&g_ic));           /* exited: once */
    CHECK(!lc_iconcache_finished(&g_ic));
    CHECK(!g_ic.busy);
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
    test_cat_icon_name();
    test_core_scan_fills_the_catalogue();
    test_core_launch_saves_the_selection_before_the_chain_then_exits();
    test_core_launch_refuses_an_index_outside_the_catalogue();
    test_core_selection_returns_a_catalogue_index();
    test_core_verdict_carries_the_flag_and_the_prompt_text();
    test_core_verdict_treats_an_unreadable_manifest_as_launchable();
    test_core_iconcache_starts_once_per_theme();
    test_core_iconcache_needs_a_card();
    test_core_iconcache_without_the_bin_starts_nothing();
    test_core_iconcache_failed_launch_hands_off_once();
    test_core_iconcache_reports_the_exit_once();
    return t_report("test_launcher_core");
}
