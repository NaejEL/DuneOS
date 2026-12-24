/*
 * ls — list directory contents. The flags and the text of an entry live in ls_fmt.c, which
 * the host suite tests.
 */

#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE   /* DT_REG and DT_DIR of <dirent.h> */
#endif

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "ls_fmt.h"

/* Kernel ABI: list active VFS mount points ("/", "/sd", "/tmp", "/dev"). */
extern int duneos_vfs_list_mounts(char (*out)[32], int max);

static ls_opts_t g_opts;
static int g_failed;

static void put(const char *s)
{
    write(STDOUT_FILENO, s, strlen(s));
}

static void err(const char *what, int e)
{
    char m[300];
    snprintf(m, sizeof m, "%s: %s", what, strerror(e));
    duneos_bin_err("ls", m);
    g_failed = 1;
}

static void print_entry(const char *name, int is_dir, int is_exec, uint64_t size, int64_t mtime)
{
    char line[320];
    ls_format(&g_opts, name, is_dir, is_exec, size, mtime, line, sizeof line);
    put(line);
    put("\n");
}

static void list_dir(const char *resolved)
{
    DIR *dir = opendir(resolved);
    if (!dir) {
        if (strcmp(resolved, "/") != 0) {
            err(resolved, errno);
            return;
        }
    } else {
        struct dirent *ent;
        errno = 0;
        while ((ent = readdir(dir)) != NULL) {
            if (!g_opts.all && ent->d_name[0] == '.') continue;

            int is_dir = ent->d_type == DT_DIR, is_exec = 0;
            uint64_t size = 0;
            int64_t mtime = 0;
            if (ls_needs_stat(&g_opts, ent->d_type)) {
                char fpath[320];
                snprintf(fpath, sizeof fpath, "%s%s%s", resolved, strcmp(resolved, "/") ? "/" : "", ent->d_name);
                struct stat st;
                if (stat(fpath, &st) == 0) {
                    is_dir = S_ISDIR(st.st_mode);
                    is_exec = (st.st_mode & 0111) != 0;
                    size = (uint64_t)st.st_size;
                    mtime = (int64_t)st.st_mtime;
                }
            }
            print_entry(ent->d_name, is_dir, is_exec, size, mtime);
            errno = 0;
        }
        if (errno != 0) err(resolved, errno);
        closedir(dir);
    }

    /* The overlay mounts (/sd /tmp /dev) are not entries of the root directory. */
    if (strcmp(resolved, "/") == 0) {
        char mounts[8][32];
        int n = duneos_vfs_list_mounts(mounts, 8);
        for (int i = 0; i < n; i++) {
            if (strcmp(mounts[i], "/") == 0) continue;
            print_entry(mounts[i] + 1, 1, 0, 0, 0);
        }
    }
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[16]; char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, 16);
    if (argc == 0) duneos_bin_err("ls", "warn: exec_args missing \xe2\x80\x94 using default cwd");

    int first = 1;
    int bad = argc ? ls_parse(argc, argv, &g_opts, &first) : 0;
    if (bad) {
        duneos_bin_badopt("ls", (char)bad, LS_USAGE);
        duneos_exit(LS_EXIT_USAGE);
    }

    if (first >= argc) {
        list_dir(cwd);
        if (g_failed) duneos_exit(LS_EXIT_FAIL);
        return;
    }

    int many = argc - first > 1;
    for (int i = first; i < argc; i++) {
        char resolved[256];
        duneos_bin_resolve(argv[i], cwd, resolved, sizeof(resolved));

        struct stat st;
        int root = strcmp(resolved, "/") == 0;
        if (!root && stat(resolved, &st) != 0) {
            err(argv[i], errno);
            continue;
        }
        if (root || S_ISDIR(st.st_mode)) {
            if (many) {
                put(argv[i]);
                put(":\n");
            }
            list_dir(resolved);
        } else {
            print_entry(argv[i], 0, (st.st_mode & 0111) != 0, (uint64_t)st.st_size, (int64_t)st.st_mtime);
        }
    }
    if (g_failed) duneos_exit(LS_EXIT_FAIL);
}
