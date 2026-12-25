#pragma once

/*
 * The one-time move off known.yaml into wpa_supplicant.conf. A program of its own, so the
 * resident daemon carries none of it: wpa_supplicant starts it when it has no data copy of
 * its conf, it works and exits.
 *
 * It reads, in this order, the user's /data/wifi/known.yaml, else the board's
 * /etc/wifi/known.yaml seed, and adds the legacy single-network /etc/wifi_daemon/config.yaml
 * (`ssid:` and `password:` in either order). It writes every network into the data copy,
 * reads that copy back, and says "migrated N networks from known.yaml". The old files stay
 * where they are and are never read again; deleting them is the user's decision. When the
 * write or the read-back fails the new file is removed and the old ones are untouched, so the
 * next start tries again; the networks then go to `alt` (a RAM copy) when there is one, which
 * the daemon reads for this boot. Networks whose key is no WPA key are skipped and counted; if
 * every one is, an empty conf is still written, so the migration is done once.
 *
 * Nothing here logs, prints or returns a key: a network it cannot take is counted, never
 * described.
 */

#include "duneos/wpa_conf.h"

typedef struct {
    const char *conf;         /* the file to write; nothing is done when it exists */
    const char *data_known;   /* the three files of the old format (each may be NULL) */
    const char *seed_known;
    const char *legacy;
    const char *alt;          /* where to keep the networks when conf cannot be written, or NULL */
    const char *seed_conf;    /* the board's wpa_supplicant.conf, written when no old network is usable */
} wpa_mig_paths_t;

typedef void (*wpa_log_fn)(void *ctx, const char *line);
typedef int (*wpa_save_fn)(const char *path, const wpa_conf_t *conf);

/* The number of networks written (more than 0), 0 when there was nothing to do (a conf is
 * there already, or no old file holds a network), or -errno when the new file could not be
 * written or read back. */
int wpa_migrate(const wpa_mig_paths_t *p, wpa_save_fn save, wpa_log_fn log, void *ctx);

/* SAVE_CONFIG, done here so the daemon carries no writer: the list the daemon left raw in
 * snap (WPA_SAVE_PATH) is written to conf by `save`. 0, -EIO for a file that is not exactly
 * one wpa_conf_t, else what save returns. The list in memory is wiped; wiping snap is the
 * daemon's job. */
int wpa_save_snapshot(const char *snap, const char *conf, wpa_save_fn save);
