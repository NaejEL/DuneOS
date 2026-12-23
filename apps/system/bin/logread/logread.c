/*
 * logread — print the userspace logs (ADR 038), the counterpart of `klog`.
 *
 * Reads the active log directory: /sd/log when an SD card is mounted, else /log. The flags
 * and the file ordering live in logread_cli.c, which the host suite tests.
 */

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "logread_cli.h"

extern int usleep(unsigned int useconds);

static void base_dir(char *o, size_t osz)
{
    struct stat st;
    if (stat("/sd", &st) == 0 && S_ISDIR(st.st_mode)) snprintf(o, osz, "/sd/log");
    else                                              snprintf(o, osz, "/log");
}

static long copy_out(int fd)
{
    char buf[256];
    ssize_t n;
    long total = 0;
    while ((n = read(fd, buf, sizeof buf)) > 0) {
        write(STDOUT_FILENO, buf, (size_t)n);
        total += n;
    }
    return total;
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);

    int follow;
    int bad = logread_parse(argc, argv, &follow);
    if (bad == '-') {
        duneos_bin_err("logread", LOGREAD_USAGE);
        duneos_exit(LOGREAD_EXIT_USAGE);
    }
    if (bad) {
        duneos_bin_badopt("logread", (char)bad, LOGREAD_USAGE);
        duneos_exit(LOGREAD_EXIT_USAGE);
    }

    char base[64];
    base_dir(base, sizeof base);
    DIR *d = opendir(base);
    if (!d) {
        char m[96];
        snprintf(m, sizeof m, "no logs yet (%s)", base);
        duneos_bin_err("logread", m);
        duneos_exit(LOGREAD_EXIT_FAIL);
    }
    static logread_files_t files;
    files.count = 0;
    struct dirent *e;
    int dropped = 0;
    while ((e = readdir(d)) != NULL)
        if (logread_add(&files, e->d_name) < 0) dropped = 1;
    closedir(d);
    if (dropped) duneos_bin_err("logread", "more than 16 log files, the last ones are not read");

    long off[LOGREAD_MAX_FILES] = { 0 };
    for (size_t i = 0; i < files.count; i++) {
        char path[96];
        snprintf(path, sizeof path, "%s/%s", base, files.name[i]);
        int fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        off[i] = copy_out(fd);
        close(fd);
    }
    if (!follow) {
        if (dropped) duneos_exit(LOGREAD_EXIT_FAIL);
        return;
    }

    int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
    for (;;) {
        long grew = 0;
        for (size_t i = 0; i < files.count; i++) {
            char path[96];
            snprintf(path, sizeof path, "%s/%s", base, files.name[i]);
            int fd = open(path, O_RDONLY);
            if (fd < 0) continue;
            struct stat st;
            if (fstat(fd, &st) == 0) off[i] = logread_resume_offset(off[i], (long)st.st_size);
            if (lseek(fd, off[i], SEEK_SET) >= 0) {
                long n = copy_out(fd);
                off[i] += n;
                grew += n;
            }
            close(fd);
        }
        char c;
        if (read(STDIN_FILENO, &c, 1) > 0 && c == '\x03') break;
        if (grew == 0) usleep(100000);
    }
    fcntl(STDIN_FILENO, F_SETFL, flags);
}
