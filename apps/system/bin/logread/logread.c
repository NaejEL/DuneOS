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

static void copy_out(int fd)
{
    char buf[256];
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0) write(STDOUT_FILENO, buf, (size_t)n);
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
    while ((e = readdir(d)) != NULL) logread_add(&files, e->d_name);
    closedir(d);

    int last = -1;
    for (size_t i = 0; i < files.count; i++) {
        char path[96];
        snprintf(path, sizeof path, "%s/%s", base, files.name[i]);
        int fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        copy_out(fd);
        if (i + 1 == files.count) last = fd;
        else close(fd);
    }
    if (!follow || last < 0) {
        if (last >= 0) close(last);
        return;
    }

    int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
    for (;;) {
        char buf[128];
        ssize_t n = read(last, buf, sizeof buf);
        if (n > 0) write(STDOUT_FILENO, buf, (size_t)n);
        char c;
        if (read(STDIN_FILENO, &c, 1) > 0 && c == '\x03') break;
        if (n <= 0) usleep(100000);
    }
    fcntl(STDIN_FILENO, F_SETFL, flags);
    close(last);
}
