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
static int  sh_poll_ctrl_c(void) { return 0; }

/* ----- the heap, counted -------------------------------------------------- */

static int g_live;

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
    for (int i = 0; i < HEAP_TRACK; i++)
        if (!g_blk[i].p) { g_blk[i].p = (char *)(h + 2); g_blk[i].n = n; break; }
    return h + 2;
}

static void t_free(void *p)
{
    if (!p) return;
    for (int i = 0; i < HEAP_TRACK; i++) if (g_blk[i].p == p) g_blk[i].p = NULL;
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
    *pid = 7;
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

int duneos_child_wait(int pid, int *code, void (*sink)(const char *, int, void *), void *ctx,
                      uint32_t timeout_ms)
{
    (void)pid; (void)timeout_ms;
    char line[256] = "";
    if (strcmp(g_child, "ext") == 0) {
        for (int i = 1; i < g_argc; i++) {
            if (i > 1) strcat(line, " ");
            strcat(line, g_argv[i]);
        }
        strcat(line, "\n");
    } else if (strcmp(g_child, "cat") == 0 && g_argc >= 2) {
        char b[512];
        FILE *f = fopen(real(g_argv[g_argc - 1], b, sizeof(b)), "r");
        size_t n = f ? fread(line, 1, sizeof(line) - 1, f) : 0;
        line[n] = '\0';
        if (f) fclose(f);
    } else if (strcmp(g_child, "wc") == 0 && g_argc >= 2) {
        snprintf(line, sizeof(line), "%d\n", count_lines(g_argv[g_argc - 1]));
    }
    if (line[0] && sink) sink(line, (int)strlen(line), ctx);
    *code = g_ext_status;
    return 0;
}
int duneos_child_stop(int pid) { (void)pid; return 0; }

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
    snprintf(s_cwd, sizeof(s_cwd), "/");
}

/* Runs `text` as one typed line (or block) and returns what it printed. */
static const char *run(const char *text)
{
    char *buf = malloc(strlen(text) + 1);
    strcpy(buf, text);
    g_out_len = 0;
    g_out[0] = '\0';
    exec_line(buf);
    free(buf);
    return g_out;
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
    CHECK_STR(run("args.sh &; echo $?"), "run: a script cannot run in the background\n1\n");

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

    test_params();
    test_capture_respects_app_bounds();
    test_at();
    test_shift();
    test_define_and_call();
    test_local();
    test_return();
    test_reserved_and_shadow();
    test_capture();
    test_bounded_functions();
    test_case();
    test_continuation();
    test_feed();
    test_unclosed_scripts();
    test_script_lookup();
    test_script_run();
    test_depth();
    test_pipeline_levels();
    test_board_script();
    test_help_lists_the_syntax();
    test_completion();
    test_existing_behaviour();

    nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return t_report("test_shell_script");
}
