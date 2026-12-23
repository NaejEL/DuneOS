#include "wpa_migrate.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int file_exists(const char *path)
{
    if (!path) return 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    close(fd);
    return 1;
}

static void say(wpa_log_fn log, void *ctx, const char *fmt, int a)
{
    if (!log) return;
    char line[96];
    snprintf(line, sizeof line, fmt, a);
    log(ctx, line);
}

typedef struct {
    wpa_conf_t *conf;
    int         cur;       /* the network the next key line completes, -1 none */
    int         skipped;
} mig_t;

/* The value of "key: value", trimmed of blanks and of one pair of double quotes. */
static char *value_of(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) s[--n] = '\0';
    if (n >= 2 && s[0] == '"' && s[n - 1] == '"') {
        s[n - 1] = '\0';
        s++;
    }
    return s;
}

static void drop(mig_t *m)
{
    wpa_conf_remove(m->conf, m->cur);
    m->skipped++;
    m->cur = -1;
}

/* One line of known.yaml (`- ssid: X`, `psk: Y`) or of the legacy single-network file
 * (`ssid: X`, `password: Y`): an ssid line opens a network, the key line after it completes
 * it. A network with an empty ssid is dropped with its key; one with no key is open. A name
 * the list already holds keeps its first entry. */
static int mig_line(void *ctx, char *line, int too_long)
{
    mig_t *m = ctx;
    (void)too_long;
    char *p = line;
    while (*p == ' ' || *p == '\t' || *p == '-') p++;

    if (strncmp(p, "ssid:", 5) == 0) {
        char *ssid = value_of(p + 5);
        m->cur = -1;
        if (!*ssid) return 0;
        for (int i = 0; i < WPA_CONF_MAX_NETS; i++)
            if (m->conf->net[i].used && strcmp(m->conf->net[i].ssid, ssid) == 0) return 0;
        int id = wpa_conf_add(m->conf);
        if (id < 0) return 0;
        m->cur = id;
        char v[WPA_SSID_CAP + 2];
        snprintf(v, sizeof v, "\"%.32s\"", ssid);
        wpa_net_t *n = &m->conf->net[id];
        if (wpa_net_set(n, "ssid", v) != 0) drop(m);
        else {
            n->key_mgmt = WPA_KM_NONE;
            n->persisted = 1;
        }
    } else if (m->cur >= 0 && (strncmp(p, "psk:", 4) == 0 || strncmp(p, "password:", 9) == 0)) {
        char *psk = value_of(strchr(p, ':') + 1);
        wpa_net_t *n = &m->conf->net[m->cur];
        if (*psk) {
            char v[WPA_PSK_CAP + 2];
            snprintf(v, sizeof v, strlen(psk) == 64 ? "%.64s" : "\"%.64s\"", psk);
            int rc = wpa_net_set(n, "psk", v);
            wpa_conf_wipe(v, sizeof v);
            if (rc != 0) drop(m);
            else n->key_mgmt = WPA_KM_PSK;
        }
        m->cur = -1;
    }
    return 0;
}

static int migrate(const wpa_boot_paths_t *p, wpa_conf_t *conf, int *written, wpa_log_fn log, void *ctx)
{
    mig_t m = { conf, -1, 0 };
    wpa_conf_init(conf);
    conf->update_config = 1;

    const char *srcs[3] = { p->data_known, p->seed_known, NULL };
    for (int i = 0; i < 2; i++)
        if (srcs[i] && wpa_conf_each_line(srcs[i], mig_line, &m) == 0) break;
    m.cur = -1;
    if (p->legacy) wpa_conf_each_line(p->legacy, mig_line, &m);

    int moved = wpa_conf_count(conf);
    if (moved == 0 && m.skipped == 0) return 0;

    if (moved > 0 && p->data_conf && wpa_conf_save(p->data_conf, conf) == 0) *written = 1;
    say(log, ctx, "migrated %d networks from known.yaml", moved);
    if (m.skipped) say(log, ctx, "skipped %d networks whose key is not a valid WPA key", m.skipped);
    if (moved > 0 && !*written) say(log, ctx, "could not write the new file (%d networks kept in memory)", moved);
    return moved;
}

int wpa_boot_load(const wpa_boot_paths_t *p, wpa_conf_t *conf, wpa_conf_err_t *err,
                  wpa_src_t *src, int *written, wpa_log_fn log, void *ctx)
{
    wpa_conf_init(conf);
    *src = WPA_SRC_NONE;
    *written = 0;

    if (file_exists(p->data_conf)) {
        int rc = wpa_conf_load(p->data_conf, conf, err);
        if (rc == 0) *src = WPA_SRC_CONF;
        return rc;
    }
    if (file_exists(p->data_known) || file_exists(p->seed_known) || file_exists(p->legacy)) {
        if (migrate(p, conf, written, log, ctx) > 0) {
            *src = WPA_SRC_MIGRATED;
            return 0;
        }
        wpa_conf_init(conf);
    }
    if (file_exists(p->etc_conf)) {
        int rc = wpa_conf_load(p->etc_conf, conf, err);
        if (rc == 0) *src = WPA_SRC_ETC;
        return rc;
    }
    return 0;
}
