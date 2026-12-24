/*
 * sd — administer the SD card from the shell (SDTOOL-01, ADR 055).
 *
 *   sd info                          state, card, filesystem, USB holder, open handles
 *   sd eject | remount               release or bring back /sd (umount /sd, mount /sd)
 *   sd format [--label NAME] [--yes] erase and format; without --yes only says what
 *                                    would be erased
 *   sd check                         read-only: is /sd mounted and its root readable
 *
 * Exit status: 0 done, 1 refused or failed, 2 bad usage (format without --yes
 * included). The decisions and the texts live in sd_cli.c, which the host suite
 * tests; this file only talks to /dev/sdctl.
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/sd_ioctl.h>

#include "sd_cli.h"

extern void duneos_exit(int code);

static void say(const char *s)
{
    write(STDOUT_FILENO, s, strlen(s));
}

static void say_line(const char *s)
{
    say(s);
    say("\r\n");
}

static void hint(const char *s)
{
    write(STDERR_FILENO, s, strlen(s));
    write(STDERR_FILENO, "\r\n", 2);
}

static int refuse(sd_op_t op, int err, const sdctl_info_t *info)
{
    char m[224];
    duneos_bin_err("sd", sd_cli_message(op, err, info, m, sizeof m));
    return SD_EXIT_FAIL;
}

static const sdctl_info_t *read_info(int fd, sdctl_info_t *info)
{
    return ioctl(fd, SDCTL_GET_INFO, info) == 0 ? info : NULL;
}

static int show_info(int fd)
{
    sdctl_info_t info;
    if (!read_info(fd, &info)) return refuse(SD_OP_INFO, errno, NULL);
    char text[384];
    say(sd_cli_render_info(&info, text, sizeof text));
    return SD_EXIT_OK;
}

static int do_action(int fd, unsigned long req, void *arg, sd_op_t op, const char *done)
{
    if (ioctl(fd, req, arg) == 0) {
        say_line(done);
        return SD_EXIT_OK;
    }
    int err = errno;
    sdctl_info_t info;
    return refuse(op, err, read_info(fd, &info));
}

static int do_check(int fd)
{
    sdctl_info_t info;
    if (!read_info(fd, &info)) return refuse(SD_OP_CHECK, errno, NULL);
    if (info.state != SDCTL_STATE_MOUNTED) {
        char m[128];
        snprintf(m, sizeof m, "/sd is not mounted (%s)", sd_cli_state_text(info.state));
        duneos_bin_err("sd", m);
        return SD_EXIT_FAIL;
    }

    DIR *d = opendir("/sd");
    if (!d) return refuse(SD_OP_CHECK, errno, &info);
    int entries = 0;
    while (readdir(d)) entries++;
    closedir(d);

    char m[64];
    snprintf(m, sizeof m, "ok: /sd is mounted, %d entries in its root", entries);
    say_line(m);
    return SD_EXIT_OK;
}

static int do_format_plan(int fd, const sd_args_t *args)
{
    sdctl_info_t info;
    if (!read_info(fd, &info)) return refuse(SD_OP_INFO, errno, NULL);
    char text[320];
    say(sd_cli_render_plan(&info, args, text, sizeof text));
    return SD_EXIT_USAGE;
}

static int run(const sd_args_t *args)
{
    int fd = open("/dev/sdctl", O_RDWR);
    if (fd < 0) return refuse(SD_OP_OPEN, errno, NULL);

    int rc;
    switch (args->cmd) {
    case SD_CMD_EJECT:
        hint("hint: 'umount /sd' does this; 'sd eject' goes away in a later release");
        break;
    case SD_CMD_REMOUNT:
        hint("hint: 'mount /sd' does this; 'sd remount' goes away in a later release");
        break;
    case SD_CMD_FORMAT_DRY:
    case SD_CMD_FORMAT:
        hint("hint: 'umount /sd' then 'mkfs.vfat [-n LABEL] /dev/mmcblk0p1' does this; "
                 "'sd format' goes away in a later release");
        break;
    default:
        break;
    }
    switch (args->cmd) {
    case SD_CMD_INFO:
        rc = show_info(fd);
        break;
    case SD_CMD_EJECT:
        rc = do_action(fd, SDCTL_EJECT, NULL, SD_OP_EJECT, "SD card ejected");
        break;
    case SD_CMD_REMOUNT:
        rc = do_action(fd, SDCTL_REMOUNT, NULL, SD_OP_REMOUNT, "SD card mounted");
        break;
    case SD_CMD_CHECK:
        rc = do_check(fd);
        break;
    case SD_CMD_FORMAT_DRY:
        rc = do_format_plan(fd, args);
        break;
    case SD_CMD_FORMAT:
        rc = do_action(fd, SDCTL_FORMAT, args->has_label ? (void *)args->label : NULL,
                       SD_OP_FORMAT, "SD card formatted");
        if (rc == SD_EXIT_OK) show_info(fd);
        break;
    default:
        rc = SD_EXIT_USAGE;
        break;
    }
    close(fd);
    return rc;
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);

    if (argc > 1 && argv[1][0] == '-' && argv[1][1] && argv[1][1] != '-') {
        duneos_bin_badopt("sd", argv[1][1], SD_CLI_USAGE);
        duneos_exit(SD_EXIT_USAGE);
    }

    sd_args_t args;
    int rc = sd_cli_parse(argc, argv, &args);
    if (rc == SD_EXIT_OK || args.cmd == SD_CMD_FORMAT_DRY) {
        rc = run(&args);
    } else {
        write(STDERR_FILENO, SD_CLI_USAGE, strlen(SD_CLI_USAGE));
        write(STDERR_FILENO, "\r\n", 2);
    }
    if (rc != SD_EXIT_OK) duneos_exit(rc);
}
