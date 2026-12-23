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
#define USAGE "usage: shot [arm | off | STEM]"

static void fail(int err)
{
    char m[64];
    const char *why = err == ENODATA ? "not armed" : strerror(err);
    snprintf(m, sizeof(m), "error: %s", why);
    duneos_bin_err("shot", m);
    duneos_exit(1);
}

static void say(const char *msg)
{
    char m[SHOT_PATH_MAX + 16];
    int n = snprintf(m, sizeof(m), "shot: %s\r\n", msg);
    write(STDOUT_FILENO, m, (size_t)(n < (int)sizeof(m) ? n : (int)sizeof(m) - 1));
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 4);
    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "", &o) != 0) { duneos_bin_badopt("shot", o.bad, USAGE); duneos_exit(1); }
    if (argc - o.argi > 1) { duneos_bin_err("shot", USAGE); duneos_exit(1); }
    const char *arg = argc > o.argi ? argv[o.argi] : DEFAULT_STEM;

    int fd = open("/dev/shot0", O_WRONLY);
    if (fd < 0) { fail(errno); return; }

    if (strcmp(arg, "arm") == 0) {
        if (ioctl(fd, SHOT_ARM, 0) != 0) fail(errno);
        else say("armed");
    } else if (strcmp(arg, "off") == 0) {
        if (ioctl(fd, SHOT_OFF, 0) != 0) fail(errno);
        else say("off");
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
                say(m);
            }
        }
    }
    close(fd);
}
