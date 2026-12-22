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

#include "duneos/libdune.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#define BACKLIGHT_SYS       "/sys/class/backlight/backlight0/"
#define BACKLIGHT_PREF_BUF  16

static int read_uint(int fd, uint32_t *out)
{
    char    buf[BACKLIGHT_PREF_BUF];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    if (n <= 0)
        return n < 0 ? -errno : -EIO;
    buf[n] = '\0';
    uint32_t v = 0;
    for (const char *p = buf; *p >= '0' && *p <= '9'; p++)
        v = v * 10u + (uint32_t)(*p - '0');
    *out = v;
    return 0;
}

int backlight_open(void)
{
    int fd = open(BACKLIGHT_SYS "brightness", O_RDWR);
    return fd < 0 ? -errno : fd;
}

int backlight_dimmable(int fd)
{
    (void)fd;
    int mfd = open(BACKLIGHT_SYS "max_brightness", O_RDONLY);
    if (mfd < 0)
        return -errno;
    uint32_t max = 0;
    int rc = read_uint(mfd, &max);
    close(mfd);
    return rc < 0 ? rc : (max > 1u ? 1 : 0);
}

int backlight_get(int fd, uint32_t *pct)
{
    if (lseek(fd, 0, SEEK_SET) < 0)
        return -errno;
    return read_uint(fd, pct);
}

static int write_level(int fd, uint32_t v)
{
    char buf[BACKLIGHT_PREF_BUF];
    int  n = snprintf(buf, sizeof(buf), "%u\n", (unsigned)v);
    return write(fd, buf, (size_t)n) == n ? 0 : -errno;
}

/* A switch-only backlight reports max_brightness 1 and refuses a percentage. */
int backlight_set(int fd, uint32_t pct)
{
    int rc = write_level(fd, pct);
    if (rc == -EINVAL && pct > 1u)
        rc = write_level(fd, 1u);
    return rc;
}

int backlight_apply_saved(void)
{
    char val[BACKLIGHT_PREF_BUF];
    uint32_t pct;
    if (duneos_pref_get(BACKLIGHT_PREF_KEY, val, sizeof(val)) != 0 ||
        !backlight_pref_parse(val, &pct))
        return -ENOENT;
    int fd = open(BACKLIGHT_SYS "brightness", O_WRONLY);
    if (fd < 0)
        return -errno;
    int rc = backlight_set(fd, pct);
    close(fd);
    return rc;
}

#endif
