#pragma once

/*
 * Read a WPA2 passphrase from a file, so an app never takes one from its command
 * line (a shell line is echoed, kept in history and printed by `ps`).
 *
 * The file holds the passphrase on one line: 8 to 63 printable ASCII bytes, then
 * an optional CR/LF. The content is never logged, and the intermediate buffer is
 * wiped on every path. Reading the file needs FS_READ in the app's manifest.
 */

#include <stddef.h>

#define PSK_FILE_MIN_LEN 8
#define PSK_FILE_MAX_LEN 63

/* A buffer that always fits one passphrase and its NUL. */
#define PSK_FILE_BUF_SIZE (PSK_FILE_MAX_LEN + 1)

/*
 * Read the passphrase in `path` into out (outsz bytes, NUL included). 0, or
 * -ENOENT (no such file), -EACCES (not readable), -EINVAL (shorter than 8 or longer
 * than 63 bytes, a non-printable byte, an empty file), -E2BIG (out too small for
 * it), or the errno of a failed read. out is "" on every failure.
 */
int psk_file_read(const char *path, char *out, size_t outsz);
