/*
 * shot — screen capture (SHOTS-01, ADR 061).
 *
 *   shot arm        start recording what is drawn
 *   shot [STEM]     write /sd/shots/STEM-N.shot (STEM defaults to "screen")
 *   shot off        stop recording
 *
 * One line out: "shot: wrote PATH" or "shot: error: REASON". `dbt screenshot`
 * parses it.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/shot_ioctl.h>

#define DEFAULT_STEM "screen"

static void fail(int err)
{
    char m[64];
    const char *why = err == ENODATA ? "not armed" : strerror(err);
    snprintf(m, sizeof(m), "error: %s", why);
    duneos_bin_err("shot", m);
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 4);
    const char *arg = argc >= 2 ? argv[1] : DEFAULT_STEM;

    int fd = open("/dev/shot0", O_WRONLY);
    if (fd < 0) { fail(errno); return; }

    if (strcmp(arg, "arm") == 0) {
        if (ioctl(fd, SHOT_ARM, 0) != 0) fail(errno);
        else duneos_bin_err("shot", "armed");
    } else if (strcmp(arg, "off") == 0) {
        if (ioctl(fd, SHOT_OFF, 0) != 0) fail(errno);
        else duneos_bin_err("shot", "off");
    } else {
        shot_take_t t;
        memset(&t, 0, sizeof(t));
        if (strlen(arg) > SHOT_STEM_MAX || !shot_stem_valid(arg)) {
            fail(EINVAL);
        } else {
            memcpy(t.stem, arg, strlen(arg));
            if (ioctl(fd, SHOT_TAKE, &t) != 0) {
                fail(errno);
            } else {
                char m[SHOT_PATH_MAX + 8];
                snprintf(m, sizeof(m), "wrote %s", t.path);
                duneos_bin_err("shot", m);
            }
        }
    }
    close(fd);
}
