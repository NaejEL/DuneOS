/*
 * getentropy() for apps: bounds and pointer check here, the bytes from the HAL.
 */
#include <errno.h>

#include "duneos/hal_random.h"
#include "duneos/supervisor.h"

int duneos_getentropy(void *buf, size_t len)
{
    if (len > DUNEOS_GETENTROPY_MAX) {
        errno = EINVAL;
        return -1;
    }
    if (len == 0) return 0;
    if (!duneos_supervisor_check_app_writable_ptr(buf, len)) {
        errno = EFAULT;
        return -1;
    }
    duneos_hal_random_fill(buf, len);
    return 0;
}
