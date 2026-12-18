/*
 * iconcache — renders the icons the SD card lacks (ICONS-02), then exits and
 * frees its RAM.
 *
 * The launcher starts it in the background on a miss: an app added after dbt
 * built the cache, a theme dbt did not render. It walks /bin, /sd/bin and
 * /sd/apps, and for each manifest `icon` and each displayed size renders
 * /sd/share/icons/<theme>/<size>/<name>.dr with the very code dbt runs on the
 * host (tools/iconproto), one image at a time, into a temp file renamed over the
 * final one, then folds each size's images into its icons.pack (iconcache_pack.h). The sizes are the directories flash keeps `application.dr` under;
 * the theme is the active one (ui_icon_theme()).
 *
 * It stops at the first EBUSY or EIO: while the USB host owns the card, or the
 * card misbehaves, nothing is written and nothing is retried.
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "duneos/appmeta.h"
#include "duneos/dlog.h"
#include "duneos/icon_pack.h"
#include "duneos/ui_themes.h"

#include "../../../tools/iconproto/icon_data.h"
#include "../../../tools/iconproto/icon_dr.h"
#include "../../../tools/iconproto/icon_render.h"

#include "iconcache_pack.h"
#include "iconcache_scan.h"

extern void duneos_exit(int code);

#define ICON_PATH_APPLICATION \
    "M19,4C20.11,4 21,4.9 21,6V18A2,2 0 0,1 19,20H5C3.89,20 3,19.1 3,18V6A2,2 0 0,1 5,4H19M19,18V8H5V18H19Z"

static const char k_application_svg[] = ICON_SVG_OPEN ICON_PATH_APPLICATION ICON_SVG_CLOSE;

#define SD_ICONS     "/sd/share/icons"
#define FLASH_THEME  "/share/icons/" UI_THEME_DEFAULT
#define CAT_PREFIX   "cat_"

typedef struct {
    uint8_t  *arena;
    uint16_t *pixels;
    uint8_t  *alpha;
    char     *svg;
} work_t;

static DIR *s_dir;

static int fs_open_dir(void *ctx, const char *dir)
{
    (void)ctx;
    s_dir = opendir(dir);
    return s_dir ? 0 : -1;
}

static const char *fs_next(void *ctx)
{
    (void)ctx;
    struct dirent *e = readdir(s_dir);
    return e ? e->d_name : NULL;
}

static void fs_close_dir(void *ctx)
{
    (void)ctx;
    closedir(s_dir);
    s_dir = NULL;
}

static bool fs_exists(void *ctx, const char *path)
{
    (void)ctx;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    close(fd);
    return true;
}

static bool fs_in_pack(void *ctx, const char *theme, int size, const char *name)
{
    char ref[IC_PATH_LEN];
    (void)ctx;
    snprintf(ref, sizeof(ref), SD_ICONS "/%s/%d/" ICON_PACK_FILE "#%s", theme, size, name);
    return icon_pack_has(ref);
}

static int fs_probe(void *ctx, const char *path, ic_probe_t *out)
{
    appmeta_t meta;
    (void)ctx;
    if (appmeta_read(path, &meta) != 0) {
        DLOGW("%s: manifest unreadable", path);
        return -1;
    }
    memset(out, 0, sizeof(*out));
    strncpy(out->icon, meta.icon, sizeof(out->icon) - 1);
    out->category = meta.category;
    out->has_svg  = appmeta_read_icon_svg(path, NULL, 0) > 0;
    return 0;
}

static int mkdir_ok(const char *path)
{
    if (mkdir(path, 0755) == 0 || errno == EEXIST) return 0;
    return -errno;
}

static int make_dirs(const char *theme, int size)
{
    char path[IC_PATH_LEN];
    int rc;

    if ((rc = mkdir_ok("/sd/share")) != 0) return rc;
    if ((rc = mkdir_ok(SD_ICONS)) != 0) return rc;
    snprintf(path, sizeof(path), SD_ICONS "/%s", theme);
    if ((rc = mkdir_ok(path)) != 0) return rc;
    snprintf(path, sizeof(path), SD_ICONS "/%s/%d", theme, size);
    return mkdir_ok(path);
}

static int write_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        if (n <= 0) return errno ? -errno : -EIO;
        p   += n;
        len -= (size_t)n;
    }
    return 0;
}

/* The header, then each row (its pixels and its alpha bytes) a row at a time: no
 * second copy of the image. */
static int write_image(const char *tmp, const uint16_t *px, const uint8_t *alpha,
                       int size)
{
    uint8_t head[ICON_DR_HEADER_SIZE];
    uint8_t row[ICON_MAX_SIZE * 2 + ICON_ALPHA_STRIDE(ICON_MAX_SIZE)];
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int rc;

    if (fd < 0) return -errno;
    icon_dr_header_fmt(head, size, size, ICON_DR_FMT_RGB565_A4);
    rc = write_all(fd, head, sizeof(head));
    for (int y = 0; rc == 0 && y < size; y++) {
        icon_dr_row_a4(row, px + y * size, alpha + y * ICON_ALPHA_STRIDE(size), size);
        rc = write_all(fd, row, icon_dr_row_bytes_a4(size));
    }
    if (close(fd) != 0 && rc == 0) rc = -EIO;
    return rc;
}

static const char *builtin_svg(const char *name)
{
    if (strcmp(name, "application") == 0) return k_application_svg;
    if (strncmp(name, CAT_PREFIX, strlen(CAT_PREFIX)) != 0) return NULL;
    for (int i = 0; i < ICON_DATA_COUNT; i++)
        if (strcmp(k_icons[i].name, name + strlen(CAT_PREFIX)) == 0) return k_icons[i].svg;
    return NULL;
}

static int render_one(work_t *w, const char *theme, const ic_job_t *job)
{
    ui_theme_def_t def;
    const char *svg;
    char path[IC_PATH_LEN], tmp[IC_PATH_LEN];
    icon_palette_t pal;
    icon_svg_diag_t diag;
    NSVGarena arena;
    int rc;

    if (ui_theme_def_find(theme, &def) != 0 || job->category >= UI_THEME_CATEGORIES)
        return -EINVAL;

    if (job->dap_path) {
        if (appmeta_read_icon_svg(job->dap_path, w->svg, ICON_SVG_MAX_BYTES + 1) <= 0)
            return -ENOENT;
        svg = w->svg;
    } else {
        svg = builtin_svg(job->name);
        if (!svg) return -ENOENT;
    }

    pal.bg = def.bg; pal.tile = def.panel; pal.fg = def.fg; pal.accent = def.accent;
    pal.border = def.cat[job->category]; pal.cat = def.cat[job->category];
    nsvgArenaInit(&arena, w->arena, ICON_ARENA_BYTES);
    memset(&diag, 0, sizeof(diag));
    if (icon_render_alpha(svg, job->size, &pal, w->pixels, w->alpha, &arena, &diag) != 0) {
        DLOGW("%s: not renderable (%s)", job->name, diag.element);
        return -EINVAL;
    }

    if ((rc = make_dirs(theme, job->size)) != 0) return rc;
    if (ic_image_path(path, sizeof(path), "/sd", theme, job->size, job->name) != 0)
        return -ENAMETOOLONG;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    rc = write_image(tmp, w->pixels, w->alpha, job->size);
    if (rc == 0 && rename(tmp, path) != 0) rc = -errno;
    if (rc != 0) unlink(tmp);
    return rc;
}

static int fs_render(void *ctx, const char *theme, const ic_job_t *job)
{
    int rc = render_one(ctx, theme, job);
    if (rc != 0) DLOGW("%s at %d px: error %d", job->name, job->size, -rc);
    return rc;
}

/* The sizes flash holds the generic icon at: the board's displayed sizes. */
static int board_sizes(int *sizes)
{
    int n = 0;
    DIR *d = opendir(FLASH_THEME);
    struct dirent *e;

    if (!d) return 0;
    while (n < IC_MAX_SIZES && (e = readdir(d)) != NULL) {
        int v = atoi(e->d_name);
        if (v >= ICON_MIN_SIZE && v <= ICON_MAX_SIZE) sizes[n++] = v;
    }
    closedir(d);
    return n;
}

void app_main(void)
{
    int sizes[IC_MAX_SIZES];
    ic_result_t res;
    work_t w;
    int n, rc;
    int max_size = ICON_MIN_SIZE;
    DIR *sd;

    dlog_open("iconcache");

    n = board_sizes(sizes);
    if (n == 0) { DLOGW("no icon sizes under %s", FLASH_THEME); duneos_exit(0); }

    sd = opendir("/sd");
    if (!sd) {
        DLOGI("no SD card (%d): nothing to do", errno);
        duneos_exit(0);
    }
    closedir(sd);

    for (int i = 0; i < n; i++)
        if (sizes[i] > max_size) max_size = sizes[i];

    w.arena  = malloc(ICON_ARENA_BYTES);
    w.pixels = malloc((size_t)max_size * (size_t)max_size * sizeof(uint16_t));
    w.alpha  = malloc((size_t)ICON_ALPHA_STRIDE(max_size) * (size_t)max_size);
    w.svg    = malloc(ICON_SVG_MAX_BYTES + 1);
    if (!w.arena || !w.pixels || !w.alpha || !w.svg) {
        DLOGE("out of memory: arena %d B, pixels %d x %d, alpha %d B, svg %d B",
              ICON_ARENA_BYTES, max_size, max_size,
              ICON_ALPHA_STRIDE(max_size) * max_size, ICON_SVG_MAX_BYTES + 1);
        duneos_exit(1);
    }

    for (int i = 0; i < n; i++) {
        char dir[IC_PATH_LEN];
        snprintf(dir, sizeof(dir), SD_ICONS "/%s/%d", ui_icon_theme(), sizes[i]);
        icp_recover(dir, sizes[i]);
    }
    {
        ic_fs_t fs = {
            .ctx = &w, .open_dir = fs_open_dir, .next = fs_next, .close_dir = fs_close_dir,
            .probe = fs_probe, .exists = fs_exists, .render = fs_render,
            .in_pack = fs_in_pack,
        };
        rc = ic_run(ui_icon_theme(), sizes, n, &fs, &res);
    }
    DLOGI("theme %s: %d app(s), %d missing, %d rendered, %d failed, %d unreadable%s",
          ui_icon_theme(), res.seen, res.missing, res.rendered, res.failed,
          res.unreadable, rc ? " (card busy, stopped)" : "");

    free(w.arena);
    free(w.pixels);
    free(w.alpha);
    free(w.svg);
    icon_pack_end();
    for (int i = 0; i < n && rc == 0; i++) {
        char dir[IC_PATH_LEN];
        if (!(res.dirty & (1u << i))) continue;
        snprintf(dir, sizeof(dir), SD_ICONS "/%s/%d", ui_icon_theme(), sizes[i]);
        rc = icp_rebuild(dir, sizes[i], NULL);
        if (rc != 0) DLOGW("%s: pack not written (%d)", dir, -rc);
    }
    duneos_exit(ic_exit_code(rc, &res));
}
