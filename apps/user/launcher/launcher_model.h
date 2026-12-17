#pragma once

/*
 * launcher_model — the pure half of the launcher (LAUNCH-01 categories): the
 * apps grouped by manifest category, and the category screen / app carousel
 * state driven by intents. No fd, no gfx, no libdune, so tests/host compiles it
 * with the host CC (test_launcher_model).
 *
 * The model indexes the launcher's own app arrays and never copies them: the
 * CardPuter has no PSRAM and the launcher an 8 KiB pool.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/appmeta.h"
#include "duneos/input_ioctl.h"

#define LM_MAX_APPS 32

enum { LM_SCREEN_CATS = 0, LM_SCREEN_APPS };

typedef enum {
    LM_NONE = 0,   /* intent ignored                                   */
    LM_MOVED,      /* focus changed on the current screen — redraw     */
    LM_SCREEN,     /* switched between the category screen and a carousel */
    LM_LAUNCH,     /* VALIDATE on an app: lm_selected_app() is the one */
} lm_event_t;

typedef struct {
    uint8_t n_apps;
    uint8_t n_cats;
    uint8_t order[LM_MAX_APPS];             /* app indices, grouped then sorted */
    uint8_t cat_id[APPMETA_CAT_COUNT];      /* appmeta_category_t of visible k  */
    uint8_t cat_start[APPMETA_CAT_COUNT + 1];
    uint8_t screen;                         /* LM_SCREEN_*                      */
    uint8_t cat;                            /* focused visible category         */
    uint8_t app;                            /* focused app within that category */
} lm_t;

/* App names are a table of NUL-terminated rows `stride` bytes apart, name i at
 * names + i * stride: the launcher's s_names as it is, so the carousel's label
 * pointers can be laid out in screen order without a second table by app. */

/* Group n apps (name i, cats[i]) into visible categories, in the fixed order
 * radio, nfc, wifi, tools, games, utilities, system, other, empty ones absent;
 * within one, by name case-insensitively, ties in scan order. A category id
 * outside appmeta_category_t counts as other. n is clamped to LM_MAX_APPS.
 * Leaves the category screen focused on the first category. */
void lm_build(lm_t *m, const char *names, size_t stride, const uint8_t *cats,
              int n);

lm_event_t lm_intent(lm_t *m, const duneos_intent_t *it);

/* Where intents come from, so the drain below runs on the host. */
typedef struct {
    void *ctx;
    /* Up to `cap` intents into `it` without blocking: the count read, 0 when
     * nothing is queued, <0 when the input is dead. */
    int (*read)(void *ctx, duneos_intent_t *it, int cap);
} lm_input_t;

/* A fast spin queues far more detents than one frame can show, and a frame costs
 * hundreds of ms on the T-Embed (TEMBED-UI-01). The drain reads at most this many
 * batches per call, so a knob that never stops cannot keep the screen from ever
 * repainting. */
#define LM_DRAIN_MAX_READS 16

typedef struct {
    bool moved;      /* focus or screen changed: one redraw covers all of it    */
    bool launch;     /* stopped at a VALIDATE on an app: lm_selected_app()      */
    int  intents;    /* intents applied                                          */
    int  reads;      /* batches taken from the input                             */
} lm_drain_t;

/* Apply every queued intent in order and report once. Stops at the first
 * LM_LAUNCH: what is still queued behind it stays in the input. */
void lm_drain(lm_t *m, const lm_input_t *in, lm_drain_t *out);

/* Reopen on the app called `name` (the selection file, ADR 031): its carousel
 * with it focused. An unknown or NULL name opens the category screen on the
 * first category. */
void lm_restore(lm_t *m, const char *names, size_t stride, const char *name);

/* Index into the caller's arrays of the focused app; -1 when none. */
int lm_selected_app(const lm_t *m);

/* First position in order[] of visible category k, and its app count. */
int lm_cat_first(const lm_t *m, int k);
int lm_cat_count(const lm_t *m, int k);

/* Display label of an appmeta_category_t ("Games", "Other", ...). */
const char *lm_cat_label(int cat_id);

/* Icon-asset name for an appmeta_category_t: "cat_<slug>" (e.g. "cat_radio"),
 * where <slug> is the canonical category token, or NULL when the category has
 * no asset (OTHER and any out-of-range id → the generic `application` icon). The
 * launcher resolves it through ui_icon_path(): the SD copy, then flash. */
const char *lm_cat_icon_name(int cat_id);

/* ----- discovery ----------------------------------------------------------
 * Which apps the launcher lists, over a directory listing and a manifest
 * reader the caller supplies, so the merge rules run on the host. */

#define LM_NAME_LEN 32
#define LM_FILE_LEN 32           /* a .dap file name this long or longer is not listed */
#define LM_PATH_LEN 48           /* "/sd/apps/" + a file name + NUL, with margin */

/* What the launcher needs from one .dap's manifest. */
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

/* Caller-owned result arrays, LM_MAX_APPS rows each (the launcher's own, so
 * nothing is copied). */
typedef struct {
    char     (*names)[LM_NAME_LEN];
    uint8_t   *dirs;         /* index of the scan directory (lm_dir_path)     */
    char     (*files)[LM_FILE_LEN];  /* the .dap file name inside that directory */
    char     (*icons)[LM_NAME_LEN];
    uint8_t   *cats;
    uint32_t   kb_unmet;     /* bit i: app i needs a keyboard the board lacks */
    int        count;
    int        total_dap;    /* .dap files seen, before any filter            */
    int        meta_ok;      /* of those, manifests read                      */
    bool       capped;       /* LM_MAX_APPS reached, the list is truncated    */
} lm_scan_t;

/* Full path of an app the scan listed, rebuilt from its directory index and
 * file name instead of kept per app: 0, or -ENAMETOOLONG / -EINVAL. */
int lm_app_path(uint8_t dir, const char *file, char *out, size_t cap);

/* Scan /bin, /sd/bin, /sd/apps in that order — the loader's — and keep the
 * launchable ones that declare a display, one per display name: the first copy
 * seen wins, so a flash app shadows an SD one of the same name. A directory
 * that will not open (no card) is skipped. Resets the counters first. */
void lm_scan(lm_scan_t *s, const lm_fs_t *fs);
