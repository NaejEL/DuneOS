/*
 * SCRIPT-01: the shipped shell interpreter (apps/system/shell_core/shell_cmds.c,
 * #included) against stand-ins for what it calls: the console, the filesystem
 * (a sandbox directory), the heap (counted) and child launch (stub commands
 * that record their argv and print a scripted line).
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "duneos/abi.h"
#include "duneos/glob.h"
#include "duneos/tmpfs_store.h"
#include "shell_bg.h"
#include "shell_complete.h"
#include "shell_exec_args.h"
#include "shell_redir_policy.h"
#include "shell_run_path.h"
#include "shell_script.h"
#include "shell_wait.h"
#include "tassert.h"

/* ----- the console ------------------------------------------------------- */

static char s_cwd[256] = "/";
static char g_out[16384];
static int  g_out_len;

static void out_append(const char *d, int n)
{
    if (g_out_len + n >= (int)sizeof(g_out)) return;
    memcpy(g_out + g_out_len, d, (size_t)n);
    g_out_len += n;
    g_out[g_out_len] = '\0';
}

static void sh_out(const char *s)   { out_append(s, (int)strlen(s)); }
static void sh_outln(const char *s) { sh_out(s); out_append("\n", 1); }
static void sh_write(const char *d, int len) { out_append(d, len); }
static int  g_ctrlc_in;
static int  sh_poll_ctrl_c(void)
{
    if (g_ctrlc_in > 0 && --g_ctrlc_in == 0) return 1;
    return 0;
}

/* ----- the heap, counted -------------------------------------------------- */

static int g_live;
static size_t g_bytes, g_peak;   /* live heap bytes, and the most since g_peak was cleared */

#define HEAP_TRACK 64
static struct { char *p; size_t n; } g_blk[HEAP_TRACK];

static int in_heap(const void *p)
{
    for (int i = 0; i < HEAP_TRACK; i++)
        if (g_blk[i].p && (const char *)p >= g_blk[i].p && (const char *)p < g_blk[i].p + g_blk[i].n) return 1;
    return 0;
}


static void *t_malloc(size_t n)
{
    size_t *h = malloc(n + sizeof(size_t) * 2);
    if (!h) return NULL;
    h[0] = n;
    g_live++;
    g_bytes += n;
    if (g_bytes > g_peak) g_peak = g_bytes;
    for (int i = 0; i < HEAP_TRACK; i++)
        if (!g_blk[i].p) { g_blk[i].p = (char *)(h + 2); g_blk[i].n = n; break; }
    return h + 2;
}

static void t_free(void *p)
{
    if (!p) return;
    for (int i = 0; i < HEAP_TRACK; i++) if (g_blk[i].p == p) g_blk[i].p = NULL;
    g_bytes -= ((size_t *)p)[-2];
    free((size_t *)p - 2);
    g_live--;
}

/* ----- the filesystem: a sandbox directory -------------------------------- */

static char g_root[256];

static const char *real(const char *path, char *buf, size_t n)
{
    snprintf(buf, n, "%s%s", g_root, path);
    return buf;
}

static int t_open(const char *path, int flags, ...)
{
    char b[512];
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    return open(real(path, b, sizeof(b)), flags, mode);
}
static int t_stat(const char *path, struct stat *st)
{
    char b[512];
    return stat(real(path, b, sizeof(b)), st);
}
static int t_unlink(const char *path)
{
    char b[512];
    return unlink(real(path, b, sizeof(b)));
}
static DIR *t_opendir(const char *path)
{
    char b[512];
    return opendir(real(path, b, sizeof(b)));
}

/* The app-bounds rule of the kernel's read(): a destination on the kernel heap
 * (a malloc of an app with no heap pool) is refused with EFAULT. */
static int g_efault;
static ssize_t t_read(int fd, void *buf, size_t n)
{
    if (in_heap(buf)) { g_efault++; errno = EFAULT; return -1; }
    return read(fd, buf, n);
}

/* ----- the kernel calls the shell makes ------------------------------------ */

#define malloc(n)          t_malloc(n)
#define free(p)            t_free(p)
#define open(...)          t_open(__VA_ARGS__)
#define stat(p, s)         t_stat(p, s)
#define unlink(p)          t_unlink(p)
#define opendir(p)         t_opendir(p)
#define read(f, b, n)      t_read(f, b, n)

static int g_exited;
void duneos_exit(int code) { (void)code; g_exited++; }
int esp_get_free_heap_size(void) { return 100000; }

int  duneos_loader_load(const char *path, duneos_app_t **out) { (void)path; (void)out; return -1; }
void duneos_loader_unload(duneos_app_t *app) { (void)app; }
int  duneos_supervisor_launch(const char *path) { (void)path; return -1; }
int  duneos_supervisor_list_slots(void *out, int count) { (void)out; (void)count; return 0; }
const duneos_app_manifest_t *duneos_loader_get_manifest(const duneos_app_t *app) { (void)app; return NULL; }

#define MAX_ARGS 24
static char g_argv[MAX_ARGS][64];
static int  g_argc;
static int  g_ext_status;
static char g_child[64];
static int  g_spawns;

/* The children the shell started, with their own pid, argv and scripted life:
 * "instant" ones (ext, cat, wc, ls, rec) answer and end at their first wait;
 * "job" runs until the test ends it with child_end(), and delivers g_job_out
 * through the sink, 512 B per wait like the kernel's relay. */
#define MAX_CH 16
typedef struct {
    int  used, pid, instant, ended, code, outlen, outpos, argc, end_after;
    char name[32];
    char argv[MAX_ARGS][64];
    char out[2048];
} ch_t;
static ch_t g_ch[MAX_CH];
static int  g_next_pid = 100;
static char g_job_out[2048];
static int  g_job_outlen;
static int  g_stops[32], g_nstops;
static int  g_wait_calls;
static int  g_spawn_fail;         /* errno the next spawns fail with, 0 for none */
static int  g_job_end_after;      /* the next "job" child ends after this many waits */
static int  g_live_at_spawn;      /* the most children alive when one started */
static int  g_spawn_log[32], g_nlog;

static ch_t *ch_find(int pid)
{
    for (int i = 0; i < MAX_CH; i++) if (g_ch[i].used && g_ch[i].pid == pid) return &g_ch[i];
    return NULL;
}

static int ch_live(void)
{
    int n = 0;
    for (int i = 0; i < MAX_CH; i++) n += g_ch[i].used;
    return n;
}

static void child_end(int pid, int code)
{
    ch_t *c = ch_find(pid);
    if (c) { c->ended = 1; c->code = code; }
}

static void ch_reset(void)
{
    memset(g_ch, 0, sizeof(g_ch));
    g_job_outlen = 0;
    g_nstops = 0;
    g_wait_calls = 0;
    g_live_at_spawn = 0;
    g_nlog = 0;
    g_ctrlc_in = 0;
    g_spawns = 0;
    g_spawn_fail = 0;
    g_job_end_after = 0;
    g_next_pid = 100;
}

int duneos_child_spawn_piped(const char *path, int *pid, int upstream, int pipe_out)
{
    (void)upstream; (void)pipe_out;
    const char *base = strrchr(path, '/');
    snprintf(g_child, sizeof(g_child), "%.60s", base ? base + 1 : path);
    char *dot = strstr(g_child, ".dap");
    if (dot) *dot = '\0';
    g_spawns++;

    char b[512];
    FILE *f = fopen(real("/tmp/.exec_args", b, sizeof(b)), "r");
    g_argc = 0;
    if (f) {
        char line[64];
        int  n = 0;
        if (fgets(line, sizeof(line), f) && fgets(line, sizeof(line), f)) n = atoi(line);
        while (g_argc < n && g_argc < MAX_ARGS && fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\n")] = '\0';
            snprintf(g_argv[g_argc++], sizeof(g_argv[0]), "%.63s", line);
        }
        fclose(f);
    }

    if (g_spawn_fail) return -g_spawn_fail;
    int live = ch_live();
    if (live + 1 > g_live_at_spawn) g_live_at_spawn = live + 1;
    ch_t *c = NULL;
    for (int i = 0; i < MAX_CH && !c; i++) if (!g_ch[i].used) c = &g_ch[i];
    if (!c || ch_live() >= 6) return -EBUSY;
    memset(c, 0, sizeof(*c));
    c->used = 1;
    c->pid = g_next_pid++;
    snprintf(c->name, sizeof(c->name), "%s", g_child);
    c->argc = g_argc;
    memcpy(c->argv, g_argv, sizeof(c->argv));
    c->instant = strcmp(g_child, "job") != 0;
    if (!c->instant) {
        memcpy(c->out, g_job_out, (size_t)g_job_outlen);
        c->outlen = g_job_outlen;
        g_job_outlen = 0;
        c->end_after = g_job_end_after;
        g_job_end_after = 0;
    }
    if (g_nlog < 32) g_spawn_log[g_nlog++] = c->pid;
    *pid = c->pid;
    return 0;
}

static int count_lines(const char *path)
{
    char b[512];
    FILE *f = fopen(real(path, b, sizeof(b)), "r");
    int n = 0, c;
    if (!f) return -1;
    while ((c = fgetc(f)) != EOF) n += c == '\n';
    fclose(f);
    return n;
}

static void instant_output(ch_t *c)
{
    char line[256] = "";
    if (strcmp(c->name, "ext") == 0) {
        for (int i = 1; i < c->argc; i++) {
            if (i > 1) strcat(line, " ");
            strcat(line, c->argv[i]);
        }
        strcat(line, "\n");
    } else if (strcmp(c->name, "cat") == 0 && c->argc >= 2) {
        char b[512];
        FILE *f = fopen(real(c->argv[c->argc - 1], b, sizeof(b)), "r");
        size_t n = f ? fread(line, 1, sizeof(line) - 1, f) : 0;
        line[n] = '\0';
        if (f) fclose(f);
    } else if (strcmp(c->name, "wc") == 0 && c->argc >= 2) {
        snprintf(line, sizeof(line), "%d\n", count_lines(c->argv[c->argc - 1]));
    }
    c->outlen = (int)strlen(line);
    memcpy(c->out, line, (size_t)c->outlen);
    c->ended = 1;
    c->code = g_ext_status;
}

int duneos_child_wait(int pid, int *code, void (*sink)(const char *, int, void *), void *ctx,
                      uint32_t timeout_ms)
{
    (void)timeout_ms;
    g_wait_calls++;
    ch_t *c = ch_find(pid);
    if (!c) return -ECHILD;
    if (c->instant && !c->ended) instant_output(c);
    if (c->end_after && --c->end_after == 0) { c->ended = 1; c->code = 0; }
    if (c->outpos < c->outlen) {
        int n = c->outlen - c->outpos;
        if (n > 512) n = 512;
        if (sink) sink(c->out + c->outpos, n, ctx);
        c->outpos += n;
    }
    if (c->ended && c->outpos >= c->outlen) {
        *code = c->code;
        c->used = 0;
        return 0;
    }
    return -ETIMEDOUT;
}

int duneos_child_stop(int pid)
{
    if (g_nstops < 32) g_stops[g_nstops++] = pid;
    child_end(pid, 143);
    return 0;
}

/* The shipped interpreter. */
#include "shell_cmds.c"

/* ----- helpers ------------------------------------------------------------- */

static int rm_cb(const char *p, const struct stat *sb, int flag, struct FTW *ftw)
{
    (void)sb; (void)flag; (void)ftw;
    return remove(p);
}

static void put_file(const char *path, const char *text)
{
    char b[512];
    FILE *f = fopen(real(path, b, sizeof(b)), "w");
    if (!f) { perror(b); exit(2); }
    fputs(text, f);
    fclose(f);
}

static void put_dir(const char *path)
{
    char b[512];
    mkdir(real(path, b, sizeof(b)), 0755);
}

static const char *slurp(const char *path)
{
    static char buf[4096];
    char b[512];
    FILE *f = fopen(real(path, b, sizeof(b)), "r");
    size_t n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
    if (f) fclose(f);
    buf[n] = '\0';
    return buf;
}

static void reset(void)
{
    while (s_funcs) func_unlink(s_funcs);
    s_nvars = 0;
    s_status = 0;
    s_loop_ctl = LOOP_NONE;
    g_ext_status = 0;
    g_out_len = 0;
    g_out[0] = '\0';
    g_argc = 0;
    g_exited = 0;
    g_efault = 0;
    ch_reset();
    snprintf(s_cwd, sizeof(s_cwd), "/");
}

static void forget_funcs(void)
{
    while (s_funcs) func_unlink(s_funcs);
}

/* Runs `text` as one typed line (or block) and returns what it printed. */
static const char *run(const char *text)
{
    char *buf = malloc(strlen(text) + 1);
    if (getenv("TRACE")) fprintf(stderr, "   run: %s\n", text);
    strcpy(buf, text);
    g_out_len = 0;
    g_out[0] = '\0';
    exec_line(buf);
    free(buf);
    return g_out;
}

/* The same, adding to what the console already shows. */
static void run_more(const char *text)
{
    char *buf = malloc(strlen(text) + 1);
    strcpy(buf, text);
    exec_line(buf);
    free(buf);
}

/* ----- positional parameters ------------------------------------------------ */

static void test_params(void)
{
    reset();
    CHECK_STR(run("f() { echo \"$#:$1:$2\"; }; f a 'b c'"), "2:a:b c\n");
    CHECK_STR(run("f() { echo $1abc; }; f X"), "Xabc\n");
    CHECK_STR(run("f() { echo $10; }; f X"), "X0\n");
    CHECK_STR(run("echo \"$#\""), "0\n");
    CHECK_STR(run("echo \"[$1]\""), "[]\n");
}

static void test_at(void)
{
    reset();
    CHECK_STR(run("f() { for a in \"$@\"; do echo \"[$a]\"; done; }; f x 'y z'"), "[x]\n[y z]\n");
    CHECK_STR(run("f() { for a in $@; do echo \"[$a]\"; done; }; f x 'y z'"), "[x]\n[y z]\n");
    run("f() { rec \"$@\"; }; f p 'q r'");
    CHECK_STR(g_child, "rec");
    CHECK_INT(g_argc, 3);
    CHECK_STR(g_argv[0], "rec");
    CHECK_STR(g_argv[1], "p");
    CHECK_STR(g_argv[2], "q r");
    CHECK_STR(run("f() { echo p$@q; }; f a b"), "pa bq\n");
    CHECK_STR(run("f() { x=\"$@\"; echo \"$x\"; }; f a b"), "a b\n");
    run("f() { rec \"$@\"; }; f");
    CHECK_INT(g_argc, 1);
}

static void test_shift(void)
{
    reset();
    CHECK_STR(run("f() { shift; echo \"$#:$1\"; }; f a b c"), "2:b\n");
    CHECK_STR(run("f() { shift 2; echo \"$#:$1\"; }; f a b c"), "1:c\n");
    CHECK_STR(run("f() { shift 5; echo \"$?:$#:$1\"; }; f a b"), "1:2:a\n");
    CHECK_STR(run("f() { shift 0; echo \"$#\"; }; f a b"), "2\n");
    CHECK_STR(run("g() { echo $1; }; f() { g z; echo $1; shift; echo \"$#\"; }; f a"), "z\na\n0\n");
    CHECK_STR(run("f() { shift; }; f a b; echo \"$#:$?\""), "0:0\n");
    CHECK_STR(run("shift; echo $?"), "1\n");
}

/* ----- functions ----------------------------------------------------------- */

static void test_capture_respects_app_bounds(void)
{
    reset();
    CHECK_STR(run("echo A$(echo hi)B"), "AhiB\n");
    CHECK_STR(run("x=$(echo one two); echo \"$x\""), "one two\n");
    CHECK_STR(run("f() { echo in-f; }; y=$(f); echo $y"), "in-f\n");
    CHECK_STR(run("echo $(echo $(echo deep))"), "deep\n");
    CHECK_INT(g_efault, 0);
}

static void test_define_and_call(void)
{
    reset();
    CHECK_STR(run("f() { echo hi; }; echo \"$?\""), "0\n");
    CHECK_STR(run("f"), "hi\n");
    CHECK_STR(run("f() { return 3; }; f; echo $?"), "3\n");
    CHECK_STR(run("f() { test 1 = 2; }; f; echo $?"), "1\n");
    CHECK_STR(run("f() { test 1 = 1; }; if f; then echo y; else echo n; fi"), "y\n");
    CHECK_STR(run("f() { test 1 = 2; }; if f; then echo y; else echo n; fi"), "n\n");
    CHECK_STR(run("f() { echo 1; }; f() { echo 2; }; f"), "2\n");
    CHECK_STR(run("f() { echo one; echo two; }\nf"), "one\ntwo\n");
    CHECK_STR(run("f() {\n  echo a\n  echo b\n}\nf"), "a\nb\n");
    CHECK_STR(run("g()\n{\n  echo c\n}\ng"), "c\n");
    CHECK_STR(run("h ( ) { echo d; }; h"), "d\n");
    CHECK_STR(run("f() { }; f; echo $?"), "0\n");
    CHECK_STR(run("if test 1 = 1; then f() { echo inif; }; fi; f"), "inif\n");
    CHECK_STR(run("f() { g() { echo inner; }; }; f; g"), "inner\n");
}

static void test_local(void)
{
    reset();
    CHECK_STR(run("x=1; f() { local x=2; echo $x; }; f; echo $x"), "2\n1\n");
    CHECK_STR(run("f() { local y=5; echo $y; }; f; set"), "5\nx=1\n");
    CHECK_STR(run("g() { echo $x; }; f() { local x=7; g; }; f; echo $x"), "7\n1\n");
    CHECK_STR(run("f() { local x; echo \"[$x]\"; x=9; }; f; echo $x"), "[]\n1\n");
    CHECK_STR(run("f() { local x=3 x=4; echo $x; }; f; echo $x"), "4\n1\n");
    CHECK_STR(run("local z=1; echo $?"), "local: not in a function\n1\n");
    CHECK_INT(s_nvars, 1);

    reset();
    char b[512] = "";
    for (int i = 0; i < SH_MAXVARS; i++) {
        char t[32];
        snprintf(t, sizeof(t), "v%d=1; ", i);
        strcat(b, t);
    }
    strcat(b, "f() { local nn=1; echo st=$?; }; f");
    const char *o = run(b);
    CHECK(strstr(o, "local: no room for another variable") != NULL);
    CHECK(strstr(o, "st=1\n") != NULL);
    CHECK_INT(s_nvars, SH_MAXVARS);
}

static void test_return(void)
{
    reset();
    CHECK_STR(run("f() { test 1 = 2; return; }; f; echo $?"), "1\n");
    CHECK_STR(run("f() { return 300; }; f; echo $?"), "44\n");
    put_file("/tmp/ret.txt", "echo a\nreturn 4\necho b\n");
    CHECK_STR(run("source /tmp/ret.txt; echo $?"), "a\n4\n");
    CHECK_STR(run("return; echo $?"), "return: not in a function or script\n1\n");
    CHECK_STR(run("f() { for i in 1 2 3; do if test $i = 2; then return 9; fi; echo $i; done; echo after; }; f; echo $?"),
              "1\n9\n");
    CHECK_STR(run("f() { while test 1 = 1; do return 5; done; }; f; echo $?"), "5\n");
    CHECK_STR(run("f() { for i in 1 2; do return; done; }; f; for j in 1 2; do echo $j; done"), "1\n2\n");
    CHECK_STR(run("f() { break; }; for i in 1 2; do f; echo $i; done"), "1\n2\n");
    CHECK_STR(run("f() { continue; echo x; }; for i in 1 2; do f; echo $i; done"), "x\n1\nx\n2\n");
    CHECK_STR(run("f() { echo a; return 0; echo b; }; f && echo ok"), "a\nok\n");
}

static void test_reserved_and_shadow(void)
{
    reset();
    static const char *const r[] = { "break", "continue", "exit", "return", "shift", "local",
                                     "source", ".", "set" };
    for (unsigned i = 0; i < sizeof(r) / sizeof(r[0]); i++) {
        char t[64];
        snprintf(t, sizeof(t), "%s() { echo x; }; echo $?", r[i]);
        if (r[i][0] == '.') continue;
        const char *o = run(t);
        CHECK(strstr(o, "cannot define a function of this name") != NULL);
        CHECK(strstr(o, "\n1\n") != NULL);
        CHECK(func_find(r[i]) == NULL);
    }
    CHECK(shell_func_name_reserved("."));
    CHECK(!shell_func_name_reserved("echo"));

    reset();
    run("echo() { rec shadow; }; echo hi");
    CHECK_STR(g_child, "rec");
    CHECK_STR(g_argv[1], "shadow");
    reset();
    CHECK_STR(run("ext() { echo mine; }; ext x"), "mine\n");
    CHECK_STR(run("pwd() { echo mypwd; }; pwd"), "mypwd\n");
}

static void test_capture(void)
{
    reset();
    run("f() { echo one; ext two; }");
    run("f > /tmp/o");
    CHECK_STR(slurp("/tmp/o"), "one\ntwo\n");
    CHECK_STR(run("f | wc -l"), "2\n");
    CHECK_STR(run("x=$(f); echo \"$x\""), "one two\n");
    run("g() { echo A > /tmp/p; echo B; }; g > /tmp/o2");
    CHECK_STR(slurp("/tmp/p"), "A\n");
    CHECK_STR(slurp("/tmp/o2"), "B\n");
    run("f >> /tmp/o");
    CHECK_STR(slurp("/tmp/o"), "one\ntwo\none\ntwo\n");
    CHECK_STR(run("f"), "one\ntwo\n");

    put_dir("/bin");
    put_file("/bin/s.sh", "echo one\next two\n");
    run("s.sh > /tmp/o3");
    CHECK_STR(slurp("/tmp/o3"), "one\ntwo\n");
    CHECK_STR(run("s.sh | wc -l"), "2\n");
    CHECK_STR(run("x=$(s.sh); echo \"$x\""), "one two\n");

    run("h() { f; echo three; }; h > /tmp/o4");
    CHECK_STR(slurp("/tmp/o4"), "one\ntwo\nthree\n");
    CHECK_STR(run("ls_dummy() { echo z; }; ls_dummy > /tmp/o5; echo done"), "done\n");
    CHECK_STR(slurp("/tmp/o5"), "z\n");
}

static void test_bounded_functions(void)
{
    reset();
    int base = g_live;
    for (int i = 0; i < SHELL_FUNC_MAX; i++) {
        char t[64];
        snprintf(t, sizeof(t), "f%d() { echo %d; }", i, i);
        run(t);
        CHECK_INT(s_status, 0);
    }
    CHECK_STR(run("f16() { echo 16; }; echo $?"), "f16: function table full\n1\n");
    CHECK(func_find("f16") == NULL);
    CHECK_STR(run("f0"), "0\n");
    CHECK_STR(run("f0() { echo again; }; f0"), "again\n");
    CHECK_INT(g_live, base + SHELL_FUNC_MAX);

    reset();
    CHECK_INT(g_live, base);
    char *big = malloc(8192);
    int n = sprintf(big, "g1() {\n");
    for (int i = 0; i < 12; i++) n += sprintf(big + n, "echo %0150d\n", i);
    n += sprintf(big + n, "}");
    run(big);
    CHECK_INT(s_status, 0);
    n = sprintf(big, "g2() {\n");
    for (int i = 0; i < 12; i++) n += sprintf(big + n, "echo %0150d\n", i);
    n += sprintf(big + n, "}");
    CHECK(strstr(run(big), "g2: function table full") != NULL);
    CHECK_INT(s_status, 1);
    CHECK(func_find("g1") != NULL);
    CHECK(func_find("g2") == NULL);
    n = sprintf(big, "g1() {\n");
    for (int i = 0; i < 18; i++) n += sprintf(big + n, "echo %0150d\n", i);
    n += sprintf(big + n, "}");
    run(big);
    CHECK_INT(s_status, 0);
    n = sprintf(big, "g3() {\n");
    for (int i = 0; i < 40; i++) n += sprintf(big + n, "echo %0150d\n", i);
    n += sprintf(big + n, "}");
    CHECK(strstr(run(big), "g3: function table full") != NULL);
    free(big);
    reset();

    /* (a) a session that defined no function holds no allocation of this work */
    base = g_live;
    run("x=1; for i in a b; do echo $i; done; case $x in 1) echo y;; esac; echo $((1+2))");
    run("if test 1 = 1; then echo t; fi");
    CHECK_INT(g_live, base);

    /* (b) a script run by name that defines functions leaves none behind */
    put_dir("/bin");
    put_file("/bin/defs.sh", "a() { echo A; }\nb() { echo B; }\na; b\n");
    CHECK_STR(run("defs.sh"), "A\nB\n");
    CHECK_INT(g_live, base);
    CHECK(func_find("a") == NULL);
    CHECK_STR(run("a"), "a: command not found\n");

    /* functions defined at the prompt, or by source, stay */
    put_file("/tmp/src.txt", "keep() { echo kept; }\n");
    run("source /tmp/src.txt");
    CHECK(func_find("keep") != NULL);
    CHECK_STR(run("keep"), "kept\n");
    reset();
    CHECK_INT(g_live, base);
}

/* ----- case ---------------------------------------------------------------- */

static void test_case(void)
{
    reset();
    CHECK_STR(run("case foo in foo) echo m;; esac"), "m\n");
    CHECK_STR(run("x=b.txt; case $x in a) echo A;; *.txt|*.md) echo T;; esac"), "T\n");
    CHECK_STR(run("case a in a) echo 1; esac"), "1\n");
    CHECK_STR(run("case z in a) echo A;; esac; echo $?"), "0\n");
    CHECK_STR(run("test 1 = 2; case z in a) echo A;; esac; echo $?"), "0\n");
    CHECK_STR(run("case a in a) test 1 = 2;; esac; echo $?"), "1\n");
    CHECK_STR(run("case a in a) ;; esac; echo $?"), "0\n");
    CHECK_STR(run("case a in (a|b) echo p;; esac"), "p\n");
    CHECK_STR(run("case 7 in [0-9]) echo digit;; esac"), "digit\n");
    CHECK_STR(run("case ab in a?) echo q;; esac"), "q\n");
    CHECK_STR(run("case x in a) echo A;; b) echo B;; *) echo other;; esac"), "other\n");
    CHECK_STR(run("case a in a) echo 1;; a) echo 2;; esac"), "1\n");
    CHECK_STR(run("case 'a b' in \"a b\") echo q;; esac"), "q\n");
    CHECK_STR(run("v=two; case $v in\n  one|two)\n    echo small\n    ;;\n  *)\n    echo other\n    ;;\nesac"),
              "small\n");
    CHECK_STR(run("case $v in\n  one)\n    echo 1\n    ;;\n  two) echo 2\n    ;;\nesac"), "2\n");
    CHECK_STR(run("case a in a|b ) echo sp;; esac"), "sp\n");
    CHECK_STR(run("case a in b | a ) echo sp2;; esac"), "sp2\n");

    CHECK_STR(run("for i in a b c; do case $i in b) continue;; esac; echo $i; done"), "a\nc\n");
    CHECK_STR(run("for i in a b c; do case $i in b) break;; esac; echo $i; done"), "a\n");
    CHECK_STR(run("if test 1 = 1; then case a in a) echo in-if;; esac; fi"), "in-if\n");
    CHECK_STR(run("case a in a) if test 1 = 1; then echo nested; fi;; esac"), "nested\n");
    CHECK_STR(run("case a in a) for j in 1 2; do echo $j; done;; esac"), "1\n2\n");
    CHECK_STR(run("case a in a) case b in b) echo deep;; esac;; esac"), "deep\n");
    CHECK_STR(run("f() { case $1 in x) echo isx;; *) echo notx;; esac; }; f x; f y"), "isx\nnotx\n");
    CHECK_STR(run("f() { case $1 in x) return 4;; esac; return 5; }; f x; echo $?; f y; echo $?"), "4\n5\n");
    CHECK_STR(run("n=0; while test $n -lt 3; do case $n in 1) echo one;; *) echo n$n;; esac; n=$((n+1)); done"),
              "n0\none\nn2\n");
    CHECK_STR(run("case a in\nb) echo b;;\nesac\necho after"), "after\n");
    CHECK_STR(run("case a in a) echo x ; ; esac"), "x\n");
}

/* ----- continuation and blocks ----------------------------------------------- */

static void test_continuation(void)
{
    reset();
    CHECK_STR(run("echo a \\\nb"), "a b\n");
    CHECK_STR(run("echo a \\\r\nb"), "a b\n");
    CHECK_STR(run("echo 'a\\b'"), "a\\b\n");
    CHECK_STR(run("# a comment \\\necho x"), "x\n");
    CHECK_STR(run("if test 1 = 1; then \\\n echo y; \\\nfi"), "y\n");

    char big[1024];
    int n = sprintf(big, "echo ");
    memset(big + n, 'a', 140);
    n += 140;
    n += sprintf(big + n, "\\\n");
    memset(big + n, 'b', 140);
    n += 140;
    big[n] = '\0';
    CHECK_STR(run(big), "shell: line too long\n");
    CHECK_INT(s_status, 2);
}

static void feed(char **blk, int *blen, const char *line)
{
    char b[512];
    snprintf(b, sizeof(b), "%s", line);
    g_out_len = 0;
    g_out[0] = '\0';
    shell_feed(blk, blen, b);
}

static void test_feed(void)
{
    reset();
    int   base = g_live;
    char *blk = NULL;
    int   blen = 0;

    feed(&blk, &blen, "echo single");
    CHECK_STR(g_out, "single\n");
    CHECK(blk == NULL);
    CHECK_INT(g_live, base);

    feed(&blk, &blen, "for i in 1 2");
    CHECK(blk != NULL);
    CHECK_STR(g_out, "");
    feed(&blk, &blen, "do");
    feed(&blk, &blen, "echo $i");
    CHECK(blk != NULL);
    feed(&blk, &blen, "done");
    CHECK_STR(g_out, "1\n2\n");
    CHECK(blk == NULL);
    CHECK_INT(g_live, base);

    feed(&blk, &blen, "f() {");
    feed(&blk, &blen, "echo in f");
    feed(&blk, &blen, "}");
    CHECK(blk == NULL);
    feed(&blk, &blen, "f");
    CHECK_STR(g_out, "in f\n");

    feed(&blk, &blen, "case x in");
    feed(&blk, &blen, "x) echo ex;;");
    CHECK(blk != NULL);
    feed(&blk, &blen, "esac");
    CHECK_STR(g_out, "ex\n");

    feed(&blk, &blen, "echo a \\");
    CHECK(blk != NULL);
    feed(&blk, &blen, "b");
    CHECK_STR(g_out, "a b\n");
    CHECK(blk == NULL);

    feed(&blk, &blen, "if test 1 = 1; then");
    char big[200];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    for (int i = 0; i < 40 && blk; i++) feed(&blk, &blen, big);
    CHECK(strstr(g_out, "shell: block too long") != NULL);
    CHECK_INT(s_status, 2);
    CHECK(blk == NULL);
    reset();
    CHECK_INT(g_live, base);

    feed(&blk, &blen, "fi");
    CHECK(blk == NULL);
}

static void test_unclosed_scripts(void)
{
    reset();
    int base = g_live;
    put_file("/tmp/open.txt", "echo first\nif test 1 = 1; then\necho inside\n");
    CHECK_STR(run("source /tmp/open.txt; echo $?"), "/tmp/open.txt: syntax error: missing fi\n2\n");
    put_dir("/bin");
    put_file("/bin/open.sh", "echo first\nfor i in 1 2; do\necho x\n");
    CHECK_STR(run("open.sh; echo $?"), "open.sh: syntax error: missing done\n2\n");
    put_file("/bin/open2.sh", "echo first\ncase x in\nx) echo y;;\n");
    CHECK_STR(run("open2.sh; echo $?"), "open2.sh: syntax error: missing esac\n2\n");
    put_file("/bin/open3.sh", "f() {\necho a\n");
    CHECK_STR(run("open3.sh; echo $?"), "open3.sh: syntax error: missing }\n2\n");
    put_file("/bin/stray.sh", "echo x\nfi\n");
    CHECK_STR(run("stray.sh; echo $?"), "stray.sh: syntax error\n2\n");
    put_file("/tmp/lines.txt", "echo a \\\necho b\n");
    CHECK_STR(run("source /tmp/lines.txt"), "a echo b\n");
    CHECK_INT(g_live, base);
}

/* ----- scripts by name ------------------------------------------------------- */

static void test_script_lookup(void)
{
    reset();
    put_dir("/bin");
    put_dir("/sd");
    put_dir("/sd/bin");
    put_dir("/sd/apps");
    put_file("/sd/apps/low.sh", "echo from apps\n");
    CHECK_STR(run("low.sh"), "from apps\n");
    put_file("/sd/bin/low.sh", "echo from sdbin\n");
    CHECK_STR(run("low.sh"), "from sdbin\n");
    put_file("/bin/low.sh", "echo from bin\n");
    CHECK_STR(run("low.sh"), "from bin\n");
    CHECK_STR(run("run low.sh"), "from bin\n");
    CHECK_STR(run("LOW.SH; echo $?"), "LOW.SH: command not found\n127\n");

    CHECK_STR(run("nothere.sh; echo $?"), "nothere.sh: command not found\n127\n");
    put_dir("/work");
    put_file("/work/here.sh", "echo in work\n");
    CHECK_STR(run("cd /work; here.sh; echo $?"), "here.sh: command not found\n127\n");
    CHECK_STR(run("./here.sh"), "in work\n");
    CHECK_STR(run("/work/here.sh"), "in work\n");
    CHECK_STR(run("cd /; work/here.sh"), "in work\n");
    CHECK_STR(run("./gone.sh; echo $?"), "./gone.sh: command not found\n127\n");
    CHECK_STR(run("cd /"), "");

    char big[3200];
    memset(big, '#', sizeof(big));
    big[3071] = '\n';
    big[3072] = '\0';
    big[3070] = 'x';
    put_file("/bin/long.sh", big);
    CHECK_STR(run("long.sh; echo $?"), "long.sh: script too long (max 3071 bytes)\n126\n");
    big[3070] = '\n';
    big[3071] = '\0';
    put_file("/bin/fits.sh", big);
    CHECK_STR(run("fits.sh; echo $?"), "0\n");

    put_file("/bin/noread.sh", "echo x\n");
    char nb[512];
    chmod(real("/bin/noread.sh", nb, sizeof(nb)), 0);
    if (geteuid() != 0) CHECK(strstr(run("noread.sh; echo $?"), "126\n") != NULL);
}

static void test_script_run(void)
{
    reset();
    put_dir("/bin");
    put_file("/bin/args.sh", "#!/bin/sh\necho \"$#:$1:$2\"\n");
    CHECK_STR(run("args.sh a 'b c'"), "2:a:b c\n");
    CHECK_STR(run("run args.sh x y"), "2:x:y\n");
    CHECK_STR(run("echo \"$#\""), "0\n");

    put_file("/bin/ex.sh", "echo before\nexit 7\necho after\n");
    CHECK_STR(run("ex.sh; echo \"$?\""), "before\n7\n");
    CHECK_INT(g_exited, 0);
    put_file("/bin/ex0.sh", "test 1 = 2\nexit\n");
    CHECK_STR(run("ex0.sh; echo $?"), "1\n");
    put_file("/bin/exfn.sh", "f() { echo infn; exit 5; echo notreached; }\nf\necho notreached2\n");
    CHECK_STR(run("exfn.sh; echo $?"), "infn\n5\n");
    CHECK_INT(g_exited, 0);

    put_file("/bin/last.sh", "echo a\ntest 1 = 2\n");
    CHECK_STR(run("last.sh; echo $?"), "a\n1\n");

    put_file("/bin/setvar.sh", "NEWVAR=kept\n");
    run("setvar.sh");
    CHECK_STR(run("echo $NEWVAR"), "kept\n");

    put_file("/bin/ret.sh", "echo r1\nreturn 3\necho r2\n");
    CHECK_STR(run("ret.sh; echo $?"), "r1\n3\n");

    CHECK_STR(run("run -b args.sh; echo $?"), "run: a script cannot run in the background\n1\n");
    CHECK_STR(run("args.sh &; echo $?"), "shell: only an external command or pipeline can run in the background\n1\n");

    CHECK_STR(run("exit"), "");
    CHECK_INT(g_exited, 1);
}

/* ----- bounds ------------------------------------------------------------------ */

static int count_of(const char *hay, const char *needle)
{
    int n = 0;
    for (const char *p = hay; (p = strstr(p, needle)) != NULL; p += strlen(needle)) n++;
    return n;
}

static void test_depth(void)
{
    reset();
    const char *o = run("f() { echo in; f; }; f; echo $?");
    CHECK_INT(count_of(o, "in\n"), SHELL_NEST_DEPTH_MAX);
    CHECK_INT(count_of(o, "shell: nested too deep"), 1);

    CHECK_STR(run("echo $(echo $(echo ok))"), "ok\n");
    o = run("echo $(echo $(echo $(echo x)))");
    CHECK(strstr(o, "shell: nested too deep") != NULL);

    put_dir("/bin");
    put_file("/tmp/cap.txt", "r=$(echo $(echo ok)); echo $r\n");
    CHECK_STR(run("source /tmp/cap.txt"), "ok\n");

    CHECK_STR(run("f() { source /tmp/cap.txt; }; f"), "shell: nested too deep\n\n");
    CHECK_STR(run("f() { echo $(echo $(echo ok)); }; f"), "ok\n");
    CHECK_STR(run("f() { echo $(echo $(echo ok)); }; g() { f; }; g"), "shell: nested too deep\n\n");
    CHECK_STR(run("f() { echo $(echo ok); }; f"), "ok\n");
    CHECK_STR(run("g() { echo $(echo ok); }; f() { g; }; f"), "ok\n");
    CHECK_STR(run("f() { echo $(echo $(echo ok)); }; echo $?"), "0\n");

    put_file("/bin/nest.sh", "source /tmp/cap.txt\n");
    CHECK_STR(run("nest.sh"), "shell: nested too deep\n");
    put_file("/tmp/inner.txt", "echo inner\n");
    put_file("/tmp/outer.txt", "source /tmp/inner.txt\n");
    CHECK_STR(run("source /tmp/outer.txt"), "shell: nested too deep\n");
    CHECK_INT(s_nest_depth, 0);
    CHECK_INT(s_source_depth, 0);
    CHECK(s_frame == NULL);

    CHECK_STR(run("f() { f2; }; f2() { f3; }; f3() { echo ok3; }; f"), "ok3\n");
    o = run("f() { f2; }; f2() { f3; }; f3() { f4; }; f4() { echo ok4; }; f");
    CHECK(strstr(o, "ok4") == NULL);
    CHECK(strstr(o, "shell: nested too deep") != NULL);
}

static void test_pipeline_levels(void)
{
    CHECK_INT(SHELL_PIPE_LEVELS, 1 + SHELL_NEST_DEPTH_MAX);
    reset();
    CHECK_STR(run("f() { echo p; }; f | wc -l"), "1\n");
    CHECK_STR(run("add() { local t=$(($1+$2)); return $t; }; add 2 3; echo $?"), "5\n");
}

static void test_stream_function_shadow(void)
{
    reset();
    put_file("/bin/ls.dap", "");
    run("ls() { echo f; }");
    CHECK_STR(run("ls | wc -l"), "1\n");
    CHECK_INT(g_spawns, 1);
    CHECK_STR(g_child, "wc");
    for (int i = 0; i < g_nlog; i++) CHECK(ch_find(g_spawn_log[i]) == NULL);

    reset();
    run("ls | wc -l");
    CHECK_INT(g_spawns, 2);
    CHECK_INT(g_live_at_spawn, 2);
}

/* ----- SCRIPT-04: background jobs ------------------------------------------- */

static int out_has_in_order(const char *hay, const char *a, const char *b)
{
    const char *pa = strstr(hay, a);
    const char *pb = strstr(hay, b);
    return pa && pb && pa < pb;
}

static void test_job_launch(void)
{
    reset();
    int base = g_live;
    CHECK_STR(run("job a b &"), "[1] 100\n");
    CHECK_INT(s_status, 0);
    CHECK_INT(s_last_bg, 100);
    CHECK_INT(g_spawns, 1);
    CHECK(ch_find(100) != NULL);
    CHECK_STR(run("echo $!"), "100\n");
    CHECK_STR(run("echo $?"), "0\n");
    CHECK_STR(g_argv[1], "a");
    CHECK_STR(g_argv[2], "b");

    child_end(100, 0);
    run("wait");
    CHECK_STR(run("f() { job x &; }; f"), "");
    CHECK_INT(g_spawns, 2);
    child_end(101, 0);
    run("wait");
    put_dir("/bin");
    put_file("/bin/bgs.sh", "job y &\n");
    CHECK_STR(run("bgs.sh"), "");
    CHECK_INT(g_spawns, 3);
    child_end(102, 0);
    run("wait");
    CHECK_STR(run("x=$(job z &); echo \"[$x]\""), "[]\n");
    CHECK_INT(g_spawns, 4);
    child_end(103, 0);
    run("wait");
    forget_funcs();
    CHECK_INT(g_live, base);
    CHECK_INT(g_efault, 0);

    reset();
    base = g_live;
    CHECK_STR(run("job a | job b &"), "[1] 101\n");
    CHECK_INT(s_jobs->j[0].n, 2);
    CHECK_INT(s_jobs->j[0].pids[0], 100);
    CHECK_INT(s_jobs->j[0].pids[1], 101);
    CHECK_INT(s_last_bg, 101);
    child_end(100, 0);
    child_end(101, 0);
    run("wait");
    forget_funcs();
    CHECK_INT(g_live, base);

    reset();
    g_spawn_fail = EBUSY;
    CHECK_STR(run("job a &; echo $?"), "job: cannot start (Device or resource busy)\n126\n");
    CHECK(s_jobs == NULL);
    g_spawn_fail = 0;
    CHECK_STR(run("nosuch &; echo $?"), "nosuch: command not found\n127\n");
    CHECK(s_jobs == NULL);
    forget_funcs();
    CHECK_INT(g_live, base);

    reset();
    CHECK_STR(run("run -b job; echo $?"), "run: cannot load '/bin/job.dap'\n1\n");
    CHECK(s_jobs == NULL);
    CHECK_INT(g_spawns, 0);
}

static void test_job_redirect(void)
{
    reset();
    int base = g_live;
    memcpy(g_job_out, "hello\n", 6);
    g_job_outlen = 6;
    CHECK_STR(run("job > /tmp/jo &"), "[1] 100\n");
    CHECK_STR(run("echo again"), "again\n");
    CHECK_STR(slurp("/tmp/jo"), "hello\n");
    child_end(100, 0);
    CHECK_STR(run("echo x"), "x\n[1] Done job > /tmp/jo\n");
    forget_funcs();
    CHECK_INT(g_live, base);
    CHECK_INT(g_efault, 0);
}

static void test_job_refusals(void)
{
    static const char msg[] = "shell: only an external command or pipeline can run in the background\n";
    reset();
    int base = g_live;
    put_dir("/bin");
    put_file("/bin/nm.sh", "echo s\n");
    CHECK_STR(run("echo x &; echo $?"), "shell: only an external command or pipeline can run in the background\n1\n");
    CHECK_STR(run("f() { echo f; }; f &; echo $?"), "shell: only an external command or pipeline can run in the background\n1\n");
    CHECK_STR(run("nm.sh &; echo $?"), "shell: only an external command or pipeline can run in the background\n1\n");
    CHECK_STR(run("( echo x ) &; echo $?"), "shell: only an external command or pipeline can run in the background\n1\n");
    CHECK_STR(run("echo hi | wc &; echo $?"), "shell: only an external command or pipeline can run in the background\n1\n");
    CHECK_STR(run("job | ext | job | ext | job &; echo $?"), "shell: only an external command or pipeline can run in the background\n1\n");
    CHECK_INT(g_spawns, 0);
    CHECK(s_jobs == NULL);
    forget_funcs();
    CHECK_INT(g_live, base);
    (void)msg;

    for (int i = 0; i < SHELL_JOBS_MAX; i++) run("job &");
    CHECK_INT(g_spawns, SHELL_JOBS_MAX);
    CHECK_STR(run("job &; echo $?"), "shell: too many jobs\n1\n");
    CHECK_INT(g_spawns, SHELL_JOBS_MAX);
    CHECK_INT(shell_jobs_count(s_jobs), SHELL_JOBS_MAX);
    for (int i = 0; i < SHELL_JOBS_MAX; i++) child_end(100 + i, 0);
    CHECK_STR(run("wait; echo $?"), "0\n");
    forget_funcs();
    CHECK_INT(g_live, base);
    CHECK_INT(g_efault, 0);
}

static void test_job_jobs_and_wait(void)
{
    reset();
    int base = g_live;
    run("job a &");
    run("job b &");
    CHECK_STR(run("jobs"), "[1] 100 Running job a\n[2] 101 Running job b\n");
    child_end(100, 5);
    CHECK_STR(run("wait %1; echo $?"), "5\n");
    CHECK_STR(run("jobs"), "[2] 101 Running job b\n");
    child_end(101, 7);
    CHECK_STR(run("wait $!; echo $?"), "7\n");
    CHECK(s_jobs == NULL);
    CHECK_STR(run("jobs"), "");

    run("job a &");
    run("job b &");
    child_end(102, 0);
    child_end(103, 0);
    CHECK_STR(run("wait; echo $?"), "0\n");
    CHECK_STR(run("jobs"), "");
    CHECK_STR(run("wait"), "");

    CHECK_STR(run("wait 999; echo $?"), "wait: 999: no such job\n127\n");
    CHECK_STR(run("wait %9; echo $?"), "wait: %9: no such job\n127\n");
    run("job a &");
    CHECK_STR(run("wait 999; echo $?"), "wait: 999: no such job\n127\n");
    CHECK_STR(run("wait %2; echo $?"), "wait: %2: no such job\n127\n");
    child_end(104, 0);
    run("wait 104");

    run("job a | job b &");
    child_end(105, 3);
    child_end(106, 9);
    CHECK_STR(run("wait %1; echo $?"), "9\n");
    forget_funcs();
    CHECK_INT(g_live, base);
    CHECK_INT(g_efault, 0);

    run("job a &");
    CHECK_STR(run("jobs"), "[1] 107 Running job a\n");
    child_end(107, 2);
    CHECK_STR(run("jobs"), "[1] 107 Exit 2 job a\n");
    CHECK_STR(run("jobs"), "");
    forget_funcs();
    CHECK_INT(g_live, base);
}

static void test_job_reaping(void)
{
    reset();
    int base = g_live;
    CHECK_INT(shell_jobs_idle(), 0);
    CHECK_INT(g_wait_calls, 0);

    run("job a &");
    CHECK_INT(g_live, base + 1);
    g_out_len = 0;
    g_out[0] = '\0';
    CHECK_INT(shell_jobs_idle(), 0);
    child_end(100, 0);
    CHECK_INT(shell_jobs_idle(), 1);
    CHECK_STR(g_out, "\r\x1b[K[1] Done job a\n");
    CHECK(ch_find(100) == NULL);
    CHECK_INT(ch_live(), 0);
    forget_funcs();
    CHECK_INT(g_live, base);
    int calls = g_wait_calls;
    CHECK_INT(shell_jobs_idle(), 0);
    CHECK_INT(g_wait_calls, calls);

    run("job a | job b &");
    child_end(101, 4);
    CHECK_INT(shell_jobs_idle(), 0);
    CHECK_INT(ch_live(), 1);
    child_end(102, 0);
    g_out_len = 0;
    CHECK_INT(shell_jobs_idle(), 1);
    CHECK(strstr(g_out, "[1] Exit 0") == NULL);
    CHECK_INT(ch_live(), 0);
    forget_funcs();
    CHECK_INT(g_live, base);

    run("job a &");
    child_end(103, 3);
    CHECK_STR(run("echo x"), "x\n[1] Exit 3 job a\n");
    CHECK_STR(run("echo y"), "y\n");
    forget_funcs();
    CHECK_INT(g_live, base);
    CHECK_INT(g_efault, 0);
}

/* What the console showed, without the editor's line-wipe and the line ends. */
static const char *plain_text(void)
{
    static char b[16384];
    int n = 0;
    for (int i = 0; i < g_out_len; i++) {
        if (g_out[i] == '\r' && strncmp(g_out + i, "\r\x1b[K", 4) == 0) { i += 3; continue; }
        if (g_out[i] != '\n') b[n++] = g_out[i];
    }
    b[n] = '\0';
    return b;
}

static void test_job_output(void)
{
    reset();
    int base = g_live;
    char flood[1501];
    for (int i = 0; i < 1500; i++) flood[i] = (char)('a' + i % 26);
    flood[1500] = '\0';
    memcpy(g_job_out, flood, 1500);
    g_job_outlen = 1500;
    run("job &");
    for (int i = 0; i < 5; i++) shell_jobs_idle();
    CHECK(strstr(plain_text(), flood) != NULL);
    CHECK_INT(strlen(plain_text()), 1500 + strlen("[1] 100"));
    CHECK(strstr(g_out, "\r\x1b[K") != NULL);
    child_end(100, 0);
    shell_jobs_idle();
    CHECK(out_has_in_order(g_out, flood + 1400, "[1] Done job\n"));
    CHECK(strstr(g_out, "[1] Done job\n") != NULL);
    forget_funcs();
    CHECK_INT(g_live, base);

    /* while a foreground command is waited for */
    reset();
    memcpy(g_job_out, flood, 1500);
    g_job_outlen = 1500;
    run("job &");
    g_job_end_after = 6;
    run_more("job fg; echo $?");
    CHECK(strstr(plain_text(), flood) != NULL);
    CHECK(g_wait_calls > 6);
    child_end(100, 0);
    shell_jobs_idle();
    CHECK(strstr(g_out, "[1] Done job") != NULL);

    reset();
    g_out_len = 0;
    CHECK_INT(shell_jobs_idle(), 0);
    CHECK_INT(g_wait_calls, 0);
    CHECK_INT(g_efault, 0);
}

static void test_job_ctrl_c(void)
{
    reset();
    run("job a &");
    g_job_end_after = 0;
    g_ctrlc_in = 2;
    run("job fg");
    CHECK_INT(g_nstops, 1);
    CHECK_INT(g_stops[0], 101);
    CHECK(ch_find(100) != NULL);
    CHECK_STR(run("jobs"), "[1] 100 Running job a\n");

    g_nstops = 0;
    g_ctrlc_in = 1;
    CHECK_INT(shell_jobs_idle(), 0);
    CHECK_INT(g_nstops, 0);

    g_ctrlc_in = 2;
    CHECK_STR(run("wait; echo $?"), "^C\n130\n");
    CHECK_INT(g_nstops, 0);
    CHECK_STR(run("jobs"), "[1] 100 Running job a\n");
    g_ctrlc_in = 0;
    child_end(100, 0);
    run("wait");
    CHECK(s_jobs == NULL);
    CHECK_INT(g_efault, 0);
}

static void test_job_text(void)
{
    reset();
    run("job aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa &");
    CHECK_INT(strlen(s_jobs->j[0].text), SHELL_JOB_TEXT_MAX - 1);
    child_end(100, 0);
    run("wait");
}

/* ----- SCRIPT-04: subshells --------------------------------------------------- */

static void test_subshell(void)
{
    reset();
    int base = g_live;
    CHECK_STR(run("x=1; (x=2; echo $x); echo $x"), "2\n1\n");
    CHECK_STR(run("(zz=5); set"), "x=1\n");
    CHECK_STR(run("cd /; (cd /tmp; pwd); pwd"), "/tmp\n/\n");
    CHECK_STR(run("(cd /tmp); pwd"), "/\n");
    CHECK_STR(run("f() { echo a; }; (f() { echo b; }; f); f"), "b\na\n");
    CHECK_STR(run("(g() { echo g; }; g); g"), "g\ng: command not found\n");
    CHECK(func_find("g") == NULL);
    CHECK_STR(run("f() { (shift; echo $1); echo $1; }; f p q"), "q\np\n");
    CHECK_STR(run("x=1; (unset_it=1; x=3; for x in a b; do echo $x; done); echo $x"), "a\nb\n1\n");
    CHECK_STR(run("x=1; ( (x=2); echo $x ); echo $x"), "1\n1\n");
    CHECK_STR(run("x=1; ( x=2; (x=3); echo $x ); echo $x"), "2\n1\n");
    CHECK_STR(run("f() { local x=5; (x=6; echo $x); echo $x; }; x=1; f; echo $x"), "6\n5\n1\n");
    CHECK_INT(s_nest_depth, 0);
    CHECK(s_sub == NULL);
    CHECK(s_frame == NULL);
    reset();
    forget_funcs();
    CHECK_INT(g_live, base);
    CHECK_INT(g_efault, 0);

    run("f() { echo a; }");
    CHECK_STR(run("(f() { echo b; }; g() { echo c; }); f; g"), "a\ng: command not found\n");
    CHECK_STR(run("(f() { echo d; }; f() { echo e; }; f); f"), "e\na\n");
    reset();
    forget_funcs();
    CHECK_INT(g_live, base);
}

static void test_subshell_status(void)
{
    reset();
    CHECK_STR(run("(test 1 = 1; test 1 = 2); echo $?"), "1\n");
    CHECK_STR(run("(exit 3); echo $?"), "3\n");
    CHECK_INT(g_exited, 0);
    CHECK_STR(run("(exit 3); echo after"), "after\n");
    CHECK_STR(run("(echo a; exit 2; echo b); echo $?"), "a\n2\n");
    put_dir("/bin");
    put_file("/bin/sx.sh", "(exit 4); echo in:$?\nexit 6\n");
    CHECK_STR(run("sx.sh; echo $?"), "in:4\n6\n");
    CHECK_STR(run("f() { (return 2); echo $?; echo after; }; f"), "2\nafter\n");
    CHECK_STR(run("( (echo in) ) && echo ok"), "in\nok\n");
    CHECK_STR(run("(test 1 = 2) && echo no || echo yes"), "yes\n");
    CHECK_STR(run("for i in 1 2 3; do (break); echo $i; done"), "1\n2\n3\n");
    CHECK_STR(run("(echo a;\n echo b\n)"), "a\nb\n");
    CHECK_STR(run("()"), "");
    CHECK_STR(run("(echo a) junk; echo $?"), "shell: syntax error\n2\n");
}

static void test_subshell_placement(void)
{
    reset();
    run("(echo a; ext b) > /tmp/o");
    CHECK_STR(slurp("/tmp/o"), "a\nb\n");
    CHECK_STR(run("(echo a; echo b) | wc -l"), "2\n");
    CHECK_STR(run("x=$( (echo a) ); echo $x"), "a\n");
    CHECK_STR(run("ext | (cat); echo $?"), "shell: a subshell must be the first stage of a pipeline\n1\n");
    CHECK_STR(run("(echo a | wc -l)"), "1\n");
    CHECK_STR(run("(echo \"a;b\")"), "a;b\n");
    CHECK_STR(run("(echo '(')"), "(\n");
    CHECK_STR(run("(case x in x) echo cx;; esac)"), "cx\n");
    CHECK_STR(run("(if test 1 = 1; then echo yes; fi)"), "yes\n");
    CHECK_STR(run("if test 1 = 1; then (echo in-if); fi"), "in-if\n");
    CHECK_STR(run("case a in a) (echo ca);; esac"), "ca\n");
    CHECK_STR(run("f() { (echo in-f); }; f > /tmp/p; cat_dummy=1"), "");
    CHECK_STR(slurp("/tmp/p"), "in-f\n");
    CHECK_STR(run("(echo a\n# a ) comment\necho b)"), "a\nb\n");
    CHECK_INT(g_efault, 0);
}

static void test_subshell_depth_and_ram(void)
{
    reset();
    int base = g_live;
    CHECK_STR(run("( ( ( (echo x) ) ) ); echo $?"), "shell: nested too deep\n1\n");
    CHECK_STR(run("( ( (echo x) ) )"), "x\n");
    CHECK_INT(s_nest_depth, 0);
    forget_funcs();
    CHECK_INT(g_live, base);
    CHECK(s_sub == NULL);

    CHECK_STR(run("x=a; (x=b); (x=c; echo $x)"), "c\n");
    forget_funcs();
    CHECK_INT(g_live, base);
    reset();

    char *t = malloc(64);
    strcpy(t, "y=7; echo $y");
    g_peak = g_bytes;
    exec_line(t);
    size_t plain = g_peak - g_bytes;
    free(t);
    reset();
    t = malloc(64);
    strcpy(t, "(y=7; echo $y)");
    g_peak = g_bytes;
    exec_line(t);
    size_t sub = g_peak - g_bytes;
    free(t);
    CHECK(sub <= plain + 1024);
    if (getenv("DBG")) fprintf(stderr, "plain %zu sub %zu (limit +1024), table %zu\n", plain, sub,
                               (size_t)(SH_MAXVARS * (SH_VARNAME + SH_VARVAL)));
    CHECK_INT(g_efault, 0);
    reset();
    forget_funcs();
    CHECK_INT(g_live, base);
}

static void test_board_script(void)
{
    reset();
    FILE *f = fopen("../../boards/m5stack-cardputer/etc/script01.sh", "r");
    CHECK(f != NULL);
    if (!f) return;
    char text[4096];
    size_t n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n] = '\0';
    CHECK(n < 3072);
    put_dir("/bin");
    put_file("/bin/script01.sh", text);
    const char *o = run("script01.sh a 'b c'; echo rc=$?");
    if (getenv("DBG")) fputs(o, stderr);
    CHECK(strstr(o, "FAIL") == NULL);
    CHECK(strstr(o, "ALL PASS") != NULL);
    CHECK(strstr(o, "rc=0") != NULL);
    CHECK_INT(count_of(o, "PASS "), 14);
}

static void test_board_script04(void)
{
    reset();
    FILE *f = fopen("../../boards/m5stack-cardputer/etc/script04.sh", "r");
    CHECK(f != NULL);
    if (!f) return;
    char text[4096];
    size_t n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n] = '\0';
    CHECK(n <= 3071);
    put_dir("/bin");
    put_file("/bin/script04.sh", text);
    put_file("/bin/wc.dap", "");
    const char *o = run("script04.sh; echo rc=$?");
    if (getenv("DBG")) fputs(o, stderr);
    CHECK(strstr(o, "FAIL") == NULL);
    CHECK(strstr(o, "ALL PASS") != NULL);
    CHECK(strstr(o, "rc=0") != NULL);
    CHECK_INT(count_of(o, "PASS "), 13);
    CHECK_INT(g_efault, 0);
    forget_funcs();
}

static void test_help_lists_the_syntax(void)
{
    reset();
    const char *o = run("help");
    CHECK(strstr(o, "$#") != NULL);
    CHECK(strstr(o, "case W in") != NULL);
    CHECK(strstr(o, "local") != NULL);
    CHECK(strstr(o, "return") != NULL);
    CHECK(strstr(o, "shift") != NULL);
    CHECK(strstr(o, "NAME.sh") != NULL);
}

static void test_completion(void)
{
    reset();
    int ts = -1, bo = -1;
    int n = shell_completions("ex", 2, &ts, &bo);
    CHECK_INT(n, 2);
    CHECK_INT(ts, 0);
    char lcp[64];
    CHECK_INT(shell_comp_lcp(lcp, sizeof(lcp)), 2);
    CHECK_STR(lcp, "ex");
    int isdir = 1;
    CHECK(shell_comp_name(0, &isdir) != NULL);
    CHECK_INT(isdir, 0);
    CHECK(shell_comp_name(n, NULL) == NULL);

    n = shell_completions("rec", 3, &ts, &bo);
    CHECK_INT(n, 1);
    CHECK_STR(shell_comp_name(0, NULL), "rec");
    put_dir("/tmp/sub");
    n = shell_completions("ls /tmp/su", 10, &ts, &bo);
    CHECK_INT(n, 1);
    CHECK_STR(shell_comp_name(0, &isdir), "sub");
    CHECK_INT(isdir, 1);
}

static void test_existing_behaviour(void)
{
    reset();
    CHECK_STR(run("for i in 1 2 3; do echo $i; done"), "1\n2\n3\n");
    CHECK_STR(run("n=0; while test $n -lt 3; do n=$((n+1)); done; echo $n"), "3\n");
    CHECK_STR(run("if test 1 = 2; then echo a; elif test 1 = 1; then echo b; else echo c; fi"), "b\n");
    CHECK_STR(run("x=hi; echo \"$x there\" && echo done || echo no"), "hi there\ndone\n");
    CHECK_STR(run("echo $(echo a)"), "a\n");
    CHECK_STR(run("echo $((2+3*4))"), "14\n");
    CHECK_STR(run("echo 'it''s'"), "its\n");
    CHECK_STR(run("# comment; echo hidden\necho shown"), "shown\n");
    CHECK_STR(run("x=\"a  b\"; echo \"$x\""), "a  b\n");
    CHECK_STR(run("for i in 1 2 3; do if test $i = 2; then continue; fi; echo $i; done"), "1\n3\n");
    CHECK_STR(run("x=$(echo  a   b); echo \"$x\""), "a b\n");
}

#define TRACE(n) do { if (getenv("TRACE")) fprintf(stderr, "== %s\n", n); } while (0)

int main(void)
{
    snprintf(g_root, sizeof(g_root), "%s/shtest.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(g_root)) { perror("mkdtemp"); return 2; }
    put_dir("/tmp");
    put_dir("/bin");
    put_dir("/dev");
    put_file("/dev/null", "");
    put_file("/bin/ext.dap", "");
    put_file("/bin/wc.dap", "");
    put_file("/bin/rec.dap", "");
    put_file("/bin/cat.dap", "");
    put_file("/bin/rm.dap", "");
    put_file("/bin/job.dap", "");

    TRACE("test_params"); test_params();
    TRACE("test_capture_respects_app_bounds"); test_capture_respects_app_bounds();
    TRACE("test_at"); test_at();
    TRACE("test_shift"); test_shift();
    TRACE("test_define_and_call"); test_define_and_call();
    TRACE("test_local"); test_local();
    TRACE("test_return"); test_return();
    TRACE("test_reserved_and_shadow"); test_reserved_and_shadow();
    TRACE("test_capture"); test_capture();
    TRACE("test_bounded_functions"); test_bounded_functions();
    TRACE("test_case"); test_case();
    TRACE("test_continuation"); test_continuation();
    TRACE("test_feed"); test_feed();
    TRACE("test_unclosed_scripts"); test_unclosed_scripts();
    TRACE("test_script_lookup"); test_script_lookup();
    TRACE("test_script_run"); test_script_run();
    TRACE("test_depth"); test_depth();
    TRACE("test_pipeline_levels"); test_pipeline_levels();
    TRACE("test_stream_function_shadow"); test_stream_function_shadow();
    TRACE("test_job_launch"); test_job_launch();
    TRACE("test_job_redirect"); test_job_redirect();
    TRACE("test_job_refusals"); test_job_refusals();
    TRACE("test_job_jobs_and_wait"); test_job_jobs_and_wait();
    TRACE("test_job_reaping"); test_job_reaping();
    TRACE("test_job_output"); test_job_output();
    TRACE("test_job_ctrl_c"); test_job_ctrl_c();
    TRACE("test_job_text"); test_job_text();
    TRACE("test_subshell"); test_subshell();
    TRACE("test_subshell_status"); test_subshell_status();
    TRACE("test_subshell_placement"); test_subshell_placement();
    TRACE("test_subshell_depth_and_ram"); test_subshell_depth_and_ram();
    TRACE("test_board_script"); test_board_script();
    test_board_script04();
    TRACE("test_help_lists_the_syntax"); test_help_lists_the_syntax();
    TRACE("test_completion"); test_completion();
    TRACE("test_existing_behaviour"); test_existing_behaviour();

    nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return t_report("test_shell_script");
}
