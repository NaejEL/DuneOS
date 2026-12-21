/* Stands in for the kernel's /dev/ledstrip<N> ioctl in the SDK host tests (the
 * link wraps ioctl: sdk/led/led_strip.c asks LEDSTRIP_GET_INFO). */
#include "duneos/ledstrip.h"

#include <errno.h>
#include <stdarg.h>

duneos_ledstrip_info_t led_test_info = { 8, 0, 0, 255, 255, 200, 8 };
duneos_ledstrip_trigger_t led_test_trigger;
int led_test_trigger_calls;
int led_test_has_ring = 1;

int __wrap_ioctl(int fd, unsigned long request, ...);

int __wrap_ioctl(int fd, unsigned long request, ...)
{
    va_list ap;
    va_start(ap, request);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (fd < 0) {
        errno = EBADF;
        return -1;
    }
    if (request == LEDSTRIP_SET_TRIGGER && arg) {
        const duneos_ledstrip_trigger_t *t = arg;
        if (t->mode != 0 && !led_test_has_ring) {
            errno = ENOTSUP;
            return -1;
        }
        led_test_trigger = *t;
        led_test_trigger_calls++;
        return 0;
    }
    if (request != LEDSTRIP_GET_INFO || !arg) {
        errno = ENOTTY;
        return -1;
    }
    *(duneos_ledstrip_info_t *)arg = led_test_info;
    return 0;
}
