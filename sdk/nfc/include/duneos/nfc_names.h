#pragma once

/*
 * nfc_names — file names of the saved-card list.
 *
 * Pure: the file system is reached through a small ops table the app fills
 * with stat()/rename(), so the rules are host-tested without a card.
 */

#include <stddef.h>

#include "duneos/nfc_card.h"

#define NFC_NAME_MAX   32
#define NFC_PATH_MAX   96
#define NFC_DIR        "/sd/nfc"

typedef struct {
    int (*exists)(void *ctx, const char *path);              /* 1, 0 or -errno */
    int (*rename)(void *ctx, const char *from, const char *to); /* 0 or -errno */
    void *ctx;
} nfc_names_ops_t;

/* Keep only [A-Za-z0-9_-], cut at NFC_NAME_MAX characters. Returns the
 * length written (without the NUL), -EINVAL when nothing is left. */
int nfc_name_sanitize(const char *in, char *out, size_t cap);

/* The default name of a card: "<Type>_<UID hex>", sanitized. */
int nfc_name_default(const nfc_dev_t *d, char *out, size_t cap);

/* `base` as is when "<dir>/<base>.nfc" is free, else base_2, base_3, ... —
 * the suffix is kept inside the cap by cutting the base. */
int nfc_name_unique(const nfc_names_ops_t *ops, const char *dir, const char *base,
                    char *out, size_t cap);

/* "<dir>/<name>.nfc" */
int nfc_name_path(const char *dir, const char *name, char *out, size_t cap);

/* Rename `from` to `to` (bare names, no extension) inside `dir`. The new
 * name is sanitized first; onto an existing file it is -EEXIST, and an empty
 * result -EINVAL. */
int nfc_name_rename(const nfc_names_ops_t *ops, const char *dir, const char *from,
                    const char *to);
