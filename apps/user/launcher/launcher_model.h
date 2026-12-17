#pragma once

/*
 * launcher_model — the carousel front's pure half: the category screen / app
 * carousel state driven by intents. The catalogue and its grouping belong to
 * launcher_core. No fd, no gfx, no libdune, so tests/host compiles it with the
 * host CC (test_launcher_model).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "launcher_core.h"
#include "duneos/input_ioctl.h"

enum { LM_SCREEN_CATS = 0, LM_SCREEN_APPS };

typedef enum {
    LM_NONE = 0,   /* intent ignored                                   */
    LM_MOVED,      /* focus changed on the current screen — redraw     */
    LM_SCREEN,     /* switched between the category screen and a carousel */
    LM_LAUNCH,     /* VALIDATE on an app: lm_selected_app() is the one */
} lm_event_t;

typedef struct {
    lm_groups_t g;                          /* the core's grouping of the catalogue */
    uint8_t screen;                         /* LM_SCREEN_*                      */
    uint8_t cat;                            /* focused visible category         */
    uint8_t app;                            /* focused app within that category */
} lm_t;

/* Group the catalogue (lm_build) and leave the category screen focused on the
 * first category. */
static inline void lm_nav_open(lm_t *m, const char *names, size_t stride,
                               const uint8_t *cats, int n)
{
    memset(m, 0, sizeof(*m));
    lm_build(&m->g, names, stride, cats, n);
}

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

/* Reopen on catalogue index `app` (what lc_sel_load returned, ADR 031): its
 * carousel with it focused. -1 or an index the grouping does not hold opens the
 * category screen on the first category. */
void lm_restore(lm_t *m, int app);

/* Catalogue index of the focused app; -1 when none. */
int lm_selected_app(const lm_t *m);
