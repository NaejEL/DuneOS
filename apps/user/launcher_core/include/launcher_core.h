#pragma once

/*
 * launcher_core — what every launcher front shares: the catalogue of installed
 * apps, the selection that survives a handoff, the requires verdict, the launch
 * and the iconcache trigger. It knows no display, no input event and no pixel size:
 * a front (the carousel in apps/user/launcher, or any other) compiles these files
 * into its own .dap, as the shells do with shell_core, and drives them by catalogue
 * index. Each front owns its screen state and its icon paths.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/appmeta.h"
#include "duneos/input_ioctl.h"

#define LM_MAX_APPS 32

#define LM_NAME_LEN 32
#define LM_FILE_LEN 32           /* a .dap file name this long or longer is not listed */
#define LM_PATH_LEN 48           /* "/sd/apps/" + a file name + NUL, with margin */

/* ----- grouping ------------------------------------------------------------
 * The model indexes the front's own app arrays and never copies them: the
 * CardPuter has no PSRAM and the launcher an 8 KiB pool. */

typedef struct {
    uint8_t n_apps;
    uint8_t n_cats;
    uint8_t order[LM_MAX_APPS];             /* app indices, grouped then sorted */
    uint8_t cat_id[APPMETA_CAT_COUNT];      /* appmeta_category_t of visible k  */
    uint8_t cat_start[APPMETA_CAT_COUNT + 1];
} lm_groups_t;

/* App names are a table of NUL-terminated rows `stride` bytes apart, name i at
 * names + i * stride. */

/* Group n apps (name i, cats[i]) into visible categories, in the fixed order
 * radio, nfc, wifi, tools, games, utilities, system, other, empty ones absent;
 * within one, by name case-insensitively, ties in scan order. A category id
 * outside appmeta_category_t counts as other. n is clamped to LM_MAX_APPS. */
void lm_build(lm_groups_t *m, const char *names, size_t stride, const uint8_t *cats,
              int n);

/* First position in order[] of visible category k, and its app count. */
int lm_cat_first(const lm_groups_t *m, int k);
int lm_cat_count(const lm_groups_t *m, int k);

/* Display label of an appmeta_category_t ("Games", "Other", ...). */
const char *lm_cat_label(int cat_id);

/* Icon-asset name for an appmeta_category_t: "cat_<slug>" (e.g. "cat_radio"),
 * where <slug> is the canonical category token, or NULL when the category has
 * no asset (OTHER and any out-of-range id → the generic `application` icon). A
 * front resolves it to a path at its own icon sizes. */
const char *lm_cat_icon_name(int cat_id);

/* ----- discovery ----------------------------------------------------------
 * Which apps are listed, over a directory listing and a manifest reader the
 * caller supplies, so the merge rules run on the host. */

/* What a front needs from one .dap's manifest. */
typedef struct {
    bool    has_display;
    bool    launchable;
    bool    kb_unmet;                /* needs a keyboard the board lacks */
    uint8_t category;                /* appmeta_category_t               */
    char    name[LM_NAME_LEN];       /* "" = fall back to the file name  */
    char    icon[LM_NAME_LEN];       /* "" = none                        */
} lm_probe_t;

typedef struct {
    void       *ctx;
    int         (*open_dir)(void *ctx, const char *dir);   /* 0, or <0 absent */
    const char *(*next)(void *ctx);                        /* file name; NULL at the end */
    void        (*close_dir)(void *ctx);
    int         (*probe)(void *ctx, const char *path, lm_probe_t *out); /* 0, or <0 unreadable */
} lm_fs_t;

/* Caller-owned result arrays, LM_MAX_APPS rows each. */
typedef struct {
    char     (*names)[LM_NAME_LEN];
    uint8_t   *dirs;         /* index of the scan directory (lm_app_path)     */
    char     (*files)[LM_FILE_LEN];  /* the .dap file name inside that directory */
    char     (*icons)[LM_NAME_LEN];
    uint8_t   *cats;
    uint32_t   kb_unmet;     /* bit i: app i needs a keyboard the board lacks */
    int        count;
    int        total_dap;    /* .dap files seen, before any filter            */
    int        meta_ok;      /* of those, manifests read                      */
    bool       capped;       /* LM_MAX_APPS reached, the list is truncated    */
} lm_scan_t;

/* Copy src into a name field of LM_NAME_LEN bytes, truncating, NUL-terminated. */
void lm_copy_name(char *dst, const char *src);

/* Full path of an app the scan listed, rebuilt from its directory index and
 * file name instead of kept per app: 0, or -ENAMETOOLONG / -EINVAL. */
int lm_app_path(uint8_t dir, const char *file, char *out, size_t cap);

/* Scan /bin, /sd/bin, /sd/apps in that order — the loader's — and keep the
 * launchable ones that declare a display, one per display name: the first copy
 * seen wins, so a flash app shadows an SD one of the same name. A directory
 * that will not open (no card) is skipped. Resets the counters first. */
void lm_scan(lm_scan_t *s, const lm_fs_t *fs);

/* ----- catalogue ---------------------------------------------------------- */

/* The installed apps a front shows: row i of each array describes catalogue
 * index i. A front keeps one, and every call below takes an index into it. */
typedef struct {
    char     names[LM_MAX_APPS][LM_NAME_LEN];   /* display name                  */
    uint8_t  dirs[LM_MAX_APPS];                 /* lm_app_path() directory index */
    char     files[LM_MAX_APPS][LM_FILE_LEN];   /* .dap file name in that directory */
    char     icons[LM_MAX_APPS][LM_NAME_LEN];   /* manifest icon name, or ""     */
    uint8_t  cats[LM_MAX_APPS];                 /* appmeta_category_t            */
    uint32_t kb_unmet;                          /* bit i: needs a keyboard the board lacks */
    int      count;
    int      total_dap;
    int      meta_ok;
    bool     capped;                            /* LM_MAX_APPS reached           */
} lc_catalog_t;

_Static_assert(LM_MAX_APPS <= 32, "kb_unmet holds one bit per listed app");

/* Scan the card and flash into cat. topo is the board's input topology, for the
 * keyboard flag of each app. */
void lc_scan(lc_catalog_t *cat, const input_topology_t *topo);

/* Body of the "nothing listed" message: how the scan classified what it saw. */
void lc_empty_body(const lc_catalog_t *cat, char *out, size_t cap);

/* ----- selection ----------------------------------------------------------
 * The highlighted app's name, in tmpfs, so a front reopens on it after the app
 * it launched exits (the navigation-stack handoff). */

void lc_sel_save(const lc_catalog_t *cat, int idx);

/* Catalogue index of the saved name, or -1: no file, or a name no longer listed. */
int lc_sel_load(const lc_catalog_t *cat);

/* ----- requires verdict ---------------------------------------------------- */

#define LC_PROMPT_LEN 64

typedef struct {
    unsigned unmet;                 /* APPMETA_UNMET_* bits; 0 = launch without asking */
    char     body[LC_PROMPT_LEN];   /* "<name> needs ...", for the front's prompt      */
} lc_verdict_t;

/* Does the board meet app idx's `requires`? 0 with *out filled, or -EINVAL for an
 * index outside the catalogue, or -ENAMETOOLONG when the path does not fit
 * (nothing may be launched; logged). An unreadable manifest is
 * not a refusal: out->unmet is 0. Warn, never hide: the front asks, then launches. */
int lc_verdict(const lc_catalog_t *cat, int idx, const input_topology_t *topo,
               lc_verdict_t *out);

/* ----- launch --------------------------------------------------------------
 * ADR 031. begin → the front releases its display and input → commit. */

/* Build app idx's path into path and save the selection: 0, -EINVAL for an index
 * outside the catalogue, or -ENAMETOOLONG. */
int lc_launch_begin(const lc_catalog_t *cat, int idx, char *path, size_t cap);

/* Register path as our successor and exit; the supervisor relaunches us when it
 * exits. Does not return. */
void lc_launch_commit(const char *path) __attribute__((noreturn));

/* ----- iconcache ---------------------------------------------------------- */

typedef struct {
    bool        busy;       /* started in the background and not yet seen to exit */
    const char *handoff;    /* the background start failed: hand the device over  */
} lc_iconcache_t;

/* A front drew a generic icon where an image was expected. Starts iconcache once
 * per boot and theme, and not at all without a card. */
void lc_iconcache_miss(lc_iconcache_t *ic, const char *theme);

/* True once, when a running iconcache has exited: the front repaints. */
bool lc_iconcache_finished(lc_iconcache_t *ic);

/* Hand the device to iconcache when its background start failed: 0 when the
 * supervisor accepted (the front saves its selection, releases its display and
 * input, then exits and the supervisor takes over), -ENOENT with nothing
 * pending, or the refusal. */
int lc_iconcache_handoff(lc_iconcache_t *ic);
