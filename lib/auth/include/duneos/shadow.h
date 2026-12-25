#pragma once

/*
 * The /etc/shadow format and the password check on top of it. Pure: the caller reads and
 * writes the file. A line is `name:hash:lastchg:min:max:warn:inactive:expire:reserved`.
 */

#include <stddef.h>

#define SHADOW_USER_MAX 32
#define SHADOW_HASH_MAX 120
#define SHADOW_FILE_MAX 1024     /* a file over this is refused, never read in part */

/* 0 and the hash field in `hash`; -ENOENT when the user has no line; -EACCES when the field is
 * empty, "!..." or "*..." (no password can match); -ENAMETOOLONG when it does not fit. */
int shadow_lookup(const char *text, size_t len, const char *user, char *hash, size_t cap);

/* The file's text with the user's line replaced by `name:hash:days:0:99999:7:::` (appended when
 * absent); every other line is kept. `days` < 0 leaves the field empty (clock not set). The
 * length written, -ENOSPC when it does not fit `cap`, -EINVAL for a name or hash holding ':' or a
 * line break. */
int shadow_set(const char *old, size_t old_len, const char *user, const char *hash, long days,
               char *out, size_t cap);

/* 1 when `pw` is the user's password, else 0. One sha512crypt runs in every case: an unknown
 * user, a locked field and a wrong password do the same work, and the hashes are compared in
 * constant time. */
int shadow_verify(const char *text, size_t len, const char *user, const char *pw);

/* 1 when `user` has a hash that a password can match. */
int shadow_has_password(const char *text, size_t len, const char *user);
