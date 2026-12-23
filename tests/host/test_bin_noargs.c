/*
 * SHELL-ARGS-01: stop, start and restart run as host processes (the bin_ls
 * pattern) with the exec-args file missing, or holding only argv[0]. A missing
 * file means the shell never delivered the arguments: the bin says so, exits
 * non-zero and never reaches the supervisor.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "tassert.h"

static char g_dir[64];

/* Runs ./bin_<cmd> with T_ARGS at `args`; returns its exit status, stdout in out. */
static int run_bin(const char *cmd, const char *args, char *out, size_t outsz)
{
    int p[2];
    if (pipe(p) != 0) exit(2);
    pid_t pid = fork();
    if (pid == 0) {
        setenv("T_ARGS", args, 1);
        dup2(p[1], STDOUT_FILENO);
        dup2(p[1], STDERR_FILENO);
        close(p[0]);
        close(p[1]);
        char exe[64];
        snprintf(exe, sizeof(exe), "./bin_%s", cmd);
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
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static void test_missing_file(void)
{
    static const char *const cmds[] = { "stop", "start", "restart" };
    char missing[96];
    snprintf(missing, sizeof(missing), "%s/missing", g_dir);
    for (unsigned i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        char out[256], want[96];
        int st = run_bin(cmds[i], missing, out, sizeof(out));
        snprintf(want, sizeof(want), "%s: no arguments received \xe2\x80\x94 command not run\r\n",
                 cmds[i]);
        CHECK_STR(out, want);
        CHECK(st != 0);
        CHECK(strstr(out, "SUPERVISOR-CALL") == NULL);
    }
}

static void test_only_argv0_still_fails_with_usage(void)
{
    static const char *const cmds[] = { "stop", "start", "restart" };
    char path[96];
    snprintf(path, sizeof(path), "%s/argv0", g_dir);
    for (unsigned i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        FILE *f = fopen(path, "w");
        fprintf(f, "/\n1\n%s\n", cmds[i]);
        fclose(f);
        char out[256], want[96];
        int st = run_bin(cmds[i], path, out, sizeof(out));
        snprintf(want, sizeof(want), "%s: usage: %s <name>\r\n", cmds[i], cmds[i]);
        CHECK_STR(out, want);
        CHECK_INT(st, 1);
        CHECK(strstr(out, "SUPERVISOR-CALL") == NULL);
    }
    unlink(path);
}

int main(void)
{
    snprintf(g_dir, sizeof(g_dir), "/tmp/duneos_noargs_XXXXXX");
    if (!mkdtemp(g_dir)) { perror("mkdtemp"); return 2; }
    test_missing_file();
    test_only_argv0_still_fails_with_usage();
    rmdir(g_dir);
    return t_report("test_bin_noargs");
}
