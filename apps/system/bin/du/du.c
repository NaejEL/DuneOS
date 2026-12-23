/*
 * du — summarise disk usage of a file tree, in 1K blocks. The walk and the flags live in
 * du_walk.c, which the host suite tests; this file is the filesystem and the output.
 */

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "du_walk.h"

#define DU_MAX_ARGS 16

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx;
    int fd = is_error ? STDERR_FILENO : STDOUT_FILENO;
    write(fd, line, strlen(line));
    write(fd, "\n", 1);
}

static int do_stat(void *ctx, const char *path, int *is_dir, uint64_t *size)
{
    (void)ctx;
    struct stat st;
    if (stat(path, &st) != 0) return -errno;
    *is_dir = S_ISDIR(st.st_mode);
    *size = (uint64_t)st.st_size;
    return 0;
}

static int do_scan(void *ctx, const char *path, du_visit_fn visit, void *vctx)
{
    (void)ctx;
    DIR *d = opendir(path);
    if (!d) return -errno;
    char child[DU_PATH_MAX];
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        int n = snprintf(child, sizeof child, "%s%s%s", path, strcmp(path, "/") ? "/" : "", e->d_name);
        if (n < 0 || n >= (int)sizeof child) continue;
        struct stat st;
        if (stat(child, &st) != 0) continue;
        visit(vctx, e->d_name, S_ISDIR(st.st_mode), (uint64_t)st.st_size);
    }
    closedir(d);
    return 0;
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[DU_MAX_ARGS]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, DU_MAX_ARGS);
    if (argc == 0) {
        duneos_bin_err("du", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(DU_EXIT_FAIL);
    }

    const du_env_t env = { .cwd = cwd, .stat = do_stat, .scan = do_scan, .say = say };
    int rc = du_run(&env, argc, argv);
    if (rc != DU_EXIT_OK) duneos_exit(rc);
}
