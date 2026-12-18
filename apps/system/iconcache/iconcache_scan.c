#include "iconcache_scan.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define SD_ROOT "/sd"

static const char *const k_scan_dirs[] = { "/bin", "/sd/bin", "/sd/apps" };

/* Indexed by appmeta_category_t (sdk/app/include/duneos/appmeta.h). */
static const char *const k_cat_icons[IC_CAT_COUNT] = {
    "", "cat_radio", "cat_nfc", "cat_wifi", "cat_tools", "cat_games",
    "cat_utilities", "cat_system",
};

const char *ic_category_icon(int category)
{
    return (category > 0 && category < IC_CAT_COUNT) ? k_cat_icons[category] : "";
}

int ic_image_path(char *out, int outsz, const char *root, const char *theme,
                  int size, const char *name)
{
    int n = snprintf(out, (size_t)outsz, "%s/share/icons/%s/%d/%s.dr", root, theme,
                     size, name);
    return (n > 0 && n < outsz) ? 0 : -ENAMETOOLONG;
}

static bool is_dap(const char *name)
{
    size_t n = strlen(name);
    if (n <= 4) return false;
    const char *ext = name + n - 4;
    static const char lower[] = ".dap";
    for (int i = 0; i < 4; i++) {
        char c = ext[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != lower[i]) return false;
    }
    return true;
}

static bool is_busy(int rc)
{
    return rc == -EBUSY || rc == -EIO;
}

/* One name at every size: renders each image the card lacks. */
static int fill(const char *theme, const int *sizes, int n_sizes, const ic_fs_t *fs,
                const ic_job_t *base, ic_result_t *res)
{
    char path[IC_PATH_LEN];

    for (int i = 0; i < n_sizes; i++) {
        ic_job_t job = *base;
        job.size = sizes[i];
        if (ic_image_path(path, sizeof(path), SD_ROOT, theme, job.size, job.name) != 0)
            continue;
        if (fs->exists(fs->ctx, path) ||
            (fs->in_pack && fs->in_pack(fs->ctx, theme, job.size, job.name)))
            continue;
        res->missing++;
        int rc = fs->render(fs->ctx, theme, &job);
        if (rc == 0) {
            res->rendered++;
            res->dirty |= (uint8_t)(1u << i);
        } else if (is_busy(rc)) {
            return rc;
        } else {
            res->failed++;
        }
    }
    return 0;
}

static int scan_dir(const char *theme, const int *sizes, int n_sizes,
                    const ic_fs_t *fs, const char *dir, ic_result_t *res)
{
    if (fs->open_dir(fs->ctx, dir) != 0) return 0;

    int rc = 0;
    const char *entry;
    while (rc == 0 && (entry = fs->next(fs->ctx)) != NULL) {
        char path[IC_PATH_LEN];
        ic_probe_t probe;

        if (!is_dap(entry)) continue;
        if (snprintf(path, sizeof(path), "%s/%s", dir, entry) >= (int)sizeof(path)) continue;
        if (fs->probe(fs->ctx, path, &probe) != 0) {
            res->unreadable++;
            continue;
        }
        res->seen++;
        if (!probe.has_svg || probe.icon[0] == '\0') continue;

        ic_job_t job = { .dap_path = path, .name = probe.icon,
                         .category = probe.category, .size = 0 };
        rc = fill(theme, sizes, n_sizes, fs, &job, res);
    }
    fs->close_dir(fs->ctx);
    return rc;
}

int ic_exit_code(int run_rc, const ic_result_t *res)
{
    return (run_rc != 0 || res->failed > 0 || res->unreadable > 0) ? 1 : 0;
}

int ic_run(const char *theme, const int *sizes, int n_sizes, const ic_fs_t *fs,
           ic_result_t *res)
{
    memset(res, 0, sizeof(*res));
    if (n_sizes > IC_MAX_SIZES) n_sizes = IC_MAX_SIZES;

    for (int cat = 1; cat < IC_CAT_COUNT; cat++) {
        ic_job_t job = { .dap_path = NULL, .name = ic_category_icon(cat),
                         .category = (uint8_t)cat, .size = 0 };
        int rc = fill(theme, sizes, n_sizes, fs, &job, res);
        if (rc != 0) return rc;
    }
    ic_job_t generic = { .dap_path = NULL, .name = "application", .category = 0, .size = 0 };
    int rc = fill(theme, sizes, n_sizes, fs, &generic, res);
    if (rc != 0) return rc;

    for (size_t d = 0; d < sizeof(k_scan_dirs) / sizeof(k_scan_dirs[0]); d++) {
        rc = scan_dir(theme, sizes, n_sizes, fs, k_scan_dirs[d], res);
        if (rc != 0) return rc;
    }
    return 0;
}
