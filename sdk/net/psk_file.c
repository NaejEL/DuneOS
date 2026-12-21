/* WPA2 passphrase file reader — see <duneos/psk_file.h>. */

#include "duneos/psk_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <unistd.h>

/* The longest line plus CRLF, and one byte more to tell "too long" from "exact". */
#define PSK_READ_MAX (PSK_FILE_MAX_LEN + 3)

/* A volatile store loop: a plain memset of a dead local is removed by the compiler. */
static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = p;
    while (n--) *v++ = 0;
}

int psk_file_read(const char *path, char *out, size_t outsz)
{
    if (!path || !out || outsz == 0) return -EINVAL;
    out[0] = '\0';

    int fd = open(path, O_RDONLY);
    if (fd < 0) return errno == ENOENT ? -ENOENT : errno == EACCES ? -EACCES : -(errno ? errno : EIO);

    char tmp[PSK_READ_MAX];
    ssize_t n = read(fd, tmp, sizeof(tmp));
    int read_errno = n < 0 ? (errno ? errno : EIO) : 0;
    close(fd);

    int rc = 0;
    size_t len = n > 0 ? (size_t)n : 0;
    if (read_errno) {
        rc = -read_errno;
    } else if (len == sizeof(tmp)) {
        rc = -EINVAL;
    } else {
        while (len > 0 && (tmp[len - 1] == '\n' || tmp[len - 1] == '\r')) len--;
        if (len < PSK_FILE_MIN_LEN || len > PSK_FILE_MAX_LEN) rc = -EINVAL;
        for (size_t i = 0; rc == 0 && i < len; i++) {
            if ((unsigned char)tmp[i] < 0x20 || (unsigned char)tmp[i] > 0x7e) rc = -EINVAL;
        }
        if (rc == 0 && len + 1 > outsz) rc = -E2BIG;
    }

    if (rc == 0) {
        for (size_t i = 0; i < len; i++) out[i] = tmp[i];
        out[len] = '\0';
    }
    wipe(tmp, sizeof(tmp));
    return rc;
}
