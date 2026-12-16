/*
 * apps/system/iconcache/iconcache_scan.c — which images of the SD icon cache are
 * missing and in what order they are rendered (ICONS-02), compiled from the
 * SHIPPED source over a fake filesystem: three directories of fake .dap files,
 * a set of present images, a renderer that records its jobs.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "iconcache_scan.h"
#include "tassert.h"

#define MAX_FILES 16
#define MAX_JOBS  64

typedef struct {
    const char *dir;
    const char *name;
    ic_probe_t  probe;
    int         probe_rc;
} fake_file_t;

static fake_file_t g_files[MAX_FILES];
static int         g_n_files;
static const char *g_absent_dir;

static char g_present[MAX_JOBS][IC_PATH_LEN];
static int  g_n_present;

static struct { char name[IC_NAME_LEN]; int size; int cat; char dap[IC_PATH_LEN]; } g_jobs[MAX_JOBS];
static int g_n_jobs;
static int g_render_rc;
static int g_fail_after = -1;

static const char *g_open_dir;
static int         g_cursor;

static void reset(void)
{
    memset(g_files, 0, sizeof(g_files));
    g_n_files = g_n_present = g_n_jobs = 0;
    g_absent_dir = NULL;
    g_render_rc = 0;
    g_fail_after = -1;
}

static void add_file(const char *dir, const char *name, const char *icon, int cat,
                     bool has_svg)
{
    fake_file_t *f = &g_files[g_n_files++];
    f->dir = dir;
    f->name = name;
    snprintf(f->probe.icon, sizeof(f->probe.icon), "%s", icon);
    f->probe.category = (uint8_t)cat;
    f->probe.has_svg = has_svg;
}

static void set_present(const char *theme, int size, const char *name)
{
    ic_image_path(g_present[g_n_present++], IC_PATH_LEN, "/sd", theme, size, name);
}

static int fk_open_dir(void *ctx, const char *dir)
{
    (void)ctx;
    if (g_absent_dir && strcmp(dir, g_absent_dir) == 0) return -1;
    g_open_dir = dir;
    g_cursor = 0;
    return 0;
}

static const char *fk_next(void *ctx)
{
    (void)ctx;
    while (g_cursor < g_n_files) {
        const fake_file_t *f = &g_files[g_cursor++];
        if (strcmp(f->dir, g_open_dir) == 0) return f->name;
    }
    return NULL;
}

static void fk_close_dir(void *ctx) { (void)ctx; }

static int fk_probe(void *ctx, const char *path, ic_probe_t *out)
{
    (void)ctx;
    for (int i = 0; i < g_n_files; i++) {
        char full[IC_PATH_LEN];
        snprintf(full, sizeof(full), "%s/%s", g_files[i].dir, g_files[i].name);
        if (strcmp(full, path) == 0) {
            if (g_files[i].probe_rc) return g_files[i].probe_rc;
            *out = g_files[i].probe;
            return 0;
        }
    }
    return -1;
}

static bool fk_exists(void *ctx, const char *path)
{
    (void)ctx;
    for (int i = 0; i < g_n_present; i++)
        if (strcmp(g_present[i], path) == 0) return true;
    return false;
}

static int fk_render(void *ctx, const char *theme, const ic_job_t *job)
{
    (void)ctx;
    if (g_fail_after >= 0 && g_n_jobs >= g_fail_after) return g_render_rc;
    snprintf(g_jobs[g_n_jobs].name, IC_NAME_LEN, "%s", job->name);
    g_jobs[g_n_jobs].size = job->size;
    g_jobs[g_n_jobs].cat = job->category;
    snprintf(g_jobs[g_n_jobs].dap, IC_PATH_LEN, "%s", job->dap_path ? job->dap_path : "");
    g_n_jobs++;
    set_present(theme, job->size, job->name);
    return 0;
}

static const ic_fs_t k_fs = {
    .ctx = NULL, .open_dir = fk_open_dir, .next = fk_next, .close_dir = fk_close_dir,
    .probe = fk_probe, .exists = fk_exists, .render = fk_render,
};

static const int k_sizes[3] = { 64, 40, 32 };

static int run(ic_result_t *res)
{
    return ic_run("dune", k_sizes, 3, &k_fs, res);
}

static int count_jobs(const char *name)
{
    int n = 0;
    for (int i = 0; i < g_n_jobs; i++)
        if (strcmp(g_jobs[i].name, name) == 0) n++;
    return n;
}

static void test_image_path(void)
{
    char out[IC_PATH_LEN];
    CHECK_INT(ic_image_path(out, sizeof(out), "/sd", "nord-dark", 40, "snake"), 0);
    CHECK_STR(out, "/sd/share/icons/nord-dark/40/snake.dr");
    CHECK(ic_image_path(out, 16, "/sd", "nord-dark", 40, "snake") != 0);
}

static void test_empty_card_renders_builtins_and_apps(void)
{
    ic_result_t res;
    reset();
    add_file("/bin", "launcher.dap", "", 0, false);
    add_file("/sd/apps", "snake.dap", "snake", 5, true);
    add_file("/sd/apps", "readme.txt", "x", 0, true);

    CHECK_INT(run(&res), 0);
    /* 7 categories + application + snake, three sizes each. */
    CHECK_INT(g_n_jobs, 27);
    CHECK_INT(res.rendered, 27);
    CHECK_INT(res.missing, 27);
    CHECK_INT(res.seen, 2);
    CHECK_INT(count_jobs("snake"), 3);
    CHECK_INT(count_jobs("application"), 3);
    CHECK_INT(count_jobs("cat_games"), 3);
    CHECK_INT(count_jobs(""), 0);
    CHECK_INT(count_jobs("x"), 0);
    CHECK_STR(g_jobs[0].name, "cat_radio");
    CHECK_INT(g_jobs[0].size, 64);
    CHECK_INT(g_jobs[1].size, 40);
    CHECK_INT(g_jobs[2].size, 32);
    CHECK_STR(g_jobs[24].name, "snake");
    CHECK_STR(g_jobs[24].dap, "/sd/apps/snake.dap");
    CHECK_INT(g_jobs[24].cat, 5);
}

static void fill_builtins(void)
{
    for (int c = 1; c < IC_CAT_COUNT; c++)
        for (int s = 0; s < 3; s++) set_present("dune", k_sizes[s], ic_category_icon(c));
    for (int s = 0; s < 3; s++) set_present("dune", k_sizes[s], "application");
}

static void test_a_complete_cache_renders_nothing(void)
{
    ic_result_t res;
    reset();
    fill_builtins();
    add_file("/sd/apps", "snake.dap", "snake", 5, true);
    for (int s = 0; s < 3; s++) set_present("dune", k_sizes[s], "snake");

    CHECK_INT(run(&res), 0);
    CHECK_INT(g_n_jobs, 0);
    CHECK_INT(res.missing, 0);
    CHECK_INT(res.seen, 1);
}

static void test_only_the_missing_size_is_rendered(void)
{
    ic_result_t res;
    reset();
    fill_builtins();
    add_file("/sd/apps", "snake.dap", "snake", 5, true);
    set_present("dune", 64, "snake");
    set_present("dune", 32, "snake");

    CHECK_INT(run(&res), 0);
    CHECK_INT(g_n_jobs, 1);
    CHECK_STR(g_jobs[0].name, "snake");
    CHECK_INT(g_jobs[0].size, 40);
}

static void test_another_theme_is_a_miss(void)
{
    ic_result_t res;
    reset();
    fill_builtins();
    CHECK_INT(ic_run("nord-dark", k_sizes, 3, &k_fs, &res), 0);
    CHECK_INT(res.missing, 24);
}

static void test_apps_without_icon_or_svg_are_left_alone(void)
{
    ic_result_t res;
    reset();
    fill_builtins();
    add_file("/bin", "a.dap", "", 0, true);
    add_file("/bin", "b.dap", "bee", 0, false);
    add_file("/bin", "c.dap", "cee", 0, true);
    g_files[2].probe_rc = -1;

    CHECK_INT(run(&res), 0);
    CHECK_INT(g_n_jobs, 0);
    CHECK_INT(res.seen, 2);
}

static void test_an_unreadable_manifest_is_counted_and_the_scan_goes_on(void)
{
    ic_result_t res;
    reset();
    fill_builtins();
    add_file("/bin", "bad.dap", "bad", 1, true);
    add_file("/bin", "good.dap", "good", 2, true);
    g_files[0].probe_rc = -1;

    CHECK_INT(run(&res), 0);
    CHECK_INT(res.unreadable, 1);
    CHECK_INT(res.seen, 1);
    CHECK_INT(count_jobs("good"), 3);
    CHECK_INT(count_jobs("bad"), 0);
}

static void test_the_exit_decision(void)
{
    ic_result_t res;

    reset();
    fill_builtins();
    CHECK_INT(run(&res), 0);
    CHECK_INT(res.missing, 0);
    CHECK_INT(ic_exit_code(0, &res), 0);

    reset();
    CHECK_INT(run(&res), 0);
    CHECK(res.rendered > 0);
    CHECK_INT(ic_exit_code(0, &res), 0);

    reset();
    fill_builtins();
    add_file("/sd/apps", "snake.dap", "snake", 5, true);
    g_render_rc = -ENOENT;
    g_fail_after = 0;
    CHECK_INT(run(&res), 0);
    CHECK(res.failed > 0);
    CHECK_INT(ic_exit_code(0, &res), 1);

    reset();
    fill_builtins();
    add_file("/bin", "bad.dap", "bad", 1, true);
    g_files[0].probe_rc = -1;
    CHECK_INT(run(&res), 0);
    CHECK_INT(ic_exit_code(0, &res), 1);

    CHECK_INT(ic_exit_code(-EBUSY, &res), 1);
}

static void test_directories_are_scanned_in_the_loaders_order(void)
{
    ic_result_t res;
    reset();
    fill_builtins();
    add_file("/sd/apps", "c.dap", "cee", 1, true);
    add_file("/sd/bin", "b.dap", "bee", 2, true);
    add_file("/bin", "a.dap", "ay", 3, true);

    CHECK_INT(run(&res), 0);
    CHECK_INT(g_n_jobs, 9);
    CHECK_STR(g_jobs[0].name, "ay");
    CHECK_STR(g_jobs[3].name, "bee");
    CHECK_STR(g_jobs[6].name, "cee");
}

static void test_a_missing_directory_and_a_shared_name(void)
{
    ic_result_t res;
    reset();
    fill_builtins();
    g_absent_dir = "/sd/bin";
    add_file("/bin", "snake.dap", "snake", 5, true);
    add_file("/sd/apps", "snake.dap", "snake", 5, true);

    CHECK_INT(run(&res), 0);
    CHECK_INT(g_n_jobs, 3);        /* the SD copy finds the flash copy's images */
    CHECK_INT(res.seen, 2);
}

static void test_a_fat_uppercase_extension_is_scanned(void)
{
    ic_result_t res;
    reset();
    fill_builtins();
    add_file("/sd/apps", "FOO.DAP", "foo", 5, true);
    add_file("/sd/apps", "notes.txt", "txt", 5, true);

    CHECK_INT(run(&res), 0);
    CHECK_INT(res.seen, 1);
    CHECK_INT(g_n_jobs, 3);
}

static void test_a_card_the_host_owns_stops_the_run(void)
{
    ic_result_t res;
    reset();
    add_file("/sd/apps", "snake.dap", "snake", 5, true);
    g_render_rc = -EBUSY;
    g_fail_after = 0;

    CHECK_INT(run(&res), -EBUSY);
    CHECK_INT(g_n_jobs, 0);
    CHECK_INT(res.rendered, 0);
    CHECK_INT(res.seen, 0);        /* it never reached the apps */

    reset();
    g_render_rc = -EIO;
    g_fail_after = 5;
    CHECK_INT(run(&res), -EIO);
    CHECK_INT(g_n_jobs, 5);
    CHECK_INT(res.rendered, 5);
}

static void test_a_failing_image_is_skipped_not_fatal(void)
{
    ic_result_t res;
    reset();
    fill_builtins();
    add_file("/sd/apps", "snake.dap", "snake", 5, true);
    g_render_rc = -ENOENT;
    g_fail_after = 0;

    CHECK_INT(run(&res), 0);
    CHECK_INT(res.failed, 3);
    CHECK_INT(res.rendered, 0);
}

int main(void)
{
    test_image_path();
    test_empty_card_renders_builtins_and_apps();
    test_a_complete_cache_renders_nothing();
    test_only_the_missing_size_is_rendered();
    test_another_theme_is_a_miss();
    test_apps_without_icon_or_svg_are_left_alone();
    test_an_unreadable_manifest_is_counted_and_the_scan_goes_on();
    test_the_exit_decision();
    test_directories_are_scanned_in_the_loaders_order();
    test_a_missing_directory_and_a_shared_name();
    test_a_fat_uppercase_extension_is_scanned();
    test_a_card_the_host_owns_stops_the_run();
    test_a_failing_image_is_skipped_not_fatal();
    return t_report("test_iconcache_scan");
}
