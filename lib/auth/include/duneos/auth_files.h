#pragma once

/*
 * Where the password file lives and how it is written. `root` is "" on the device and a
 * directory in the host suite. The override under /data survives an image update; /etc is what
 * an image ships (never a password).
 */

#include <stddef.h>

#define AUTH_SHADOW_DATA "/data/etc/shadow"
#define AUTH_SHADOW_ETC  "/etc/shadow"
#define AUTH_PASSWD_DATA "/data/etc/passwd"

/* The shadow text: /data's file when it exists, else /etc's. 0 and *len; -ENOENT when neither
 * exists; -EFBIG when the file is over `cap` - 1 (never read in part). */
int auth_shadow_load(const char *root, char *buf, size_t cap, size_t *len);

/* Replaces /data/etc/shadow with `text` (mode 0600), through a temporary file and one rename: a
 * cut leaves the old or the new file whole. Also writes /data/etc/passwd
 * (`root:x:0:0:root:/:/bin/sh`) when it is missing. 0 or -errno. */
int auth_shadow_store(const char *root, const char *text, size_t len);
