#include "tassert.h"
#include "df_fmt.h"

#include <string.h>

static char out[2048], err[512];

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx;
    char *dst = is_error ? err : out;
    strcat(dst, line);
    strcat(dst, "\n");
}

static int exists(void *ctx, const char *path)
{
    (void)ctx;
    return strcmp(path, "/nosuch") != 0 && strcmp(path, "/home/nosuch") != 0;
}

static int info(void *ctx, const char *path, uint64_t *total, uint64_t *freeb)
{
    (void)ctx;
    if (strncmp(path, "/tmp", 4) == 0 || strncmp(path, "/proc", 5) == 0 ||
        strncmp(path, "/sys", 4) == 0) return -95;
    if (strncmp(path, "/sd", 3) == 0) { *total = 4096ull * 1024 * 1024; *freeb = 1024ull * 1024 * 1024; return 0; }
    *total = 1000 * 1024;
    *freeb = 250 * 1024 + 1;
    return 0;
}

static int run(const char *mounts_text, int argc, char **argv)
{
    static df_mount_t mounts[8];
    int n = df_parse_mounts(mounts_text, mounts, 8);
    df_env_t env = { mounts, n, "/home", exists, info, say, NULL };
    out[0] = err[0] = '\0';
    return df_run(&env, argc, argv);
}

static const char *MOUNTS = "/dev/mtdblock3 / littlefs rw 0 0\n/dev/mmcblk0p1 /sd vfat rw 0 0\ntmpfs /tmp tmpfs rw 0 0\n"
                            "proc /proc proc rw 0 0\nsysfs /sys sysfs rw 0 0\n";

int main(void)
{
    df_mount_t m[8];
    CHECK_INT(df_parse_mounts(MOUNTS, m, 8), 5);
    CHECK_STR(m[1].dir, "/sd");
    CHECK_STR(df_mount_for(m, 3, "/sd/music/a.mp3")->dir, "/sd");
    CHECK_STR(df_mount_for(m, 3, "/sdx")->dir, "/");
    CHECK_STR(df_mount_for(m, 3, "/bin/ls")->dir, "/");

    char *plain[] = { "df" };
    CHECK_INT(run(MOUNTS, 1, plain), 0);
    CHECK(strncmp(out, "Filesystem           1K-blocks      Used Available Use% Mounted on\n", 63) == 0);
    CHECK(strstr(out, "/dev/mtdblock3") != NULL);
    CHECK(strstr(out, "tmpfs") == NULL);
    CHECK(strstr(out, "/proc") == NULL);
    CHECK(strstr(out, "/sys") == NULL);

    char *all[] = { "df", "-a" };
    CHECK_INT(run(MOUNTS, 2, all), 0);
    CHECK(strstr(out, "   - /proc\n") != NULL);
    CHECK(strstr(out, "   - /sys\n") != NULL);
    CHECK(strstr(out, "   - /tmp\n") != NULL);
    /* 1000 total, 250.001 free: used 749.999 K rounds up to 75% */
    CHECK(strstr(out, " 75% /\n") != NULL);

    char *hum[] = { "df", "-h", "/sd" };
    CHECK_INT(run(MOUNTS, 3, hum), 0);
    CHECK(strstr(out, "Size") != NULL);
    CHECK(strstr(out, "4.0G") != NULL);
    CHECK(strstr(out, " 75% /sd\n") != NULL);

    char *miss[] = { "df", "/nosuch" };
    CHECK_INT(run(MOUNTS, 2, miss), 1);
    CHECK(strstr(err, "df: /nosuch: No such file or directory") != NULL);

    char *tmp[] = { "df", "/tmp" };
    CHECK_INT(run(MOUNTS, 2, tmp), 0);
    CHECK(strstr(out, "tmpfs") != NULL);
    CHECK(strstr(out, "   - /tmp") != NULL);

    char *bad[] = { "df", "-x" };
    CHECK_INT(run(MOUNTS, 2, bad), 1);
    CHECK(strstr(err, "invalid option") != NULL);
    CHECK(strstr(err, "usage: df") != NULL);

    return t_report("test_df_fmt");
}
