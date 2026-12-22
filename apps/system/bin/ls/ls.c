#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>

#include <duneos/bin_args.h>

/* Kernel ABI: list active VFS mount points ("/", "/sd", "/tmp", "/dev"). */
extern int duneos_vfs_list_mounts(char (*out)[32], int max);

static void out(const char *s)           { write(STDOUT_FILENO, s, strlen(s)); }
static void outf(const char *fmt, ...)
{
    char buf[256]; va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap); out(buf);
}
static void errf(const char *fmt, ...)
{
    char buf[256]; va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap); write(STDERR_FILENO, buf, strlen(buf));
}

/* Render a byte count as a short human-readable string (1023, 4.0K, 12M…).
 * Integer math only — bins can't use double (the loader has no libgcc soft-float
 * helpers; __muldf3 & friends would be unresolved symbols at load time). */
static void human(long bytes, char *o, size_t osz)
{
    const char *u = "BKMGT";
    int  i = 0;
    long n = bytes, div = 1;
    while (n >= 1024 && u[i + 1]) { n /= 1024; div *= 1024; i++; }
    if (i == 0) { snprintf(o, osz, "%ld", bytes); return; }
    long whole = bytes / div;
    long tenth = (bytes * 10 / div) % 10;     /* one decimal place */
    if (whole < 10) snprintf(o, osz, "%ld.%ld%c", whole, tenth, u[i]);
    else            snprintf(o, osz, "%ld%c", whole, u[i]);
}

static void print_entry(const char *name, int is_dir, long size,
                        int long_fmt, int human_fmt)
{
    if (!long_fmt) { outf("%s%s\n", name, is_dir ? "/" : ""); return; }

    char sz[16];
    if (human_fmt) human(size, sz, sizeof(sz));
    else           snprintf(sz, sizeof(sz), "%ld", size);
    outf("%c %8s  %s%s\r\n", is_dir ? 'd' : '-', sz, name, is_dir ? "/" : "");
}

static int g_long, g_all, g_human, g_failed;

static void list_dir(const char *resolved)
{
    DIR *dir = opendir(resolved);
    if (!dir) {
        /* "/" is a real FS now (LittleFS root), so opendir normally succeeds;
         * only fall through to the mount-only view if it somehow can't. */
        if (strcmp(resolved, "/") != 0) {
            errf("ls: %s: %s\r\n", resolved, strerror(errno));
            g_failed = 1;
            return;
        }
    } else {
        struct dirent *ent;
        errno = 0;
        while ((ent = readdir(dir)) != NULL) {
            if (!g_all && ent->d_name[0] == '.') continue;   /* hide dotfiles */

            int  is_dir = 0;
            long size   = 0;
            char fpath[320];
            snprintf(fpath, sizeof(fpath), "%s/%s", resolved, ent->d_name);
            struct stat st;
            if (stat(fpath, &st) == 0) { is_dir = S_ISDIR(st.st_mode); size = (long)st.st_size; }

            print_entry(ent->d_name, is_dir, size, g_long, g_human);
            errno = 0;
        }
        if (errno != 0) {
            errf("ls: %s: %s\r\n", resolved, strerror(errno));
            g_failed = 1;
        }
        closedir(dir);
    }

    /* The overlay mounts (/sd /tmp /dev) are not physical entries in the root
     * directory — append them so `ls /` shows them like Linux mountpoint dirs. */
    if (strcmp(resolved, "/") == 0) {
        char mounts[8][32];
        int n = duneos_vfs_list_mounts(mounts, 8);
        for (int i = 0; i < n; i++) {
            if (strcmp(mounts[i], "/") == 0) continue;   /* root already listed */
            print_entry(mounts[i] + 1, 1, 0, g_long, g_human);
        }
    }
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[16]; char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, 16);
    if (argc == 0)
        errf("ls: warn: exec_args missing — using default cwd\r\n");

    const char *targets[16]; int nt = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1]) {
            for (const char *f = argv[i] + 1; *f; f++) {
                switch (*f) {
                case 'l': g_long = 1;  break;
                case 'a': g_all = 1;   break;
                case 'h': g_human = 1; break;
                default:
                    duneos_bin_badopt("ls", *f, "usage: ls [-lah] [path...]");
                    duneos_exit(1);
                }
            }
        } else if (nt < 16) {
            targets[nt++] = argv[i];
        }
    }

    if (nt == 0) { list_dir(cwd); if (g_failed) duneos_exit(1); return; }

    /* Each operand: a file prints its own line; a directory is listed (with a
     * "name:" header when more than one operand, like coreutils ls). */
    for (int i = 0; i < nt; i++) {
        char resolved[256];
        duneos_bin_resolve(targets[i], cwd, resolved, sizeof(resolved));

        struct stat st;
        if (strcmp(resolved, "/") != 0 && stat(resolved, &st) != 0) {
            errf("ls: %s: %s\r\n", targets[i], strerror(errno));
            g_failed = 1;
            continue;
        }
        int is_dir = (strcmp(resolved, "/") == 0) || S_ISDIR(st.st_mode);
        if (is_dir) {
            if (nt > 1) outf("%s%s:\r\n", targets[i], "");
            list_dir(resolved);
        } else {
            print_entry(targets[i], 0, (long)st.st_size, g_long, g_human);
        }
    }
    if (g_failed) duneos_exit(1);
}
