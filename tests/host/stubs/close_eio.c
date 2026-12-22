/* Linked with -Wl,--wrap=close: with T_CLOSE_FAIL set, every close of a
 * descriptor above stderr releases it and then reports EIO, the way a FAT
 * file whose only disk write happens at close() does. */
#include <errno.h>
#include <stdlib.h>

int __real_close(int fd);

int __wrap_close(int fd)
{
    int rc = __real_close(fd);
    if (fd > 2 && getenv("T_CLOSE_FAIL")) {
        errno = EIO;
        return -1;
    }
    return rc;
}
