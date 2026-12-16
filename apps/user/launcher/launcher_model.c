#include "launcher_model.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

static const char *const k_labels[APPMETA_CAT_COUNT] = {
    [APPMETA_CAT_OTHER]     = "Other",
    [APPMETA_CAT_RADIO]     = "Radio",
    [APPMETA_CAT_NFC]       = "NFC",
    [APPMETA_CAT_WIFI]      = "WiFi",
    [APPMETA_CAT_TOOLS]     = "Tools",
    [APPMETA_CAT_GAMES]     = "Games",
    [APPMETA_CAT_UTILITIES] = "Utilities",
    [APPMETA_CAT_SYSTEM]    = "System",
};

const char *lm_cat_label(int cat_id)
{
    if (cat_id <= APPMETA_CAT_OTHER || cat_id >= APPMETA_CAT_COUNT)
        return k_labels[APPMETA_CAT_OTHER];
    return k_labels[cat_id];
}

/* Icon-asset name per category: the slug portion MUST stay in sync with the
 * canonical category token set in tools/dbt/manifest.py `_CATEGORIES` and
 * sdk/app/libappmeta.c `k_cat_tokens[]` (both indexed by appmeta_category_t).
 * OTHER (index 0) and any out-of-range id have no asset → NULL. */
static const char *const k_cat_icons[APPMETA_CAT_COUNT] = {
    [APPMETA_CAT_RADIO]     = "cat_radio",
    [APPMETA_CAT_NFC]       = "cat_nfc",
    [APPMETA_CAT_WIFI]      = "cat_wifi",
    [APPMETA_CAT_TOOLS]     = "cat_tools",
    [APPMETA_CAT_GAMES]     = "cat_games",
    [APPMETA_CAT_UTILITIES] = "cat_utilities",
    [APPMETA_CAT_SYSTEM]    = "cat_system",
};
_Static_assert(sizeof(k_cat_icons) / sizeof(k_cat_icons[0]) == APPMETA_CAT_COUNT,
               "category icon table must cover every appmeta_category_t");

const char *lm_cat_icon_name(int cat_id)
{
    if (cat_id <= APPMETA_CAT_OTHER || cat_id >= APPMETA_CAT_COUNT)
        return NULL;
    return k_cat_icons[cat_id];
}

/* OTHER is 0 in the enum, so a zeroed appmeta_t defaults to it, but it is
 * listed last: its screen position is not its value. */
static int cat_rank(uint8_t id)
{
    if (id == APPMETA_CAT_OTHER || id >= APPMETA_CAT_COUNT)
        return APPMETA_CAT_COUNT - 1;
    return id - 1;
}

static uint8_t cat_norm(uint8_t id)
{
    return id >= APPMETA_CAT_COUNT ? APPMETA_CAT_OTHER : id;
}

static int lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

/* strcasecmp is not in the kernel export table. */
static int name_cmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        int ca = lower((unsigned char)*a), cb = lower((unsigned char)*b);
        if (ca != cb || ca == 0) return ca - cb;
    }
}

/* Strictly before: the index tiebreak is what keeps equal names in scan order. */
static bool app_before(const char *names, size_t stride, const uint8_t *cats,
                       uint8_t a, uint8_t b)
{
    int ra = cat_rank(cats[a]), rb = cat_rank(cats[b]);
    if (ra != rb) return ra < rb;
    int c = name_cmp(names + a * stride, names + b * stride);
    if (c != 0) return c < 0;
    return a < b;
}

void lm_build(lm_t *m, const char *names, size_t stride, const uint8_t *cats,
              int n)
{
    memset(m, 0, sizeof(*m));
    if (n < 0) n = 0;
    if (n > LM_MAX_APPS) n = LM_MAX_APPS;
    m->n_apps = (uint8_t)n;

    for (int i = 0; i < n; i++) {
        uint8_t v = (uint8_t)i;
        int j = i;
        for (; j > 0 && app_before(names, stride, cats, v, m->order[j - 1]); j--)
            m->order[j] = m->order[j - 1];
        m->order[j] = v;
    }

    for (int k = 0; k < n; k++) {
        uint8_t id = cat_norm(cats[m->order[k]]);
        if (m->n_cats == 0 || m->cat_id[m->n_cats - 1] != id) {
            m->cat_id[m->n_cats]    = id;
            m->cat_start[m->n_cats] = (uint8_t)k;
            m->n_cats++;
        }
    }
    m->cat_start[m->n_cats] = (uint8_t)n;
}

int lm_cat_first(const lm_t *m, int k)
{
    return (k < 0 || k >= m->n_cats) ? 0 : m->cat_start[k];
}

int lm_cat_count(const lm_t *m, int k)
{
    return (k < 0 || k >= m->n_cats) ? 0 : m->cat_start[k + 1] - m->cat_start[k];
}

int lm_selected_app(const lm_t *m)
{
    if (m->screen != LM_SCREEN_APPS || m->app >= lm_cat_count(m, m->cat))
        return -1;
    return m->order[lm_cat_first(m, m->cat) + m->app];
}

static uint8_t step(uint8_t pos, int n, int d)
{
    return (uint8_t)((pos + d + n) % n);
}

lm_event_t lm_intent(lm_t *m, const duneos_intent_t *it)
{
    if (!it || m->n_cats == 0) return LM_NONE;

    bool cats = m->screen == LM_SCREEN_CATS;
    int  n    = cats ? m->n_cats : lm_cat_count(m, m->cat);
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

void lm_restore(lm_t *m, const char *names, size_t stride, const char *name)
{
    m->screen = LM_SCREEN_CATS;
    m->cat    = 0;
    m->app    = 0;
    if (!name) return;
    for (int k = 0; k < m->n_apps; k++) {
        if (strcmp(names + m->order[k] * stride, name) != 0) continue;
        for (int c = 0; c < m->n_cats; c++) {
            if (k < m->cat_start[c + 1]) {
                m->screen = LM_SCREEN_APPS;
                m->cat    = (uint8_t)c;
                m->app    = (uint8_t)(k - m->cat_start[c]);
                return;
            }
        }
    }
}

/* ----- discovery --------------------------------------------------------- */

static const char *const k_scan_dirs[] = { "/bin", "/sd/bin", "/sd/apps" };

/* Case-insensitive ".dap" suffix test. strcasecmp is not in the kernel export
 * table, and FAT returns 8.3 names uppercased, so compare by hand. */
static bool has_dap_ext(const char *name, int *base_len)
{
    int len = (int)strlen(name);
    if (len < 4) return false;
    const char *e = name + len - 4;
    char c1 = e[1] | 0x20, c2 = e[2] | 0x20, c3 = e[3] | 0x20;
    if (e[0] != '.' || c1 != 'd' || c2 != 'a' || c3 != 'p') return false;
    *base_len = len - 4;
    return true;
}

static bool already_listed(const lm_scan_t *s, const char *name)
{
    for (int i = 0; i < s->count; i++)
        if (strcmp(s->names[i], name) == 0) return true;
    return false;
}

static void copy_name(char *dst, const char *src)
{
    int i = 0;
    for (; src[i] && i < LM_NAME_LEN - 1; i++) dst[i] = src[i];
    dst[i] = '\0';
}

static void scan_dir(lm_scan_t *s, const lm_fs_t *fs, int dir_idx)
{
    const char *dir = k_scan_dirs[dir_idx];
    if (fs->open_dir(fs->ctx, dir) != 0) return;
    const char *file;
    while ((file = fs->next(fs->ctx)) != NULL) {
        int base_len;
        if (!has_dap_ext(file, &base_len)) continue;
        s->total_dap++;
        if (strlen(file) >= LM_FILE_LEN) continue;   /* no room to keep it: not listed */

        char path[LM_PATH_LEN];
        snprintf(path, sizeof(path), "%s/%s", dir, file);

        lm_probe_t p;
        if (fs->probe(fs->ctx, path, &p) != 0) continue;   /* unreadable / not a dap */
        s->meta_ok++;
        if (!p.has_display) continue;                       /* CLI / daemon — hide    */
        if (!p.launchable) continue;                        /* boot asset / launcher  */

        char name[LM_NAME_LEN];
        if (p.name[0]) {
            copy_name(name, p.name);
        } else {
            if (base_len >= LM_NAME_LEN) base_len = LM_NAME_LEN - 1;
            memcpy(name, file, (size_t)base_len);
            name[base_len] = '\0';
        }
        if (already_listed(s, name)) continue;

        /* The list is full, but keep scanning so total_dap stays honest and
         * the cap is reported rather than hiding apps in silence (MAGIC-04). */
        if (s->count >= LM_MAX_APPS) { s->capped = true; continue; }

        int i = s->count;
        copy_name(s->names[i], name);
        memcpy(s->files[i], file, strlen(file) + 1);
        s->dirs[i] = (uint8_t)dir_idx;
        copy_name(s->icons[i], p.icon);
        s->cats[i] = p.category;
        if (p.kb_unmet) s->kb_unmet |= 1u << i;
        s->count++;
    }
    fs->close_dir(fs->ctx);
}

int lm_app_path(uint8_t dir, const char *file, char *out, size_t cap)
{
    if (dir >= sizeof(k_scan_dirs) / sizeof(k_scan_dirs[0]) || !file || !out) return -EINVAL;
    int n = snprintf(out, cap, "%s/%s", k_scan_dirs[dir], file);
    return (n < 0 || (size_t)n >= cap) ? -ENAMETOOLONG : 0;
}

void lm_scan(lm_scan_t *s, const lm_fs_t *fs)
{
    s->count = 0;
    s->total_dap = 0;
    s->meta_ok = 0;
    s->capped = false;
    s->kb_unmet = 0;
    for (size_t i = 0; i < sizeof(k_scan_dirs) / sizeof(k_scan_dirs[0]); i++)
        scan_dir(s, fs, (int)i);
}
