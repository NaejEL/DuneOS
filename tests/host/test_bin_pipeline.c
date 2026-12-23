/*
 * SHELL-SPAWN-01 board run 2: the real ls, grep and wc sources, each a host
 * process, joined by pipes the way the shell joins them, with the argv the
 * shell builds (shell_stream_stage_input) in the exec-args file each reads.
 * What the shell prints for `ls /bin | wc -l`, `| grep ba`, `| grep ba | wc -l`
 * and `| grep a | grep b | wc -l` is what the last process writes here.
 */
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <sys/stat.h>

#include <stdio.h>
#include <duneos/bin_args.h>
#include "shell_wait.h"
#include "tassert.h"

void duneos_exit(int code) { exit(code); }

#define NAMES 12

static const char *k_names[NAMES] = {
    "battery.dap", "battery_pub.dap", "cat.dap", "cp.dap", "df.dap", "grep.dap",
    "ls.dap", "wc.dap", "baz.dap", "sed.dap", "head.dap", "tail.dap",
};

static char g_dir[64];

static void make_dir(void)
{
    snprintf(g_dir, sizeof(g_dir), "/tmp/duneos_binpipe_XXXXXX");
    if (!mkdtemp(g_dir)) { perror("mkdtemp"); exit(2); }
    for (int i = 0; i < NAMES; i++) {
        char p[128];
        snprintf(p, sizeof(p), "%s/%s", g_dir, k_names[i]);
        close(open(p, O_WRONLY | O_CREAT, 0644));
    }
}

static void remove_dir(void)
{
    for (int i = 0; i < NAMES; i++) {
        char p[128];
        snprintf(p, sizeof(p), "%s/%s", g_dir, k_names[i]);
        unlink(p);
    }
    for (int i = 0; i < 4; i++) {
        char p[128];
        snprintf(p, sizeof(p), "%s/.args%d", g_dir, i);
        unlink(p);
    }
    rmdir(g_dir);
}

/* One stage: `cmdline` words, plus the input argument the shell would append. */
static void write_args(const char *path, const char *words, const char *in)
{
    char buf[512];
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s", words);
    const char *w[16];
    int n = 0;
    for (char *t = strtok(tmp, " "); t && n < 14; t = strtok(NULL, " ")) w[n++] = t;
    if (in) w[n++] = in;
    int o = snprintf(buf, sizeof(buf), "%s\n%d\n", g_dir, n);
    for (int i = 0; i < n; i++) o += snprintf(buf + o, sizeof(buf) - (size_t)o, "%s\n", w[i]);
    FILE *f = fopen(path, "w");
    fputs(buf, f);
    fclose(f);
}

static int g_raw_args;

/* Runs the pipeline `stages` (each "bin words"); returns the last stage's stdout. */
static void run(const char *const *stages, int ns, char *out, size_t outsz)
{
    int  rd_prev = -1;
    pid_t pids[4];
    int  last_rd = -1;
    for (int i = 0; i < ns; i++) {
        int p[2];
        if (pipe(p) != 0) exit(2);
        char args[96];
        snprintf(args, sizeof(args), "%s/.args%d", g_dir, i);
        char bin[32], words[128];
        sscanf(stages[i], "%31s", bin);
        snprintf(words, sizeof(words), "%s", stages[i]);
        write_args(args, words, g_raw_args ? NULL : shell_stream_stage_input(i, NULL));
        pids[i] = fork();
        if (pids[i] == 0) {
            setenv("T_ARGS", args, 1);
            if (rd_prev >= 0) dup2(rd_prev, 0);
            else close(0);
            dup2(p[1], STDOUT_FILENO);
            close(p[0]); close(p[1]);
            char exe[64];
            snprintf(exe, sizeof(exe), "./bin_%s", bin);
            execl(exe, exe, (char *)NULL);
            _exit(127);
        }
        close(p[1]);
        if (rd_prev >= 0) close(rd_prev);
        rd_prev = p[0];
        last_rd = p[0];
    }
    size_t len = 0;
    ssize_t r;
    while (len + 1 < outsz && (r = read(last_rd, out + len, outsz - 1 - len)) > 0) len += (size_t)r;
    out[len] = '\0';
    close(last_rd);
    for (int i = 0; i < ns; i++) waitpid(pids[i], NULL, 0);
}

static int lines_of(const char *s);

static void run_plain(const char *const *stage, char *out, size_t outsz)
{
    g_raw_args = 1;
    run(stage, 1, out, outsz);
    g_raw_args = 0;
}

static int lines_of(const char *s)
{
    int n = 0;
    for (; *s; s++) if (*s == '\n') n++;
    return n;
}

static void test_ls_one_entry_per_line(void)
{
    char out[1024];
    const char *st[] = { "ls ." };
    run(st, 1, out, sizeof(out));
    CHECK_INT(lines_of(out), NAMES);
    CHECK(strstr(out, "battery.dap\n") != NULL);
}

static void test_two_stage_count(void)
{
    char out[1024];
    const char *st[] = { "ls .", "wc -l" };
    run(st, 2, out, sizeof(out));
    CHECK(strstr(out, "/dev/shellpipe") == NULL);
    CHECK_INT(atoi(out), NAMES);
    CHECK_INT(lines_of(out), 1);
}

static void test_two_stage_filter(void)
{
    char out[1024];
    const char *st[] = { "ls .", "grep ba" };
    run(st, 2, out, sizeof(out));
    CHECK_INT(lines_of(out), 3);
    CHECK(strstr(out, "battery.dap\n") != NULL);
    CHECK(strstr(out, "baz.dap\n") != NULL);
    CHECK(strstr(out, "cat.dap") == NULL);
}

static void test_three_stage_filter_count(void)
{
    char out[1024];
    const char *st[] = { "ls .", "grep ba", "wc -l" };
    run(st, 3, out, sizeof(out));
    CHECK_INT(atoi(out), 3);
    CHECK(strstr(out, "/dev/shellpipe") == NULL);
}

static void test_four_stage_filter_count(void)
{
    char out[1024];
    const char *st[] = { "ls .", "grep a", "grep b", "wc -l" };
    run(st, 4, out, sizeof(out));
    CHECK_INT(atoi(out), 3);
    CHECK(strstr(out, "/dev/shellpipe") == NULL);
}

static void test_redirect_input_is_stdin(void)
{
    char src[160], words[256], out[256];
    snprintf(src, sizeof(src), "%s/in.txt", g_dir);
    FILE *f = fopen(src, "w");
    fputs("a\nb\nc\nd\ne\n", f);
    fclose(f);
    snprintf(words, sizeof(words), "wc -l %s %s", SHELL_STDIN_MARK, src);
    const char *st[] = { words };
    run_plain(st, out, sizeof(out));
    CHECK_INT(atoi(out), 5);
    CHECK_INT(lines_of(out), 1);
    CHECK(strstr(out, "in.txt") == NULL);
    unlink(src);
}

/* The fd table is global (ESP-IDF VFS): a stage that moved its input onto fd 0
 * would replace the one every other task, the shell included, reads. */
static void test_input_never_touches_fd0(void)
{
    char src[160], args[160];
    snprintf(src, sizeof(src), "%s/pipe_src", g_dir);
    snprintf(args, sizeof(args), "%s/.args_inproc", g_dir);
    FILE *f = fopen(src, "w");
    fputs("x\n", f);
    fclose(f);
    write_args(args, "wc", "/dev/shellpipe");
    setenv("T_ARGS", args, 1);
    setenv("T_PIPE", src, 1);

    struct stat before, after;
    CHECK_INT(fstat(0, &before), 0);
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE], *argv[8], *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, 8);
    CHECK_INT(argc, 1);
    CHECK_INT(fstat(0, &after), 0);
    CHECK(before.st_ino == after.st_ino && before.st_dev == after.st_dev);
    CHECK(duneos_bin_stdin_fd != 0);
    char c = 0;
    CHECK_INT(read(duneos_bin_stdin_fd, &c, 1), 1);
    CHECK_INT(c, 'x');
    close(duneos_bin_stdin_fd);
    unlink(src);
    unlink(args);
}

static void test_long_listing_through_stages(void)
{
    char out[1024];
    const char *st[] = { "ls long", "grep a", "grep b", "wc -l" };
    char d[160];
    snprintf(d, sizeof(d), "%s/long", g_dir);
    mkdir(d, 0755);
    int want = 0;
    for (int i = 0; i < 300; i++) {
        char p[220];
        int ab = i % 3 == 0;
        snprintf(p, sizeof(p), "%s/entry_%03d_%s.dap", d, i, ab ? "ab" : "zz");
        want += ab;
        close(open(p, O_WRONLY | O_CREAT, 0644));
    }
    run(st, 4, out, sizeof(out));
    CHECK_INT(atoi(out), want);
    DIR *dir = opendir(d);
    struct dirent *e;
    while ((e = readdir(dir))) {
        char p[512];
        snprintf(p, sizeof(p), "%s/%s", d, e->d_name);
        unlink(p);
    }
    closedir(dir);
    rmdir(d);
}

static void test_stage_input_argument(void)
{
    CHECK(shell_stream_stage_input(0, NULL) == NULL);
    CHECK_STR(shell_stream_stage_input(0, "in.txt"), "in.txt");
    CHECK_STR(shell_stream_stage_input(1, NULL), "/dev/shellpipe");
    CHECK_STR(shell_stream_stage_input(2, ""), "/dev/shellpipe");
}

int main(void)
{
    make_dir();
    test_stage_input_argument();
    test_input_never_touches_fd0();
    test_long_listing_through_stages();
    test_redirect_input_is_stdin();
    test_ls_one_entry_per_line();
    test_two_stage_count();
    test_two_stage_filter();
    test_three_stage_filter_count();
    test_four_stage_filter_count();
    remove_dir();
    return t_report("test_bin_pipeline");
}
