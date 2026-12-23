#pragma once

/*
 * What wpa_supplicant starts from, and the one-time move off known.yaml.
 *
 * The daemon reads wpa_supplicant.conf: the data copy when it exists, else the one the
 * board ships in /etc. When there is no data copy and a known.yaml does (the user's
 * /data/wifi/known.yaml, the board's /etc/wifi/known.yaml seed, or the legacy single-network
 * /etc/wifi_daemon/config.yaml), the networks of all of them are written into the data copy
 * once and "migrated N networks from known.yaml" is logged. The old files stay where they
 * are and are never read again; deleting them is the user's decision. A failed write does not
 * stop the daemon: it runs from the migrated list in memory and migrates again next start.
 *
 * Nothing here logs, prints or returns a key: a parse error names the key and the line only.
 */

#include "duneos/wpa_conf.h"

typedef struct {
    const char *data_conf;    /* where the list is written, and read first */
    const char *etc_conf;     /* the board's copy, read when there is no data copy (may be NULL) */
    const char *data_known;   /* the three files of the old format (each may be NULL) */
    const char *seed_known;
    const char *legacy;
} wpa_boot_paths_t;

typedef void (*wpa_log_fn)(void *ctx, const char *line);

typedef enum {
    WPA_SRC_NONE = 0,     /* no file anywhere: an empty list */
    WPA_SRC_CONF,         /* the data copy */
    WPA_SRC_ETC,          /* the board's copy */
    WPA_SRC_MIGRATED,     /* built from known.yaml */
} wpa_src_t;

/* Fills conf. Returns 0, or -EINVAL when the file in use does not parse (err names the
 * line and the key; conf is then empty). *src says where the list came from, *written is 1
 * when the data copy was just written. */
int wpa_boot_load(const wpa_boot_paths_t *p, wpa_conf_t *conf, wpa_conf_err_t *err,
                  wpa_src_t *src, int *written, wpa_log_fn log, void *ctx);
