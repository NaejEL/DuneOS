#pragma once

/*
 * iconcache_scan — the pure half of the iconcache bin (ICONS-02): which images
 * of the SD icon cache are missing, over a directory listing, a manifest reader
 * and a renderer the caller supplies, so the rules run on the host with a fake
 * filesystem (tests/host/test_iconcache_scan.c).
 *
 * An image is /sd/share/icons/<theme>/<size>/<name>.dr, or an entry of the
 * icons.pack of that directory (iconcache_pack.h). A name is an app's
 * manifest `icon`, a category icon (cat_<slug>) or the generic `application`.
 * The scan asks for one missing image at a time and never keeps more than that.
 */

#include <stdbool.h>
#include <stdint.h>

#define IC_NAME_LEN   32
#define IC_PATH_LEN   288
#define IC_MAX_SIZES  4

/* What the scan needs from one .dap's manifest. */
typedef struct {
    char    icon[IC_NAME_LEN];   /* manifest `icon`, "" = none */
    uint8_t category;            /* appmeta_category_t         */
    bool    has_svg;             /* the manifest carries icon_svg */
} ic_probe_t;

/* One image to render. `dap_path` is the manifest to take the SVG from, or NULL
 * for a built-in source (a category icon, `application`) named by `name`. */
typedef struct {
    const char *dap_path;
    const char *name;
    uint8_t     category;
    int         size;
} ic_job_t;

typedef struct {
    void       *ctx;
    int         (*open_dir)(void *ctx, const char *dir);          /* 0, or <0 absent  */
    const char *(*next)(void *ctx);                               /* NULL at the end  */
    void        (*close_dir)(void *ctx);
    int         (*probe)(void *ctx, const char *path, ic_probe_t *out);   /* 0, or <0  */
    bool        (*exists)(void *ctx, const char *path);
    /* 0 on success, -EBUSY/-EIO when the card is not ours (the run stops),
     * any other negative errno for this image only (it is skipped). */
    int         (*render)(void *ctx, const char *theme, const ic_job_t *job);
    /* Optional: the image is in a valid icon pack of that theme and size, so it
     * is not missing. */
    bool        (*in_pack)(void *ctx, const char *theme, int size, const char *name);
} ic_fs_t;

typedef struct {
    int seen;        /* .dap files whose manifest was read             */
    int missing;     /* images found missing                          */
    int rendered;
    int failed;
    int unreadable;  /* .dap files whose manifest could not be read    */
    uint8_t dirty;   /* bit i: an image was rendered at sizes[i], its pack is stale */
} ic_result_t;

#define IC_CAT_COUNT 8

/* The built-in icon names, indexed by appmeta_category_t; "" for OTHER. */
const char *ic_category_icon(int category);

/* Where an image lives: <root>/share/icons/<theme>/<size>/<name>.dr. */
int ic_image_path(char *out, int outsz, const char *root, const char *theme,
                  int size, const char *name);

/*
 * Render every image of `theme` at `sizes` that the card lacks, for the built-in
 * names first and then for the apps found in /bin, /sd/bin and /sd/apps. Returns
 * 0, or -EBUSY / -EIO the moment the renderer reports the card is not ours —
 * nothing is retried and nothing further is written.
 */
int ic_run(const char *theme, const int *sizes, int n_sizes, const ic_fs_t *fs,
           ic_result_t *res);

/* The process exit code: non-zero when the run stopped early or left an image
 * failed or an app unreadable, so a caller can tell "0 rendered" from "done". */
int ic_exit_code(int run_rc, const ic_result_t *res);
