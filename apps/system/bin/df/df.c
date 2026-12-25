/*
 * df — report filesystem usage in 1K blocks, from /proc/mounts and the kernel's block
 * accounting. The table and the flags live in df_fmt.c, which the host suite tests.
 */

#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include <duneos/bin_args.h>

#include "df_fmt.h"

extern int duneos_fs_info(const char *path, uint64_t *total, uint64_t *freeb);

#define DF_MAX_ARGS   16
#define DF_MAX_MOUNTS 14   /* the kernel table, DUNEOS_VFS_MOUNT_MAX */
#define MOUNTS_MAX    512

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx;
    int fd = is_error ? STDERR_FILENO : STDOUT_FILENO;
    write(fd, line, strlen(line));
    write(fd, "\n", 1);
}

static int exists(void *ctx, const char *path)
{
    (void)ctx;
    struct stat st;
    return strcmp(path, "/") == 0 || stat(path, &st) == 0;
}

static int info(void *ctx, const char *path, uint64_t *total, uint64_t *freeb)
{
    (void)ctx;
    return duneos_fs_info(path, total, freeb);
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[DF_MAX_ARGS]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, DF_MAX_ARGS);
    if (argc == 0) {
        duneos_bin_err("df", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(DF_EXIT_FAIL);
    }

    char text[MOUNTS_MAX];
    text[0] = '\0';
    int truncated = 0;
    int fd = open("/proc/mounts", O_RDONLY);
    if (fd >= 0) {
        int n = (int)read(fd, text, sizeof(text) - 1);
        close(fd);
        text[n > 0 ? n : 0] = '\0';
        truncated = n >= (int)sizeof(text) - 1;
    }
    df_mount_t mounts[DF_MAX_MOUNTS];
    int n_mounts = df_parse_mounts(text, mounts, DF_MAX_MOUNTS);
    if (truncated || n_mounts == DF_MAX_MOUNTS)
        duneos_bin_err("df", "mount table too long, the listing is incomplete");

    const df_env_t env = {
        .mounts = mounts, .n_mounts = n_mounts, .cwd = cwd,
        .exists = exists, .info = info, .say = say,
    };
    int rc = df_run(&env, argc, argv);
    if (rc == DF_EXIT_OK && (truncated || n_mounts == DF_MAX_MOUNTS)) rc = DF_EXIT_FAIL;
    if (rc != DF_EXIT_OK) duneos_exit(rc);
}
