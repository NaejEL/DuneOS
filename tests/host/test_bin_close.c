/*
 * SD-ESP32-01: cp and touch run as host processes (the bin_ls pattern) with a
 * close() that fails with EIO. A write the file system only takes at close is
 * lost when that error is dropped, so each bin prints one diagnostic and exits
 * non-zero; with close succeeding both stay silent and exit 0.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "tassert.h"

static char g_dir[64];

static void write_args(const char *path, const char *words)
{
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s", words);
    const char *w[8];
    int n = 0;
    for (char *t = strtok(tmp, " "); t && n < 8; t = strtok(NULL, " ")) w[n++] = t;
    FILE *f = fopen(path, "w");
    fprintf(f, "%s\n%d\n", g_dir, n);
    for (int i = 0; i < n; i++) fprintf(f, "%s\n", w[i]);
    fclose(f);
}

static int run_bin(const char *cmd, const char *words, int fail_close, char *out, size_t outsz)
{
    char args[96];
    snprintf(args, sizeof(args), "%s/.args", g_dir);
    write_args(args, words);
    int p[2];
    if (pipe(p) != 0) exit(2);
    pid_t pid = fork();
    if (pid == 0) {
        setenv("T_ARGS", args, 1);
        if (fail_close) setenv("T_CLOSE_FAIL", "1", 1);
        dup2(p[1], STDOUT_FILENO);
        dup2(p[1], STDERR_FILENO);
        close(p[0]);
        close(p[1]);
        char exe[64];
        snprintf(exe, sizeof(exe), "./bin_%s_eio", cmd);
        execl(exe, exe, (char *)NULL);
        _exit(127);
    }
    close(p[1]);
    size_t len = 0;
    ssize_t r;
    while (len + 1 < outsz && (r = read(p[0], out + len, outsz - 1 - len)) > 0) len += (size_t)r;
    out[len] = '\0';
    close(p[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    unlink(args);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int lines(const char *s)
{
    int n = 0;
    for (; *s; s++) if (*s == '\n') n++;
    return n;
}

static void test_cp_reports_a_failed_close(void)
{
    char src[96], dst[96], words[300], out[512];
    snprintf(src, sizeof(src), "%s/src", g_dir);
    snprintf(dst, sizeof(dst), "%s/dst", g_dir);
    FILE *f = fopen(src, "w");
    fputs("payload", f);
    fclose(f);
    snprintf(words, sizeof(words), "cp %s %s", src, dst);

    int st = run_bin("cp", words, 1, out, sizeof(out));
    CHECK(st != 0);
    CHECK_INT(lines(out), 1);
    CHECK(strstr(out, "cp: ") == out);
    CHECK(strstr(out, dst) != NULL);
    CHECK(strstr(out, "write failed on close") != NULL);

    st = run_bin("cp", words, 0, out, sizeof(out));
    CHECK_INT(st, 0);
    CHECK_STR(out, "");
    unlink(src);
    unlink(dst);
}

static void test_touch_reports_a_failed_close(void)
{
    char file[96], words[300], out[512];
    snprintf(file, sizeof(file), "%s/new", g_dir);
    snprintf(words, sizeof(words), "touch %s", file);

    int st = run_bin("touch", words, 1, out, sizeof(out));
    CHECK(st != 0);
    CHECK_INT(lines(out), 1);
    CHECK(strstr(out, "touch: ") == out);
    CHECK(strstr(out, "write failed on close") != NULL);
    unlink(file);

    st = run_bin("touch", words, 0, out, sizeof(out));
    CHECK_INT(st, 0);
    CHECK_STR(out, "");
    unlink(file);
}

int main(void)
{
    snprintf(g_dir, sizeof(g_dir), "/tmp/duneos_binclose_XXXXXX");
    if (!mkdtemp(g_dir)) { perror("mkdtemp"); return 2; }
    test_cp_reports_a_failed_close();
    test_touch_reports_a_failed_close();
    rmdir(g_dir);
    return t_report("test_bin_close");
}
