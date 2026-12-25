/*
 * apps/system/bin/sh/sh_rights.h, compiled from the shipped source: sh holds every
 * permission bit and opens on its own authority only under a local shell; under any other
 * parent it refuses what the mask it had before (FS_READ|FS_WRITE) refused.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "sh_rights.h"
#include "tassert.h"

static int         s_ppid;
static const char *s_status;

int __wrap_getppid(void) { return s_ppid; }

int __real_open(const char *path, int flags, ...);

int __wrap_open(const char *path, int flags, ...)
{
    if (strncmp(path, "/proc/", 6) != 0) return __real_open(path, flags);
    if (!s_status) { errno = ENOENT; return -1; }
    int p[2];
    if (pipe(p) != 0) return -1;
    if (write(p[1], s_status, strlen(s_status)) < 0) return -1;
    close(p[1]);
    return p[0];
}

static int local_under(int ppid, const char *status)
{
    s_ppid   = ppid;
    s_status = status;
    return sh_parent_is_local_shell();
}

static void test_the_parent_decides(void)
{
    CHECK(local_under(5, "Name:\tusb_shell\nState:\tS (sleeping)\n"));
    CHECK(local_under(5, "Name:\tuart_shell\n"));
    CHECK(local_under(5, "Name:\tjtag_shell\n"));
    CHECK(local_under(5, "Name:\tg_shell\n"));
    CHECK(!local_under(5, "Name:\ttelnetd\n"));
    CHECK(!local_under(5, "Name:\tsh\n"));
    CHECK(!local_under(5, "Name:\tusb_shell2\n"));
    CHECK(!local_under(5, "garbage\n"));
    CHECK(!local_under(5, NULL));
    CHECK(!local_under(1, "Name:\tusb_shell\n"));
}

static void test_a_restricted_sh_keeps_the_old_mask(void)
{
    s_sh_local = 0;
    CHECK(sh_open_refused("/sys/class/backlight/backlight0/brightness", O_WRONLY | O_TRUNC));
    CHECK(sh_open_refused("/dev/gpiochip0", O_RDWR));
    CHECK(sh_open_refused("/dev/fb0", O_WRONLY));
    CHECK(!sh_open_refused("/tmp/out", O_WRONLY | O_CREAT | O_TRUNC));
    CHECK(!sh_open_refused("/sd/log.txt", O_WRONLY | O_CREAT | O_APPEND));
    CHECK(!sh_open_refused("/sys/class/backlight/backlight0/brightness", O_RDONLY));

    s_sh_local = 1;
    CHECK(!sh_open_refused("/sys/class/backlight/backlight0/brightness", O_WRONLY | O_TRUNC));
    CHECK(!sh_open_refused("/dev/gpiochip0", O_RDWR));
}

int main(void)
{
    test_the_parent_decides();
    test_a_restricted_sh_keeps_the_old_mask();
    return t_report("test_sh_rights");
}
