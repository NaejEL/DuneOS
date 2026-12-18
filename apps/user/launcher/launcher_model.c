#include "launcher_model.h"

#include <string.h>

int lm_selected_app(const lm_t *m)
{
    if (m->screen != LM_SCREEN_APPS || m->app >= lm_cat_count(&m->g, m->cat))
        return -1;
    return m->g.order[lm_cat_first(&m->g, m->cat) + m->app];
}


static uint8_t step(uint8_t pos, int n, int d)
{
    return (uint8_t)((pos + d + n) % n);
}

lm_event_t lm_intent(lm_t *m, const duneos_intent_t *it)
{
    if (!it || m->g.n_cats == 0) return LM_NONE;

    bool cats = m->screen == LM_SCREEN_CATS;
    int  n    = cats ? m->g.n_cats : lm_cat_count(&m->g, m->cat);
    uint8_t *pos = cats ? &m->cat : &m->app;

    switch (it->kind) {
    case INPUT_INTENT_PREV:
    case INPUT_INTENT_ALT_PREV:
        *pos = step(*pos, n, -1);
        return LM_MOVED;
    case INPUT_INTENT_NEXT:
    case INPUT_INTENT_ALT_NEXT:
        *pos = step(*pos, n, 1);
        return LM_MOVED;
    case INPUT_INTENT_VALIDATE:
        if (!cats) return LM_LAUNCH;
        m->screen = LM_SCREEN_APPS;
        m->app    = 0;
        return LM_SCREEN;
    case INPUT_INTENT_BACK:
        /* The category screen is home: BACK there does not quit. */
        if (cats) return LM_NONE;
        m->screen = LM_SCREEN_CATS;
        return LM_SCREEN;
    default:
        return LM_NONE;
    }
}

void lm_drain(lm_t *m, const lm_input_t *in, lm_drain_t *out)
{
    memset(out, 0, sizeof(*out));
    duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
    while (out->reads < LM_DRAIN_MAX_READS) {
        int n = in->read(in->ctx, it, INPUT_INTENT_BATCH_MAX);
        if (n <= 0) return;
        out->reads++;
        for (int i = 0; i < n; i++) {
            out->intents++;
            switch (lm_intent(m, &it[i])) {
            case LM_MOVED:
            case LM_SCREEN:
                out->moved = true;
                break;
            case LM_LAUNCH:
                out->launch = true;
                return;
            case LM_NONE:
                break;
            }
        }
    }
}

void lm_restore(lm_t *m, int app)
{
    m->screen = LM_SCREEN_CATS;
    m->cat    = 0;
    m->app    = 0;
    for (int k = 0; app >= 0 && k < m->g.n_apps; k++) {
        if (m->g.order[k] != app) continue;
        for (int c = 0; c < m->g.n_cats; c++) {
            if (k < m->g.cat_start[c + 1]) {
                m->screen = LM_SCREEN_APPS;
                m->cat    = (uint8_t)c;
                m->app    = (uint8_t)(k - m->g.cat_start[c]);
                return;
            }
        }
    }
}
