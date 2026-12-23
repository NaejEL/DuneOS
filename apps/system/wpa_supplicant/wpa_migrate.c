#include "wpa_migrate.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "duneos/known_yaml.h"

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

/* One known.yaml entry as a network of the list. 0, or -EINVAL for a key that is no WPA key. */
static int add_known(wpa_conf_t *conf, const known_net_t *k)
{
    int id = wpa_conf_add(conf);
    if (id < 0) return -ENOSPC;
    wpa_net_t *n = &conf->net[id];
    char v[KNOWN_YAML_PSK_CAP + 2];

    snprintf(v, sizeof v, "\"%.32s\"", k->ssid);
    int rc = wpa_net_set(n, "ssid", v);
    if (rc == 0) {
        if (k->psk[0] == '\0') {
            rc = wpa_net_set(n, "key_mgmt", "NONE");
        } else {
            if (strlen(k->psk) == 64) snprintf(v, sizeof v, "%.64s", k->psk);
            else snprintf(v, sizeof v, "\"%.64s\"", k->psk);
            rc = wpa_net_set(n, "psk", v);
            if (rc == 0) rc = wpa_net_set(n, "key_mgmt", "WPA-PSK");
        }
    }
    wpa_conf_wipe(v, sizeof v);
    if (rc != 0) wpa_conf_remove(conf, id);
    else n->persisted = 1;
    return rc;
}

static int migrate(const wpa_boot_paths_t *p, wpa_conf_t *conf, int *written, wpa_log_fn log, void *ctx)
{
    known_net_t nets[KNOWN_YAML_MAX_NETS];
    int count = -1;
    const char *srcs[2] = { p->data_known, p->seed_known };
    for (int i = 0; i < 2 && count < 0; i++)
        if (srcs[i]) count = known_yaml_load(srcs[i], nets, KNOWN_YAML_MAX_NETS);
    if (count < 0) count = 0;
    if (p->legacy) known_yaml_merge_legacy(p->legacy, nets, &count, KNOWN_YAML_MAX_NETS);

    wpa_conf_init(conf);
    conf->update_config = 1;
    int moved = 0, skipped = 0;
    for (int i = 0; i < count; i++) {
        if (add_known(conf, &nets[i]) == 0) moved++;
        else skipped++;
    }
    wpa_conf_wipe(nets, sizeof nets);

    if (moved == 0 && skipped == 0) return 0;

    if (moved > 0 && p->data_conf && wpa_conf_save(p->data_conf, conf) == 0) *written = 1;
    say(log, ctx, "migrated %d networks from known.yaml", moved);
    if (skipped) say(log, ctx, "skipped %d networks whose key is not a valid WPA key", skipped);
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
