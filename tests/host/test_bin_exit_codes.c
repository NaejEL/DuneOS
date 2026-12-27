/*
 * LINUX-01 Scope 4/5: the exit status of the real /bin sources, run as host
 * processes (the bin_ls pattern), and the stream their diagnostics use.
 *
 * Operand failure is 1 and every other operand is still processed; a usage
 * error or an unknown option is the BusyBox applet status (1, but 2 for grep);
 * grep is 0 on a match, 1 on none, 2 on a bad pattern or any unreadable file.
 * A diagnostic is on stderr and never on stdout.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "tassert.h"

static char g_dir[64];
static char g_out[1024], g_err[1024];
static const char *g_stdin = "/dev/null";

static void slurp(int fd, char *buf, size_t sz)
{
    size_t len = 0;
    ssize_t r;
    while (len + 1 < sz && (r = read(fd, buf + len, sz - 1 - len)) > 0) len += (size_t)r;
    buf[len] = '\0';
    close(fd);
}

/* Runs ./bin_<words[0]> with the exec-args file holding `words`; stdout and
 * stderr land in g_out and g_err. Returns the exit status. */
static int run(const char *words)
{
    char tmp[256], args[96];
    snprintf(tmp, sizeof(tmp), "%s", words);
    const char *w[12];
    int n = 0;
    for (char *t = strtok(tmp, " "); t && n < 12; t = strtok(NULL, " ")) w[n++] = t;
    snprintf(args, sizeof(args), "%s/.args", g_dir);
    FILE *f = fopen(args, "w");
    fprintf(f, "%s\n%d\n", g_dir, n);
    for (int i = 0; i < n; i++) fprintf(f, "%s\n", w[i]);
    fclose(f);

    int po[2], pe[2];
    if (pipe(po) != 0 || pipe(pe) != 0) exit(2);
    pid_t pid = fork();
    if (pid == 0) {
        setenv("T_ARGS", args, 1);
        dup2(po[1], STDOUT_FILENO);
        dup2(pe[1], STDERR_FILENO);
        close(po[0]); close(po[1]); close(pe[0]); close(pe[1]);
        if (!freopen(g_stdin, "r", stdin)) _exit(126);
        char exe[64];
        snprintf(exe, sizeof(exe), "./bin_%s", w[0]);
        execl(exe, exe, (char *)NULL);
        _exit(127);
    }
    close(po[1]); close(pe[1]);
    slurp(po[0], g_out, sizeof(g_out));
    slurp(pe[0], g_err, sizeof(g_err));
    int st = 0;
    waitpid(pid, &st, 0);
    unlink(args);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* One line in a words template: "%D" stands for the scratch directory. */
static int runf(const char *tmpl)
{
    char words[256];
    int o = 0;
    for (const char *p = tmpl; *p && o + 1 < (int)sizeof(words); p++) {
        if (p[0] == '%' && p[1] == 'D') {
            o += snprintf(words + o, sizeof(words) - (size_t)o, "%s", g_dir);
            p++;
        } else {
            words[o++] = *p;
        }
    }
    words[o] = '\0';
    return run(words);
}

static void put(const char *name, const char *text)
{
    char path[128];
    snprintf(path, sizeof(path), "%s/%s", g_dir, name);
    FILE *f = fopen(path, "w");
    fputs(text, f);
    fclose(f);
}

static int exists(const char *name)
{
    char path[128];
    snprintf(path, sizeof(path), "%s/%s", g_dir, name);
    return access(path, F_OK) == 0;
}

static void remove_all(void)
{
    static const char *const names[] = { "a", "b", "x", "new", "t" };
    char path[128];
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", g_dir, names[i]);
        unlink(path);
    }
    snprintf(path, sizeof(path), "%s/d", g_dir);
    rmdir(path);
}

static void make_fixtures(void)
{
    char path[128];
    remove_all();
    put("a", "alpha\n");
    put("b", "beta\n");
    snprintf(path, sizeof(path), "%s/d", g_dir);
    mkdir(path, 0777);
}

/* A diagnostic: on stderr, prefixed by the command, nothing on stdout. */
static void diag_on_stderr(const char *cmd)
{
    char prefix[32];
    snprintf(prefix, sizeof(prefix), "%s: ", cmd);
    CHECK(strstr(g_err, prefix) != NULL);
    CHECK(strstr(g_out, prefix) == NULL);
}

/* head and tail take -N as -n N, from a file and from standard input; anything else that
 * starts with a digit is refused. */
static void test_head_tail_dash_count(void)
{
    make_fixtures();
    put("t", "one\ntwo\nthree\n");
    char in[128];
    snprintf(in, sizeof(in), "%s/t", g_dir);

    CHECK_INT(runf("head -1 %D/t"), 0);
    CHECK_STR(g_out, "one\n");
    CHECK_INT(runf("head -0 %D/t"), 0);
    CHECK_STR(g_out, "");
    CHECK_INT(runf("tail -1 %D/t"), 0);
    CHECK_STR(g_out, "three\n");
    CHECK_INT(runf("tail -2 %D/t"), 0);
    CHECK_STR(g_out, "two\nthree\n");

    g_stdin = in;
    CHECK_INT(runf("head -2"), 0);
    CHECK_STR(g_out, "one\ntwo\n");
    CHECK_INT(runf("tail -2"), 0);
    CHECK_STR(g_out, "two\nthree\n");
    CHECK_INT(runf("tail"), 0);
    CHECK_STR(g_out, "one\ntwo\nthree\n");
    g_stdin = "/dev/null";

    static const char *const refused[] = {
        "head -1x %D/t", "head -n 1 -1 %D/t", "head -9999999999 %D/t",
        "tail -1x %D/t", "tail -f -1 %D/t", "tail -9999999999 %D/t",
    };
    for (unsigned i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        CHECK_INT(runf(refused[i]), 1);
        CHECK(strstr(g_err, "invalid option") != NULL);
        CHECK_STR(g_out, "");
    }
}

/* `..` leaves the directory whatever the file system knows of it. */
static void test_parent_paths(void)
{
    char words[160];
    make_fixtures();
    CHECK_INT(run("cat d/../a"), 0);
    CHECK_STR(g_out, "alpha\n");
    CHECK_INT(run("cat d/.././b"), 0);
    CHECK_STR(g_out, "beta\n");
    snprintf(words, sizeof(words), "cat ../%s/a", strrchr(g_dir, '/') + 1);
    CHECK_INT(run(words), 0);
    CHECK_STR(g_out, "alpha\n");
}

static void test_sha256sum(void)
{
    static const char alpha[] = "b6a98d9ce9a2d9149288fa3df42d377c3e42737afdcdaf714e33c0a100b51060";
    char in[128], want[96];
    make_fixtures();
    snprintf(in, sizeof(in), "%s/a", g_dir);
    g_stdin = in;
    snprintf(want, sizeof(want), "%s  -\n", alpha);
    CHECK_INT(run("sha256sum"), 0);
    CHECK_STR(g_out, want);
    CHECK_INT(run("sha256sum -"), 0);
    CHECK_STR(g_out, want);
    snprintf(want, sizeof(want), "%s  a\n", alpha);
    CHECK_INT(run("sha256sum a"), 0);
    CHECK_STR(g_out, want);
    g_stdin = "/dev/null";
    CHECK_INT(run("sha256sum missing a"), 1);
    CHECK_STR(g_out, want);
    diag_on_stderr("sha256sum");
}

static void test_grep_statuses(void)
{
    make_fixtures();
    CHECK_INT(runf("grep alpha %D/a"), 0);
    CHECK_STR(g_out, "alpha\n");
    CHECK_STR(g_err, "");

    CHECK_INT(runf("grep zzz %D/a"), 1);
    CHECK_STR(g_out, "");
    CHECK_STR(g_err, "");

    CHECK_INT(runf("grep [ %D/a"), 2);
    diag_on_stderr("grep");
    CHECK(strstr(g_err, "bad pattern") != NULL);

    CHECK_INT(runf("grep alpha %D/a %D/missing"), 2);
    CHECK(strstr(g_out, "alpha") != NULL);
    diag_on_stderr("grep");

    CHECK_INT(runf("grep alpha %D/missing"), 2);
    diag_on_stderr("grep");

    CHECK_INT(runf("grep"), 2);
    diag_on_stderr("grep");

    CHECK_INT(runf("grep -Z alpha %D/a"), 2);
    CHECK_STR(g_out, "");
    CHECK(strstr(g_err, "invalid option -- 'Z'") != NULL);
}

static void test_operand_failures(void)
{
    make_fixtures();

    CHECK_INT(runf("cat %D/a %D/missing %D/b"), 1);
    CHECK_STR(g_out, "alpha\nbeta\n");
    diag_on_stderr("cat");
    CHECK_INT(runf("cat %D/a %D/b"), 0);

    CHECK_INT(runf("rm %D/missing"), 1);
    diag_on_stderr("rm");
    CHECK_INT(runf("rm -f %D/missing"), 0);
    CHECK_INT(runf("rm %D/missing %D/b"), 1);
    CHECK(!exists("b"));

    CHECK_INT(runf("mkdir %D/d"), 1);
    diag_on_stderr("mkdir");
    CHECK_INT(runf("mkdir %D/d %D/new"), 1);
    CHECK_INT(runf("mkdir -p %D/d"), 0);

    CHECK_INT(runf("mv %D/missing %D/x"), 1);
    diag_on_stderr("mv");

    CHECK_INT(runf("wc %D/missing %D/a"), 1);
    CHECK(strstr(g_out, "/a") != NULL);
    diag_on_stderr("wc");

    CHECK_INT(runf("head %D/missing %D/a"), 1);
    CHECK(strstr(g_out, "alpha") != NULL);
    diag_on_stderr("head");

    CHECK_INT(runf("tail %D/missing"), 1);
    diag_on_stderr("tail");

    CHECK_INT(runf("find %D/missing"), 1);
    diag_on_stderr("find");

    CHECK_INT(runf("du %D/missing"), 1);
    diag_on_stderr("du");

    CHECK_INT(runf("df %D/missing"), 1);
    diag_on_stderr("df");

    CHECK_INT(runf("cp %D/missing %D/x"), 1);
    diag_on_stderr("cp");

    CHECK_INT(runf("sed s/a/b/ %D/missing %D/a"), 1);
    CHECK_STR(g_out, "blpha\n");
    diag_on_stderr("sed");

    CHECK_INT(runf("touch %D/missing/x %D/t"), 1);
    diag_on_stderr("touch");
    CHECK(exists("t"));

    CHECK_INT(runf("ls %D/missing"), 1);
    diag_on_stderr("ls");
}

static void test_unknown_option_is_a_usage_error(void)
{
    static const char *const cmds[] = {
        "cat", "mkdir", "mv", "rm", "wc", "head", "tail", "find", "du", "df",
        "cp", "sed", "touch", "ls", "service",
    };
    make_fixtures();
    for (unsigned i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        char words[256];
        snprintf(words, sizeof(words), "%s -Z %s/a %s/b", cmds[i], g_dir, g_dir);
        int st = run(words);
        if (st != 1) fprintf(stderr, "  %s -Z: status %d\n", cmds[i], st);
        CHECK_INT(st, 1);
        CHECK_STR(g_out, "");
        CHECK(strstr(g_err, cmds[i]) == g_err);
    }
    CHECK(exists("a") && exists("b"));
}

static void test_usage_without_operands(void)
{
    static const char *const cmds[] = { "mkdir", "mv", "rm", "touch", "cp", "sed",
                                         "service" };
    make_fixtures();
    for (unsigned i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        int st = run(cmds[i]);
        if (st != 1) fprintf(stderr, "  %s: status %d\n", cmds[i], st);
        CHECK_INT(st, 1);
        CHECK_STR(g_out, "");
        diag_on_stderr(cmds[i]);
    }
}

#define CALL "SUPERVISOR-CALL "

/* `service`'s statuses: 0 done or nothing to do, 1 failed, 2 unknown action, 3 stopped. */
static void test_service(void)
{
    static const char *const usage[] = { "service up", "service up stop now", "service --status-all up" };
    char init[128], card[128];
    snprintf(init, sizeof(init), "%s/a", g_dir);
    snprintf(card, sizeof(card), "%s/b", g_dir);
    setenv("T_INIT", init, 1);
    setenv("T_INIT_SD", card, 1);
    make_fixtures();
    put("a", "services:\n  # - path: /bin/hidden.dap\n  - path: /bin/up.dap\n    restart: always\n"
             "  - restart: no\n    path: bin/once.dap\r\n");
    put("b", "services:\n- path: /sd/bin/once.dap\n- path: /sd/bin/nomem.dap");

    CHECK_INT(run("service --status-all"), 0);
    CHECK_STR(g_out, " [ + ]  up\r\n [ + ]  shell\r\n [ + ]  job\r\n [ - ]  down\r\n"
                     " [ - ]  once\r\n [ - ]  nomem\r\n");

    CHECK_INT(run("service up status"), 0);
    CHECK_STR(g_out, "up is running (restart: always, restarts: 3)\r\n");
    CHECK_INT(run("service down status"), 3);
    CHECK_STR(g_out, "down is stopped\r\n");
    CHECK_INT(run("service once status"), 3);

    CHECK_INT(run("service down start"), 0);
    CHECK_STR(g_out, CALL "start down\ndown started\r\n");
    CHECK_INT(run("service up start"), 0);
    CHECK(strstr(g_out, "up is already running") != NULL);
    CHECK_INT(run("service once start"), 0);   /* the flash's entry, not the card's */
    CHECK_STR(g_out, CALL "start once\n" CALL "launch /bin/once.dap\nonce started\r\n");
    CHECK_INT(run("service nomem start"), 1);
    CHECK_STR(g_err, "service: nomem: out of memory\r\n");

    CHECK_INT(run("service up stop"), 0);
    CHECK_STR(g_out, CALL "stop up\nup stopped\r\n");
    CHECK_INT(run("service down stop"), 0);
    CHECK(strstr(g_out, "down is not running") != NULL);
    CHECK_INT(run("service shell stop"), 1);
    CHECK_STR(g_err, "service: shell is this shell\r\n");

    CHECK_INT(run("service up restart"), 0);
    CHECK_STR(g_out, CALL "restart up\nup restarting\r\n");
    CHECK_INT(run("service down restart"), 0);
    CHECK_STR(g_out, CALL "restart down\n" CALL "start down\ndown started\r\n");
    CHECK_INT(run("service job restart"), 1);
    diag_on_stderr("service");

    static const char *const verbs[] = { "start", "stop", "restart", "status" };
    for (unsigned i = 0; i < 4; i++) {
        char words[64];
        snprintf(words, sizeof(words), "service hidden %s", verbs[i]);
        CHECK_INT(run(words), 1);
        CHECK_STR(g_err, "service: hidden: unrecognized service\r\n");
    }
    CHECK_INT(run("service up reload"), 2);
    CHECK_STR(g_out, "");
    diag_on_stderr("service");
    CHECK_INT(run("service up --full-restart"), 1);
    CHECK_STR(g_err, "service: --full-restart is not supported\r\n");
    for (unsigned i = 0; i < sizeof(usage) / sizeof(usage[0]); i++) {
        CHECK_INT(run(usage[i]), 1);
        CHECK_STR(g_out, "");
        CHECK(strstr(g_err, "usage: service") != NULL);
    }
}

int main(void)
{
    snprintf(g_dir, sizeof(g_dir), "/tmp/duneos_exitcodes_XXXXXX");
    if (!mkdtemp(g_dir)) { perror("mkdtemp"); return 2; }
    test_grep_statuses();
    test_head_tail_dash_count();
    test_operand_failures();
    test_unknown_option_is_a_usage_error();
    test_usage_without_operands();
    test_service();
    test_parent_paths();
    test_sha256sum();
    remove_all();
    rmdir(g_dir);
    return t_report("test_bin_exit_codes");
}
