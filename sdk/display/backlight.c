#include "duneos/backlight.h"

bool backlight_pref_parse(const char *s, uint32_t *pct)
{
    if (!s || !*s)
        return false;
    uint32_t v = 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9')
            return false;
        v = v * 10u + (uint32_t)(*p - '0');
        if (v > BACKLIGHT_PREF_MAX)
            return false;
    }
    if (v < BACKLIGHT_PREF_MIN)
        return false;
    *pct = v;
    return true;
}

#ifndef BACKLIGHT_PURE_ONLY

#include "duneos/backlight_ioctl.h"
#include "duneos/libdune.h"

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#define BACKLIGHT_DEV       "/dev/backlight0"
#define BACKLIGHT_PREF_BUF  16

int backlight_open(void)
{
    int fd = open(BACKLIGHT_DEV, O_RDWR);
    return fd < 0 ? -errno : fd;
}

int backlight_dimmable(int fd)
{
    backlight_info_t info;
    if (ioctl(fd, BACKLIGHT_GET_INFO, &info) != 0)
        return -errno;
    return info.dimmable ? 1 : 0;
}

int backlight_get(int fd, uint32_t *pct)
{
    return ioctl(fd, BACKLIGHT_GET, pct) == 0 ? 0 : -errno;
}

int backlight_set(int fd, uint32_t pct)
{
    return ioctl(fd, BACKLIGHT_SET, &pct) == 0 ? 0 : -errno;
}

int backlight_apply_saved(void)
{
    char val[BACKLIGHT_PREF_BUF];
    uint32_t pct;
    if (duneos_pref_get(BACKLIGHT_PREF_KEY, val, sizeof(val)) != 0 ||
        !backlight_pref_parse(val, &pct))
        return -ENOENT;
    int fd = backlight_open();
    if (fd < 0)
        return fd;
    int rc = backlight_set(fd, pct);
    close(fd);
    return rc;
}

#endif
