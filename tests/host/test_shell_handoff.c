/*
 * SCRIPT-04: the line runner (the shipped shell_cmds.c as the resident shells build
 * it) and `sh` (the same sources as apps/system/bin/sh builds them), side by side
 * in one process, joined by the files and the stub child of the hand-off:
 * which lines go to sh, what it receives, what comes back, and the runner's own
 * behaviour at the prompt (feed, completion, help, command words with a `/`).
 */
#define _GNU_SOURCE
#define SHELL_THIN 1
#include <stdio.h>

#include "shell_handoff.h"
#include "shell_stubs.h"
#include "shell_units.h"
#include "duneos/child_table.h"
#include "tassert.h"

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
    static char buf[8192];
    char b[512];
    FILE *f = fopen(real(path, b, sizeof(b)), "r");
    size_t n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
    if (f) fclose(f);
    buf[n] = '\0';
    return buf;
}

/* The hand-off files of any process are gone. */
static int handoff_files_left(void)
{
    char b[512];
    DIR *d = opendir(real("/tmp", b, sizeof(b)));
    int n = 0;
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL)
        if (strncmp(e->d_name, ".sh_in", 6) == 0 || strncmp(e->d_name, ".sh_out", 7) == 0) n++;
    if (d) closedir(d);
    return n;
}

static int spy_rc;
static char g_in_text[4096];
static int  g_sh_runs;

/* The text that follows the state in the file the runner left for sh. */
static void spy_in_text(const char *path)
{
    const char *f = slurp(path);
    int lines = 4;
    const char *p = f;
    while (lines-- > 0 && (p = strchr(p, '\n')) != NULL) p++;
    if (!p) { g_in_text[0] = '\0'; return; }
    int nv = atoi(strchr(strchr(strchr(f, '\n') + 1, '\n') + 1, '\n') + 1);
    for (int i = 0; i < 2 * nv && p; i++) { p = strchr(p, '\n'); if (p) p++; }
    snprintf(g_in_text, sizeof(g_in_text), "%s", p ? p : "");
}

/* The other end of the hand-off, with the file it was given looked at first. */
static int spy_hook(int argc, char **argv)
{
    g_sh_runs++;
    if (argc == 4) spy_in_text(argv[2]);
    int rc = sh_unit_main(argc, argv);
    g_exited = 0;              /* sh's duneos_exit ends that child's task, not the shell */
    return rc;
}

static void reset(void)
{
    shell_stubs_reset();
    runner_reset();
    sh_unit_reset();
    g_sh_hook = spy_hook;
    g_sh_runs = 0;
    g_in_text[0] = '\0';
    spy_rc = 0;
    put_file("/bin/sh.dap", "");
}

static const char *run(const char *text)
{
    g_out_len = 0;
    g_out[0] = '\0';
    runner_line(text);
    return g_out;
}

/* ----- which lines go to sh (AC2) ----------------------------------------- */

static void test_classification(void)
{
    static const char *const runner[] = {
        "ls /bin", "ls /bin | wc -l", "echo hi > /tmp/o", "x=1", "x=1; echo $x",
        "test 1 = 2 || echo no && echo yes", "[ -f /x ] && echo y", "cd /tmp", "ls *.txt",
        "run ls", "run -b ls", "test_spawn child long &", "./foo a", "/sd/apps/foo.dap | wc -l",
        "echo '$(x)'", "echo \"if\"", "echo for done", "# comment", "", "   ", "echo a # (b)",
        "echo hi # $(x)", "cat a.sh", "exit", "exit 3", "help", "pwd; cd /; pwd",
        "echo a \\\n b", "ls 2>/dev/null", "echo 'a & b'", "echo \"a & b\"", "echo a \\& b",
        "ls | wc -l; ls", "echo $?", "echo ${x}", "echo $1 $# $@",
        "ls > /tmp/o &", "ls 2> /tmp/e &", "ls >> /tmp/o 2>&1 &", "cat < /tmp/i &", "jobs", "wait",
        "wait %1", "wait 100", "jobs; wait", "ls & ", "ls &; jobs",
    };
    for (unsigned i = 0; i < sizeof(runner) / sizeof(runner[0]); i++) {
        if (shell_needs_sh(runner[i])) fprintf(stderr, "  runner line sent to sh: %s\n", runner[i]);
        CHECK(!shell_needs_sh(runner[i]));
    }
    static const char *const sh[] = {
        "if true; then echo y; fi", "for i in 1 2; do echo $i; done", "while false; do :; done",
        "case x in x) echo x;; esac", "f() { echo a; }", "x=$(ls)", "echo \"$(ls)\"",
        "echo $((1+2))", "(cd /tmp; ls)", "echo a; (echo b)", "a & b", "ls | wc -l &",
        "a & wait", "s.sh", "./s.sh x", "source f", ". f", "local x", "shift", "return", "return 2", "break", "continue",
        "cd /tmp; for i in 1; do :; done", "echo hi; if true; then echo a; fi", "true && fi",
        "x=1\nfor i in 1; do echo $i; done", "{ echo a; }", "/sd/bin/x.sh", "A.SH", "f ()",
        "echo a & echo b", "&", "echo $(echo $(echo a))", "(echo a",
        "echo x &&& y", "echo a | (cat)",
    };
    for (unsigned i = 0; i < sizeof(sh) / sizeof(sh[0]); i++) {
        if (!shell_needs_sh(sh[i])) fprintf(stderr, "  line kept by the runner: %s\n", sh[i]);
        CHECK(shell_needs_sh(sh[i]));
    }
    CHECK(!shell_needs_sh("ls &"));
    CHECK(!shell_needs_sh("ls & "));
    CHECK(!shell_needs_sh("ls &; echo x"));
    CHECK(shell_needs_sh("ls &; echo x &; ls & echo y"));
}

/* ----- the hand-off: what sh receives and gives back (AC3, AC4, AC5) ------------ */

static void test_handoff_start(void)
{
    reset();
    int base = g_live;
    CHECK_STR(run("if test 1 = 1; then echo y; fi"), "y\n");
    CHECK_INT(g_spawns, 1);
    CHECK_STR(g_spawn_paths[0], "/bin/sh.dap");
    CHECK_INT(g_sh_runs, 1);
    CHECK_INT(g_live, base);
    CHECK_INT(handoff_files_left(), 0);

    /* the text, byte for byte, with its comment, quoted `;`, `;;` and a `\` join */
    reset();
    const char *block = "# a comment line\ncase x in x) echo \"a;b\";; esac\necho c \\\nd";
    CHECK_STR(run(block), "a;b\nc d\n");
    CHECK_STR(g_in_text, block);
    CHECK_INT(g_spawns, 1);

    /* its variables, `$?` and cwd go in */
    reset();
    runner_set_var("x", "a b");
    runner_set_status(1);
    runner_set_cwd("/tmp");
    CHECK_STR(run("for i in 1; do echo \"$x $? $(pwd)\"; done"), "a b 1 /tmp\n");
    CHECK_STR(g_exec_cwd, "/tmp");

    /* `$?` after the line is sh's exit code */
    reset();
    run("for i in 1; do test 1 = 2; done");
    CHECK_INT(runner_status(), 1);
    run("if test 1 = 1; then exit 4; fi");
    CHECK_INT(runner_status(), 4);
    CHECK_STR(run("echo $?"), "4\n");
    CHECK_INT(g_exited, 0);

    /* sh nowhere */
    reset();
    {
        char b[512];
        remove(real("/bin/sh.dap", b, sizeof(b)));
    }
    base = g_live;
    CHECK_STR(run("if test 1 = 1; then echo y; fi"), "sh: command not found\n");
    CHECK_INT(runner_status(), 127);
    CHECK_INT(g_spawns, 0);
    CHECK_INT(g_live, base);
    CHECK_INT(handoff_files_left(), 0);

    /* the spawn refused */
    reset();
    g_spawn_fail = ENOMEM;
    CHECK_STR(run("for i in 1; do :; done"), "sh: cannot start (Cannot allocate memory)\n");
    CHECK_INT(runner_status(), 126);
    CHECK_INT(g_live, base);
    CHECK_INT(handoff_files_left(), 0);

    /* the line not written */
    reset();
    char dir[64];
    snprintf(dir, sizeof(dir), "/tmp/.sh_in.%d", (int)getpid());
    put_dir(dir);
    CHECK_STR(run("for i in 1; do :; done"), "sh: cannot pass the line (Is a directory)\n");
    CHECK_INT(runner_status(), 126);
    CHECK_INT(g_spawns, 0);
    {
        char b[512];
        rmdir(real(dir, b, sizeof(b)));
    }
    CHECK_INT(g_live, base);
    CHECK_INT(g_efault, 0);
}

static void test_state_back(void)
{
    reset();
    int base = g_live;
    put_dir("/sd");
    run("x=1; for i in a b; do x=$x$i; done; cd /tmp");
    CHECK_STR(run("echo $x; pwd"), "1ab\n/tmp\n");
    CHECK_INT(handoff_files_left(), 0);

    reset();
    run("y=$(echo hi)");
    CHECK_STR(run("echo $y"), "hi\n");

    reset();
    put_file("/tmp/v.sh", "z=3\ncd /sd\n");
    run("source /tmp/v.sh");
    CHECK_STR(run("echo $z; pwd"), "3\n/sd\n");

    /* a script by name leaves nothing behind (Q5) */
    reset();
    put_file("/bin/s.sh", "w=1\ncd /tmp\nf() { echo f; }\n");
    run("s.sh");
    CHECK(strstr(run("set"), "w=1") == NULL);
    CHECK_STR(run("pwd"), "/\n");
    CHECK_STR(run("echo $w"), "\n");

    /* sh cannot write its state back: one line, the prompt's state unchanged, $? the line's */
    reset();
    runner_set_var("keep", "me");
    runner_set_cwd("/tmp");
    char outdir[64];
    snprintf(outdir, sizeof(outdir), "/tmp/.sh_out.%d", (int)getpid());
    put_dir(outdir);
    const char *o = run("for i in 1; do x=2; cd /sd; test 1 = 2; done");
    CHECK(strstr(o, "sh: cannot save the state (Is a directory)") != NULL);
    CHECK_STR(runner_var("keep"), "me");
    CHECK_STR(runner_var("x"), "");
    CHECK_STR(runner_cwd(), "/tmp");
    CHECK_INT(runner_status(), 1);
    {
        char b[512];
        rmdir(real(outdir, b, sizeof(b)));
    }
    CHECK_INT(handoff_files_left(), 0);
    CHECK_INT(g_live, base + runner_table() + sh_unit_table());
    CHECK_INT(g_efault, 0);
}

/* A sh that leaves a state file of its own: more variables than the table holds. */
static int crafted_hook(int argc, char **argv)
{
    (void)argc;
    char b[512], line[64];
    FILE *f = fopen(real(argv[3], b, sizeof(b)), "w");
    fputs("0\n0\n/sd\n15\n", f);
    for (int i = 0; i < 15; i++) {
        snprintf(line, sizeof(line), "v%d\nval%d\n", i, i);
        fputs(line, f);
    }
    fclose(f);
    unlink(argv[2]);
    return 0;
}

static void test_state_table_bound(void)
{
    reset();
    runner_set_var("old", "gone");
    runner_set_cwd("/tmp");
    put_dir("/sd");
    g_sh_hook = crafted_hook;
    run("for i in 1; do :; done");
    CHECK_INT(runner_nvars(), runner_maxvars());
    CHECK_STR(runner_var("v0"), "val0");
    CHECK_STR(runner_var("v11"), "val11");
    CHECK_STR(runner_var("v12"), "");
    CHECK_STR(runner_cwd(), "/sd");
    CHECK_INT(handoff_files_left(), 0);
    g_sh_hook = spy_hook;
}

static void test_functions_and_syntax(void)
{
    reset();
    CHECK_STR(run("f() { echo a; }; f"), "a\n");
    CHECK_STR(run("f() { echo a; }"), "sh: functions last for one line; put them in a script\n");
    CHECK_STR(run("f"), "f: command not found\n");
    CHECK_INT(runner_status(), 127);
    CHECK_STR(run("(echo a; echo b)"), "a\nb\n");
    const char *o = run("( echo a");
    CHECK(strstr(o, "syntax error") != NULL);
    CHECK_INT(runner_status(), 2);
    CHECK_STR(run("echo still here"), "still here\n");
    CHECK_INT(g_efault, 0);
}

/* LINUX-01: a `for` of more words than the loop holds, typed at the line runner of a
 * PSRAM board, is refused by `sh` on its fd 2 in one write (a message and its newline drained
 * apart let the sentinel `echo` land mid-line, and `dbt shell run` then never
 * sees its status), and the runner is back at its prompt with nothing of the
 * hand-off left behind. */
static void test_for_word_limit_through_sh(void)
{
    reset();
    char line[1024];
    int  o = snprintf(line, sizeof(line), "for i in");
    for (int w = 1; w <= 40; w++) o += snprintf(line + o, sizeof(line) - (size_t)o, " %d", w);
    snprintf(line + o, sizeof(line) - (size_t)o, "; do echo $i; done; echo END:$?");

    const char *out = run(line);
    CHECK_INT(g_sh_runs, 1);
    CHECK_INT(g_errlog_writes, 1);
    CHECK(strstr(out, "END:2\n") != NULL);
    CHECK(strstr(out, "shell: too many words (max 32)") != NULL);
    CHECK(strstr(out, "1\n") == NULL);
    CHECK_INT(handoff_files_left(), 0);
    CHECK_INT(g_efault, 0);
    CHECK_STR(run("echo back"), "back\n");
    CHECK_INT(runner_status(), 0);
}

/* Ctrl-C while the runner waits for sh (AC15). */
static void test_ctrl_c(void)
{
    reset();
    g_sh_hang = 1;
    g_ctrlc_in = 2;
    const char *o = run("for i in 1; do x; done");
    CHECK(strstr(o, "^C") != NULL);
    CHECK_INT(runner_status(), 130);
    CHECK_INT(g_nstops, 1);
    CHECK_INT(g_stops[0], 100);
    CHECK_INT(handoff_files_left(), 0);
    CHECK_STR(run("echo next"), "next\n");
}

/* ----- command words with a `/` (AC20) ------------------------------------------ */

static void test_path_words(void)
{
    reset();
    put_dir("/sd");
    put_dir("/sd/x");
    put_dir("/sd/y");
    put_dir("/sd/apps");
    put_file("/sd/x/foo.dap", "");
    put_file("/sd/x/ls.dap", "");
    put_file("/sd/y/foo.dap", "");
    put_file("/sd/apps/foo.dap", "");
    put_file("/bin/ls.dap", "");
    runner_set_cwd("/sd/x");

    run("./foo a");
    CHECK_STR(g_spawn_paths[0], "/sd/x/foo.dap");
    CHECK_STR(g_argv[0], "./foo");
    CHECK_STR(g_argv[1], "a");
    CHECK_INT(g_argc, 2);
    reset();
    runner_set_cwd("/sd/x");
    run("../y/foo");
    CHECK_STR(g_spawn_paths[0], "/sd/y/foo.dap");
    reset();
    run("/sd/apps/foo");
    CHECK_STR(g_spawn_paths[0], "/sd/apps/foo.dap");
    run("/sd/apps/foo.dap");
    CHECK_STR(g_spawn_paths[1], "/sd/apps/foo.dap");

    reset();
    runner_set_cwd("/sd/x");
    run("./ls");
    CHECK_INT(g_spawns, 1);
    CHECK(strcmp(g_spawn_paths[0], "/bin/ls.dap") != 0);
    CHECK_STR(g_spawn_paths[0], "/sd/x/ls.dap");

    reset();
    runner_set_cwd("/sd/x");
    run("./foo | wc -l");
    CHECK_INT(g_live_at_spawn, 2);
    CHECK_INT(g_spawns, 2);
    CHECK_STR(g_spawn_paths[0], "/sd/x/foo.dap");

    reset();
    runner_set_cwd("/sd/x");
    CHECK_STR(run("./nope"), "./nope: not found\n");
    CHECK_INT(runner_status(), 127);
    CHECK_STR(run("run ./nope"), "run: command not found\n");

    reset();
    runner_set_cwd("/sd/x");
    CHECK_STR(run("./foo &"), "[1] 100\n");
    CHECK_INT(g_launches, 0);
    CHECK_STR(g_spawn_paths[0], "/sd/x/foo.dap");
    CHECK_INT(g_spawns, 1);
    CHECK_INT(g_last_upstream, DUNEOS_CHILD_BACKGROUND);

    reset();
    runner_set_cwd("/sd/x");
    put_file("/sd/x/s.sh", "echo hi\n");
    CHECK_STR(run("./s.sh"), "hi\n");
    CHECK_INT(g_spawns, 1);
    CHECK_STR(g_spawn_paths[0], "/bin/sh.dap");

    reset();
    runner_set_cwd("/sd/x");
    run("foo");
    CHECK_INT(g_spawns, 1);
    CHECK_STR(g_spawn_paths[0], "/sd/apps/foo.dap");
    CHECK_STR(run("nosuch"), "nosuch: command not found\n");
    CHECK_INT(runner_status(), 127);
    CHECK_INT(g_spawns, 1);
    CHECK_INT(g_efault, 0);
}

/* The same words, in sh (AC20): the runner harness's cases against the interpreter. */
static void test_path_words_in_sh(void)
{
    reset();
    put_dir("/sd");
    put_dir("/sd/x");
    put_dir("/sd/y");
    put_dir("/sd/apps");
    put_file("/sd/x/foo.dap", "");
    put_file("/sd/y/foo.dap", "");
    put_file("/sd/apps/foo.dap", "");
    put_file("/sd/x/ls.dap", "");
    put_file("/bin/ls.dap", "");
    put_file("/sd/x/s.sh", "echo script $1\n");
    runner_set_cwd("/sd/x");
    g_sh_hook = NULL;

    static const struct { const char *line; const char *path; } t[] = {
        { "./foo a",              "/sd/x/foo.dap" },
        { "../y/foo",             "/sd/y/foo.dap" },
        { "/sd/apps/foo",         "/sd/apps/foo.dap" },
        { "/sd/apps/foo.dap",     "/sd/apps/foo.dap" },
        { "./ls",                 "/sd/x/ls.dap" },
    };
    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        shell_stubs_reset();
        snprintf(g_exec_cwd, sizeof(g_exec_cwd), "/sd/x");
        char text[64];
        snprintf(text, sizeof(text), "%s", t[i].line);
        char *av[] = { "sh", "-c", text };
        sh_unit_reset();
        sh_unit_set_cwd("/sd/x");
        g_out_len = 0;
        sh_unit_main(3, av);
        CHECK_INT(g_spawns, 1);
        CHECK_STR(g_spawn_paths[0], t[i].path);
    }

    shell_stubs_reset();
    snprintf(g_exec_cwd, sizeof(g_exec_cwd), "/sd/x");
    {
        char *av[] = { "sh", "-c", "./foo | wc -l" };
        sh_unit_main(3, av);
        CHECK_INT(g_live_at_spawn, 2);
        CHECK_INT(g_spawns, 2);
    }
    shell_stubs_reset();
    snprintf(g_exec_cwd, sizeof(g_exec_cwd), "/sd/x");
    {
        char *av[] = { "sh", "-c", "./nope" };
        g_out_len = 0;
        CHECK_INT(sh_unit_main(3, av), 127);
        CHECK_STR(g_out, "./nope: not found\n");
    }
    shell_stubs_reset();
    snprintf(g_exec_cwd, sizeof(g_exec_cwd), "/sd/x");
    {
        char *av[] = { "sh", "-c", "./s.sh q" };
        g_out_len = 0;
        CHECK_INT(sh_unit_main(3, av), 0);
        CHECK_STR(g_out, "script q\n");
        CHECK_INT(g_spawns, 0);
    }
    shell_stubs_reset();
    snprintf(g_exec_cwd, sizeof(g_exec_cwd), "/sd/x");
    {
        char *av[] = { "sh", "-c", "nosuch" };
        g_out_len = 0;
        CHECK_INT(sh_unit_main(3, av), 127);
        CHECK_STR(g_out, "nosuch: command not found\n");
        CHECK_INT(g_spawns, 0);
    }
    g_sh_hook = spy_hook;
    CHECK_INT(g_efault, 0);
}

/* ----- the line runner at the prompt --------------------------------------------- */

static void feed(char **blk, int *blen, const char *line)
{
    g_out_len = 0;
    g_out[0] = '\0';
    runner_feed(blk, blen, line);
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
    CHECK_INT(g_live, base + runner_table() + sh_unit_table());

    feed(&blk, &blen, "f() {");
    feed(&blk, &blen, "echo in f");
    feed(&blk, &blen, "}");
    CHECK(blk == NULL);
    CHECK_STR(g_out, "sh: functions last for one line; put them in a script\n");
    feed(&blk, &blen, "f");
    CHECK_STR(g_out, "f: command not found\n");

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
    CHECK_INT(runner_status(), 2);
    CHECK(blk == NULL);

    feed(&blk, &blen, "fi");
    CHECK(blk == NULL);
    CHECK_INT(g_efault, 0);
}

static void test_runner_lines(void)
{
    reset();
    int base = g_live;
    CHECK_STR(run("echo a; echo b"), "a\nb\n");
    CHECK_STR(run("x=1; echo $x"), "1\n");
    CHECK_STR(run("test 1 = 2 || echo no && echo yes"), "no\nyes\n");
    CHECK_STR(run("ext one two"), "one two\n");
    CHECK_STR(run("echo hi > /tmp/o; cat /tmp/o"), "hi\n");
    CHECK_STR(run("echo $?"), "0\n");
    CHECK_STR(run("echo $1 $# x"), " 0 x\n");
    CHECK_STR(run("echo \"a  b\" 'c  d'"), "a  b c  d\n");
    CHECK_INT(g_live, base + runner_table() + sh_unit_table());
    CHECK_INT(g_efault, 0);
    CHECK_INT(handoff_files_left(), 0);
    CHECK_INT(g_sh_runs, 0);
}

static void test_help(void)
{
    reset();
    CHECK_INT(stub_install_help("shell"), 0);
    const char *o = run("help");
    CHECK(strstr(o, "$#") != NULL);
    CHECK(strstr(o, "case W in") != NULL);
    CHECK(strstr(o, "local") != NULL);
    CHECK(strstr(o, "return") != NULL);
    CHECK(strstr(o, "shift") != NULL);
    CHECK(strstr(o, "NAME.sh") != NULL);
    CHECK(strstr(o, "&") != NULL);
    CHECK(strstr(o, "jobs") != NULL);
    CHECK(strstr(o, "wait") != NULL);
    CHECK(strstr(o, "$!") != NULL);
    CHECK(strstr(o, "( list )") != NULL);
    CHECK(strstr(o, "sh FILE") != NULL);
}

/* `help` is the runner's: sh has no copy of its text. */
static void test_sh_has_no_help(void)
{
    reset();
    char *av[] = { "sh", "-c", "help" };
    g_out_len = 0;
    CHECK_INT(sh_unit_main(3, av), 127);
    CHECK_STR(g_out, "help: command not found\n");
}

static void test_completion(void)
{
    reset();
    put_file("/bin/rec2.dap", "");
    int ts, bo, isdir;
    int n = runner_completions("ex", 2, &ts, &bo);
    CHECK(n >= 1);
    CHECK_STR(runner_comp_name(0, &isdir) ? runner_comp_name(0, &isdir) : "", "exit");
    n = runner_completions("rec", 3, &ts, &bo);
    CHECK_INT(n, 2);
    char lcp[64];
    CHECK_INT(runner_comp_lcp(lcp, sizeof(lcp)), 3);
    CHECK(runner_comp_name(0, &isdir) != NULL);
    CHECK(runner_comp_name(n, NULL) == NULL);
    put_dir("/tmp/sub");
    n = runner_completions("ls /tmp/su", 10, &ts, &bo);
    CHECK_INT(n, 1);
    CHECK_STR(runner_comp_name(0, &isdir), "sub");
    CHECK_INT(isdir, 1);
    /* the interpreter's words are not the runner's to complete */
    n = runner_completions("so", 2, &ts, &bo);
    CHECK_INT(n, 0);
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
    put_file("/bin/sh.dap", "");

    test_classification();
    test_handoff_start();
    test_state_back();
    test_state_table_bound();
    test_functions_and_syntax();
    test_for_word_limit_through_sh();
    test_ctrl_c();
    test_path_words();
    test_path_words_in_sh();
    test_feed();
    test_runner_lines();
    test_help();
    test_completion();
    test_sh_has_no_help();

    nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return t_report("test_shell_handoff");
}
