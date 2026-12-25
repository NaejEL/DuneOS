#include "wpa_migrate.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "duneos/known_yaml.h"

static int file_exists(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd >= 0) close(fd);
    return fd >= 0;
}

static void say(wpa_log_fn log, void *ctx, const char *fmt, int a)
{
    if (!log) return;
    char line[96];
    snprintf(line, sizeof line, fmt, a);
    log(ctx, line);
}

/* One known network into the list: -1 when its name or key is not one wpa_supplicant takes. */
static int add_net(wpa_conf_t *c, const known_net_t *k)
{
    int id = wpa_conf_add(c);
    if (id < 0) return -1;
    wpa_net_t *n = &c->net[id];
    char v[WPA_PSK_CAP + 2];
    snprintf(v, sizeof v, "\"%.32s\"", k->ssid);
    int rc = wpa_net_set(n, "ssid", v);
    if (rc == 0 && k->psk[0]) {
        snprintf(v, sizeof v, strlen(k->psk) == 64 ? "%.64s" : "\"%.64s\"", k->psk);
        rc = wpa_net_set(n, "psk", v);
        n->key_mgmt = WPA_KM_PSK;
    } else {
        n->key_mgmt = WPA_KM_NONE;
    }
    wpa_conf_wipe(v, sizeof v);
    n->persisted = 1;
    if (rc != 0) wpa_conf_remove(c, id);
    return rc;
}

/* The list to write. When none of the old networks is usable it is the board's seed, so the
 * conf written (and with it "done once") never hides the network the board ships with. */
static int build(wpa_conf_t *c, const known_net_t *nets, int n, const char *seed)
{
    int skipped = 0;
    wpa_conf_init(c);
    c->update_config = 1;
    for (int i = 0; i < n; i++)
        if (add_net(c, &nets[i]) != 0) skipped++;
    wpa_conf_err_t err;
    if (wpa_conf_count(c) == 0 && seed && wpa_conf_load(seed, c, &err) != 0) wpa_conf_init(c);
    return skipped;
}

static int write_back(const char *path, wpa_save_fn save, wpa_conf_t *c, int moved)
{
    int rc = save(path, c);
    if (rc == 0) {
        wpa_conf_err_t err;
        rc = wpa_conf_load(path, c, &err);
        if (rc == 0 && wpa_conf_count(c) != moved) rc = -EIO;
    }
    return rc;
}

/* Static: read() takes no buffer of the kernel heap, which is where malloc goes when the daemon
 * and not a shell starts this program. */
static wpa_conf_t s_conf;

int wpa_save_snapshot(const char *snap, const char *conf, wpa_save_fn save)
{
    wpa_conf_t *c = &s_conf;
    int fd = open(snap, O_RDONLY);
    int rc = -EIO;
    if (fd >= 0) {
        char extra;
        if (read(fd, c, sizeof *c) == (ssize_t)sizeof *c && read(fd, &extra, 1) == 0)
            rc = save(conf, c);
        close(fd);
    }
    wpa_conf_wipe(c, sizeof *c);
    return rc;
}

int wpa_migrate(const wpa_mig_paths_t *p, wpa_save_fn save, wpa_log_fn log, void *ctx)
{
    if (file_exists(p->conf)) return 0;

    known_net_t *nets = malloc(sizeof(known_net_t) * KNOWN_YAML_MAX_NETS);
    wpa_conf_t *c = &s_conf;
    int n = 0, nk = 0, moved = 0, skipped = 0, rc = 0;
    if (!nets) {
        rc = -ENOMEM;
        goto out;
    }

    n = p->data_known ? known_yaml_load(p->data_known, nets, KNOWN_YAML_MAX_NETS) : -1;
    if (n < 0 && p->seed_known) n = known_yaml_load(p->seed_known, nets, KNOWN_YAML_MAX_NETS);
    if (n < 0) n = 0;
    nk = n;
    if (p->legacy) known_yaml_merge_legacy(p->legacy, nets, &n, KNOWN_YAML_MAX_NETS);
    if (n == 0) goto out;

    skipped = build(c, nets, n, p->seed_conf);
    moved = wpa_conf_count(c);

    rc = write_back(p->conf, save, c, moved);
    if (rc != 0) {
        unlink(p->conf);
        if (p->alt) {
            build(c, nets, n, p->seed_conf);
            if (write_back(p->alt, save, c, moved) == 0) {
                say(log, ctx, "%d networks kept in a temporary copy", moved);
                rc = 0;
            } else {
                unlink(p->alt);
            }
        }
    }
    if (rc != 0) {
        say(log, ctx, "write failed (%d networks), old files are untouched", moved);
        moved = 0;
        goto out;
    }
    if (skipped < n)
        say(log, ctx, nk ? "migrated %d networks from known.yaml" : "migrated %d networks from config.yaml",
            moved);
    if (skipped) say(log, ctx, "skipped %d networks: not a WPA key", skipped);

out:
    if (nets) wpa_conf_wipe(nets, sizeof(known_net_t) * KNOWN_YAML_MAX_NETS);
    wpa_conf_wipe(c, sizeof *c);
    free(nets);
    return rc != 0 ? rc : moved;
}
