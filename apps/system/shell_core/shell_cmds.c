/*
 * shell_cmds.c — DuneOS shell command dispatch (shared by all shell backends).
 *
 * NOT a standalone compilation unit. Include from a backend that provides:
 *
 *   static char  s_cwd[CWD_MAX];          // current working directory
 *   static void  sh_out(const char *s);   // write a string to the shell output
 *   static void  sh_outln(const char *s); // write a string + newline
 *   static void  sh_write(const char *d, int len); // write a raw chunk (stream sink)
 *   static int   sh_poll_ctrl_c(void);    // 1 if Ctrl-C arrived on the console
 *                                         // (a bounded wait; 0 where there is none)
 *
 * Provides: exec_line(char *line), try_run_bin(), pass_exec_args().
 *
 * Built three ways, one source (SCRIPT-04, ADR 074; shell_config.h picks):
 *   SHELL_SH    apps/system/bin/sh: the whole interpreter, subshells and jobs too.
 *   SHELL_FULL  the SCRIPT-01 interpreter of a resident shell on a board without PSRAM:
 *               SHELL_OLD, the code as it was before SCRIPT-04, with no hand-off at all.
 *   SHELL_THIN  the line runner of a board with PSRAM: simple commands, pipelines,
 *               redirects, variables, globs, `;` `&&` `||` and the builtins; a line
 *               that needs the interpreter is handed to /bin/sh.
 */

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <sys/stat.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <ctype.h>
#include <stdarg.h>
#include <sys/select.h>
#include <sys/time.h>

#include "shell_config.h"
#include "shell_fd_guard.c"
#include "shell_redir_policy.h"
#include "shell_run_path.h"
#include "shell_bg.h"
#include "shell_wait.h"
#include "shell_exec_args.h"
#include "shell_complete.h"
#include "shell_script.h"
#include "shell_errline.h"
#include "shell_tty.h"
#ifndef SHELL_SH
#define SHELL_JOBS_ONE_STAGE
#endif
#include "shell_jobs.h"
#ifdef SHELL_THIN
#include "shell_handoff.h"
#endif
#include "duneos/tmpfs_store.h"
#include "duneos/child_table.h"

static size_t sh_strlcpy(char *dst, const char *src, size_t n)
{
    size_t i;
    for (i = 0; i + 1 < n && src[i]; i++) dst[i] = src[i];
    if (n) dst[i] = '\0';
    return strlen(src);
}

/* ----- kernel ABI -------------------------------------------------------- */

#include "duneos/glob.h"
#include "duneos/abi.h"   /* duneos_app_t + duneos_app_manifest_t */
#include "duneos/slot_info.h"

extern void duneos_exit(int code);
extern int  usleep(unsigned int useconds);

typedef void (*duneos_shell_sink_fn)(const char *data, int len, void *ctx);

extern int  duneos_loader_load(const char *path, duneos_app_t **out);
extern void duneos_loader_unload(duneos_app_t *app);
extern int  duneos_supervisor_launch(const char *path);
extern int  duneos_supervisor_list_slots(duneos_slot_info_t *out, int count);
extern const duneos_app_manifest_t *duneos_loader_get_manifest(const duneos_app_t *app);

/* Every command is a foreground child in its own task (ADR 059). */
extern int  duneos_child_spawn_piped(const char *path, int *pid, int upstream, int pipe_out);
extern int  duneos_child_wait_err(int pid, int *code, duneos_shell_sink_fn sink, void *ctx,
                                  duneos_shell_sink_fn err_sink, void *err_ctx, uint32_t timeout_ms);
extern int  duneos_child_stop(int pid);

#define CHILD_POLL_MS 100   /* the wait's bound: the console is watched between */

/* A shell that owns its console as a terminal (SHELL_TTY, ADR 087) is told of a Ctrl-C by
 * its wait, which returns EINTR once the kernel has stopped the foreground; the other shells
 * look at their console between waits. `s_sigint` is set once a Ctrl-C stopped a command: the
 * list, loop or script it was in ends with it, until the next typed line. */
#ifdef SHELL_TTY
#define SH_KTTY 1
#else
#define SH_KTTY 0
#endif
static int s_sigint;

static void ctrl_c_seen(void);
static int  sh_interrupted(void);

/* The console's line settings around a foreground command: kept before it starts,
 * given back when it was killed. Backends with no terminal define neither. */
#ifndef SHELL_HAS_TTY
static inline void sh_tty_save(void) {}
static inline void sh_tty_restore(void) {}
static inline void sh_tty_note(void) {}
#endif

extern char **environ;
static const char *var_get(const char *name);
static void sh_write(const char *data, int len);   /* defined by the backend */

/* The shell's own diagnostics are the running stage's fd 2: from here on sh_outln
 * follows its `2>`, as a POSIX shell's `cmd 2>/dev/null` silences "not found".
 * (sh_outln) is the backend's plain console line. */
static void diag_ln(const char *s);
#define sh_outln(s) diag_ln(s)

/* ----- configuration ----------------------------------------------------- */

/* The backends include <dirent.h> before this file, under -D_POSIX_C_SOURCE alone, which
 * hides the DT_* values; they are the same ones the kernel's header gives. */
#ifndef DT_DIR
#define DT_REG 1
#define DT_DIR 2
#endif

#define CWD_MAX       256
#define BIN_DIR       "/sd/bin"
#define FLASH_BIN_DIR "/bin"
#define SD_APPS_DIR   "/sd/apps"
#define DEFAULT_PATH  FLASH_BIN_DIR ":" BIN_DIR ":" SD_APPS_DIR

/* ----- path resolution --------------------------------------------------- */

/* Collapse `.`, `..` and `//` on an absolute path, in place. The VFS (FAT /
 * LittleFS) does not resolve `..` itself, so the shell must do it before any
 * stat()/open() — otherwise `cd ..`, `cat ../x`, globs, etc. all fail. */
static void normalize_path(char *p, size_t cap)
{
    char out[CWD_MAX];
    int  oi = 1;
    out[0] = '/';
    for (const char *s = p; *s; ) {
        while (*s == '/') s++;
        if (!*s) break;
        const char *start = s;
        while (*s && *s != '/') s++;
        int len = (int)(s - start);
        if (len == 1 && start[0] == '.') continue;
        if (len == 2 && start[0] == '.' && start[1] == '.') {
            while (oi > 1 && out[oi - 1] != '/') oi--;
            if (oi > 1) oi--;                       /* drop the separating '/' */
            continue;
        }
        if (oi > 1 && oi < (int)sizeof(out) - 1) out[oi++] = '/';
        for (int i = 0; i < len && oi < (int)sizeof(out) - 1; i++) out[oi++] = start[i];
    }
    out[oi] = '\0';
    sh_strlcpy(p, out, cap);
}

static void resolve_path(const char *arg, char *out, size_t out_sz)
{
    if (arg[0] == '/') sh_strlcpy(out, arg, out_sz);
    else               snprintf(out, out_sz, "%s/%s", s_cwd, arg);
    normalize_path(out, out_sz);
}

/* `path` made absolute in place (the source and the destination must not overlap). */
static void absolutize(char *path, size_t n)
{
    if (path[0] == '/') return;
    char rel[CWD_MAX];
    sh_strlcpy(rel, path, sizeof(rel));
    resolve_path(rel, path, n);
}

/* ----- exec args --------------------------------------------------------- */

#define EXEC_ARGS_PATH "/tmp/.exec_args"

extern int esp_get_free_heap_size(void);

static int s_args_fd = -1;

static int args_io_open(void *ctx)
{
    (void)ctx;
    s_args_fd = open(EXEC_ARGS_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    return s_args_fd;
}
static ssize_t args_io_write(void *ctx, const char *d, size_t n)
{
    (void)ctx;
    return write(s_args_fd, d, n);
}
static int args_io_close(void *ctx)
{
    (void)ctx;
    int fd = s_args_fd;
    s_args_fd = -1;
    return fd < 0 ? 0 : close(fd);
}
/* A stale file would hand the next bin the previous command's arguments
 * (a command read another's argc and printed its usage). Better none. */
static void args_io_remove(void *ctx)
{
    (void)ctx;
    if (s_args_fd >= 0) { close(s_args_fd); s_args_fd = -1; }
    unlink(EXEC_ARGS_PATH);
}

/* One line formatted and written: the call sites of the shell's messages stay small. */
static __attribute__((noinline, format(printf, 1, 2))) void sh_outf(const char *fmt, ...)
{
    char m[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m, sizeof(m), fmt, ap);
    va_end(ap);
    sh_outln(m);
}

/* 0 when the bin will find its arguments; otherwise the refusal is printed and
 * the status to return (SHELL_EXIT_NOEXEC) comes back, with nothing launched. */
static __attribute__((noinline)) int pass_exec_args(const char *cmd, int argc, char **argv)
{
    static const exec_args_io_t io = {
        args_io_open, args_io_write, args_io_close, args_io_remove, NULL,
    };
    int rc = exec_args_write(&io, s_cwd, argc, argv);
    if (rc == 0) return 0;
    char m[CWD_MAX + 64];
    int st = exec_args_refusal(m, sizeof(m), cmd, rc, (unsigned long)esp_get_free_heap_size());
    sh_outln(m);
    return st;
}

/* ----- redirectable output ----------------------------------------------- */
/* Builtin normal output goes through sh_emit so a pipeline / `>` can capture it
 * to a file (s_emit_fd >= 0); otherwise it renders on the shell (backend sh_out).
 * Errors keep using sh_outln directly — they belong on the terminal, not in a
 * redirected file. */
static int s_emit_fd = -1;
static int s_sink_failed = 0;

/* A line and its newline in one write (shell_errline's), so nothing the console
 * interleaves can separate them. */
static int s_line_fd;
static int s_line_failed;

static void fd_line_w(const char *d, int len)
{
    if (write(s_line_fd, d, (size_t)len) != (ssize_t)len) s_line_failed = 1;
}

static int fd_line(int fd, const char *s)
{
    s_line_fd = fd;
    s_line_failed = 0;
    shell_errline(s, fd_line_w);
    return s_line_failed ? -1 : 0;
}

#ifdef SHELL_SH
#define console_ln(s) shell_errline((s), sh_write)
#else
#define console_ln(s) (sh_outln)(s)
#endif

static void sh_emitln(const char *s)
{
    if (s_emit_fd >= 0) {
        if (s_sink_failed) return;
        if (fd_line(s_emit_fd, s) < 0) s_sink_failed = 1;
    } else console_ln(s);
}

/* ----- built-in commands ------------------------------------------------- */

static int cmd_cd(int argc, char **argv)
{
    const char *home = var_get("HOME");
    char path[CWD_MAX];
    resolve_path(argc >= 2 ? argv[1] : home[0] ? home : "/", path, sizeof(path));
    if (strcmp(path, "/") != 0) {
        struct stat st;
        if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
            sh_outf("cd: %.128s: not a directory", path);
            return 1;
        }
    }
    sh_strlcpy(s_cwd, path, CWD_MAX);
    return 0;
}

static void echo_put(const char *s, int n)
{
    if (s_emit_fd < 0) { sh_write(s, n); return; }
    if (!s_sink_failed && write(s_emit_fd, s, (size_t)n) != n) s_sink_failed = 1;
}

/* One byte under the console writer's 128 B window less its CRLF room: a line
 * that fits it is one write. A full window keeps its last byte back, so the
 * terminator always leaves with text and never alone. */
#define ECHO_WIN 126

static void echo_ch(char *b, int *o, char c)
{
    if (*o == ECHO_WIN) {
        echo_put(b, *o - 1);
        b[0] = b[*o - 1];
        *o = 1;
    }
    b[(*o)++] = c;
}

/* BusyBox ash: only the leading words made of n, e and E are options. */
static __attribute__((noinline)) void cmd_echo(int argc, char **argv)
{
    int nl = 1, esc = 0, i = 1, stop = 0;
    for (; i < argc; i++) {
        const char *a = argv[i];
        int ok = a[0] == '-' && a[1];
        for (const char *f = a + 1; ok && *f; f++) ok = *f == 'n' || *f == 'e' || *f == 'E';
        if (!ok) break;
        for (const char *f = a + 1; *f; f++) {
            if (*f == 'n') nl = 0;
            else esc = *f == 'e';
        }
    }
    char b[ECHO_WIN];
    int  o = 0;
    for (int first = i; i < argc && !stop; i++) {
        if (i > first) echo_ch(b, &o, ' ');
        for (const char *s = argv[i]; *s && !stop; s++) {
            char c = *s;
            if (esc && c == '\\' && s[1]) {
                c = *++s;
                static const char NAMES[] = "abfnrtv\\", CHARS[] = "\a\b\f\n\r\t\v\\";
                const char *k = strchr(NAMES, c);
                if (k) c = CHARS[k - NAMES];
                else if (c == 'c') { stop = 1; nl = 0; continue; }
                else if (c == '0') {
                    int v = 0;
                    for (int j = 0; j < 3 && s[1] >= '0' && s[1] <= '7'; j++) v = v * 8 + (*++s - '0');
                    c = (char)v;
                } else echo_ch(b, &o, '\\');
            }
            echo_ch(b, &o, c);
        }
    }
    if (nl) echo_ch(b, &o, '\n');
    if (o) echo_put(b, o);
}

static int run_path_exists(void *ctx, const char *path)
{
    (void)ctx;
    struct stat st;
    return stat(path, &st) == 0;
}

#ifndef SHELL_SH
static const char *const k_builtins[] = {
    "cd", "pwd", "echo", "test", "set", "exit", "help", "true", "false",
    "export", "unset", "env", "jobs", "wait",
};

#ifndef DUNEOS_APP_NAME
#define DUNEOS_APP_NAME "shell"
#endif

#ifdef SHELL_OLD
#define HELP_OTHER_BUILD "{t}"
#else
#define HELP_OTHER_BUILD "{o}"
#endif

/* The text is share/<app>/help.txt, the SD copy first, not a string in every resident
 * shell. Opened by name: libdune's lookup costs about 500 B of code in each shell. A line
 * that starts {o} or {t} belongs to one build of the shell only. */
static __attribute__((noinline)) int help_from_file(void)
{
    int fd = open("/sd/share/" DUNEOS_APP_NAME "/help.txt", O_RDONLY);
    if (fd < 0) fd = open("/share/" DUNEOS_APP_NAME "/help.txt", O_RDONLY);
    if (fd < 0) return -1;
    char chunk[48], line[112];
    int ll = 0, n;
    while ((n = (int)read(fd, chunk, sizeof(chunk))) > 0) {
        for (int i = 0; i < n; i++) {
            if (chunk[i] != '\n') { if (ll < (int)sizeof(line) - 1) line[ll++] = chunk[i]; continue; }
            line[ll] = '\0';
            ll = 0;
            if (strncmp(line, HELP_OTHER_BUILD, 3) == 0) continue;
            sh_emitln(line[0] == '{' && line[2] == '}' ? line + 3 : line);
        }
    }
    close(fd);
    return 0;
}

static __attribute__((noinline)) void cmd_help(void)
{
    if (help_from_file() == 0) return;
    char names[96];
    size_t o = 0;
    for (size_t i = 0; i < sizeof(k_builtins) / sizeof(k_builtins[0]) && o + 12 < sizeof(names); i++)
        o += (size_t)snprintf(names + o, sizeof(names) - o, " %s", k_builtins[i]);
    sh_emitln("Built-in commands:");
    sh_emitln(names + 1);
}
#endif

/* ----- bin fallback ------------------------------------------------------ */

/* Stream sink for a child's stdout: duneos_child_wait hands us each chunk the
 * child wrote, on this task. sh_write (backend-provided) renders it. */
/* Re-entrancy guard: a sink must never call back into a sink. If a child's fd 1
 * ever ends up pointing at /dev/shellpipe-of-itself, the sink would recurse
 * forever (instant reboot). One static flag (the sink only ever runs on the
 * shell's task) turns that into a dropped write, not a crash. */
static int s_in_sink = 0;

static void sh_write(const char *data, int len);   /* defined by the backend */
static void stream_sink(const char *data, int len, void *ctx)
{
    (void)ctx;
    if (s_in_sink) return;
    s_in_sink = 1;
    sh_write(data, len);
    s_in_sink = 0;
}

#ifdef SHELL_SH
/* A child's fd 2 left on the console: `sh` runs inside a command's captures, so it
 * relays that to its own fd 2 and never into what its stdout feeds. */
static void errcons_sink(const char *data, int len, void *ctx)
{
    (void)ctx;
    if (s_in_sink) return;
    s_in_sink = 1;
    sh_ewrite(data, len);
    s_in_sink = 0;
}
#else
#define errcons_sink stream_sink
#endif

/* Where the child being run writes its fd 2 (LINUX-01): the console unless the
 * stage said otherwise. ERR_MERGE hands it to the stdout sink with the rest. */
enum { ERR_CONSOLE, ERR_FILE, ERR_MERGE };
static int s_emode = ERR_CONSOLE;
static int s_efd   = -1;

static void errfile_sink(const char *data, int len, void *ctx)
{
    if (s_in_sink) return;
    s_in_sink = 1;
    int fd = *(int *)ctx;
    if (fd >= 0 && len > 0 && write(fd, data, len) != len) { /* a diagnostic that cannot be saved is not worth a status */ }
    s_in_sink = 0;
}

static void diag_ln(const char *s)
{
    if (s_emode == ERR_FILE && s_efd >= 0) {
        if (fd_line(s_efd, s) < 0) { /* as errfile_sink */ }
    } else if (s_emode == ERR_MERGE && s_emit_fd >= 0) {
        if (!s_sink_failed && fd_line(s_emit_fd, s) < 0) s_sink_failed = 1;
    } else if (s_emode == ERR_MERGE) {
        console_ln(s);
    } else {
        (sh_outln)(s);
    }
}

/* Sink that writes a child's output to an fd (pipe scratch / `>` file). */
static void file_sink(const char *data, int len, void *ctx)
{
    if (s_in_sink) return;
    s_in_sink = 1;
    int fd = *(int *)ctx;
    if (fd >= 0 && len > 0 && !s_sink_failed && write(fd, data, len) != len)
        s_sink_failed = 1;
    s_in_sink = 0;
}

static int run_app_path(const char *cmd, const char *path, int argc, char **argv,
                        duneos_shell_sink_fn sink, void *ctx);

/* Where the command word `cmd` runs from. A word with no `/` is searched in $PATH
 * (an unset or empty PATH is the default), `.dap` appended unless typed. A word with
 * a `/` is a path, relative to the cwd, `.dap` appended when missing, and never looked
 * up in $PATH (`./ls` is not `ls`). 1 and its path, or 0 when the file is not there
 * (the caller says `not found`). */
static __attribute__((noinline)) int cmd_path(const char *cmd, char *path, size_t n)
{
    int found = shell_run_resolve(cmd, var_get("PATH"), path, n, run_path_exists, NULL);
    if (found < 0) return 0;
    if (found) return 1;
    if (!strchr(cmd, '/')) return 0;
    absolutize(path, n);
    return run_path_exists(NULL, path);
}

/* `NAME: command not found` for a bare word, `NAME: not found` for a path. */
static void say_not_found(const char *cmd)
{
    sh_outf("%.100s: %snot found", cmd, strchr(cmd, '/') ? "" : "command ");
}

/* The stages of the streaming pipeline being run (ADR 059), so a Ctrl-C can stop
 * them all and the last stage knows what feeds it. Every run_pipeline owns one
 * for its duration and restores its caller's. */
typedef struct {
    int n;                          /* upstream stages launched */
    int pids[SHELL_STREAM_MAX];
    int up;                         /* the stage the next spawn reads from, or 0 */
} stream_ctx_t;

static stream_ctx_t *s_stream;

static void stream_stop_all(const stream_ctx_t *st)
{
    for (int i = 0; i < st->n; i++) duneos_child_stop(st->pids[i]);
}

/* ----- background jobs (SCRIPT-04, SHELL-RUN-01, ADR 059 addenda) -------------- */
/* A job is one to four children of the shell, in a table that is on the heap only
 * while a job is. Their output goes to the console (or the job's `>` file) whenever
 * the shell waits for something: a foreground command, `wait`, a key at the prompt.
 * Ctrl-C reaches the foreground's stream_ctx_t, never a job. */

static shell_jobs_t *s_jobs;
static char     s_job_last;       /* the last byte a job printed */
static unsigned s_job_printed;    /* bytes jobs have printed: a quiet console is not idle while it moves */
static int      s_last_bg;        /* $! — the pid of the last job's last stage */
#ifdef SHELL_SH
static int s_prompt_mode;         /* `sh` runs a line typed at a resident shell: it reports its jobs */
static int s_cmds_run, s_funcs_def;   /* statements run, functions defined: a line of definitions only is noted */
#define JOB_REPORTS s_prompt_mode
#else
#define JOB_REPORTS 1
#endif

static void job_say(const char *line)
{
    if (s_job_last && s_job_last != '\n') sh_write("\n", 1);
    s_job_last = 0;
    sh_outln(line);
}

static void job_sink(const char *data, int len, void *ctx)
{
    const shell_job_t *j = ctx;
    if (len <= 0) return;
    if (j->out_fd >= 0) {
        ssize_t w = write(j->out_fd, data, (size_t)len);
        (void)w;
        return;
    }
    stream_sink(data, len, NULL);
    s_job_last = data[len - 1];
    s_job_printed += (unsigned)len;
}

static void job_errfile_sink(const char *data, int len, void *ctx)
{
    const shell_job_t *j = ctx;
    if (len > 0 && j->err_fd >= 0) {
        ssize_t w = write(j->err_fd, data, (size_t)len);
        (void)w;
    }
}

static void job_drop(shell_job_t *j)
{
    if (j->out_fd >= 0) close(j->out_fd);
    if (j->err_fd >= 0) close(j->err_fd);
    j->num = 0;
}

#define JOBS_EACH(jp) \
    for (shell_job_t *jp = s_jobs ? s_jobs->j : NULL; jp && jp < s_jobs->j + SHELL_JOBS_MAX; jp++)

static void jobs_trim(void)
{
    if (s_jobs && !shell_jobs_count(s_jobs)) { free(s_jobs); s_jobs = NULL; }
}

/* One look at every live stage: what it wrote is shown, an ended one is waited
 * for. `target` is the pid this call may block on for CHILD_POLL_MS. 1 when a Ctrl-C ended
 * that wait (SHELL_TTY). */
static __attribute__((noinline)) int jobs_pump(int target)
{
    int intr = 0;
    JOBS_EACH(j)
        for (int k = 0; j->num && k < SHELL_JOB_N(j); k++) {
            if (j->reaped & (1u << k)) continue;
            int code = 0;
            duneos_shell_sink_fn es = j->err_fd == SHELL_JOB_ERR_MERGE ? NULL
                                    : j->err_fd >= 0 ? job_errfile_sink : errcons_sink;
            int rc = duneos_child_wait_err(j->pids[k], &code, job_sink, j, es, j,
                                           j->pids[k] == target ? CHILD_POLL_MS : 0);
            if (rc == -ETIMEDOUT) continue;
            if (rc == -EINTR && SH_KTTY) { intr = 1; continue; }
            j->reaped |= 1u << k;
            if (k == SHELL_JOB_N(j) - 1) j->code = rc == 0 ? code : 1;
        }
    return intr;
}

/* The jobs, listed (`jobs`) or only the finished ones reported and dropped. */
static __attribute__((noinline)) void jobs_show(int list)
{
    jobs_pump(0);
    JOBS_EACH(j) {
        int done = shell_job_done(j);
        if (!j->num || !(list || done)) continue;
        char line[SHELL_JOB_TEXT_MAX + 48];
        shell_job_fmt(line, sizeof(line), s_jobs, j, list);
        if (list) sh_emitln(line); else if (JOB_REPORTS) job_say(line);
        if (done) job_drop(j);
    }
    jobs_trim();
}

/* The pid of the first stage of `j` that has not been waited for, or 0 (a free slot too). */
static int job_live_pid(const shell_job_t *j)
{
    for (int k = 0; j->num && k < SHELL_JOB_N(j); k++)
        if (!(j->reaped & (1u << k))) return j->pids[k];
    return 0;
}

/* Waits for `j`, showing what it writes. Its status, or -1 when Ctrl-C ended the wait
 * (the job goes on). `sh` does not read the console: a Ctrl-C reaches the shell that
 * started it, which stops `sh`. */
static int wait_job(shell_job_t *j)
{
    int pid;
    while ((pid = job_live_pid(j)) != 0) {
        int intr = jobs_pump(pid);
        if (job_live_pid(j) && (intr || sh_poll_ctrl_c())) {
            ctrl_c_seen();
            return -1;
        }
    }
    int st = j->code;
    job_drop(j);
    return st;
}

/* wait [%N|PID]: one job, or every job. */
static __attribute__((noinline)) int cmd_wait(int argc, char **argv)
{
    int st = 0;
    shell_job_t *one = NULL;
    if (argc > 1) {
        const char *a = argv[1];
        if (s_jobs) one = a[0] == '%' ? shell_jobs_by_num(s_jobs, atoi(a + 1)) : shell_jobs_by_pid(s_jobs, atoi(a));
        if (!one) {
            sh_outf("wait: %.40s: no such job", a);
            return SHELL_EXIT_NOTFOUND;
        }
    }
    JOBS_EACH(j)
        if (st >= 0 && j->num && (!one || j == one)) st = wait_job(j);
    jobs_trim();
    return st < 0 ? DUNEOS_CHILD_EXIT_INTR : one ? st : 0;
}

/* The pid of a live stage of the table, or 0. */
static int jobs_live_pid(void)
{
    JOBS_EACH(j) {
        int pid = job_live_pid(j);
        if (pid) return pid;
    }
    return 0;
}

#ifdef SHELL_SH
/* What the text started and did not wait for ends with it: each job's output
 * is shown, and in a line typed at the prompt its `Done` line. */
static __attribute__((noinline)) void jobs_finish(void)
{
    while (s_jobs && shell_jobs_count(s_jobs)) {
        jobs_pump(jobs_live_pid());
        jobs_show(0);
    }
}
#endif

#ifndef SHELL_SH
extern int kill(int pid, int sig);

#define JOBS_END_SLICES 20   /* x CHILD_POLL_MS: the most a session end waits for its jobs */

/* The shell, or the telnet session, ends: its jobs get TERM, as at a terminal hang-up,
 * are reaped, and the table is gone, so the next session starts with none. */
static __attribute__((noinline)) void jobs_end(void)
{
    JOBS_EACH(j) {
        int pid = job_live_pid(j);
        if (pid) kill(pid, 15);
    }
    for (int t = 0, pid; t < JOBS_END_SLICES && (pid = jobs_live_pid()) != 0; t++) jobs_pump(pid);
    JOBS_EACH(j) if (j->num) job_drop(j);
    jobs_trim();
    s_last_bg = 0;
}

/* The idle loop of a console: what the jobs wrote since the last look is shown. 1 when
 * something was; the line being edited is not redrawn, so the output lands where the
 * cursor is, as it does on Linux. */
static __attribute__((unused)) int shell_idle(void)
{
    unsigned before = s_job_printed;
    jobs_pump(0);
    return s_job_printed != before;
}

/* The prompt is about to be drawn: the jobs that ended are reported, once. */
static __attribute__((unused)) void shell_before_prompt(void)
{
    jobs_show(0);
}

/* A console whose read() blocks (jtag_shell, g_shell's key device): with a job alive the
 * wait for input goes a slice at a time, and the jobs are drained between slices.
 * 1 when `fd` has input, or the console cannot say (read then blocks as it always did);
 * 0 after a slice with none, `*printed` set when a job wrote meanwhile. */
static __attribute__((unused)) int shell_input_wait(int fd, int *printed)
{
    *printed = 0;
    if (!s_jobs) return 1;
    fd_set r;
    struct timeval tv = { 0, CHILD_POLL_MS * 1000 };
    FD_ZERO(&r);
    FD_SET(fd, &r);
    int rc = select(fd + 1, &r, NULL, NULL, &tv);
    if (rc != 0) return 1;
    *printed = shell_idle();
    return 0;
}
#endif

/* Run an external bin, streaming its stdout to `sink`. Returns the app's exit
 * code, or -1 if no such command (caller prints "not found"). */
static int try_run_bin(const char *cmd, int argc, char **argv,
                       duneos_shell_sink_fn sink, void *ctx)
{
    char path[CWD_MAX];
    if (!cmd_path(cmd, path, sizeof(path))) return -1;
    return run_app_path(cmd, path, argc, argv, sink, ctx);
}

static void ctrl_c_seen(void)
{
    (sh_outln)("^C");   /* the terminal's echo, not a diagnostic a `2>` takes */
    s_sigint = 1;
}

/* Asked before the shell goes on to other work: a Ctrl-C typed while no child was waited for
 * is seen here. The terminal is looked at first by any wait that may block, and no child has
 * pid 0, so that one comes back at once. `sh` is itself a stopped child: it ends in the sleep.
 * The other consoles have no look that costs nothing: see loop_stops. */
static __attribute__((noinline)) int sh_interrupted(void)
{
#ifdef SHELL_TTY
    if (!s_sigint && duneos_child_wait_err(0, NULL, NULL, NULL, NULL, NULL, 1) == -EINTR) ctrl_c_seen();
#elif defined(SHELL_SH)
    usleep(0);
#endif
    return s_sigint;
}

/* The arguments handed over and the child spawned: 0 and its pid, or the status the
 * statement ends in, the refusal already printed. */
static __attribute__((noinline)) int child_start(const char *cmd, const char *path, int argc,
                                                 char **argv, int up, int piped, int *pid)
{
    if (sh_interrupted()) return DUNEOS_CHILD_EXIT_INTR;
    int refused = pass_exec_args(cmd, argc, argv);
    if (refused) return refused;
    int rc = duneos_child_spawn_piped(path, pid, up, piped);
    if (rc == 0) return 0;
    sh_outf("%.48s: cannot start (%s)", cmd, strerror(-rc));
    return shell_spawn_status(rc);
}

#ifdef SHELL_LENDS_TTY
#ifndef SHELL_TTY_REMOTE
#define SHELL_TTY_REMOTE 0
#endif

/* Lends the terminal to the command that reads it itself (publish) or takes it back. */
static __attribute__((noinline)) void tty_lend(int publish)
{
    char name[32], line[24];
    if (shell_tty_name(name, sizeof(name), getpid()) != 0) return;
    if (!publish) { unlink(name); return; }
    int n = shell_tty_format(line, sizeof(line), s_fd_r, s_fd_w, SHELL_TTY_REMOTE);
    int fd = n > 0 ? open(name, O_WRONLY | O_CREAT | O_TRUNC, 0600) : -1;
    if (fd < 0) return;
    if (write(fd, line, (size_t)n) != n) unlink(name);
    close(fd);
}
#else
static inline void tty_lend(int publish) { (void)publish; }
#endif

static int run_app_wait(const char *cmd, const char *path, int argc, char **argv,
                        duneos_shell_sink_fn sink, void *ctx, int owns_tty);

static int run_app_path(const char *cmd, const char *path, int argc, char **argv,
                        duneos_shell_sink_fn sink, void *ctx)
{
    int owns_tty = shell_tty_claims(path);
    if (owns_tty) tty_lend(1);
    int rc = run_app_wait(cmd, path, argc, argv, sink, ctx, owns_tty);
    if (owns_tty) tty_lend(0);
    return rc;
}

static int run_app_wait(const char *cmd, const char *path, int argc, char **argv,
                        duneos_shell_sink_fn sink, void *ctx, int owns_tty)
{
    int pid = 0;
    int up  = s_stream ? s_stream->up : 0;
    if (s_stream) s_stream->up = 0;
    sh_tty_save();
    int rc  = child_start(cmd, path, argc, argv, up, 0, &pid);
    if (rc != 0) return rc;

    /* Bounded waits: each return drains the child's output to the sink and looks
     * for Ctrl-C. The child's code is its own, 130 after the Ctrl-C (exec_line sees to
     * the one that had ended by then). */
    int code    = 0;
    int stopped = 0;
    duneos_shell_sink_fn es = s_emode == ERR_MERGE ? NULL : s_emode == ERR_FILE ? errfile_sink : errcons_sink;
    void *ec = s_emode == ERR_FILE ? &s_efd : NULL;
    for (;;) {
        rc = duneos_child_wait_err(pid, &code, sink, ctx, es, ec, CHILD_POLL_MS);
        if (rc == 0) {
            if (stopped || code >= 128) sh_tty_restore();
            else sh_tty_note();
            return code;
        }
        if (rc != -ETIMEDOUT && !(SH_KTTY && rc == -EINTR)) {
            sh_outf("%.48s: wait failed (%s)", cmd, strerror(-rc));
            return 1;
        }
        /* An upstream stage blocks on a full stderr relay until it is drained. */
        if (s_stream)
            for (int i = 0; i < s_stream->n; i++) {
                int up_code;
                duneos_child_wait_err(s_stream->pids[i], &up_code, NULL, NULL, errcons_sink, NULL, 0);
            }
        /* The kernel stopped what ran when it took the key; a stage started since did not hear it. */
        if (!stopped && (rc == -EINTR || (!owns_tty && sh_poll_ctrl_c()))) {
            ctrl_c_seen();
            duneos_child_stop(pid);
            if (s_stream) stream_stop_all(s_stream);
            stopped = 1;
        }
        jobs_pump(0);
    }
}

#ifdef SHELL_FULL
static int run_script_file(int argc, char **argv);
#endif

#ifndef SHELL_SH
/* ----- tab completion (shared; terminal-agnostic gathering) -------------- */
/*
 * The line editor is shell-specific (VT100 escapes for serial, a libui widget
 * for g_shell), but *what* completes is not — it's builtins + /bin apps for the
 * command word, and filesystem entries for arguments. So the gathering lives
 * here and each backend renders the result (extend the line, list the choices)
 * in its own idiom. State is a small static table; the shells are spawned
 * daemons with their own data pool, so static storage here is fine.
 */

#define COMP_MAX   32
#define COMP_NAME  64

/* One block, taken for a Tab press and handed back by shell_comp_release(): a shell that
 * is resident for hours would otherwise keep 2 KB of names it needs for a second. */
typedef struct { char name[COMP_MAX][COMP_NAME]; char isdir[COMP_MAX]; } comp_tab_t;

static comp_tab_t *s_comp_tab;
static int         s_comp_n;

#define s_comp(i) (s_comp_tab->name[i])

static void shell_comp_release(void)
{
    free(s_comp_tab);
    s_comp_tab = NULL;
    s_comp_n = 0;
}

static void comp_add(const char *name, int isdir)
{
    if (s_comp_n >= COMP_MAX) return;
    for (int i = 0; i < s_comp_n; i++)
        if (strcmp(s_comp(i), name) == 0) return;   /* dedup (e.g. /bin + /sd/bin) */
    sh_strlcpy(s_comp(s_comp_n), name, COMP_NAME);
    s_comp_tab->isdir[s_comp_n] = (char)isdir;
    s_comp_n++;
}

/* Case-insensitive ".dap" suffix test — FAT upper-cases 8.3 names. */
static int comp_has_dap(const char *nm, int *base_len)
{
    int l = (int)strlen(nm);
    if (l < 4) return 0;
    const char *e = nm + l - 4;
    if (e[0] != '.' || (e[1] | 0x20) != 'd' || (e[2] | 0x20) != 'a' || (e[3] | 0x20) != 'p')
        return 0;
    *base_len = l - 4;
    return 1;
}

typedef struct { const char *pfx; int plen; } comp_bin_t;

/* shell_path_find's callback: the apps of one $PATH directory (`dir_slash` ends in `/`). */
static int comp_scan_bin(void *ctx, const char *dir_slash)
{
    const comp_bin_t *c = ctx;
    char dir[CWD_MAX];
    sh_strlcpy(dir, dir_slash, strlen(dir_slash));
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        int bl;
        if (!comp_has_dap(e->d_name, &bl)) continue;
        e->d_name[bl] = '\0';
        if (c->plen == 0 || strncmp(e->d_name, c->pfx, c->plen) == 0) comp_add(e->d_name, 0);
    }
    closedir(d);
    return 0;
}

static void comp_scan_dir(const char *dir, const char *base, int blen)
{
    DIR *d = opendir(dir);
    if (!d) return;
    int dlen  = (int)strlen(dir);
    int trail = (dlen > 0 && dir[dlen - 1] == '/');
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        const char *nm = e->d_name;
        if (strcmp(nm, ".") == 0 || strcmp(nm, "..") == 0) continue;
        if (nm[0] == '.' && (blen == 0 || base[0] != '.')) continue;  /* hide dotfiles */
        if (blen > 0 && strncmp(nm, base, blen) != 0) continue;
        char full[CWD_MAX];
        int isdir = e->d_type == DT_DIR;
        if (e->d_type != DT_DIR && e->d_type != DT_REG) {
            struct stat st;
            snprintf(full, sizeof(full), "%s%s%s", dir, trail ? "" : "/", nm);
            isdir = stat(full, &st) == 0 && S_ISDIR(st.st_mode);
        }
        comp_add(nm, isdir);
    }
    closedir(d);
}

/*
 * Gather completions for the trailing token of line[0..len). Fills the table, which the caller
 * hands back with shell_comp_release(); 0 with no memory.
 *   *tok_start = index in line where the trailing token begins
 *   *base_off  = offset within that token where the completable prefix starts
 *                (past the last '/', for path arguments)
 * Returns the candidate count.
 */
static int shell_completions(const char *line, int len, int *tok_start, int *base_off)
{
    shell_comp_release();
    s_comp_tab = malloc(sizeof(*s_comp_tab));
    if (!s_comp_tab) return 0;

    int ts = len;
    while (ts > 0 && line[ts - 1] != ' ') ts--;
    const char *token = line + ts;
    int tlen = len - ts;

    int is_cmd = 1;
    for (int i = 0; i < ts; i++) if (line[i] != ' ') { is_cmd = 0; break; }

    if (is_cmd) {
        for (size_t i = 0; i < sizeof(k_builtins) / sizeof(k_builtins[0]); i++)
            if (tlen == 0 || strncmp(k_builtins[i], token, tlen) == 0)
                comp_add(k_builtins[i], 0);
        comp_bin_t cb = { token, tlen };
        char       pd[CWD_MAX];
        shell_path_find(var_get("PATH"), "", pd, sizeof(pd), comp_scan_bin, &cb);
        *base_off = 0;
    } else {
        int si = -1;
        for (int i = 0; i < tlen; i++) if (token[i] == '/') si = i;
        int boff = (si >= 0) ? si + 1 : 0;

        char dir[CWD_MAX];
        if      (si <  0) sh_strlcpy(dir, s_cwd, sizeof(dir));
        else if (si == 0) sh_strlcpy(dir, "/",   sizeof(dir));
        else {
            char dp[CWD_MAX];
            int dl = si; if (dl >= (int)sizeof(dp)) dl = (int)sizeof(dp) - 1;
            memcpy(dp, token, dl); dp[dl] = '\0';
            if (dp[0] == '/') sh_strlcpy(dir, dp, sizeof(dir));
            else snprintf(dir, sizeof(dir), "%s/%s", s_cwd, dp);
        }
        comp_scan_dir(dir, token + boff, tlen - boff);
        *base_off = boff;
    }
    *tok_start = ts;
    return s_comp_n;
}

/* Longest common prefix of the gathered candidates (for partial completion). */
static int shell_comp_lcp(char *out, int outsz)
{
    if (s_comp_n == 0) { if (outsz) out[0] = '\0'; return 0; }
    sh_strlcpy(out, s_comp(0), outsz);
    int l = (int)strlen(out);
    for (int i = 1; i < s_comp_n; i++) {
        int j = 0;
        while (j < l && s_comp(i)[j] && s_comp(i)[j] == out[j]) j++;
        l = j; out[l] = '\0';
    }
    return l;
}

static const char *shell_comp_name(int i, int *isdir)
{
    if (i < 0 || i >= s_comp_n) return NULL;
    if (isdir) *isdir = s_comp_tab->isdir[i];
    return s_comp(i);
}
#endif

/* ----- shell variables + expansion (scripting, ADR 037) ------------------ */
/* The shell is a spawned daemon (own data pool), so static state is fine here —
 * unlike a bin. Scope: variables, $VAR/${VAR}/$? expansion, '/" quoting,
 * and ; && || sequencing. Control flow (if/while/for) is the next step. */

#define SH_MAXVARS 12
#define SH_VARNAME 24
#define SH_VARVAL  192

/* Taken when the first variable is set and given back when the last is unset: a resident
 * shell that never assigns one holds no 2.5 KB table. */
typedef struct { char name[SH_VARNAME]; char val[SH_VARVAL]; } sh_var_t;
static sh_var_t *s_vars;
static int s_nvars;
#ifndef SH_VARS_ALLOC
#define SH_VARS_ALLOC(n) malloc(n)
#endif
static int s_status;       /* $? — exit status of the last command */
#ifdef SHELL_FULL
#ifdef SHELL_SH
struct sh_frame;
static struct sh_frame *s_sub;   /* the innermost subshell's frame, or NULL */
static void sub_note(const char *name);
#define SUB_NOTE(n) do { if (s_sub) sub_note(n); } while (0)
#else
#define SUB_NOTE(n) ((void)0)
#endif
#define SH_LAST_BG  s_last_bg
#define SH_ARGC     (s_frame ? s_frame->argc : 0)

/* LOOP_RETURN and LOOP_EXIT unwind past loops: the first ends a function or a
 * script, the second the script run by name. */
enum { LOOP_NONE, LOOP_BREAK, LOOP_CONTINUE, LOOP_RETURN, LOOP_EXIT };
static int s_loop_ctl = LOOP_NONE;   /* set by break/continue/return/exit, consumed by the loop */
#else
#define SUB_NOTE(n) ((void)0)
#define SH_LAST_BG  s_last_bg
#define SH_ARGC     0
#endif

#ifndef SHELL_SH
/* A shell some program started ends with a status that program can read. One that init started
 * has no reader, and the supervisor counts a non-zero end as a crash: four of them within 30 s
 * switch the service off, and that service is the only way in on a board with no other console. */
static int resident_exit_code(int argc, char **argv)
{
    return getppid() == DUNEOS_PID_BOOT ? 0 : argc > 1 ? atoi(argv[1]) & 0xff : s_status;
}
#endif

static int var_find(const char *name)
{
    for (int i = 0; i < s_nvars; i++)
        if (strcmp(s_vars[i].name, name) == 0) return i;
    return -1;
}

static const char *var_get(const char *name)
{
    int i = var_find(name);
    if (i >= 0) return s_vars[i].val;
    const char *e = getenv(name);
    return e ? e : "";
}

static int var_set(const char *name, const char *val)
{
    SUB_NOTE(name);
    int i = var_find(name);
    if (i < 0) {
        if (s_nvars >= SH_MAXVARS) return -ENOSPC;
        if (!s_vars && !(s_vars = SH_VARS_ALLOC(sizeof(sh_var_t) * SH_MAXVARS))) return -ENOMEM;
        i = s_nvars++;
        sh_strlcpy(s_vars[i].name, name, SH_VARNAME);
    }
    sh_strlcpy(s_vars[i].val, val, SH_VARVAL);
    if (getenv(name)) setenv(name, val, 1);   /* an exported variable stays exported */
    return 0;
}

static void var_fail(int rc)
{
    sh_outln(rc == -ENOSPC ? "shell: too many variables" : "shell: out of memory");
}

/* PATH and HOME are variables the shell has from the start, exported to its children. */
static __attribute__((unused)) void shell_env_init(void)
{
    static const char *const init[][2] = {
        { "PATH", DEFAULT_PATH },
        { "HOME", "/" },
#ifdef SHELL_TTY
        { "TTY", SHELL_TTY },
#endif
    };
    for (unsigned i = 0; i < sizeof(init) / sizeof(init[0]); i++) setenv(init[i][0], init[i][1], 0);
}

struct sh_frame;
static struct sh_frame *s_frame;

/* The table goes back when no variable is left, but never while a function or subshell frame
 * is open: its restore of a saved variable must not need memory, so it cannot fail. */
static void var_table_trim(void)
{
    if (s_nvars == 0 && !s_frame) { free(s_vars); s_vars = NULL; }
}

static void var_unset(const char *name)
{
    SUB_NOTE(name);
    int i = var_find(name);
    if (i < 0) return;
    s_nvars--;
    memmove(&s_vars[i], &s_vars[i + 1], (size_t)(s_nvars - i) * sizeof(s_vars[0]));
    var_table_trim();
}

/* The text of `v`, cut where the expansion buffer ends. */
static void put_str(const char *v, char *out, int *o, int osz)
{
    while (*v && *o < osz - 1) out[(*o)++] = *v++;
}

#ifdef SHELL_FULL
/* ----- positional parameters, locals, functions (SCRIPT-01, ADR 037) ----------- */
/* One heap frame per function call or script run by name: its $1.. and the values
 * its `local`s hid. Functions are heap nodes too, so nothing here is resident
 * until the operator defines or calls one. */

typedef struct sh_saved {
    struct sh_saved *next;
    int              existed;
    char             name[SH_VARNAME];
    char             val[SH_VARVAL];
} sh_saved_t;

typedef struct sh_func sh_func_t;

/* A subshell is a frame too: `saved` holds the variables it changed (one record
 * per name, the value from before), `retired` the functions it replaced, and
 * `pool` the cwd to go back to. */
typedef struct sh_frame {
    struct sh_frame *prev;
#ifdef SHELL_SH
    struct sh_frame *up;                      /* the enclosing subshell's frame */
    sh_func_t       *retired;
#endif
    sh_saved_t      *saved;
    int              is_func;
    int              argc;
    const char      *args;                    /* the next parameter, inside pool */
#ifdef SHELL_OLD
    char             pool[SHELL_ARGS_BYTES_MAX];
#else
    char             pool[];
#endif
} sh_frame_t;

struct sh_func {
    struct sh_func *next;
#ifdef SHELL_SH
    sh_frame_t     *sub;                      /* the subshell it was defined in */
#else
    int             by_script;                /* defined while a script ran by name */
#endif
    char            name[SH_VARNAME];
    char            body[];
};

static sh_frame_t *s_frame;
static sh_func_t  *s_funcs;
static int         s_nest_depth;              /* levels open below the typed line */
static int         s_script_lvl;              /* a script run by name is running */
static int         s_func_out = -1;           /* the output fd of the enclosing call, or -1 */

static const char *param_get(int n)
{
    if (!s_frame || n < 1 || n > s_frame->argc) return "";
    const char *a = s_frame->args;
    while (--n > 0) a += strlen(a) + 1;
    return a;
}

static __attribute__((noinline)) int frame_push(int is_func, int argc, char **argv)
{
    int need = 0;
    for (int i = 0; i < argc; i++) need += (int)strlen(argv[i]) + 1;
    if (need > SHELL_ARGS_BYTES_MAX) { sh_outln("shell: too many arguments"); return -1; }
#ifdef SHELL_OLD
    sh_frame_t *f = malloc(sizeof(*f));
#else
    sh_frame_t *f = malloc(sizeof(*f) + (size_t)need);
#endif
    if (!f) { sh_outln("shell: out of memory"); return -1; }
    f->prev    = s_frame;
    f->saved   = NULL;
    f->is_func = is_func;
    f->argc    = argc;
    f->args    = f->pool;
    char *w = f->pool;
    for (int i = 0; i < argc; i++) {
        size_t n = strlen(argv[i]) + 1;
        memcpy(w, argv[i], n);
        w += n;
    }
    s_frame = f;
    return 0;
}

static __attribute__((noinline)) void frame_pop(void)
{
    sh_frame_t *f = s_frame;
    while (f->saved) {
        sh_saved_t *v = f->saved;
        f->saved = v->next;
        if (v->existed) var_set(v->name, v->val);
        else            var_unset(v->name);
        free(v);
    }
    s_frame = f->prev;
    free(f);
    var_table_trim();
}

static sh_func_t *func_find(const char *name)
{
    for (sh_func_t *f = s_funcs; f; f = f->next)
        if (strcmp(f->name, name) == 0) return f;
    return NULL;
}

/* A function that predates the subshell running is kept on its frame, not
 * freed, so the subshell's end can put it back. */
static void func_unlink(sh_func_t *dead)
{
#ifdef SHELL_OLD
    for (sh_func_t **pp = &s_funcs; *pp; pp = &(*pp)->next)
        if (*pp == dead) { *pp = dead->next; free(dead); return; }
#else
    for (sh_func_t **pp = &s_funcs; *pp; pp = &(*pp)->next) {
        if (*pp != dead) continue;
        *pp = dead->next;
#ifdef SHELL_SH
        if (s_sub && dead->sub != s_sub) { dead->next = s_sub->retired; s_sub->retired = dead; }
        else
#endif
        free(dead);
        return;
    }
#endif
}

#ifdef SHELL_SH
/* The value `name` holds before the subshell first changes it, kept once. */
static void sub_note(const char *name)
{
    for (sh_saved_t *v = s_sub->saved; v; v = v->next)
        if (strcmp(v->name, name) == 0) return;
    int i = var_find(name);
    sh_saved_t *v = malloc(sizeof(*v));
    if (!v) return;
    v->existed = i >= 0;
    sh_strlcpy(v->name, name, SH_VARNAME);
    sh_strlcpy(v->val, i >= 0 ? s_vars[i].val : "", SH_VARVAL);
    v->next = s_sub->saved;
    s_sub->saved = v;
}

/* The frame of a subshell: the parameters of the frame below (shared, `shift`
 * moves only this one's view) and the cwd to come back to. */
static __attribute__((noinline)) sh_frame_t *sub_push(void)
{
    size_t cl = strlen(s_cwd) + 1;
    sh_frame_t *f = malloc(sizeof(*f) + cl);
    if (!f) return NULL;
    f->prev    = s_frame;
    f->up      = s_sub;
    f->saved   = NULL;
    f->retired = NULL;
    f->is_func = s_frame && s_frame->is_func;
    f->argc    = s_frame ? s_frame->argc : 0;
    f->args    = s_frame ? s_frame->args : NULL;
    memcpy(f->pool, s_cwd, cl);
    s_sub = s_frame = f;
    return f;
}

static __attribute__((noinline)) void sub_pop(sh_frame_t *f)
{
    for (sh_func_t *g = s_funcs, *nx; g; g = nx) {
        nx = g->next;
        if (g->sub == f) func_unlink(g);
    }
    for (sh_func_t *g = f->retired, *nx; g; g = nx) {
        nx = g->next;
        g->next = s_funcs;
        s_funcs = g;
    }
    sh_strlcpy(s_cwd, f->pool, CWD_MAX);
    sh_frame_t *up = f->up;
    s_sub = NULL;           /* the restore below is not a change of the enclosing subshell */
    frame_pop();
    s_sub = up;
}

#endif

/* Run a command and capture its stdout into `out` (for $(...) substitution).
 * Re-enters the command machinery, so it's deep — the loader's stack guard
 * turns "too deep" into a graceful refusal, not a crash. */
static void run_andor(char *seg);          /* defined later (same TU) */

/* $(...) re-enters run_pipeline; per-depth scratch names keep a nested
 * substitution from unlinking the enclosing pipeline's files mid-flight. */
static int s_capture_depth = 0;

#define MSG_TOO_DEEP "shell: nested too deep"

#define SUBST_CAP  256
#define SUBST_LINE 280   /* the command, then ` > file` */

/* read() refuses a destination outside the app's own data and stack, and `out`
 * is a heap block: the file is read through a stack chunk, after the nested level
 * has returned so the chunk never sits under it. */
static __attribute__((noinline)) int read_capture(const char *path, char *out, int osz)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    char chunk[64];
    int  n = 0;
    while (n < osz - 1) {
        int want = osz - 1 - n;
        int k = (int)read(fd, chunk, want < (int)sizeof(chunk) ? (size_t)want : sizeof(chunk));
        if (k <= 0) break;
        memcpy(out + n, chunk, (size_t)k);
        n += k;
    }
    close(fd);
    unlink(path);
    out[n] = '\0';
    return n;
}

static void cmd_capture(char *line, char *out, int osz)
{
    out[0] = '\0';
    if (!shell_nest_ok(s_capture_depth, SHELL_NEST_CAPTURE_MAX) ||
        !shell_nest_ok(s_nest_depth, SHELL_NEST_DEPTH_MAX)) {
        sh_outln(MSG_TOO_DEEP);
        s_status = 1;
        return;
    }
    char sub[32];
    snprintf(sub, sizeof(sub), "/tmp/.cmdsub%d", s_capture_depth);
#ifdef SHELL_OLD
    size_t ll = strlen(line);
    snprintf(line + ll, SUBST_LINE - ll, " > %s", sub);
#else
    size_t ll = strlen(line), cut;
    const char *amp = "";
    if (shell_amp_scan(line, &cut, NULL) == SHELL_AMP_TRAILING) { ll = cut; amp = " &"; }   /* the target goes before the `&` */
    snprintf(line + ll, SUBST_LINE - ll, " > %s%s", sub, amp);
#endif
    s_capture_depth++;
    s_nest_depth++;
    run_andor(line);
    s_nest_depth--;
    s_capture_depth--;
    s_loop_ctl = LOOP_NONE;
    int n = read_capture(sub, out, osz);
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = '\0';
}

/* Integer arithmetic for $((...)) — recursive descent: + - * / % and ( ). */
static const char *s_arith;
static long arith_expr(void);
static void arith_skip(void) { while (*s_arith == ' ' || *s_arith == '\t') s_arith++; }
static long arith_factor(void)
{
    arith_skip();
    if (*s_arith == '(') { s_arith++; long v = arith_expr(); arith_skip(); if (*s_arith == ')') s_arith++; return v; }
    if (*s_arith == '-') { s_arith++; return -arith_factor(); }
    if (*s_arith == '+') { s_arith++; return  arith_factor(); }
    int dollar = *s_arith == '$';
    if (dollar) s_arith++;                                /* allow $var inside */
    if (dollar && *s_arith >= '1' && *s_arith <= '9') return atoi(param_get(*s_arith++ - '0'));
    if (*s_arith >= '0' && *s_arith <= '9') {
        long v = 0;
        while (*s_arith >= '0' && *s_arith <= '9') v = v * 10 + (*s_arith++ - '0');
        return v;
    }
    char name[SH_VARNAME]; int n = 0;
    while (is_name_char(*s_arith) && n < SH_VARNAME - 1) name[n++] = *s_arith++;
    name[n] = '\0';
    return n ? atoi(var_get(name)) : 0;   /* atoi is exported; long==int (ILP32) */
}
static long arith_term(void)
{
    long v = arith_factor();
    for (;;) {
        arith_skip();
        char op = *s_arith;
        if      (op == '*') { s_arith++; v *= arith_factor(); }
        else if (op == '/') { s_arith++; long d = arith_factor(); v = d ? v / d : 0; }
        else if (op == '%') { s_arith++; long d = arith_factor(); v = d ? v % d : 0; }
        else break;
    }
    return v;
}
static long arith_expr(void)
{
    long v = arith_term();
    for (;;) {
        arith_skip();
        char op = *s_arith;
        if      (op == '+') { s_arith++; v += arith_term(); }
        else if (op == '-') { s_arith++; v -= arith_term(); }
        else break;
    }
    return v;
}
static long eval_arith(const char *e) { s_arith = e; return arith_expr(); }

/* The parameters, joined by `sep`, or each NUL-terminated for 0. */
static void put_params(char *out, int *o, int osz, char sep)
{
    for (int k = 1; k <= (s_frame ? s_frame->argc : 0); k++) {
        if (k > 1 && sep && *o < osz - 1) out[(*o)++] = sep;
        put_str(param_get(k), out, o, osz);
        if (!sep && *o < osz) out[(*o)++] = '\0';
    }
}

/* Append the $-expansion at `p` (points at '$') into out[*o]. Returns new p. */
/* The two buffers of an expansion that re-enters the interpreter are kept off
 * the stack: they would sit under the whole nested level. */
static __attribute__((noinline)) void subst_append(const char *cmd, int cl, char *out, int *o, int osz)
{
    char *m = malloc(SUBST_LINE + SUBST_CAP);
    if (!m) { sh_outln("shell: out of memory"); s_status = 1; return; }
    char *cap = m + SUBST_LINE;
    if (cl > SUBST_LINE - 24) cl = SUBST_LINE - 24;
    memcpy(m, cmd, (size_t)cl);
    m[cl] = '\0';
    cmd_capture(m, cap, SUBST_CAP);
    for (const char *c = cap; *c && *o < osz - 1; c++) out[(*o)++] = (*c == '\n') ? ' ' : *c;
    free(m);
}

static __attribute__((noinline)) void arith_append(const char *e, int el, char *out, int *o, int osz)
{
    char expr[160];
    if (el > 159) el = 159;
    memcpy(expr, e, (size_t)el);
    expr[el] = '\0';
    char b[24];
    snprintf(b, sizeof(b), "%ld", eval_arith(expr));
    put_str(b, out, o, osz);
}
#endif

static const char *expand_dollar(const char *p, char *out, int *o, int osz)
{
    p++;                                    /* skip '$' */
#ifdef SHELL_FULL
    if (*p == '(') {
        if (p[1] == '(') {                  /* $((expr)) — arithmetic */
            p += 2;
            const char *e = p; int d = 0;
            while (*p) { if (*p == '(') d++; else if (*p == ')') { if (d == 0) break; d--; } p++; }
            arith_append(e, (int)(p - e), out, o, osz);
            if (*p == ')') p++;
            if (*p == ')') p++;
            return p;
        }
        p++;                                /* $(cmd) — command substitution */
        const char *e = p; int d = 1;
        while (*p) { if (*p == '(') d++; else if (*p == ')') { if (--d == 0) break; } p++; }
        int cl = (int)(p - e);
        if (*p == ')') p++;
        subst_append(e, cl, out, o, osz);
        return p;
    }
#endif
#ifdef SHELL_OLD
    if (*p == '?' || *p == '#' || *p == '!') {
        char b[12];
        snprintf(b, sizeof(b), "%d", *p == '?' ? s_status : *p == '!' ? SH_LAST_BG : s_frame ? s_frame->argc : 0);
#else
    if (*p == '?' || *p == '#' || *p == '!') {
        char b[12];
        snprintf(b, sizeof(b), "%d", *p == '?' ? s_status : *p == '!' ? SH_LAST_BG : SH_ARGC);
#endif
        p++;
        put_str(b, out, o, osz);
        return p;
    }
    if (*p == '@' || (*p >= '0' && *p <= '9')) {
#ifdef SHELL_FULL
        if (*p == '@') put_params(out, o, osz, ' ');
        else put_str(param_get(*p - '0'), out, o, osz);
#endif
        return p + 1;
    }
    int braced = (*p == '{');
    if (braced) p++;
    char name[SH_VARNAME];
    int  n = 0;
    while (is_name_char(*p) && n < SH_VARNAME - 1) name[n++] = *p++;
    name[n] = '\0';
    if (braced && *p == '}') p++;
    put_str(var_get(name), out, o, osz);
    return p;
}

/* What an expansion had to cut instead of fitting: 1 words, 2 bytes. A caller reads
 * it right after expand_tokenize through expand_refused. */
static int s_expand_over;

/* Expand a glob token (last path component only) against the filesystem. Matches
 * are written NUL-separated into `out`; argv[] entries point into it. Returns the
 * match count (0 = no match → caller keeps the literal), *written = bytes used. */
static int glob_expand(const char *pat, char *out, int outsz, char **argv, int maxv, int *written)
{
    const char *slash = strrchr(pat, '/');
    const char *base;
    char dir[CWD_MAX], prefix[CWD_MAX];

    if (slash) {
        int dl = (int)(slash - pat);
        if (dl + 1 >= (int)sizeof(prefix)) return 0;
        memcpy(prefix, pat, dl + 1); prefix[dl + 1] = '\0';   /* includes the '/' */
        base = slash + 1;
        if (dl == 0) sh_strlcpy(dir, "/", sizeof(dir));
        else { char dp[CWD_MAX]; memcpy(dp, pat, dl); dp[dl] = '\0'; resolve_path(dp, dir, sizeof(dir)); }
    } else {
        prefix[0] = '\0';
        base = pat;
        sh_strlcpy(dir, s_cwd, sizeof(dir));
    }

    DIR *d = opendir(dir);
    if (!d) return 0;
    int count = 0, o = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' && base[0] != '.') continue;   /* glob skips dotfiles */
        if (!duneos_globmatch(base, e->d_name)) continue;
        if (count >= maxv) { s_expand_over |= 1; break; }
        char *start = &out[o];
        int n = snprintf(&out[o], outsz - o, "%s%s", prefix, e->d_name);
        if (n < 0 || o + n + 1 > outsz) { s_expand_over |= 2; break; }
        o += n + 1;
        argv[count++] = start;
    }
    closedir(d);
    *written = o;
    return count;
}

#ifdef SHELL_FULL
/* The text after `$@` or `"$@"` when it stands alone as a word, else NULL: that
 * word is one argv entry per parameter. */
static const char *at_word(const char *p)
{
    int q = (*p == '"');
    if (p[q] != '$' || p[q + 1] != '@') return NULL;
    p += q + 2;
    if (q) { if (*p != '"') return NULL; p++; }
    return (*p == '\0' || *p == ' ' || *p == '\t') ? p : NULL;
}
#endif

/* Expand quotes + $vars + globs while splitting `in` into argv (tokens written
 * to `scratch`). '...' is literal; "..." expands but doesn't split; an unquoted
 * token with * ? [ is matched against the filesystem. Returns argc. */
#define SCR_PUT(ch) do { if (o < ssz - 1) scratch[o++] = (ch); else over |= 2; } while (0)

static int expand_words(const char *in, char *scratch, int ssz, char **argv, int maxargv, int join)
{
    int argc = 0, o = 0, over = 0;
    const char *p = in;
    while (*p) {
        while (!join && (*p == ' ' || *p == '\t')) p++;
        if (!*p) break;
        if (argc >= maxargv) { over |= 1; break; }
#ifdef SHELL_FULL
        const char *after = join ? NULL : at_word(p);
        if (after) {
            p = after;
            int first = o;
            put_params(scratch, &o, ssz, '\0');
            for (int k = first; k < o; k += (int)strlen(&scratch[k]) + 1) {
                if (argc >= maxargv) { over |= 1; break; }
                argv[argc++] = &scratch[k];
            }
            continue;
        }
#endif
        int tok_start = o;
        int has_glob = 0;
        while (*p && (join || (*p != ' ' && *p != '\t'))) {
            char c = *p;
            if (c == '\'') {
                p++;
                while (*p && *p != '\'') { SCR_PUT(*p); p++; }
                if (*p == '\'') p++;
            } else if (c == '"') {
                p++;
                while (*p && *p != '"') {
                    if (*p == '$') { p = expand_dollar(p, scratch, &o, ssz); if (o >= ssz - 1) over |= 2; }
                    else { SCR_PUT(*p); p++; }
                }
                if (*p == '"') p++;
            } else if (c == '$') {
                p = expand_dollar(p, scratch, &o, ssz);
                if (o >= ssz - 1) over |= 2;
            } else if (c == '\\' && p[1]) {
                SCR_PUT(p[1]);
                p += 2;
            } else {
                if (c == '*' || c == '?' || c == '[') has_glob = 1;
                SCR_PUT(c);
                p++;
            }
        }
        if (o < ssz) scratch[o++] = '\0';
        else over |= 2;

        char *tok = &scratch[tok_start];
        if (has_glob && !join && argc < maxargv) {
            int written = 0;
            int n = glob_expand(tok, &scratch[o], ssz - o, &argv[argc], maxargv - argc, &written);
            over |= s_expand_over;
            s_expand_over = 0;
            if (n > 0) { argc += n; o += written; }
            else argv[argc++] = tok;       /* no match → literal (nullglob off) */
        } else {
            argv[argc++] = tok;
        }
    }
    s_expand_over = join ? 0 : over;
    return argc;
}

/* 0 when the last expand_tokenize kept every word and no Ctrl-C cut a `$(...)` short; otherwise
 * the refusal is printed (or, after a Ctrl-C, nothing) and the status to give comes back: nothing
 * may run with a shortened list or a truncated substitution. */
static __attribute__((noinline)) int expand_refused(int maxw)
{
    int over = s_expand_over;
    s_expand_over = 0;
    if (s_sigint) return 130;
    if (!over) return 0;
    char m[40];
    if (over & 1) snprintf(m, sizeof(m), "shell: too many words (max %d)", maxw);
    else          snprintf(m, sizeof(m), "shell: line too long");
    sh_outln(m);
    return 2;
}

static int expand_tokenize(const char *in, char *scratch, int ssz, char **argv, int maxargv)
{
    return expand_words(in, scratch, ssz, argv, maxargv, 0);
}

/* Expand the RHS of an assignment into a single value (no word splitting, no
 * glob, blanks kept). */
static void expand_value(const char *p, char *out, int osz)
{
    char *one[1];
    out[0] = '\0';
    expand_words(p, out, osz, one, 1, 1);
}

/* If `stmt` begins `NAME=`, split it (NUL the '='), point *val at the RHS, and
 * return 1. Mutates `stmt`. */
static int assign_split(char *stmt, char **val)
{
    char *q = stmt;
    if (!((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || *q == '_')) return 0;
    while (is_name_char(*q)) q++;
    if (*q != '=') return 0;
    *q = '\0';
    *val = q + 1;
    return 1;
}

/* ----- test / [ builtin -------------------------------------------------- */

static int test_err(const char *w)
{
    sh_outf("test: %.40s: unknown operand", w);
    return 2;
}

/* -e -f -d -s -r -w -x. The file systems here keep no owner: -r is "exists", -w and
 * -x read the mode bits stat reports. */
static int test_file(char op, const char *arg)
{
    char path[CWD_MAX];
    resolve_path(arg, path, sizeof(path));
    struct stat st;
    if (stat(path, &st) != 0) return 1;
    switch (op) {
    case 'f': return S_ISREG(st.st_mode) ? 0 : 1;
    case 'd': return S_ISDIR(st.st_mode) ? 0 : 1;
    case 's': return st.st_size > 0 ? 0 : 1;
    case 'w': return (st.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH)) ? 0 : 1;
    case 'x': return (st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) ? 0 : 1;
    default:  return 0;
    }
}

static int test_eval(int c, char **a)
{
    if (c == 0) return 1;
    if (c == 1) return a[0][0] ? 0 : 1;
    if (c == 2) {
        const char *o = a[0];
        if (o[0] == '-' && o[1] && !o[2]) {
            if (o[1] == 'z') return a[1][0] ? 1 : 0;
            if (o[1] == 'n') return a[1][0] ? 0 : 1;
            if (strchr("efdsrwx", o[1])) return test_file(o[1], a[1]);
        }
        return test_err(o);
    }
    if (c == 3) {
        const char *op = a[1];
        if (strcmp(op, "=")  == 0) return strcmp(a[0], a[2]) == 0 ? 0 : 1;
        if (strcmp(op, "!=") == 0) return strcmp(a[0], a[2]) != 0 ? 0 : 1;
        int x = atoi(a[0]), y = atoi(a[2]);
        static const char NUMOPS[] = "-eq\0-ne\0-lt\0-le\0-gt\0-ge";
        int k = 0;
        while (k < 6 && strcmp(op, NUMOPS + k * 4) != 0) k++;
        if (k == 6) return test_err(op);
        int hold = k == 0 ? x == y : k == 1 ? x != y : k == 2 ? x < y : k == 3 ? x <= y
                 : k == 4 ? x > y : x >= y;
        return hold ? 0 : 1;
    }
    sh_outln("test: too many arguments");
    return 2;
}

static int cmd_test(int argc, char **argv)
{
    int n = argc;
    if (strcmp(argv[0], "[") == 0) {
        if (n < 2 || strcmp(argv[n - 1], "]") != 0) { sh_outln("[: missing ]"); return 2; }
        n--;
    }
    int    c = n - 1;
    char **a = argv + 1;
    int neg = c >= 2 && strcmp(a[0], "!") == 0 &&
              !(c == 3 && (a[1][0] == '=' || (a[1][0] == '!' && a[1][1] == '=')));
    if (neg) { a++; c--; }
    int rc = test_eval(c, a);
    return neg && rc < 2 ? !rc : rc;
}

/* ----- the environment children inherit (export, unset, env) ------------- */

static int cmd_env(void)
{
    for (char **e = environ; e && *e; e++) sh_emitln(*e);
    return 0;
}

static int env_name_ok(const char *s, size_t n)
{
    if (!n || n >= SH_VARNAME || (s[0] >= '0' && s[0] <= '9')) return 0;
    for (size_t i = 0; i < n; i++)
        if (!is_name_char(s[i])) return 0;
    return 1;
}

static __attribute__((noinline)) int cmd_export(int argc, char **argv)
{
    if (argc < 2) return cmd_env();
    for (int i = 1; i < argc; i++) {
        const char *eq = strchr(argv[i], '=');
        size_t nl = eq ? (size_t)(eq - argv[i]) : strlen(argv[i]);
        if (!env_name_ok(argv[i], nl)) {
            sh_outf("export: %.40s: bad variable name", argv[i]);
            return 1;
        }
        char name[SH_VARNAME];
        memcpy(name, argv[i], nl);
        name[nl] = '\0';
        const char *val = eq ? eq + 1 : var_get(name);
        int vrc = eq ? var_set(name, val) : 0;
        if (vrc < 0) { var_fail(vrc); return 1; }
        if (setenv(name, val, 1) != 0) { sh_outln("export: out of memory"); return 1; }
    }
    return 0;
}

static __attribute__((noinline)) int cmd_unset(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (!env_name_ok(argv[i], strlen(argv[i]))) {
            sh_outf("unset: %.40s: bad variable name", argv[i]);
            return 1;
        }
        var_unset(argv[i]);
        unsetenv(argv[i]);
    }
    return 0;
}

/* ----- command dispatch + sequencing ------------------------------------- */

#ifdef SHELL_FULL
static __attribute__((noinline)) void say_name_p(const char *pre, const char *name, const char *msg)
{
    sh_outf("%s%.100s: %s", pre, name, msg);
}
#define say_name(n, m) say_name_p("", (n), (m))

static int  cmd_source(int argc, char **argv);   /* defined after run_script */
static void run_script(char *buf);
static int  s_source_depth;                       /* `source` and scripts run by name */
#endif

/* What the pipeline machinery runs in the shell itself, not as a child: the
 * builtins and, in `sh`, the functions the operator defined and the scripts named *.sh. */
enum {
    B_CD, B_PWD, B_ECHO, B_EXIT, B_EXPORT, B_UNSET, B_ENV,
#ifndef SHELL_SH
    B_HELP,
#endif
    B_TEST, B_BRACKET, B_SET, B_TRUE, B_FALSE, B_JOBS, B_WAIT,
#ifdef SHELL_FULL
    B_SOURCE, B_DOT, B_BREAK, B_CONTINUE, B_SHIFT, B_RETURN, B_LOCAL,
#endif
    B_NONE
};

/* The index of builtin `cmd` in the enum above, or B_NONE. */
static int builtin_id(const char *cmd)
{
    static const char *const b[B_NONE] = { "cd", "pwd", "echo", "exit", "export", "unset", "env",
#ifndef SHELL_SH
                                           "help",
#endif
                                           "test", "[", "set", "true", "false", "jobs", "wait",
#ifdef SHELL_FULL
                                           "source", ".", "break", "continue",
                                           "shift", "return", "local"
#endif
    };
    int i = 0;
    while (i < B_NONE && strcmp(cmd, b[i]) != 0) i++;
    return i;
}

static int is_builtin(const char *cmd)
{
    if (builtin_id(cmd) != B_NONE) return 1;
#ifdef SHELL_FULL
    return func_find(cmd) != NULL || shell_is_script_name(cmd);
#else
    return 0;
#endif
}

static __attribute__((noinline)) int cmd_set(void)
{
    for (int i = 0; i < s_nvars; i++) {
        char b[SH_VARNAME + SH_VARVAL + 2];
        snprintf(b, sizeof(b), "%s=%s", s_vars[i].name, s_vars[i].val);
        sh_emitln(b);
    }
    return 0;
}

#ifdef SHELL_FULL
static __attribute__((noinline)) int cmd_local(int argc, char **argv)
{
    if (!s_frame || !s_frame->is_func) { sh_outln("local: not in a function"); return 1; }
    for (int a = 1; a < argc; a++) {
        char name[SH_VARNAME];
        const char *eq = strchr(argv[a], '=');
        sh_strlcpy(name, argv[a], eq && eq - argv[a] < SH_VARNAME ? (size_t)(eq - argv[a]) + 1 : SH_VARNAME);
        int i = var_find(name);
        sh_saved_t *v = i >= 0 || s_nvars < SH_MAXVARS ? malloc(sizeof(*v)) : NULL;
        if (!v) {
            say_name("local", "no room for another variable");
            return 1;
        }
        v->existed = i >= 0;
        sh_strlcpy(v->name, name, SH_VARNAME);
        sh_strlcpy(v->val, i >= 0 ? s_vars[i].val : "", SH_VARVAL);
        int vrc = var_set(name, eq ? eq + 1 : "");
        if (vrc < 0) {
            free(v);
            var_fail(vrc);
            s_loop_ctl = LOOP_RETURN;
            return 1;
        }
        v->next = s_frame->saved;
        s_frame->saved = v;
    }
    return 0;
}

static int cmd_shift(int argc, char **argv)
{
    int n = argc > 1 ? atoi(argv[1]) : 1;
    if (n < 0 || n > (s_frame ? s_frame->argc : 0)) return 1;
    for (; n > 0; n--) { s_frame->args += strlen(s_frame->args) + 1; s_frame->argc--; }
    return 0;
}

#ifdef SHELL_SH
/* `exit` ends the text `sh` runs: the script run by name, the subshell, or all
 * of it, which finishes the jobs and saves its state first. */
static void sh_finish(int code);

static int cmd_exit(int argc, char **argv)
{
    int code = argc > 1 ? atoi(argv[1]) & 0xff : s_status;
    s_loop_ctl = LOOP_EXIT;
    if (!s_script_lvl && !s_sub) sh_finish(code);
    return code;
}
#else
/* `exit` inside a script run by name ends that script; everywhere else the shell. */
static int cmd_exit(int argc, char **argv)
{
    if (!s_script_lvl) { jobs_end(); shell_close_console(); duneos_exit(resident_exit_code(argc, argv)); }
    s_loop_ctl = LOOP_EXIT;
    return argc > 1 ? atoi(argv[1]) & 0xff : s_status;
}
#endif

static int cmd_return(int argc, char **argv)
{
    if (!s_frame && !s_source_depth) { sh_outln("return: not in a function or script"); return 1; }
    s_loop_ctl = LOOP_RETURN;
    return argc > 1 ? atoi(argv[1]) & 0xff : s_status;
}

/* A function runs its stored body on a copy (the interpreter edits what it runs)
 * in a frame of its own; its output goes where the call's goes. */
static __attribute__((noinline)) int call_func(const sh_func_t *f, int argc, char **argv)
{
    if (!shell_nest_ok(s_nest_depth, SHELL_NEST_DEPTH_MAX)) { sh_outln(MSG_TOO_DEEP); return 1; }
    char *body = malloc(strlen(f->body) + 1);
    if (!body) { sh_outln("shell: out of memory"); return 1; }
    strcpy(body, f->body);
    if (frame_push(1, argc - 1, argv + 1) != 0) { free(body); return 1; }
    int outer = s_func_out;
    s_func_out = s_emit_fd;
    s_nest_depth++;
    s_status = 0;
    run_script(body);
    s_nest_depth--;
    s_func_out = outer;
    frame_pop();
    free(body);
    return s_status;
}
#else
static int cmd_exit(int argc, char **argv)
{
    jobs_end();
    shell_close_console();
    duneos_exit(resident_exit_code(argc, argv));
    return 0;
}
#endif

/* Builtins only — output goes through sh_emit (redirectable). */
static __attribute__((noinline)) int dispatch(int argc, char **argv)
{
    const char *cmd = argv[0];
#ifdef SHELL_FULL
    const sh_func_t *fn = func_find(cmd);
    if (fn) return call_func(fn, argc, argv);
    if (shell_is_script_name(cmd)) return run_script_file(argc, argv);
#endif
    switch (builtin_id(cmd)) {
    case B_CD:     return cmd_cd(argc, argv);
    case B_PWD:    sh_emitln(s_cwd); return 0;
    case B_ECHO:   cmd_echo(argc, argv); return 0;
    case B_EXIT:   return cmd_exit(argc, argv);
    case B_EXPORT: return cmd_export(argc, argv);
    case B_UNSET:  return cmd_unset(argc, argv);
    case B_ENV:    return cmd_env();
#ifndef SHELL_SH
    case B_HELP:   cmd_help(); return 0;
#endif
#ifdef SHELL_FULL
    case B_SOURCE:
    case B_DOT:      return cmd_source(argc, argv);
    case B_BREAK:    s_loop_ctl = LOOP_BREAK; return 0;
    case B_CONTINUE: s_loop_ctl = LOOP_CONTINUE; return 0;
    case B_RETURN:   return cmd_return(argc, argv);
    case B_SHIFT:    return cmd_shift(argc, argv);
    case B_LOCAL:    return cmd_local(argc, argv);
#endif
    case B_JOBS:    jobs_show(1); return 0;
    case B_WAIT:    return cmd_wait(argc, argv);
    case B_TEST:
    case B_BRACKET: return cmd_test(argc, argv);
    case B_SET:     return cmd_set();
    case B_FALSE:   return 1;
    default:        break;
    }
    return 0;
}

/* ----- pipelines & redirection (ADR 034, Model A — serialized via tmpfs) --- */

/* Strip the redirections out of `in`, leaving the command in `cmd_out`: `<` and
 * `>`/`>>` (`0<`, `1>`, `1>>` too) into infile/outfile/append, `2>`, `2>>` and
 * `2>&1` into `er`. Any other `N>`, `N>>`, `N<` or `N>&M` is not carried out: it
 * comes back as RD_BAD with its text in er->bad. Redir filenames are not
 * variable-expanded in this pass (literal). */
#define RD_ERR 1   /* fd 2 is redirected */
#define RD_BAD 2   /* a redirection this shell does not carry out */

typedef struct {
    char file[96];   /* 2> or 2>> target */
    char bad[12];
    char mode;       /* 0 none, 1 file, 2 where stdout finally goes, 3 where it went before this stage's `>` */
    char app;
} rerr_t;

static int parse_redirs(const char *in, char *cmd_out, int cmdsz,
                        char *infile, char *outfile, int *append, rerr_t *er)
{
    int co = 0, seen_out = 0, flags = 0;
    infile[0] = outfile[0] = '\0';
    *append = 0;
    if (er) { er->file[0] = er->bad[0] = '\0'; er->mode = er->app = 0; }
    const char *p = in;
    while (*p) {
        if (*p == '\'' || *p == '"') {
            char q = *p;
            if (co < cmdsz - 1) cmd_out[co++] = *p;
            p++;
            while (*p && *p != q) { if (co < cmdsz - 1) cmd_out[co++] = *p; p++; }
            if (*p) { if (co < cmdsz - 1) cmd_out[co++] = *p; p++; }
#ifdef SHELL_SH
        } else if (*p == '(' && shell_paren_end(p, NULL)) {
            const char *e = shell_paren_end(p, NULL);
            while (p < e) { if (co < cmdsz - 1) cmd_out[co++] = *p; p++; }
#endif
        } else if (*p == '<' || *p == '>') {
            char which = *p++;
            int  fd = which == '<' ? 0 : 1;
            int  k = co;
            while (k > 0 && cmd_out[k - 1] >= '0' && cmd_out[k - 1] <= '9') k--;
            if (k < co && (k == 0 || cmd_out[k - 1] == ' ' || cmd_out[k - 1] == '\t')) {
                fd = co - k > 2 ? 99 : 0;
                for (int j = k; j < co && fd != 99; j++) fd = fd * 10 + (cmd_out[j] - '0');
                co = k;
            }
            int app = 0, dup = -1;
            if (which == '>' && *p == '>') { app = 1; p++; }
            else if (which == '>' && *p == '&') {
                p++;
                dup = (*p >= '0' && *p <= '9') ? 0 : 99;
                while (*p >= '0' && *p <= '9') dup = dup * 10 + (*p++ - '0');
            }
            if (dup == 1 && fd == 2) {
                flags |= RD_ERR;
                if (er) er->mode = seen_out ? 2 : 3;
                continue;
            }
            char fn[96]; int fo = 0;
            if (dup < 0) {
                while (*p == ' ' || *p == '\t') p++;
                while (*p && *p != ' ' && *p != '\t' && *p != '<' && *p != '>') {
                    if (fo < (int)sizeof(fn) - 1) fn[fo++] = *p;
                    p++;
                }
            }
            fn[fo] = '\0';
            if (dup < 0 && which == '<' && fd == 0) sh_strlcpy(infile, fn, 96);
            else if (dup < 0 && which == '>' && fd == 1) { sh_strlcpy(outfile, fn, 96); *append = app; seen_out = 1; }
            else if (dup < 0 && which == '>' && fd == 2) {
                flags |= RD_ERR;
                if (er) { sh_strlcpy(er->file, fn, sizeof(er->file)); er->app = (char)app; er->mode = 1; }
            } else {
                flags |= RD_BAD;
                if (er && !er->bad[0]) {
                    snprintf(er->bad, sizeof(er->bad), dup >= 0 ? "%d>&%d" : which == '<' ? "%d<" : app ? "%d>>" : "%d>",
                             fd % 100, dup % 100);
                }
            }
        } else {
            if (co < cmdsz - 1) cmd_out[co++] = *p;
            p++;
        }
    }
    cmd_out[co] = '\0';
    return flags;
}

/* The big buffers of a pipeline: one set per running pipeline (a pipeline run by
 * `source` or `$(...)` is a level deeper and takes its own), malloc'd for the
 * duration of the run. Neither on the stack, which is the scarce region, nor in
 * the data pool, where they would stay resident for as long as the shell lives. */
#define PIPE_SCRATCH 512
typedef struct {
    char scratch[PIPE_SCRATCH];   /* expanded words of the stage being run */
    char cmd[256];                /* the stage text without its redirections */
    char out_path[CWD_MAX];
    char rin[96], rout[96];       /* the stage's < and > targets */
    char in_file[64];             /* what feeds the next stage */
    rerr_t er;                    /* the stage's fd 2 */
} pipe_ws_t;

static int s_pipe_lvl;

/* No stage of the pipeline carries a redirection this shell cannot carry out: a
 * refusal is printed, status 2 follows, and nothing has run. */
static __attribute__((noinline)) int redirs_refused(pipe_ws_t *ws, char **stages, int ns)
{
    for (int i = 0; i < ns; i++) {
        int app;
        if (!(parse_redirs(stages[i], ws->cmd, sizeof(ws->cmd), ws->rin, ws->rout, &app, &ws->er) & RD_BAD))
            continue;
        sh_outf("shell: unsupported redirection '%s'", ws->er.bad);
        return 1;
    }
    return 0;
}

/* A function or a script: `sh` runs it itself and hands it no input operand. */
#ifdef SHELL_FULL
#define OWN_WORD(w) (func_find(w) || shell_is_script_name(w))
#else
#define OWN_WORD(w) 0
#endif

#ifdef SHELL_SH
/* `( list )` as a stage: the list runs one level down in this task, with a view
 * of its own of the variables, the cwd, the parameters and the functions. Only
 * the first stage of a pipeline can be one: nothing is forwarded to it. */
static __attribute__((noinline)) int run_subshell(const char *text, const char *in_file)
{
    if (in_file && in_file[0]) { sh_outln("shell: a subshell must be the first stage of a pipeline"); return 1; }
    if (!shell_nest_ok(s_nest_depth, SHELL_NEST_DEPTH_MAX)) { sh_outln(MSG_TOO_DEEP); return 1; }
    const char *close = shell_paren_end(text, NULL);
    for (const char *t = close; t && *t; t++)
        if (!shell_blank(*t)) close = NULL;
    if (!close) { sh_outln("shell: syntax error"); return 2; }
    size_t n = (size_t)(close - text) - 2;
    char *body = malloc(n + 1);
    sh_frame_t *f = body ? sub_push() : NULL;
    if (!f) { free(body); sh_outln("shell: out of memory"); return 1; }
    memcpy(body, text + 1, n);
    body[n] = '\0';
    int outer = s_func_out;
    s_func_out = s_emit_fd;
    s_nest_depth++;
    s_status = 0;
    run_script(body);
    s_nest_depth--;
    s_func_out = outer;
    s_loop_ctl = LOOP_NONE;
    sub_pop(f);
    free(body);
    return s_status;
}
#endif

/* Run one pipeline stage. `in_file` (a pipe scratch or `<` target) is appended
 * as the trailing argument for tools that read files; `out_fd` is where stdout
 * goes (>=0 file/scratch, -1 terminal). Returns the command's exit status. */
static int run_stage(char *stage, const char *in_file, int in_redir, int out_fd, char *scratch)
{
#ifdef SHELL_SH
    const char *sp = stage;
    while (shell_blank(*sp)) sp++;
    if (*sp == '(') {
        int prev = s_emit_fd;
        s_emit_fd = out_fd;
        int st = run_subshell(sp, in_file);
        s_emit_fd = prev;
        return st;
    }
#endif
    char *argv[24];
    int   argc = expand_tokenize(stage, scratch, PIPE_SCRATCH, argv, 22);
    int er = expand_refused(22);
    if (er) return er;
    if (argc == 0) return s_status;
    const char *cmd = argv[0];
    if (in_file && in_file[0] && !OWN_WORD(cmd)) {
        if (in_redir && !is_builtin(cmd)) argv[argc++] = (char *)SHELL_STDIN_MARK;
        argv[argc++] = (char *)in_file;
    }

    if (is_builtin(cmd)) {
        int prev = s_emit_fd;
        s_emit_fd = out_fd;
        int st = dispatch(argc, argv);
        s_emit_fd = prev;
        return st;
    }
    int r;
    if (out_fd >= 0) { int fd = out_fd; r = try_run_bin(cmd, argc, argv, file_sink, &fd); }
    else             r = try_run_bin(cmd, argc, argv, stream_sink, NULL);
    if (r == -1) {
        int prev = s_emit_fd;
        if (s_emode == ERR_MERGE && out_fd >= 0) s_emit_fd = out_fd;
        say_not_found(cmd);
        s_emit_fd = prev;
        return SHELL_EXIT_NOTFOUND;
    }
    return r;
}

/* Above fd 2: see shell_fd_guard.c — fd 1 is the children's stdout, and a
 * target there would be written back into shellpipe by file_sink. */
#ifndef SH_OPEN_REFUSED
#define SH_OPEN_REFUSED(path, flags) 0
#endif

static int open_target(const char *path, int append)
{
    int fl = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
#ifdef SHELL_SH
    if (SH_OPEN_REFUSED(path, fl)) { errno = EACCES; return -1; }
#endif
    return shell_open_above_stdio(path, fl, 0644);
}

/* The refusal names the target and the reason, as BusyBox does. */
static __attribute__((noinline)) void redir_refused(const char *path)
{
    int e = errno;
    sh_outf("shell: %.100s: %s", path, e ? strerror(e) : "I/O error");
}

extern int ioctl(int fd, unsigned long request, ...);

static int  redir_close_fd(void *ctx, int fd)
{
    (void)ctx;
    return close(fd) == 0 ? 0 : -(errno ? errno : EIO);
}
static int  redir_unlink_path(void *ctx, const char *p) { (void)ctx; return unlink(p); }
static void redir_say(void *ctx, const char *line) { (void)ctx; sh_outln(line); }
static int  redir_truncate_fd(void *ctx, int fd, size_t size)
{
    (void)ctx;
    return ioctl(fd, TMPFS_IOC_TRUNCATE, &size);
}

static const redir_ops_t REDIR_OPS = {
    NULL, redir_close_fd, redir_unlink_path, redir_truncate_fd, redir_say,
};

/* A redirection target through expand_value, in place: the temporary is a frame
 * of its own, gone before the stage runs (the shell's stack is the scarce one). */
static __attribute__((noinline)) void expand_in_place(char *s, size_t n)
{
    char x[96];
    expand_value(s, x, sizeof(x));
    sh_strlcpy(s, x, n);
}

/* The stage's fd 2: where its diagnostics go while it runs. 0, or 1 when it cannot
 * be set up (the refusal is printed); `*owned` is the fd to close afterwards. */
static __attribute__((noinline)) int err_plan_begin(pipe_ws_t *ws, int last, int *owned, int pm, int pfd)
{
    const rerr_t *e = &ws->er;
    int mode = e->mode;
    *owned = -1;
    s_emode = pm;   /* a stage with no 2> of its own runs under its caller's (`f 2>file`) */
    s_efd   = pfd;
    if (mode == 3 && strncmp(ws->rout, "/tmp/.cmdsub", 12) == 0) mode = 2;   /* `$(cmd 2>&1)` */
    if (mode == 1) {
        char path[CWD_MAX];
        expand_in_place(ws->er.file, sizeof(ws->er.file));
        if (s_sigint) return 1;
        resolve_path(e->file, path, sizeof(path));
        int fd = open_target(path, e->app);
        if (fd < 0) { redir_refused(path); return 1; }
        *owned = s_efd = fd;
        s_emode = ERR_FILE;
    } else if (mode == 2 || (mode == 3 && !ws->rout[0])) {
        s_emode = ERR_MERGE;
    } else if (mode == 3) {
        if (!last) { sh_outln("shell: '2>&1' before '>' needs the last stage of a pipeline"); return 1; }
#ifdef SHELL_FULL
        if (s_func_out >= 0) { s_emode = ERR_FILE; s_efd = s_func_out; }
#endif
    }
    return 0;
}

static void err_plan_end(int owned, int pm, int pfd)
{
    if (owned >= 0) close(owned);
    s_emode = pm;
    s_efd   = pfd;
}

/* A stage failed to start, the line was refused or a Ctrl-C ended it, with upstream stages already
 * running: they are stopped, not waited for. */
static int stream_failed(int status, int first, int ns)
{
    return s_sigint || status == SHELL_EXIT_NOEXEC || status == SHELL_EXIT_NOTFOUND || (status == 2 && first == ns);
}

#ifndef SHELL_SH
/* The target of one of the job's redirections, opened above fd 2. -1 with the refusal
 * printed. `ws->cmd` is free by now: its words are in the scratch. */
static __attribute__((noinline)) int job_open(pipe_ws_t *ws, const char *name, int app)
{
    resolve_path(name, ws->cmd, sizeof(ws->cmd));
    int fd = open_target(ws->cmd, app);
    if (fd < 0) redir_refused(ws->cmd);
    return fd;
}

/* `cmd [args] [redirections] &`: the command is a child of this shell that keeps
 * running while the prompt returns; the shell reads its output whenever it waits for
 * something (SHELL-RUN-01). `stmt` is also the text `jobs` shows. */
static __attribute__((noinline)) int job_launch(pipe_ws_t *ws, const char *stmt)
{
    int app = 0;
    if (parse_redirs(stmt, ws->cmd, sizeof(ws->cmd), ws->rin, ws->rout, &app, &ws->er) & RD_BAD) {
        sh_outf("shell: unsupported redirection '%s'", ws->er.bad);
        return 2;
    }
    expand_in_place(ws->rin, sizeof(ws->rin));
    expand_in_place(ws->rout, sizeof(ws->rout));
    expand_in_place(ws->er.file, sizeof(ws->er.file));

    char *argv[24];
    int   argc = expand_tokenize(ws->cmd, ws->scratch, PIPE_SCRATCH, argv, 22);
    int er = expand_refused(22);
    if (er) return er;
    if (argc == 0) return 1;
    if (is_builtin(argv[0]) || shell_is_script_name(argv[0])) {
        sh_outln("shell: only an external command can run in the background");
        return 1;
    }
    if (!cmd_path(argv[0], ws->out_path, sizeof(ws->out_path))) {
        say_not_found(argv[0]);
        return SHELL_EXIT_NOTFOUND;
    }
    if (ws->rin[0]) {
        argv[argc++] = (char *)SHELL_STDIN_MARK;
        argv[argc++] = ws->rin;
    }

    int out_fd = -1, err_fd = -1, st = 1, pid = 0;
    shell_job_t *j = NULL;
    int ok = !ws->rout[0] || (out_fd = job_open(ws, ws->rout, app)) >= 0;
    if (ws->er.mode == 1) {
        if (ok) ok = (err_fd = job_open(ws, ws->er.file, ws->er.app)) >= 0;
    } else if (ws->er.mode == 2 || (ws->er.mode == 3 && !ws->rout[0])) {
        err_fd = SHELL_JOB_ERR_MERGE;
    }
    if (ok) {
        st = child_start(argv[0], ws->out_path, argc, argv, DUNEOS_CHILD_BACKGROUND, 0, &pid);
        if (st == 0 && !(j = shell_jobs_add(s_jobs, &pid, 1, out_fd, stmt))) {
            duneos_child_stop(pid);
            st = 1;
        }
    }
    if (!j) {
        if (out_fd >= 0) close(out_fd);
        if (err_fd >= 0) close(err_fd);
        return st;
    }
    j->err_fd = err_fd;
    s_last_bg = pid;
    sh_outf("[%d] %d", j->num, pid);
    return 0;
}

/* A job can start: the ones that ended are reported and cleared first, then the
 * table needs a free number, a fourth is refused. */
static __attribute__((noinline)) int job_start(const char *stmt)
{
    jobs_show(0);
    if (s_jobs && shell_jobs_count(s_jobs) >= SHELL_JOBS_MAX) {
        sh_outln("shell: too many jobs");
        return 1;
    }
    if (!s_jobs && (s_jobs = malloc(sizeof(*s_jobs))) != NULL) memset(s_jobs, 0, sizeof(*s_jobs));
    pipe_ws_t *ws = s_jobs ? malloc(sizeof(*ws)) : NULL;
    int st = 1;
    if (ws) st = job_launch(ws, stmt);
    else sh_outln("shell: out of memory");
    free(ws);
    jobs_trim();
    return st;
}
#endif

#ifdef SHELL_OLD
/* Is the whole pipeline one the streaming path can run? Decided on the raw text,
 * before any expansion could run a command: every stage names a bin plainly and
 * redirects only where shell_stream_redirs_ok allows. */
static __attribute__((noinline)) int pipeline_streamable(char **stages, int ns)
{
    if (ns < 2 || ns > SHELL_STREAM_MAX) return 0;
    for (int i = 0; i < ns; i++) {
        char cmd[256], rin[96], rout[96], word[48], path[CWD_MAX];
        int  app;
        if (parse_redirs(stages[i], cmd, sizeof(cmd), rin, rout, &app, NULL) & RD_ERR) return 0;
        if (!shell_stream_redirs_ok(i, ns, rin[0] != 0, rout[0] != 0)) return 0;
        if (!shell_plain_word(cmd, word, sizeof(word))) return 0;
        if (is_builtin(word) || !cmd_path(word, path, sizeof(path))) return 0;
    }
    return 1;
}

/* Start one upstream stage: its stdout feeds the next stage's /dev/shellpipe. */
static __attribute__((noinline)) int launch_upstream(pipe_ws_t *ws, char *stage, int idx,
                                                     int up, int *pid)
{
    char rin[96], rout[96], path[CWD_MAX];
    char *argv[24];
    int   app;
    parse_redirs(stage, ws->cmd, sizeof(ws->cmd), rin, rout, &app, NULL);
    expand_in_place(rin, sizeof(rin));

    int argc = expand_tokenize(ws->cmd, ws->scratch, PIPE_SCRATCH, argv, 22);
    int er = expand_refused(22);
    if (er) return er == 130 ? -EINTR : -E2BIG;
    if (argc == 0) return -EINVAL;
    const char *in = shell_stream_stage_input(idx, rin);
    if (in && idx == 0) argv[argc++] = (char *)SHELL_STDIN_MARK;
    if (in) argv[argc++] = (char *)in;
    if (!cmd_path(argv[0], path, sizeof(path))) {
        say_not_found(argv[0]);
        return -ENOENT;
    }
    int st = child_start(argv[0], path, argc, argv, up, 1, pid);
    return !st ? 0 : s_sigint ? -EINTR : -EIO;
}
#else
/* A stage word the streaming path can start: an external command that exists. A
 * function or a script of that name is run by the shell itself (is_builtin). */
static __attribute__((noinline)) int ext_bin_ok(const char *word)
{
    char path[CWD_MAX];
    return !is_builtin(word) && cmd_path(word, path, sizeof(path));
}

#ifdef SHELL_SH
/* The same for a job, which reports a missing command when it starts it. */
static int ext_word_ok(const char *word) { return !is_builtin(word); }
#endif

/* Start one stage of a streaming pipeline or of a job (a job's last stage too,
 * `last`): its stdout feeds the next stage's /dev/shellpipe, or, for the last,
 * is left for the shell to read. */
static __attribute__((noinline)) int launch_upstream(pipe_ws_t *ws, char *stage, int idx, int up,
                                                  int last, int *pid)
{
    char *argv[24];
    int   app;
    char *path = ws->out_path;
    parse_redirs(stage, ws->cmd, sizeof(ws->cmd), ws->rin, ws->rout, &app, NULL);
    expand_in_place(ws->rin, sizeof(ws->rin));

    int argc = expand_tokenize(ws->cmd, ws->scratch, PIPE_SCRATCH, argv, 22);
    int er = expand_refused(22);
    if (er) return er == 130 ? -EINTR : -E2BIG;
    if (argc == 0) return -EINVAL;
    const char *in = shell_stream_stage_input(idx, ws->rin);
    if (in && idx == 0) argv[argc++] = (char *)SHELL_STDIN_MARK;
    if (in) argv[argc++] = (char *)in;
    if (!cmd_path(argv[0], path, sizeof(ws->out_path))) {
        say_not_found(argv[0]);
        return -ENOENT;
    }
    int st = child_start(argv[0], path, argc, argv, up, !last, pid);
    return !st ? 0 : s_sigint ? -EINTR : -EIO;
}
#endif
/* The upstream stages are done once the last one is: wait for each, stopping
 * them first when `stop` (the last stage failed to start). */
static __attribute__((noinline)) void stream_reap(stream_ctx_t *st, int stop)
{
    if (stop) stream_stop_all(st);
    for (int i = 0; i < st->n; i++) {
        for (;;) {
            int code = 0;
            int rc   = duneos_child_wait_err(st->pids[i], &code, NULL, NULL, errcons_sink, NULL,
                                             CHILD_POLL_MS);
            if (rc != -ETIMEDOUT && !(SH_KTTY && rc == -EINTR)) break;
            if (rc == -EINTR || (!stop && sh_poll_ctrl_c())) {
                if (!s_sigint) ctrl_c_seen();
                stream_stop_all(st);
                stop = 1;
            }
            jobs_pump(0);
        }
    }
}

#ifdef SHELL_SH
/* Start a pipeline as a job instead of waiting for it: the table is made, the
 * `>` target of the last stage opened. 0 when the stages may start; otherwise the
 * refusal is printed and 1 comes back, nothing started. */
static __attribute__((noinline)) int job_prepare(pipe_ws_t *ws, char **stages, int ns, int *out_fd)
{
    int app = 0;
    if (!shell_stream_ok(stages, ns, ext_word_ok)) {
        sh_outln("shell: only an external command or pipeline can run in the background");
        return 1;
    }
    if (s_jobs && shell_jobs_count(s_jobs) >= SHELL_JOBS_MAX) jobs_show(0);
    if (s_jobs && shell_jobs_count(s_jobs) >= SHELL_JOBS_MAX) { sh_outln("shell: too many jobs"); return 1; }
    if (!s_jobs && (s_jobs = malloc(sizeof(*s_jobs))) != NULL) memset(s_jobs, 0, sizeof(*s_jobs));
    if (!s_jobs) { sh_outln("shell: out of memory"); return 1; }
    if (parse_redirs(stages[ns - 1], ws->cmd, sizeof(ws->cmd), ws->rin, ws->rout, &app, NULL) & RD_ERR) {
        sh_outln("shell: 2> is not supported on a background job");
        jobs_trim();
        return 1;
    }
    expand_in_place(ws->rout, sizeof(ws->rout));
    if (!ws->rout[0]) return 0;
    resolve_path(ws->rout, ws->out_path, sizeof(ws->out_path));
    *out_fd = open_target(ws->out_path, app);
    if (*out_fd >= 0) return 0;
    redir_refused(ws->out_path);
    jobs_trim();
    return 1;
}

/* The stages started: they are a job now, `$!` is the last one's pid. */
static __attribute__((noinline)) void job_register(const stream_ctx_t *st, int out_fd, const char *text)
{
    shell_job_t *j = shell_jobs_add(s_jobs, st->pids, st->n, out_fd, text);
    s_last_bg = shell_job_pid(j);
    if (!s_prompt_mode || s_nest_depth) return;
    sh_outf("[%d] %d", j->num, s_last_bg);
}
#endif

#ifdef SHELL_OLD
/* Split a statement on top-level | into stages and run them: together, each in
 * its own task with a bounded buffer between neighbours, when every stage allows
 * it (pipeline_streamable); otherwise serially, each stage's output file the
 * next one's input. Sets $? to the last stage's status. */
static void run_pipeline(char *stmt)
{
    if (!shell_nest_ok(s_pipe_lvl, SHELL_PIPE_LEVELS)) {
        sh_outln("shell: nested too deep");
        s_status = 1;
        return;
    }
    pipe_ws_t *ws = malloc(sizeof(*ws));
    if (!ws) {
        sh_outln("shell: out of memory");
        s_status = 1;
        return;
    }
    s_pipe_lvl++;
    int pm = s_emode, pfd = s_efd;
    char *stages[8];
    int   ns = 0;
    char *p = stmt;
    stages[ns++] = p;
    while (*p && ns < 8) {
        if (*p == '\'' || *p == '"') { char q = *p++; while (*p && *p != q) p++; if (*p) p++; continue; }
        if (*p == '|' && p[1] != '|') { *p++ = '\0'; stages[ns++] = p; continue; }
        p++;
    }
    if (redirs_refused(ws, stages, ns)) { s_pipe_lvl--; free(ws); s_status = 2; return; }

    char scratch_a[32], scratch_b[32];
    snprintf(scratch_a, sizeof(scratch_a), "/tmp/.pipe0_%d", s_pipe_lvl);
    snprintf(scratch_b, sizeof(scratch_b), "/tmp/.pipe1_%d", s_pipe_lvl);
    char *in_file = ws->in_file;
    in_file[0] = '\0';
    int  status = 0;
    int  first  = 0;

    stream_ctx_t  stream = { 0 };
    stream_ctx_t *outer  = s_stream;
    s_stream = &stream;
    if (pipeline_streamable(stages, ns)) {
        for (first = 0; first < ns - 1; first++) {
            int up = first ? stream.pids[first - 1] : 0;
            int rc = launch_upstream(ws, stages[first], first, up, &stream.pids[first]);
            if (rc != 0) {
                status = rc == -ENOENT ? SHELL_EXIT_NOTFOUND : rc == -E2BIG ? 2 : rc == -EINTR ? 130 : SHELL_EXIT_NOEXEC;
                break;
            }
            stream.n++;
        }
        if (status == 0) {
            stream.up = stream.pids[ns - 2];
            sh_strlcpy(in_file, "/dev/shellpipe", sizeof(ws->in_file));
        } else {
            first = ns;   /* nothing left to run: the stages started are stopped below */
        }
    }

    for (int i = first; i < ns; i++) {
        int last = (i == ns - 1);
        char *rin = ws->rin, *rout = ws->rout;
        int   app;
        char *cmd = ws->cmd;
        parse_redirs(stages[i], cmd, sizeof(ws->cmd), rin, rout, &app, &ws->er);
        /* Redirect filenames carry $vars/quotes like any word — expand them. */
        expand_in_place(rin, sizeof(ws->rin));
        expand_in_place(rout, sizeof(ws->rout));
        int efd;
        if (s_sigint) { status = 130; break; }
        if (err_plan_begin(ws, last, &efd, pm, pfd)) { status = s_sigint ? 130 : 1; break; }

        const char *stdin_file = rin[0] ? rin : (in_file[0] ? in_file : NULL);

        int  out_fd = -1;
        int  inherited = 0;
        const char *out_name = NULL;
        ws->out_path[0] = '\0';
        int  existed = 0;
        size_t pre_size = 0;
        if (rout[0])      out_name = rout;                       /* explicit > / >> */
        else if (!last)   out_name = (i & 1) ? scratch_b : scratch_a;
        if (out_name) {
            resolve_path(out_name, ws->out_path, sizeof(ws->out_path));
            struct stat pst;
            if (stat(ws->out_path, &pst) == 0) { existed = 1; pre_size = (size_t)pst.st_size; }
            out_fd = open_target(ws->out_path, rout[0] ? app : 0);
            if (out_fd < 0) { redir_refused(ws->out_path); status = 1; err_plan_end(efd, pm, pfd); break; }
        } else if (last && s_func_out >= 0) {
            out_fd = s_func_out;
            inherited = 1;
        }

        if (!inherited) s_sink_failed = 0;
        status = run_stage(cmd, stdin_file, rin[0] != 0, out_fd, ws->scratch);
        err_plan_end(efd, pm, pfd);
        int failed = out_fd >= 0 && !inherited && s_sink_failed;
        if (failed) {
            if (status == 0) status = 1;
            redir_write_failed(&REDIR_OPS, out_fd, rout[0] != 0, ws->out_path, app,
                               existed, pre_size, scratch_a, scratch_b);
        } else if (out_fd >= 0 && !inherited) {
            if (redir_close_checked(&REDIR_OPS, out_fd, ws->out_path) != 0) {
                if (status == 0) status = 1;
                failed = 1;
            }
        }
        if (!pipeline_continues(failed) || s_sigint) break;

        /* Next stage reads this stage's scratch (only when we piped, not on `>`). */
        if (!last && !rout[0]) sh_strlcpy(in_file, out_name, sizeof(ws->in_file));
        else in_file[0] = '\0';
    }

    stream_reap(&stream, stream_failed(status, first, ns));
    s_stream = outer;
    s_pipe_lvl--;
    s_emode = pm;
    s_efd = pfd;
    free(ws);

    unlink(scratch_a);
    unlink(scratch_b);
    s_status = status;
}

#else
/* Split a statement on top-level | into stages and run them: together, each in
 * its own task with a bounded buffer between neighbours, when every stage allows
 * it (shell_stream_ok); otherwise serially, each stage's output file the
 * next one's input. Sets $? to the last stage's status. With `bg` (a trailing
 * `&`) the stages start the same way, the last one too, and are not waited for:
 * they become a job. */
#ifdef SHELL_SH
static void run_pipeline(char *stmt, int bg)
#else
static void run_pipeline(char *stmt)
#endif
{
#ifndef SHELL_SH
    const int bg = 0;
#endif
    if (!shell_nest_ok(s_pipe_lvl, SHELL_PIPE_LEVELS)) {
        sh_outln("shell: nested too deep");
        s_status = 1;
        return;
    }
    pipe_ws_t *ws = malloc(sizeof(*ws));
    if (!ws) {
        sh_outln("shell: out of memory");
        s_status = 1;
        return;
    }
    s_pipe_lvl++;
    int pm = s_emode, pfd = s_efd;
    char *in_file = ws->in_file;
    in_file[0] = '\0';
    if (bg) sh_strlcpy(in_file, stmt, sizeof(ws->in_file));   /* the job's text, before the split */
    char *stages[8];
    int   ns = shell_pipe_split(stmt, stages, 8);
    if (redirs_refused(ws, stages, ns)) { s_pipe_lvl--; free(ws); s_status = 2; return; }

    char scratch_a[32], scratch_b[32];
    snprintf(scratch_a, sizeof(scratch_a), "/tmp/.pipe0_%d", s_pipe_lvl);
    snprintf(scratch_b, sizeof(scratch_b), "/tmp/.pipe1_%d", s_pipe_lvl);
    int  status = 0;
    int  first  = 0;
    int  job_fd = -1;

    stream_ctx_t  stream = { 0 };
    stream_ctx_t *outer  = s_stream;
    s_stream = &stream;
#ifdef SHELL_SH
    int together = bg ? !(status = job_prepare(ws, stages, ns, &job_fd))
                      : ns >= 2 && shell_stream_ok(stages, ns, ext_bin_ok);
    if (bg && !together) first = ns;
#else
    int together = ns >= 2 && shell_stream_ok(stages, ns, ext_bin_ok);
#endif
    if (together) {
        int upto = bg ? ns : ns - 1;
        for (first = 0; first < upto; first++) {
            int up = first ? stream.pids[first - 1] : bg ? DUNEOS_CHILD_BACKGROUND : 0;
            int rc = launch_upstream(ws, stages[first], first, up, first == ns - 1, &stream.pids[first]);
            if (rc != 0) {
                status = rc == -ENOENT ? SHELL_EXIT_NOTFOUND : rc == -E2BIG ? 2 : rc == -EINTR ? 130 : SHELL_EXIT_NOEXEC;
                break;
            }
            stream.n++;
        }
        if (status == 0 && !bg) {
            stream.up = stream.pids[ns - 2];
            sh_strlcpy(in_file, "/dev/shellpipe", sizeof(ws->in_file));
        } else {
            first = ns;   /* nothing left to run: the stages started are stopped below */
        }
    }

    for (int i = first; i < ns; i++) {
        int last = (i == ns - 1);
        char *rin = ws->rin, *rout = ws->rout;
        int   app;
        char *cmd = ws->cmd;
        parse_redirs(stages[i], cmd, sizeof(ws->cmd), rin, rout, &app, &ws->er);
        /* Redirect filenames carry $vars/quotes like any word — expand them. */
        expand_in_place(rin, sizeof(ws->rin));
        expand_in_place(rout, sizeof(ws->rout));
        int efd;
        if (s_sigint) { status = 130; break; }
        if (err_plan_begin(ws, last, &efd, pm, pfd)) { status = s_sigint ? 130 : 1; break; }

        const char *stdin_file = rin[0] ? rin : (in_file[0] ? in_file : NULL);

        int  out_fd = -1;
        int  inherited = 0;
        const char *out_name = NULL;
        ws->out_path[0] = '\0';
        int  existed = 0;
        size_t pre_size = 0;
        if (rout[0])      out_name = rout;                       /* explicit > / >> */
        else if (!last)   out_name = (i & 1) ? scratch_b : scratch_a;
        if (out_name) {
            resolve_path(out_name, ws->out_path, sizeof(ws->out_path));
            struct stat pst;
            if (stat(ws->out_path, &pst) == 0) { existed = 1; pre_size = (size_t)pst.st_size; }
            out_fd = open_target(ws->out_path, rout[0] ? app : 0);
            if (out_fd < 0) { redir_refused(ws->out_path); status = 1; err_plan_end(efd, pm, pfd); break; }
#ifdef SHELL_FULL
        } else if (last && s_func_out >= 0) {
            out_fd = s_func_out;
            inherited = 1;
#endif
        }

        if (!inherited) s_sink_failed = 0;
        status = run_stage(cmd, stdin_file, rin[0] != 0, out_fd, ws->scratch);
        err_plan_end(efd, pm, pfd);
        int failed = out_fd >= 0 && !inherited && s_sink_failed;
        if (failed) {
            if (status == 0) status = 1;
            redir_write_failed(&REDIR_OPS, out_fd, rout[0] != 0, ws->out_path, app,
                               existed, pre_size, scratch_a, scratch_b);
        } else if (out_fd >= 0 && !inherited) {
            if (redir_close_checked(&REDIR_OPS, out_fd, ws->out_path) != 0) {
                if (status == 0) status = 1;
                failed = 1;
            }
        }
        if (!pipeline_continues(failed) || s_sigint) break;

        /* Next stage reads this stage's scratch (only when we piped, not on `>`). */
        if (!last && !rout[0]) sh_strlcpy(in_file, out_name, sizeof(ws->in_file));
        else in_file[0] = '\0';
    }

#ifdef SHELL_SH
    if (bg && status == 0 && together) {
        job_register(&stream, job_fd, ws->in_file);
    } else
#endif
    {
        if (job_fd >= 0) close(job_fd);
        stream_reap(&stream, stream_failed(status, first, ns));
#ifdef SHELL_SH
        if (bg) jobs_trim();
#endif
    }
    s_stream = outer;
    s_pipe_lvl--;
    s_emode = pm;
    s_efd = pfd;
    free(ws);

    unlink(scratch_a);
    unlink(scratch_b);
    s_status = status;
}
#endif
/* The value is expanded into the heap: a `$(...)` in it runs a nested level, and
 * its buffer would sit on the stack under that whole level. */
static __attribute__((noinline)) void run_assign(const char *name, char *val)
{
    char *v = malloc(SH_VARVAL);
    if (!v) { sh_outln("shell: out of memory"); s_status = 1; return; }
    expand_value(val, v, SH_VARVAL);
    if (s_sigint) { free(v); s_status = 130; return; }
    int rc = var_set(name, v);
    free(v);
    if (rc < 0) var_fail(rc);
    s_status = rc < 0 ? 1 : 0;
}

#ifdef SHELL_OLD
/* Run one statement (already ;/&&/|| separated): assignment or a pipeline. */
static void run_statement(char *stmt)
{
    while (*stmt == ' ' || *stmt == '\t') stmt++;
    char *end = stmt + strlen(stmt);
    while (end > stmt && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
    if (!*stmt) return;

    char *val;
    if (assign_split(stmt, &val)) {
        run_assign(stmt, val);
        return;
    }
    size_t cut = 0;
    shell_amp_t amp = shell_amp_scan(stmt, &cut, NULL);
    if (amp == SHELL_AMP_REFUSED) {
        sh_outln("shell: '&' must end a simple command, with no pipe");
        s_status = 1;
        return;
    }
    if (amp == SHELL_AMP_TRAILING) {
        while (cut > 0 && (stmt[cut - 1] == ' ' || stmt[cut - 1] == '\t')) cut--;
        stmt[cut] = '\0';
        s_status = job_start(stmt);
        return;
    }
    run_pipeline(stmt);
}
#else
#ifdef SHELL_SH
/* A statement that is a `( list )` and nothing else: it runs without the
 * pipeline machinery (and its workspace) around it. */
static int sub_alone(const char *s)
{
    const char *c = shell_paren_end(s, NULL);
    while (c && shell_blank(*c)) c++;
    return c && !*c;
}

/* Run one statement (already ;/&&/|| separated): assignment or a pipeline. */
static void run_statement(char *stmt)
{
    while (*stmt == ' ' || *stmt == '\t') stmt++;
    char *end = stmt + strlen(stmt);
    while (end > stmt && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
    if (!*stmt) return;
    s_cmds_run++;

    size_t cut = 0;
    shell_amp_t amp = shell_amp_scan(stmt, &cut, NULL);
    if (amp == SHELL_AMP_REFUSED) {
        sh_outln("shell: syntax error");
        s_status = 2;
        return;
    }
    if (amp == SHELL_AMP_TRAILING) {
        while (cut > 0 && shell_blank(stmt[cut - 1])) cut--;
        stmt[cut] = '\0';
        run_pipeline(stmt, 1);
        return;
    }
    if (*stmt == '(' && sub_alone(stmt)) {
        s_status = run_subshell(stmt, NULL);
        return;
    }
    char *val;
    if (assign_split(stmt, &val)) {
        run_assign(stmt, val);
        return;
    }
    run_pipeline(stmt, 0);
}
#else
/* Run one statement (already ;/&&/|| separated): assignment, a job (a simple command
 * ending in a lone `&`) or a pipeline. */
static void run_statement(char *stmt)
{
    while (*stmt == ' ' || *stmt == '\t') stmt++;
    char *end = stmt + strlen(stmt);
    while (end > stmt && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
    if (!*stmt) return;

    char *val;
    if (assign_split(stmt, &val)) {
        run_assign(stmt, val);
        return;
    }
    size_t cut = 0;
    shell_amp_t amp = shell_amp_scan(stmt, &cut, NULL);
    if (amp == SHELL_AMP_REFUSED) {
        sh_outln("shell: '&' must end a simple command, with no pipe");
        s_status = 1;
        return;
    }
    if (amp == SHELL_AMP_TRAILING) {
        while (cut > 0 && (stmt[cut - 1] == ' ' || stmt[cut - 1] == '\t')) cut--;
        stmt[cut] = '\0';
        s_status = job_start(stmt);
        return;
    }
    run_pipeline(stmt);
}
#endif
#endif
/* Run one "segment" (no ';'/newline): split on top-level && / || and run each
 * statement with short-circuit. */
static void run_andor(char *seg)
{
    char *p = seg;
    int   run = 1;
#ifndef SHELL_SH
    size_t cut;
    int    list = 0;
    if (shell_amp_scan(seg, &cut, &list) == SHELL_AMP_TRAILING && list) {
        sh_outln("shell: '&' after && or || is not supported");
        s_status = 2;
        return;
    }
#endif
    while (*p) {
        char *start = p;
        while (*p) {
            if (*p == '\'') { p++; while (*p && *p != '\'') p++; if (*p) p++; continue; }
            if (*p == '"')  { p++; while (*p && *p != '"')  p++; if (*p) p++; continue; }
#ifdef SHELL_SH
            if (*p == '(') { const char *e = shell_paren_end(p, NULL); if (e) { p = (char *)e; continue; } }
#endif
            if ((p[0] == '&' && p[1] == '&') || (p[0] == '|' && p[1] == '|')) break;
            p++;
        }
        char  sep0 = p[0], sep1 = sep0 ? p[1] : 0;
        char *sepp = p, saved = *sepp;
        *sepp = '\0';
        if (run) run_statement(start);
        *sepp = saved;
        if (sep0 && sh_interrupted()) break;
        if      (sep0 == '&' && sep1 == '&') { run = (s_status == 0); p = sepp + 2; }
        else if (sep0 == '|' && sep1 == '|') { run = (s_status != 0); p = sepp + 2; }
        else break;
    }
}

#ifdef SHELL_OLD
#define SOURCE_MAX 3072
#define TEXT_CAP(path) ((size_t)SOURCE_MAX)
#else
/* ----- the hand-off between the line runner and `sh` (SCRIPT-04, ADR 067) --- */
/* One file each way, in /tmp. Both carry the shell's state, line by line:
 *   STATUS \n LASTBG \n CWD \n NVARS \n (NAME \n VALUE \n)*
 * and the file the runner writes then holds the typed text, byte for byte. A
 * variable's name and value are one line each: a quote does not cross a newline. */

#define SOURCE_MAX 3072   /* a typed block, a script: the longest text one run takes */

#ifdef SHELL_SH
/* The buffer a text of the file at `path` needs: its size and a NUL, at most SOURCE_MAX.
 * The heap `sh` borrows is the 8 KiB captured pool, which a full SOURCE_MAX buffer
 * for a one-line text would eat more than a third of. */
static size_t text_cap(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && (size_t)st.st_size + 1 < SOURCE_MAX ? (size_t)st.st_size + 1 : SOURCE_MAX;
}
#define TEXT_CAP(path) text_cap(path)
#else
#define TEXT_CAP(path) ((size_t)SOURCE_MAX)
#endif

#define STATE_IN_FMT  "/tmp/.sh_in.%d"
#define STATE_OUT_FMT "/tmp/.sh_out.%d"

#ifdef SHELL_SH
/* `sh -p IN OUT` names the hand-off's own files and nothing else: `PREFIX<digits>`, the
 * whole of it, so a typed `sh -p /dev/dsp x` is refused before anything is opened or
 * unlinked. */
static int state_name_ok(const char *p, const char *prefix)
{
    const char *start = p;
    while (*prefix)
        if (*p++ != *prefix++) return 0;
    const char *d = p;
    for (; *p; p++)
        if (*p < '0' || *p > '9') return 0;
    return p != d && p - start < 24;
}
#endif

static int state_put(int fd, const char *s)
{
    size_t n = strlen(s);
    errno = 0;
    return write(fd, s, n) == (ssize_t)n ? 0 : -(errno ? errno : EIO);
}

static __attribute__((noinline)) int state_write(const char *path, const char *text)
{
    if (SH_OPEN_REFUSED(path, O_WRONLY | O_CREAT | O_TRUNC)) return -EACCES;
    int fd = shell_open_above_stdio(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -(errno ? errno : EIO);
    char num[12];
    snprintf(num, sizeof(num), "%d\n", s_status);
    int rc = state_put(fd, num);
    snprintf(num, sizeof(num), "%d\n", s_last_bg);
    if (!rc) rc = state_put(fd, num);
    if (!rc) rc = state_put(fd, s_cwd);
    if (!rc) rc = state_put(fd, "\n");
    snprintf(num, sizeof(num), "%d\n", s_nvars);
    if (!rc) rc = state_put(fd, num);
    for (int i = 0; !rc && i < s_nvars; i++) {
        rc = state_put(fd, s_vars[i].name);
        if (!rc) rc = state_put(fd, "\n");
        if (!rc) rc = state_put(fd, s_vars[i].val);
        if (!rc) rc = state_put(fd, "\n");
    }
    if (!rc && text) rc = state_put(fd, text);
    errno = 0;
    if (close(fd) < 0 && !rc) rc = -(errno ? errno : EIO);
    if (rc) unlink(path);
    return rc;
}

/* The state in `path` becomes the shell's. `text` (a SOURCE_MAX buffer) takes what
 * follows it, NULL to drop it; with it the status comes too, which only the
 * runner's side of the hand-off carries. 0, or -errno. read() sees a stack chunk,
 * never a heap block. */
static __attribute__((noinline)) int state_read(const char *path, char *text, int cap)
{
    if (SH_OPEN_REFUSED(path, O_RDONLY)) return -EACCES;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -errno;
    char chunk[128], line[SH_VARVAL], name[SH_VARNAME];
    int  ll = 0, st = 0, nv = 0, got = 0, tl = 0, n, rc = 0;
    while ((n = (int)read(fd, chunk, sizeof(chunk))) > 0) {
        for (int i = 0; i < n; i++) {
            char c = chunk[i];
            if (st == 5) { if (text && tl < cap - 1) text[tl++] = c; continue; }
            if (c != '\n') { if (ll < (int)sizeof(line) - 1) line[ll++] = c; continue; }
            line[ll] = '\0';
            ll = 0;
            if (st == 0) { if (text) s_status = atoi(line); st = 6; }
            else if (st == 6) { if (text) s_last_bg = atoi(line); st = 1; }
            else if (st == 1) { sh_strlcpy(s_cwd, line, CWD_MAX); st = 2; }
            else if (st == 2) { nv = atoi(line); s_nvars = 0; st = nv > 0 ? 3 : 5; }
            else if (st == 3) { sh_strlcpy(name, line, sizeof(name)); st = 4; }
            else { int vrc = var_set(name, line); if (vrc < 0 && !rc) rc = vrc; st = ++got >= nv ? 5 : 3; }
        }
    }
    close(fd);
    if (text) text[tl] = '\0';
    var_table_trim();
    return rc ? rc : st == 5 ? 0 : -EIO;
}

#ifndef SHELL_SH
/* A line the runner cannot run is `sh`'s: it starts with the line and the
 * runner's variables, `$?` and cwd, and what it leaves comes back. */
static __attribute__((noinline)) void handoff(const char *line)
{
    char in[24], out[24], path[CWD_MAX], m[CWD_MAX + 48];
    snprintf(in, sizeof(in), STATE_IN_FMT, (int)getpid());
    snprintf(out, sizeof(out), STATE_OUT_FMT, (int)getpid());
    if (shell_run_resolve("sh", var_get("PATH"), path, sizeof(path), run_path_exists, NULL) != 1) {
        /* The shell's own syntax does not depend on PATH. */
        sh_strlcpy(path, FLASH_BIN_DIR "/sh.dap", sizeof(path));
        if (!run_path_exists(NULL, path)) {
            sh_outln("sh: command not found");
            s_status = SHELL_EXIT_NOTFOUND;
            return;
        }
    }
    int rc = state_write(in, line);
    if (rc) {
        snprintf(m, sizeof(m), "sh: cannot pass the line (%s)", strerror(-rc));
        sh_outln(m);
        s_status = SHELL_EXIT_NOEXEC;
        return;
    }
    char *argv[] = { "sh", "-p", in, out };
    int st = run_app_path("sh", path, 4, argv, stream_sink, NULL);
    int rd = state_read(out, NULL, 0);
    unlink(in);
    unlink(out);
    s_status = st;
    if (rd == -ENOMEM) { sh_outln("shell: out of memory"); s_status = 1; }
}
#endif
#endif

#ifdef SHELL_FULL
/* ----- control flow: if / for / while / case / functions (ADR 037) ------- */
/* Operates on a list of `;`/newline-separated statements; control keywords lead
 * a statement (then/do/else inline bodies are split off during the scan). */

typedef struct { char **v; int n; } stmts_t;

#define SHELL_STMTS_MAX 190   /* statements one script or body holds */

static char *const k_dsemi = (char *)";;";   /* the `;;` that ends a case item */

static int is_term(const char *s)
{
    static const char *const TERMS[] = { "fi", "done", "else", "elif" };
    for (unsigned i = 0; i < sizeof TERMS / sizeof TERMS[0]; i++)
        if (shell_kw(s, TERMS[i])) return 1;
    return 0;
}

/* Run a statement string without mutating it (loop bodies re-run). */
static void run_stmt_str(const char *s)
{
    char tmp[SHELL_STMT_MAX + 1];
#ifdef SHELL_OLD
    sh_strlcpy(tmp, s, sizeof(tmp));
#else
    if (sh_strlcpy(tmp, s, sizeof(tmp)) > SHELL_STMT_MAX) {
        sh_outln("shell: line too long");
        s_status = 2;
        return;
    }
#endif
    run_andor(tmp);
}

/* +1 for a statement that opens a block, -1 for one that closes a block. */
static int block_delta(const char *s)
{
    int nl, wl;
    const char *rest;
    int k = shell_word_kind(s, NULL, &wl);
    if (k == 'i' || k == 'l' || k == 'c' || k == '{') return 1;
    if (k == 'I' || k == 'L' || k == 'C' || k == 'F') return -1;
    return shell_funcdef(s, NULL, &nl, &rest) && *rest == '{';
}

/* Index of the closer of a block opened just before `start`. */
static int find_block_end(stmts_t *S, int start)
{
    int depth = 1;
    for (int j = start; j < S->n; j++)
        if ((depth += block_delta(S->v[j])) == 0) return j;
    return S->n;
}

static int ctrl_exec(stmts_t *S, int i, int run);

/* `i` past the statement when it is the keyword `kw`. */
static int eat_kw(const stmts_t *S, int i, const char *kw)
{
    return i < S->n && shell_kw(S->v[i], kw) ? i + 1 : i;
}

/* Once break/continue fires, statements are skipped (run gated off) but still
 * scanned so i advances correctly past the rest of the block; the enclosing loop
 * consumes s_loop_ctl. */
static int ctrl_seq_until(stmts_t *S, int i, int run)   /* until a terminator */
{
    while (i < S->n && !is_term(S->v[i])) i = ctrl_exec(S, i, run && !s_loop_ctl);
    return i;
}
static int ctrl_run_range(stmts_t *S, int i, int end, int run)
{
    while (i < end) i = ctrl_exec(S, i, run && !s_loop_ctl);
    return i;
}

/* A loop pass is over: 1 when the loop must stop (break, or a return/exit that
 * goes on past it). */
static int loop_stops(void)
{
#if !SH_KTTY && !defined(SHELL_SH)
    /* Commands that end within one wait never get to its look at the console, and this one may
     * take 100 ms: once a second. */
    static unsigned char looked;
    struct timeval now;
    gettimeofday(&now, NULL);
    if ((unsigned char)now.tv_sec != looked && !s_sigint) {
        looked = (unsigned char)now.tv_sec;
        if (sh_poll_ctrl_c()) ctrl_c_seen();
    }
#endif
    if (sh_interrupted()) return 1;
    if (s_loop_ctl == LOOP_BREAK)    { s_loop_ctl = LOOP_NONE; return 1; }
    if (s_loop_ctl == LOOP_CONTINUE) { s_loop_ctl = LOOP_NONE; return 0; }
    return s_loop_ctl != LOOP_NONE;
}

/* The `for` loop: its word list lives only as long as the loop does, on the
 * heap, so a statement that is not a `for` carries nothing for it and a nested
 * level costs the stack no more than its frame. */
#define FOR_WORDS_BYTES 256
#define FOR_WORDS_MAX   32
static __attribute__((noinline)) void ctrl_for(stmts_t *S, const char *var, const char *words,
                                               int body, int end)
{
    char *wbuf = malloc(FOR_WORDS_BYTES + FOR_WORDS_MAX * sizeof(char *));
    if (!wbuf) { sh_outln("shell: out of memory"); s_status = 1; return; }
    char **wv = (char **)(wbuf + FOR_WORDS_BYTES);
    int    wc = expand_tokenize(words, wbuf, FOR_WORDS_BYTES, wv, FOR_WORDS_MAX);
    int er = expand_refused(FOR_WORDS_MAX);
    if (er) { free(wbuf); s_status = er; return; }
    for (int w = 0; w < wc; w++) {
        int vrc = var_set(var, wv[w]);
        if (vrc < 0) { var_fail(vrc); s_status = 1; break; }
        ctrl_run_range(S, body, end, 1);
        if (loop_stops()) break;
    }
    free(wbuf);
}

/* Index of the `;;` that ends the item starting at `from`, or `end`. */
static int case_item_end(stmts_t *S, int from, int end)
{
    int depth = 0;
    for (int j = from; j < end; j++) {
        if (depth == 0 && S->v[j] == k_dsemi) return j;
        depth += block_delta(S->v[j]);
    }
    return end;
}

/* Does `word` match one of the `|`-separated patterns of an item (a leading `(`
 * allowed)? The text goes through $-expansion and quote removal first, then
 * splits at `|`: a quoted metacharacter, `|` included, keeps its meaning. */
static __attribute__((noinline)) int case_match(const char *pat, const char *word)
{
    char alt[SH_VARVAL];
    while (shell_blank(*pat) || *pat == '(') pat++;
    expand_value(pat, alt, sizeof(alt));
    for (char *a = alt; a; ) {
        while (shell_blank(*a)) a++;
        char *bar  = strchr(a, '|');
        char *next = bar ? bar + 1 : NULL;
        char *e    = bar ? bar : a + strlen(a);
        while (e > a && shell_blank(e[-1])) e--;
        *e = '\0';
        if (duneos_globmatch(a, word)) return 1;
        a = next;
    }
    return 0;
}

/* `case WORD in` — the splitter ends the header right after `in`. */
static __attribute__((noinline)) int ctrl_case(stmts_t *S, int i, int run)
{
    int end = find_block_end(S, i + 1);
    if (!run) return end < S->n ? end + 1 : end;

    const char *hdr = shell_kw(S->v[i], "case");
    const char *in = shell_case_in(S->v[i], NULL);
    if (!in) {
        sh_outln("shell: syntax error");
        s_status = 2;
        return end < S->n ? end + 1 : end;
    }
    char *stop = (char *)in - 2;
    while (stop > hdr && shell_blank(stop[-1])) stop--;
    char saved = *stop;
    *stop = '\0';
    char *cword = malloc(SH_VARVAL);
    if (cword) expand_value(hdr, cword, SH_VARVAL);
    *stop = saved;
    if (!cword) { sh_outln("shell: out of memory"); s_status = 1; return end < S->n ? end + 1 : end; }
    if (s_sigint) { free(cword); s_status = 130; return end < S->n ? end + 1 : end; }

    int matched = 0;
    for (i++; i < end; ) {
        const char *pat = S->v[i++];
        int ie = case_item_end(S, i, end);
        if (!matched && !s_loop_ctl && case_match(pat, cword)) {
            matched = 1;
            s_status = 0;
            ctrl_run_range(S, i, ie, 1);
        }
        i = ie < end ? ie + 1 : ie;
    }
    if (!matched) s_status = 0;
    free(cword);
    return end < S->n ? end + 1 : end;
}

static void func_define(const char *name, int nl, stmts_t *S,
                                                  int from, int to)
{
    char nm[SH_VARNAME];
    int  toolong = nl >= SH_VARNAME;
    if (toolong) nl = SH_VARNAME - 1;
    memcpy(nm, name, (size_t)nl);
    nm[nl] = '\0';
    s_status = 1;
    if (toolong || shell_func_name_reserved(nm)) {
        say_name(nm, "cannot define a function of this name");
        return;
    }
    size_t len = 0;
    for (int k = from; k < to; k++) len += strlen(S->v[k]) + 1;

    int count = 0;
    size_t bytes = 0;
    sh_func_t *old = NULL;
    for (sh_func_t *f = s_funcs; f; f = f->next) {
        if (strcmp(f->name, nm) == 0) { old = f; continue; }
        count++;
        bytes += strlen(f->body) + 1;
    }
    if (count >= SHELL_FUNC_MAX || bytes + len > SHELL_FUNC_BYTES_MAX) {
        say_name(nm, "function table full");
        return;
    }
    sh_func_t *f = malloc(sizeof(*f) + (len ? len : 1));
    if (!f) { sh_outln("shell: out of memory"); return; }
    sh_strlcpy(f->name, nm, SH_VARNAME);
#ifdef SHELL_SH
    f->sub = s_sub;
#else
    f->by_script = s_script_lvl > 0;
#endif
    char *w = f->body;
    for (int k = from; k < to; k++) {
        size_t l = strlen(S->v[k]);
        memcpy(w, S->v[k], l);
        w += l;
        *w++ = '\n';
    }
    if (len) w[-1] = '\0'; else *w = '\0';
    if (old) func_unlink(old);
    f->next = s_funcs;
    s_funcs = f;
#ifdef SHELL_SH
    s_funcs_def++;
#endif
    s_status = 0;
}

static __attribute__((noinline)) int ctrl_funcdef(stmts_t *S, int i, int run, int nl, int braced)
{
    const char *name = S->v[i++];
    if (!braced) {
        if (i < S->n && shell_kw(S->v[i], "{")) i++;
        else { sh_outln("shell: syntax error"); s_status = 2; return i; }
    }
    int end = find_block_end(S, i);
    if (run) func_define(name, nl, S, i, end);
    return end < S->n ? end + 1 : end;
}

static int ctrl_exec(stmts_t *S, int i, int run)
{
    char *s = S->v[i];
    const char *r;
    int nl;

    /* Not before the first statement of a text: a pasted line that is one builtin costs no look,
     * which would drop what the terminal's queue has no room for. */
    if (s_sigint || (run && i > 0 && sh_interrupted())) run = 0;

    if ((r = shell_kw(s, "if"))) {
        int cond = 0;
        if (run) { run_stmt_str(r); cond = (s_status == 0); }
        i++;
        i = eat_kw(S, i, "then");
        i = ctrl_seq_until(S, i, run && cond);
        int taken = cond;
        while (i < S->n && (r = shell_kw(S->v[i], "elif"))) {
            int c2 = 0;
            if (run && !taken) { run_stmt_str(r); c2 = (s_status == 0); }
            i++;
            i = eat_kw(S, i, "then");
            i = ctrl_seq_until(S, i, run && !taken && c2);
            if (c2) taken = 1;
        }
        int els = eat_kw(S, i, "else");
        if (els != i) i = ctrl_seq_until(S, els, run && !taken);
        i = eat_kw(S, i, "fi");
        return i;
    }

    if ((r = shell_kw(s, "for"))) {
        char var[SH_VARNAME]; int vi = 0;
        const char *p = r;
        while (is_name_char(*p) && vi < SH_VARNAME - 1) var[vi++] = *p++;
        var[vi] = '\0';
        while (*p == ' ' || *p == '\t') p++;
        const char *words = shell_kw(p, "in");
        i++;
        i = eat_kw(S, i, "do");
        int body = i, end = find_block_end(S, i);
        if (run && var[0] && words) ctrl_for(S, var, words, body, end);
        i = end;
        i = eat_kw(S, i, "done");
        return i;
    }

    if ((r = shell_kw(s, "while"))) {
        i++;
        i = eat_kw(S, i, "do");
        int body = i, end = find_block_end(S, i), guard = 0;
        while (run) {
            run_stmt_str(r);
            if (s_status != 0) break;
            ctrl_run_range(S, body, end, 1);
            if (loop_stops()) break;
            if (++guard > 100000) break;          /* runaway guard */
        }
        i = end;
        i = eat_kw(S, i, "done");
        return i;
    }

    if (shell_kw(s, "case")) return ctrl_case(S, i, run);

    const char *rest;
    if (shell_funcdef(s, NULL, &nl, &rest)) return ctrl_funcdef(S, i, run, nl, *rest == '{');

    if (run) run_stmt_str(s);
    return i + 1;
}

/* One statement `frag` of the scan: ends it where an inline body starts (`then`,
 * `do`, `else`, `{`) and returns that body, or NULL. A `case WORD in` header ends
 * after `in` and the item after it starts. */
static char *split_frag(char *frag, int *item)
{
    int nl, wl;
    const char *rest;
    char *body = NULL;
    int k = shell_word_kind(frag, NULL, &wl);

    if (*item) {
        *item = 0;
        if (k == 'C') return NULL;
        char *rp = (char *)shell_close_paren(frag, NULL);
        if (!rp) return NULL;
        *rp = '\0';
        body = rp + 1;
    } else if (k == 'c') {
        const char *q = shell_case_in(frag, NULL);
        if (!q) return NULL;
        *item = 1;
        body = (char *)q;
        if (*body) *body++ = '\0';
    } else {
        int klen = k == 't' || k == '{' ? wl : 0;
        if (!klen && shell_funcdef(frag, NULL, &nl, &rest) && *rest == '{') klen = (int)(rest + 1 - frag);
        if (klen && frag[klen]) {
            body = frag + klen;
            while (shell_blank(*body)) body++;
            frag[klen] = '\0';
        }
    }
    if (body) while (shell_blank(*body)) body++;
    return body && *body ? body : NULL;
}

/* Split `buf` into ;/newline statements (quote-aware, comments skipped, inline
 * then/do/else/{ bodies and case items split off) and run them through the
 * control-flow engine. */
static void run_script(char *buf)
{
#ifdef SHELL_OLD
    char **stmts = malloc((SHELL_STMTS_MAX + 2) * sizeof(char *));
#else
    size_t cap = strlen(buf) / 2 + 3;        /* a statement takes a character and a separator at least */
    if (cap > SHELL_STMTS_MAX + 2) cap = SHELL_STMTS_MAX + 2;
    char **stmts = malloc(cap * sizeof(char *));
#endif
    if (!stmts) { sh_outln("shell: out of memory"); s_status = 1; return; }
    int n = 0, item = 0, f;
    const char *rp = buf, *st, *en;
    while (n < SHELL_STMTS_MAX - 2 && (f = shell_stmt_next(&rp, &st, &en)) != 0) {
        if (f & SHELL_ST_STMT) {
            *(char *)en = '\0';
            for (char *frag = (char *)st; frag && n < SHELL_STMTS_MAX; ) {
                char *next = split_frag(frag, &item);
                stmts[n++] = frag;
                frag = next;
            }
        }
        if (f & SHELL_ST_DSEMI) { stmts[n++] = k_dsemi; item = 1; }
    }
    stmts_t S = { stmts, n };
    int i = 0;
    while (i < S.n) i = ctrl_exec(&S, i, s_loop_ctl < LOOP_RETURN);
    free(stmts);
    if (s_loop_ctl != LOOP_EXIT) s_loop_ctl = LOOP_NONE;   /* a stray break/continue/return stays inside */
}
#endif

#ifdef SHELL_FULL
#ifdef SHELL_SH
static void exec_line(char *line)
{
    s_sigint = 0;
    if (shell_join_lines(line) < 0) { sh_outln("shell: line too long"); s_status = 2; return; }
    run_script(line);
    jobs_show(0);
}
#endif

/* source / . — run a script file through the interpreter. */

#define SOURCE_CHUNK 192

/* The script in a malloc'd, NUL-terminated buffer that lives only while it runs
 * (the caller frees it), or NULL. read() validates its destination against the
 * app's bounds and the shell's malloc heap can fall outside them (EFAULT,
 * silently truncating to 0), so the bytes arrive through a small stack chunk
 * that is gone before the script runs. A longer script is truncated (`over`). */
#ifdef SHELL_OLD
#  define RS_PARAM
#  define RS_ARG(c)
#  define RS_CAP SOURCE_MAX
#else
#  define RS_PARAM , int cap
#  define RS_ARG(c) , (int)(c)
#  define RS_CAP cap
#endif
static __attribute__((noinline)) char *read_script(int fd, int *over RS_PARAM)
{
    char *buf = malloc((size_t)(RS_CAP));
    if (!buf) return NULL;
    char chunk[SOURCE_CHUNK];
    int  tot = 0, k;
    *over = 0;
    for (;;) {
        int want = RS_CAP - 1 - tot;
        if (want <= 0) { *over = read(fd, chunk, 1) > 0; break; }
        if (want > (int)sizeof(chunk)) want = (int)sizeof(chunk);
        k = (int)read(fd, chunk, (size_t)want);
        if (k <= 0) break;
        memcpy(buf + tot, chunk, (size_t)k);
        tot += k;
    }
    buf[tot] = '\0';
    return buf;
}

/* The file of a script, read in a frame of its own: its path buffer is gone
 * before the script runs. `named` is a script run by NAME.sh (looked up in $PATH
 * like an app, too long a file refused); otherwise `source`'s FILE
 * (a long one truncated, `*over`). NULL, message printed, with the status the
 * command ends in `*rc`. */
static __attribute__((noinline)) char *script_load(int named, const char *arg, int *over, int *rc)
{
    char path[CWD_MAX];
    shell_script_find_t f = SHELL_SCRIPT_PATH;
    if (named) f = shell_script_resolve(arg, var_get("PATH"), path, sizeof(path), run_path_exists, NULL);
    if (f == SHELL_SCRIPT_PATH) resolve_path(arg, path, sizeof(path));
    int denied = 0;
#ifdef SHELL_SH
    denied = f != SHELL_SCRIPT_MISSING && SH_OPEN_REFUSED(path, O_RDONLY);
#endif
    int fd  = f == SHELL_SCRIPT_MISSING || denied ? -1 : open(path, O_RDONLY);
    int err = fd >= 0 ? 0 : f == SHELL_SCRIPT_MISSING ? ENOENT : denied ? EACCES : errno;
    char *buf = fd >= 0 ? read_script(fd, over RS_ARG(TEXT_CAP(path))) : NULL;
    if (fd >= 0) close(fd);
    *rc = 1;
    if (buf && !(named && *over)) return buf;
    if (!named && err) say_name_p("source: ", arg, strerror(err));
    else if (err == ENOENT) { say_name(arg, "command not found"); *rc = SHELL_EXIT_NOTFOUND; }
    else if (err) { say_name(arg, strerror(err)); *rc = SHELL_EXIT_NOEXEC; }
    else if (buf) { say_name(arg, "script too long (max 3071 bytes)"); *rc = SHELL_EXIT_NOEXEC; }
    else sh_outln("shell: out of memory");
    free(buf);
    return NULL;
}

/* Joins and checks the text of a script before any of it runs: 0 when whole,
 * else the refusal is printed and the status (2) comes back. */
static __attribute__((noinline)) int script_check(const char *name, char *buf)
{
    if (shell_join_lines(buf) < 0) { sh_outln("shell: line too long"); return 2; }
    const char *missing = NULL;
    shell_input_t st = shell_input_check(buf, &missing);
    if (st == SHELL_INPUT_COMPLETE) return 0;
    sh_outf("%.100s: syntax error%s%s", name,
             missing ? ": missing " : "", missing ? missing : "");
    return 2;
}

/* Runs a loaded, checked script one level down; `script` is set for a script
 * run by name, which is a subshell: what it sets, defines or changes the directory
 * to is gone when it ends. The status it ends with. */
static __attribute__((noinline)) int script_run(char *buf, int script)
{
#ifdef SHELL_SH
    sh_frame_t *sub = script ? sub_push() : NULL;
    if (script && !sub) { sh_outln("shell: out of memory"); return 1; }
#endif
    int outer = s_func_out;
    s_func_out = s_emit_fd;
    s_source_depth++;
    s_nest_depth++;
    s_script_lvl += script;
    run_script(buf);
    s_script_lvl -= script;
    s_nest_depth--;
    s_source_depth--;
    s_func_out = outer;
#ifdef SHELL_OLD
    if (script) {
        if (s_loop_ctl == LOOP_EXIT) s_loop_ctl = LOOP_NONE;
        for (sh_func_t *f = s_funcs, *nx; f; f = nx) {
            nx = f->next;
            if (f->by_script) func_unlink(f);
        }
    }
#else
    if (script && s_loop_ctl == LOOP_EXIT) s_loop_ctl = LOOP_NONE;
#endif
#ifdef SHELL_SH
    if (sub) sub_pop(sub);
#elif !defined(SHELL_OLD)
    if (script)
        for (sh_func_t *f = s_funcs, *nx; f; f = nx) {
            nx = f->next;
            if (f->by_script) func_unlink(f);
        }
#endif
    return s_status;
}

/* `source FILE [ARGS]` (named 0) and `NAME.sh [ARGS]` (named 1): the file read,
 * checked whole, then run one level down with $1.. its arguments. A script run by
 * name also ends at `exit`; only `source` leaves its variables and directory behind. */
static __attribute__((noinline)) int script_exec(int named, int argc, char **argv)
{
    int skip = !named;
    if (argc < 1 + skip) { sh_outln("usage: source FILE [ARGS]"); return 1; }
    if (!shell_nest_ok(s_source_depth, SHELL_NEST_SOURCE_MAX) ||
        !shell_nest_ok(s_nest_depth, SHELL_NEST_DEPTH_MAX)) {
        sh_outln(MSG_TOO_DEEP);
        return 1;
    }
    int   over = 0, rc = 1;
    char *buf = script_load(named, argv[skip], &over, &rc);
    if (!buf) return rc;
    if (over) sh_outln("source: script truncated (max 3071 bytes)");
    int framed = named || argc > 2;
    if (framed && frame_push(0, argc - 1 - skip, argv + 1 + skip) != 0) { free(buf); return 1; }
    rc = script_check(argv[skip], buf);
    if (!rc) rc = script_run(buf, named);
    if (framed) frame_pop();
    free(buf);
    return rc;
}

static int cmd_source(int argc, char **argv) { return script_exec(0, argc, argv); }

static int run_script_file(int argc, char **argv) { return script_exec(1, argc, argv); }

#ifdef SHELL_SH
/* ----- how `sh` starts and ends ------------------------------------------- */

static char s_state_out[32];   /* where a line typed at a shell leaves its state, else empty */

/* The text is over: its jobs are waited for, a typed line's state is saved for
 * the shell that sent it, and `sh` ends with `code`. */
static void sh_finish(int code)
{
    jobs_finish();
    if (s_prompt_mode && s_funcs_def && !s_cmds_run)
        sh_outln("sh: functions last for one line; put them in a script");
    if (s_state_out[0]) {
        int rc = state_write(s_state_out, NULL);
        if (rc) {
            sh_outf("sh: cannot save the state (%s)", strerror(-rc));
        }
    }
    duneos_exit(code);
}

/* `sh FILE [ARGS]`, `sh -c TEXT`, and `sh -p IN OUT` (a line typed at a resident
 * shell: IN holds its state and text, OUT is where the state goes back). */
static int sh_main(int argc, char **argv)
{
    shell_env_init();
    if (argc < 2 || argv[1][0] == '-') {
        int line = argc == 4 && strcmp(argv[1], "-p") == 0;
        int cmd  = argc >= 3 && strcmp(argv[1], "-c") == 0;
        if (!line && !cmd) { sh_outln("usage: sh FILE [ARGS] | sh -c TEXT"); return 2; }
        if (line && !(state_name_ok(argv[2], "/tmp/.sh_in.") && state_name_ok(argv[3], "/tmp/.sh_out."))) {
            sh_outln("sh: -p takes the files of the shell's hand-off");
            return 2;
        }
        size_t cap = cmd ? strlen(argv[2]) + 1 : TEXT_CAP(argv[2]);
        char *text = malloc(cap);
        if (!text) { sh_outln("sh: out of memory"); return 1; }
        text[0] = '\0';
        if (cmd) sh_strlcpy(text, argv[2], cap);
        else {
            int rc = state_read(argv[2], text, (int)cap);
            unlink(argv[2]);
            if (rc) {
                sh_outf("sh: cannot read the line (%s)", strerror(-rc));
                free(text);
                return SHELL_EXIT_NOEXEC;
            }
            sh_strlcpy(s_state_out, argv[3], sizeof(s_state_out));
            s_prompt_mode = 1;
        }
        exec_line(text);
        free(text);
    } else {
        s_status = script_exec(1, argc - 1, argv + 1);
    }
    sh_finish(s_status);
    return s_status;
}
#endif
#endif /* SHELL_FULL */

#ifndef SHELL_SH
/* A line `sh` does not take: the interpreter in the shell where there is one, else
 * its statements one after the other. */
static void line_run(char *line)
{
#ifndef SHELL_OLD
    if (shell_needs_sh(line)) { handoff(line); return; }
#endif
    if (shell_join_lines(line) < 0) { sh_outln("shell: line too long"); s_status = 2; return; }
#ifdef SHELL_FULL
    run_script(line);
#else
    const char *rp = line, *st, *en;
    int f;
    while ((f = shell_stmt_next(&rp, &st, &en)) != 0) {
        if (!(f & SHELL_ST_STMT)) continue;
        if (en - st > SHELL_STMT_MAX) { sh_outln("shell: line too long"); s_status = 2; return; }
        *(char *)en = '\0';
        run_andor((char *)st);
        if (*rp && sh_interrupted()) break;
    }
#endif
}

/* Whatever the Ctrl-C cut (a built-in, a `case`, the stages after the last one) ends in 130. */
static void exec_line(char *line)
{
    s_sigint = 0;
    line_run(line);
    if (s_sigint) s_status = DUNEOS_CHILD_EXIT_INTR;
}

/* The operator pressed Enter on `line`: run it, or keep it as one more line of
 * the block still open (`*blk`, NULL when none: it exists only while a block is
 * pending). Every shell's line reader goes through here. */
static void shell_feed(char **blk, int *blen, char *line)
{
    if (!*blk) {
        if (shell_input_check(line, NULL) != SHELL_INPUT_MORE) { exec_line(line); return; }
        *blk = malloc(SOURCE_MAX);
        if (!*blk) { sh_outln("shell: out of memory"); s_status = 2; return; }
        *blen = 0;
    }
    *blen = shell_block_add(*blk, *blen, SOURCE_MAX, line);
    if (*blen < 0) { sh_outln("shell: block too long"); s_status = 2; }
    else if (shell_input_check(*blk, NULL) == SHELL_INPUT_MORE) return;
    else exec_line(*blk);
    free(*blk);
    *blk = NULL;
}
#endif
