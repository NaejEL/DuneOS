#include "launcher_core.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "lc_sys.h"

/* Where the highlighted app's name waits across a handoff (ADR 031). */
#define SEL_FILE "/tmp/.launcher_sel"

/* The theme iconcache last ran for, in tmpfs: it survives the front's relaunch
 * after every app, so a miss that cannot be rendered (an app with an icon name
 * and no icon_svg) starts it once per boot and theme, not once per return to the
 * home screen. */
#define ICONCACHE_MARK   "/tmp/.iconcache"
#define ICONCACHE_NAME   "iconcache"
#define ICONCACHE_SLOTS  4
#define ICONCACHE_THEME_LEN 32
static const char *const k_iconcache_paths[] = {
    "/bin/iconcache.dap", "/sd/bin/iconcache.dap", "/sd/apps/iconcache.dap",
};

/* The kernel writes psram: and heap: right after board:, so the head of the
 * file is all the check needs; reading the display lines too would cost stack. */
#define BOARD_INFO      "/board.info"
#define BOARD_INFO_HEAD 160

/* ----- catalogue --------------------------------------------------------- */

/* Probe one .dap for the scan: the manifest read and the keyboard check stay
 * here, the merge rules live in lc_catalog.c. */
static int probe_dap(void *ctx, const char *path, lm_probe_t *out)
{
    const input_topology_t *topo = ctx;
    appmeta_t meta;
    if (lc_appmeta_read(path, &meta) != 0) return -1;
    out->has_display = meta.has_display;
    out->launchable  = meta.launchable;
    out->category    = meta.category;
    out->kb_unmet    = (appmeta_keyboard_check(&meta, topo) & APPMETA_UNMET_KEYBOARD) != 0;
    lm_copy_name(out->name, meta.name);
    lm_copy_name(out->icon, meta.icon);
    return 0;
}

static DIR *s_dir;

static int open_dir(void *ctx, const char *dir)
{
    (void)ctx;
    s_dir = lc_opendir(dir);
    return s_dir ? 0 : -1;
}

static const char *next_entry(void *ctx)
{
    (void)ctx;
    struct dirent *e = lc_readdir(s_dir);
    return e ? e->d_name : NULL;
}

static void close_dir(void *ctx)
{
    (void)ctx;
    lc_closedir(s_dir);
    s_dir = NULL;
}

void lc_scan(lc_catalog_t *cat, const input_topology_t *topo)
{
    lm_scan_t scan = {
        .names = cat->names, .dirs = cat->dirs, .files = cat->files,
        .icons = cat->icons, .cats = cat->cats,
    };
    lm_fs_t fs = {
        .ctx = (void *)topo, .open_dir = open_dir, .next = next_entry,
        .close_dir = close_dir, .probe = probe_dap,
    };
    lm_scan(&scan, &fs);
    cat->count     = scan.count;
    cat->total_dap = scan.total_dap;
    cat->meta_ok   = scan.meta_ok;
    cat->capped    = scan.capped;
    cat->kb_unmet  = scan.kb_unmet;
}

void lc_empty_body(const lc_catalog_t *cat, char *out, size_t cap)
{
    snprintf(out, cap, "sd+flash: %d dap, %d read, %d gui",
             cat->total_dap, cat->meta_ok, cat->count);
}

/* ----- selection --------------------------------------------------------- */

void lc_sel_save(const lc_catalog_t *cat, int idx)
{
    if (idx < 0 || idx >= cat->count) return;
    int fd = lc_open(SEL_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    lc_write(fd, cat->names[idx], (int)strlen(cat->names[idx]));
    lc_close(fd);
}

int lc_sel_load(const lc_catalog_t *cat)
{
    char buf[LM_NAME_LEN];
    int fd = lc_open(SEL_FILE, O_RDONLY);
    if (fd < 0) return -1;
    int n = (int)lc_read(fd, buf, sizeof(buf) - 1);
    lc_close(fd);
    if (n <= 0) return -1;
    buf[n] = '\0';
    for (int i = 0; i < cat->count; i++)
        if (strcmp(cat->names[i], buf) == 0) return i;
    return -1;
}

/* ----- requires verdict (ADR 045) ---------------------------------------- */

/* Read the head of /board.info into buf, dropping a line the read cut short.
 * Returns buf, or NULL when the file is absent or empty. */
static const char *board_info_head(char *buf, int size)
{
    int fd = lc_open(BOARD_INFO, O_RDONLY);
    if (fd < 0) return NULL;
    int n = (int)lc_read(fd, buf, size - 1);
    lc_close(fd);
    if (n <= 0) return NULL;
    buf[n] = '\0';
    char *last_nl = strrchr(buf, '\n');
    if (last_nl) last_nl[1] = '\0';
    return buf;
}

/* noinline so this buffer never shares a frame with the manifest read or with
 * a front's draw paths: a stack is computed from the worst case (ADR 029), so
 * stacking them would cost DRAM on a board with no PSRAM. */
static __attribute__((noinline)) unsigned board_verdict(const appmeta_t *meta,
                                                         const char *path,
                                                         const input_topology_t *topo)
{
    char info[BOARD_INFO_HEAD];
    unsigned verdict = appmeta_requires_check(meta,
                                              board_info_head(info, sizeof(info))) |
                       appmeta_keyboard_check(meta, topo);
    if (verdict & APPMETA_FACT_UNKNOWN)
        DLOGW("%s: the board does not report a fact it requires — not checked", path);
    return verdict;
}

static void prompt_body(const appmeta_t *meta, unsigned unmet, char *body, size_t cap)
{
    if (unmet & APPMETA_UNMET_PSRAM)
        snprintf(body, cap, "%s needs PSRAM", meta->name);
    else if (unmet & APPMETA_UNMET_HEAP)
        snprintf(body, cap, "%s needs %u KiB heap", meta->name,
                 (unsigned)(meta->req_min_heap / 1024u));
    else
        snprintf(body, cap, "%s needs a keyboard", meta->name);
}

static int app_path(const lc_catalog_t *cat, int idx, char *path, size_t cap)
{
    if (idx < 0 || idx >= cat->count) return -EINVAL;
    return lm_app_path(cat->dirs[idx], cat->files[idx], path, cap) == 0 ? 0 : -ENAMETOOLONG;
}

__attribute__((noinline)) int lc_verdict(const lc_catalog_t *cat, int idx,
                                         const input_topology_t *topo,
                                         lc_verdict_t *out)
{
    out->unmet   = 0;
    out->body[0] = '\0';

    char path[LM_PATH_LEN];
    int rc = app_path(cat, idx, path, sizeof(path));
    if (rc == -ENAMETOOLONG) DLOGW("%s: path does not fit — not launched", cat->files[idx]);
    if (rc != 0) return rc;

    appmeta_t meta;
    if (lc_appmeta_read(path, &meta) != 0) return 0;

    unsigned verdict = board_verdict(&meta, path, topo);
    out->unmet = verdict & APPMETA_UNMET_MASK;
    if (!out->unmet) return 0;

    DLOGW("%s: requires not met (0x%x) — asking", path, verdict);
    prompt_body(&meta, out->unmet, out->body, sizeof(out->body));
    return 0;
}

/* ----- launch (navigation-stack handoff, ADR 031) ------------------------ */

int lc_launch_begin(const lc_catalog_t *cat, int idx, char *path, size_t cap)
{
    int rc = app_path(cat, idx, path, cap);
    if (rc != 0) return rc;
    DLOGI_SD("launching %s", path);
    lc_sel_save(cat, idx);
    return 0;
}

/* The front has released its display and input; the supervisor frees our RAM,
 * runs the app in the freed space and relaunches us when it exits, so the front
 * is never resident during a child and a RAM-hungry app gets the contiguous
 * block it needs. */
void lc_launch_commit(const char *path)
{
    duneos_supervisor_chain(path);
    duneos_exit(0);
}

/* ----- iconcache --------------------------------------------------------- */

static bool theme_already_cached(const char *theme)
{
    char seen[ICONCACHE_THEME_LEN];
    int fd = lc_open(ICONCACHE_MARK, O_RDONLY);
    if (fd < 0) return false;
    int n = (int)lc_read(fd, seen, sizeof(seen) - 1);
    lc_close(fd);
    if (n <= 0) return false;
    seen[n] = '\0';
    return strcmp(seen, theme) == 0;
}

static __attribute__((noinline)) bool iconcache_running(void)
{
    duneos_slot_info_t slots[ICONCACHE_SLOTS];
    int n = duneos_supervisor_list_slots(slots, ICONCACHE_SLOTS);
    for (int i = 0; i < n; i++)
        if (slots[i].active && strcmp(slots[i].name, ICONCACHE_NAME) == 0) return true;
    return false;
}

/* The cache lives under /sd; an unmounted card registers no mount point, so
 * opening it fails. Without one iconcache has nowhere to write and would only
 * take the home screen away for a run that exits 1. */
static bool icon_storage_present(void)
{
    DIR *d = lc_opendir("/sd");
    if (!d) return false;
    lc_closedir(d);
    return true;
}

/* Start iconcache in its own slot so the home screen stays up with the generic
 * icon until the image appears. When that launch fails (no RAM for a second
 * task), ic->handoff is set and the front hands off to iconcache instead; a
 * failure is logged, never fatal. */
void lc_iconcache_miss(lc_iconcache_t *ic, const char *theme)
{
    if (ic->busy) return;
    if (theme_already_cached(theme)) return;
    if (!icon_storage_present()) {
        static bool logged;
        if (!logged) DLOGI_SD("no /sd — generic icons stay, iconcache not started");
        logged = true;
        return;
    }

    int fd = lc_open(ICONCACHE_MARK, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        lc_write(fd, theme, (int)strlen(theme));
        lc_close(fd);
    }
    for (size_t i = 0; i < sizeof(k_iconcache_paths) / sizeof(k_iconcache_paths[0]); i++) {
        int have = lc_open(k_iconcache_paths[i], O_RDONLY);
        if (have < 0) continue;
        lc_close(have);
        int rc = duneos_supervisor_launch(k_iconcache_paths[i]);
        if (rc < 0) {
            DLOGW("iconcache not started in the background (%d) — handing off to it", rc);
            ic->handoff = k_iconcache_paths[i];
        } else {
            ic->busy = true;
        }
        return;
    }
    DLOGW("icons missing for theme %s and no %s to render them", theme, ICONCACHE_NAME);
}

bool lc_iconcache_finished(lc_iconcache_t *ic)
{
    if (!ic->busy || iconcache_running()) return false;
    ic->busy = false;
    return true;
}

/* MEM-01: when a second task does not fit beside the front, it hands the device
 * to iconcache like it does to an app and is relaunched when it exits. The mark
 * written before the first attempt keeps this to once per boot and theme, so a
 * refused handoff cannot loop. */
int lc_iconcache_handoff(lc_iconcache_t *ic)
{
    const char *path = ic->handoff;
    if (!path) return -ENOENT;
    ic->handoff = NULL;
    int rc = duneos_supervisor_chain(path);
    if (rc != 0) {
        DLOGW("handoff to %s refused — generic icons stay", path);
        return rc < 0 ? rc : -EBUSY;
    }
    DLOGI_SD("handing off to %s", path);
    return 0;
}
