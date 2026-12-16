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

#include "shell_fd_guard.c"
#include "shell_redir_policy.h"
#include "shell_run_path.h"
#include "shell_bg.h"
#include "shell_wait.h"
#include "shell_exec_args.h"
#include "duneos/tmpfs_store.h"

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

extern void duneos_exit(int code);
extern int  usleep(unsigned int useconds);

typedef void (*duneos_shell_sink_fn)(const char *data, int len, void *ctx);

extern int  duneos_loader_load(const char *path, duneos_app_t **out);
extern void duneos_loader_unload(duneos_app_t *app);
extern int  duneos_supervisor_launch(const char *path);
extern int  duneos_supervisor_list_slots(void *out, int count);
extern const duneos_app_manifest_t *duneos_loader_get_manifest(const duneos_app_t *app);

/* Every command is a foreground child in its own task (ADR 059). */
extern int  duneos_child_spawn_piped(const char *path, int *pid, int upstream, int pipe_out);
extern int  duneos_child_wait(int pid, int *code, duneos_shell_sink_fn sink, void *ctx,
                              uint32_t timeout_ms);
extern int  duneos_child_stop(int pid);

#define CHILD_POLL_MS 100   /* the wait's bound: the console is watched between */

/* ----- configuration ----------------------------------------------------- */

#define CWD_MAX       256
#define BIN_DIR       "/sd/bin"
#define FLASH_BIN_DIR "/bin"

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
 * (`stop` read `services`' argc 1 and printed its usage). Better none. */
static void args_io_remove(void *ctx)
{
    (void)ctx;
    if (s_args_fd >= 0) { close(s_args_fd); s_args_fd = -1; }
    unlink(EXEC_ARGS_PATH);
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

static void sh_emitln(const char *s)
{
    if (s_emit_fd >= 0) {
        if (s_sink_failed) return;
        size_t n = strlen(s);
        if (write(s_emit_fd, s, n) != (ssize_t)n || write(s_emit_fd, "\n", 1) != 1)
            s_sink_failed = 1;
    }
    else sh_outln(s);
}

/* ----- built-in commands ------------------------------------------------- */

static int cmd_cd(int argc, char **argv)
{
    if (argc < 2) { sh_strlcpy(s_cwd, "/", CWD_MAX); return 0; }
    char path[CWD_MAX];
    resolve_path(argv[1], path, sizeof(path));
    if (strcmp(path, "/") != 0) {
        struct stat st;
        if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
            char msg[CWD_MAX + 32];
            snprintf(msg, sizeof(msg), "cd: %s: not a directory", path);
            sh_outln(msg);
            return 1;
        }
    }
    sh_strlcpy(s_cwd, path, CWD_MAX);
    return 0;
}

static void cmd_echo(int argc, char **argv)
{
    char buf[512];
    int  pos = 0;
    for (int i = 1; i < argc && pos < (int)sizeof(buf) - 1; i++) {
        if (i > 1 && pos < (int)sizeof(buf) - 1) buf[pos++] = ' ';
        int rem  = sizeof(buf) - pos - 1;
        int slen = strlen(argv[i]);
        if (slen > rem) slen = rem;
        memcpy(buf + pos, argv[i], slen);
        pos += slen;
    }
    buf[pos] = '\0';
    sh_emitln(buf);
}

static int run_path_exists(void *ctx, const char *path)
{
    (void)ctx;
    struct stat st;
    return stat(path, &st) == 0;
}

static int cmd_run(int argc, char **argv);

static void cmd_help(void)
{
    sh_emitln("Built-in commands:");
    sh_emitln("  cd [path]     change directory");
    sh_emitln("  pwd           print working directory");
    sh_emitln("  echo <text>   print text");
    sh_emitln("  run <app> [args]     run a .dap: a bare name is searched in /bin, /sd/bin, /sd/apps");
    sh_emitln("  run -b <app> [args]  start it in the background (stop <name> ends it)");
    sh_emitln("  <cmd> [args] &       same as run -b <cmd> [args]");
    sh_emitln("  test / [ ]    evaluate a condition (sets $?)");
    sh_emitln("  set           list shell variables");
    sh_emitln("  exit          exit the shell");
    sh_emitln("  help          this message");
    sh_emitln("Scripting:  NAME=value   $NAME ${NAME} $?   '...' \"...\"");
    sh_emitln("            $(cmd) subst   $((expr)) math   ; && ||");
    sh_emitln("            if C; then ..; [elif C; then ..;] [else ..;] fi");
    sh_emitln("            for V in W..; do ..; done   while C; do ..; done");
    sh_emitln("            break  continue  source FILE");
    sh_emitln("Pipes/redir: cmd1 | cmd2   cmd > file   cmd >> file   cmd < file");
    sh_emitln("Globs:      *  ?  [..]   (expanded against the filesystem)");
    sh_emitln("External (/bin/ or /sd/bin/):");
    sh_emitln("  ls cat cp head tail touch wc du df grep sed find");
    sh_emitln("  mkdir(-p) rm(-rf) mv  free klog gpio battery");
    sh_emitln("  services restart reboot input ping");
}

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

/* Where the bin `cmd` lives: 1 and its path, or 0. */
static int bin_path(const char *cmd, char *path, size_t n)
{
    struct stat st;
    snprintf(path, n, "%s/%s.dap", FLASH_BIN_DIR, cmd);
    if (stat(path, &st) == 0) return 1;
    snprintf(path, n, "%s/%s.dap", BIN_DIR, cmd);
    return stat(path, &st) == 0;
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

/* Run an external bin, streaming its stdout to `sink`. Returns the app's exit
 * code, or -1 if no such command (caller prints "not found"). */
static int try_run_bin(const char *cmd, int argc, char **argv,
                       duneos_shell_sink_fn sink, void *ctx)
{
    char path[CWD_MAX];
    if (!bin_path(cmd, path, sizeof(path))) return -1;
    return run_app_path(cmd, path, argc, argv, sink, ctx);
}

static int run_app_path(const char *cmd, const char *path, int argc, char **argv,
                        duneos_shell_sink_fn sink, void *ctx)
{
    int refused = pass_exec_args(cmd, argc, argv);
    if (refused) return refused;

    int pid = 0;
    int up  = s_stream ? s_stream->up : 0;
    if (s_stream) s_stream->up = 0;
    int rc  = duneos_child_spawn_piped(path, &pid, up, 0);
    if (rc != 0) {
        char m[CWD_MAX + 48];
        snprintf(m, sizeof(m), "%s: cannot start (%s)", cmd, strerror(-rc));
        sh_outln(m);
        return shell_spawn_status(rc);
    }

    /* Bounded waits: each return drains the child's output to the sink and looks
     * for Ctrl-C. The child's code is its own, 130 after the Ctrl-C. */
    int code    = 0;
    int stopped = 0;
    for (;;) {
        rc = duneos_child_wait(pid, &code, sink, ctx, CHILD_POLL_MS);
        if (rc == 0) return code;
        if (rc != -ETIMEDOUT) {
            char m[CWD_MAX + 48];
            snprintf(m, sizeof(m), "%s: wait failed (%s)", cmd, strerror(-rc));
            sh_outln(m);
            return 1;
        }
        if (!stopped && sh_poll_ctrl_c()) {
            sh_outln("^C");
            duneos_child_stop(pid);
            if (s_stream) stream_stop_all(s_stream);
            stopped = 1;
        }
    }
}

/* ----- run / run -b / trailing & ----------------------------------------- */

typedef struct {
    char     name[64];   /* DUNEOS_APP_NAME_MAX */
    _Bool    active;
    int      restart_policy;
    unsigned restart_count;
} shell_slot_t;

#define BG_SLOTS 8   /* small: this runs on the shell's own stack */

static int bg_name_running(const char *name)
{
    shell_slot_t slots[BG_SLOTS];
    int n = duneos_supervisor_list_slots((void *)slots, BG_SLOTS);
    for (int i = 0; i < n && i < BG_SLOTS; i++)
        if (slots[i].active && strcmp(slots[i].name, name) == 0) return 1;
    return 0;
}

static int run_background(const char *path, int argc, char **argv)
{
    char name[64];
    char msg[CWD_MAX + 32];

    duneos_app_t *app = NULL;
    if (duneos_loader_load(path, &app) != 0) {
        snprintf(msg, sizeof(msg), "run: cannot load '%s'", path);
        sh_outln(msg);
        return 1;
    }
    const duneos_app_manifest_t *m = duneos_loader_get_manifest(app);
    sh_strlcpy(name, m ? m->name : "", sizeof(name));
    duneos_loader_unload(app);

    if (name[0] && bg_name_running(name)) {
        snprintf(msg, sizeof(msg), "run: %s already running", name);
        sh_outln(msg);
        return 1;
    }

    int refused = pass_exec_args(argv[0], argc, argv);
    if (refused) return refused;
    if (duneos_supervisor_launch(path) != 0) {
        snprintf(msg, sizeof(msg), "run: cannot launch '%s'", path);
        sh_outln(msg);
        return 1;
    }
    snprintf(msg, sizeof(msg), "[bg] %s", name);
    sh_outln(msg);
    return 0;
}

/* argv[0] is the app as typed, `run` and `-b` already stripped. */
static int run_app(int bg, int argc, char **argv)
{
    char path[CWD_MAX];
    int found = shell_run_resolve(argv[0], path, sizeof(path), run_path_exists, NULL);
    if (found < 0) { sh_outln("run: name too long"); return 1; }
    if (!found && path[0] != '/') {
        char rel[CWD_MAX];
        sh_strlcpy(rel, path, sizeof(rel));
        resolve_path(rel, path, sizeof(path));
    }
    if (bg) return run_background(path, argc, argv);

    if (s_emit_fd >= 0) {
        int fd = s_emit_fd;
        return run_app_path(argv[0], path, argc, argv, file_sink, &fd);
    }
    return run_app_path(argv[0], path, argc, argv, stream_sink, NULL);
}

static int cmd_run(int argc, char **argv)
{
    shell_run_req_t rq = shell_run_parse(argc, argv);
    if (rq.mode == SHELL_RUN_USAGE) {
        sh_outln(argc >= 2 ? "usage: run -b <app> [args]" : "usage: run [-b] <app> [args]");
        return 1;
    }
    return run_app(rq.mode == SHELL_RUN_BG, argc - rq.app, argv + rq.app);
}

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

static char s_comp[COMP_MAX][COMP_NAME];
static char s_comp_isdir[COMP_MAX];
static int  s_comp_n;

static const char *const k_builtins[] = {
    "cd", "pwd", "echo", "run", "test", "set", "exit", "help",
};

static void comp_add(const char *name, int isdir)
{
    if (s_comp_n >= COMP_MAX) return;
    for (int i = 0; i < s_comp_n; i++)
        if (strcmp(s_comp[i], name) == 0) return;   /* dedup (e.g. /bin + /sd/bin) */
    sh_strlcpy(s_comp[s_comp_n], name, COMP_NAME);
    s_comp_isdir[s_comp_n] = (char)isdir;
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

static void comp_scan_bin(const char *dir, const char *pfx, int plen)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        int bl;
        if (!comp_has_dap(e->d_name, &bl)) continue;
        if (bl >= COMP_NAME) bl = COMP_NAME - 1;
        char base[COMP_NAME];
        memcpy(base, e->d_name, bl);
        base[bl] = '\0';
        if (plen == 0 || strncmp(base, pfx, plen) == 0) comp_add(base, 0);
    }
    closedir(d);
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
        if (trail) snprintf(full, sizeof(full), "%s%s",  dir, nm);
        else       snprintf(full, sizeof(full), "%s/%s", dir, nm);
        struct stat st;
        int isdir = (stat(full, &st) == 0 && S_ISDIR(st.st_mode));
        comp_add(nm, isdir);
    }
    closedir(d);
}

/*
 * Gather completions for the trailing token of line[0..len). Fills s_comp[].
 *   *tok_start = index in line where the trailing token begins
 *   *base_off  = offset within that token where the completable prefix starts
 *                (past the last '/', for path arguments)
 * Returns the candidate count.
 */
static int shell_completions(const char *line, int len, int *tok_start, int *base_off)
{
    s_comp_n = 0;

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
        comp_scan_bin(FLASH_BIN_DIR, token, tlen);
        comp_scan_bin(BIN_DIR,       token, tlen);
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
    sh_strlcpy(out, s_comp[0], outsz);
    int l = (int)strlen(out);
    for (int i = 1; i < s_comp_n; i++) {
        int j = 0;
        while (j < l && s_comp[i][j] && s_comp[i][j] == out[j]) j++;
        l = j; out[l] = '\0';
    }
    return l;
}

static const char *shell_comp_name(int i, int *isdir)
{
    if (i < 0 || i >= s_comp_n) return NULL;
    if (isdir) *isdir = s_comp_isdir[i];
    return s_comp[i];
}

/* ----- shell variables + expansion (scripting, ADR 037) ------------------ */
/* The shell is a spawned daemon (own data pool), so static state is fine here —
 * unlike a bin. Scope: variables, $VAR/${VAR}/$? expansion, '/" quoting,
 * and ; && || sequencing. Control flow (if/while/for) is the next step. */

#define SH_MAXVARS 12
#define SH_VARNAME 24
#define SH_VARVAL  192

static struct { char name[SH_VARNAME]; char val[SH_VARVAL]; } s_vars[SH_MAXVARS];
static int s_nvars;
static int s_status;       /* $? — exit status of the last command */

enum { LOOP_NONE, LOOP_BREAK, LOOP_CONTINUE };
static int s_loop_ctl = LOOP_NONE;   /* set by break/continue, consumed by the loop */

static int is_name_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static const char *var_get(const char *name)
{
    for (int i = 0; i < s_nvars; i++)
        if (strcmp(s_vars[i].name, name) == 0) return s_vars[i].val;
    return "";
}

static void var_set(const char *name, const char *val)
{
    for (int i = 0; i < s_nvars; i++)
        if (strcmp(s_vars[i].name, name) == 0) { sh_strlcpy(s_vars[i].val, val, SH_VARVAL); return; }
    if (s_nvars >= SH_MAXVARS) return;
    sh_strlcpy(s_vars[s_nvars].name, name, SH_VARNAME);
    sh_strlcpy(s_vars[s_nvars].val,  val,  SH_VARVAL);
    s_nvars++;
}

/* Run a command and capture its stdout into `out` (for $(...) substitution).
 * Re-enters the command machinery, so it's deep — the loader's stack guard
 * turns "too deep" into a graceful refusal, not a crash. */
static void run_andor(char *seg);          /* defined later (same TU) */

/* $(...) re-enters run_pipeline; per-depth scratch names keep a nested
 * substitution from unlinking the enclosing pipeline's files mid-flight. */
static int s_capture_depth = 0;

static void cmd_capture(const char *cmd, char *out, int osz)
{
    out[0] = '\0';
    if (!shell_nest_ok(s_capture_depth, SHELL_NEST_CAPTURE_MAX)) {
        sh_outln("$(...): nested too deep");
        s_status = 1;
        return;
    }
    char sub[32];
    snprintf(sub, sizeof(sub), "/tmp/.cmdsub%d", s_capture_depth);
    char line[280];
    snprintf(line, sizeof(line), "%s > %s", cmd, sub);
    s_capture_depth++;
    run_andor(line);
    s_capture_depth--;
    int fd = open(sub, O_RDONLY);
    if (fd < 0) return;
    int n = (int)read(fd, out, osz - 1);
    close(fd);
    unlink(sub);
    if (n < 0) n = 0;
    out[n] = '\0';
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
    if (*s_arith == '$') s_arith++;                       /* allow $var inside */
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

/* Append the $-expansion at `p` (points at '$') into out[*o]. Returns new p. */
static const char *expand_dollar(const char *p, char *out, int *o, int osz)
{
    p++;                                    /* skip '$' */
    if (*p == '(') {
        if (p[1] == '(') {                  /* $((expr)) — arithmetic */
            p += 2;
            const char *e = p; int d = 0;
            while (*p) { if (*p == '(') d++; else if (*p == ')') { if (d == 0) break; d--; } p++; }
            char expr[160]; int el = (int)(p - e); if (el > 159) el = 159;
            memcpy(expr, e, el); expr[el] = '\0';
            if (*p == ')') p++;
            if (*p == ')') p++;
            char b[24]; int bn = snprintf(b, sizeof(b), "%ld", eval_arith(expr));
            for (int i = 0; i < bn && *o < osz - 1; i++) out[(*o)++] = b[i];
            return p;
        }
        p++;                                /* $(cmd) — command substitution */
        const char *e = p; int d = 1;
        while (*p) { if (*p == '(') d++; else if (*p == ')') { if (--d == 0) break; } p++; }
        char cmd[256]; int cl = (int)(p - e); if (cl > 255) cl = 255;
        memcpy(cmd, e, cl); cmd[cl] = '\0';
        if (*p == ')') p++;
        char cap[256];
        cmd_capture(cmd, cap, sizeof(cap));
        for (const char *c = cap; *c && *o < osz - 1; c++) out[(*o)++] = (*c == '\n') ? ' ' : *c;
        return p;
    }
    if (*p == '?') {
        p++;
        char b[12];
        int n = snprintf(b, sizeof(b), "%d", s_status);
        for (int i = 0; i < n && *o < osz - 1; i++) out[(*o)++] = b[i];
        return p;
    }
    int braced = (*p == '{');
    if (braced) p++;
    char name[SH_VARNAME];
    int  n = 0;
    while (is_name_char(*p) && n < SH_VARNAME - 1) name[n++] = *p++;
    name[n] = '\0';
    if (braced && *p == '}') p++;
    const char *v = var_get(name);
    while (*v && *o < osz - 1) out[(*o)++] = *v++;
    return p;
}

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
    while ((e = readdir(d)) != NULL && count < maxv) {
        if (e->d_name[0] == '.' && base[0] != '.') continue;   /* glob skips dotfiles */
        if (!duneos_globmatch(base, e->d_name)) continue;
        char *start = &out[o];
        int n = snprintf(&out[o], outsz - o, "%s%s", prefix, e->d_name);
        if (n < 0 || o + n + 1 > outsz) break;
        o += n + 1;
        argv[count++] = start;
    }
    closedir(d);
    *written = o;
    return count;
}

/* Expand quotes + $vars + globs while splitting `in` into argv (tokens written
 * to `scratch`). '...' is literal; "..." expands but doesn't split; an unquoted
 * token with * ? [ is matched against the filesystem. Returns argc. */
static int expand_tokenize(const char *in, char *scratch, int ssz, char **argv, int maxargv)
{
    int argc = 0, o = 0;
    const char *p = in;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || argc >= maxargv) break;
        int tok_start = o;
        int has_glob = 0;
        while (*p && *p != ' ' && *p != '\t') {
            char c = *p;
            if (c == '\'') {
                p++;
                while (*p && *p != '\'') { if (o < ssz - 1) scratch[o++] = *p; p++; }
                if (*p == '\'') p++;
            } else if (c == '"') {
                p++;
                while (*p && *p != '"') {
                    if (*p == '$') p = expand_dollar(p, scratch, &o, ssz);
                    else { if (o < ssz - 1) scratch[o++] = *p; p++; }
                }
                if (*p == '"') p++;
            } else if (c == '$') {
                p = expand_dollar(p, scratch, &o, ssz);
            } else if (c == '\\' && p[1]) {
                if (o < ssz - 1) scratch[o++] = p[1];
                p += 2;
            } else {
                if (c == '*' || c == '?' || c == '[') has_glob = 1;
                if (o < ssz - 1) scratch[o++] = c;
                p++;
            }
        }
        if (o < ssz) scratch[o++] = '\0';

        char *tok = &scratch[tok_start];
        if (has_glob && argc < maxargv) {
            int written = 0;
            int n = glob_expand(tok, &scratch[o], ssz - o, &argv[argc], maxargv - argc, &written);
            if (n > 0) { argc += n; o += written; }
            else argv[argc++] = tok;       /* no match → literal (nullglob off) */
        } else {
            argv[argc++] = tok;
        }
    }
    return argc;
}

/* Expand the RHS of an assignment into a single value (no word splitting). */
static void expand_value(const char *p, char *out, int osz)
{
    int o = 0;
    while (*p) {
        char c = *p;
        if (c == '\'') {
            p++;
            while (*p && *p != '\'') { if (o < osz - 1) out[o++] = *p; p++; }
            if (*p == '\'') p++;
        } else if (c == '"') {
            p++;
            while (*p && *p != '"') {
                if (*p == '$') p = expand_dollar(p, out, &o, osz);
                else { if (o < osz - 1) out[o++] = *p; p++; }
            }
            if (*p == '"') p++;
        } else if (c == '$') {
            p = expand_dollar(p, out, &o, osz);
        } else if (c == '\\' && p[1]) {
            if (o < osz - 1) out[o++] = p[1];
            p += 2;
        } else {
            if (o < osz - 1) out[o++] = c;
            p++;
        }
    }
    out[o] = '\0';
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

static int cmd_test(int argc, char **argv)
{
    int n = argc;
    if (strcmp(argv[0], "[") == 0) {
        if (n < 2 || strcmp(argv[n - 1], "]") != 0) return 2;   /* missing ] */
        n--;
    }
    int   c = n - 1;          /* operand count */
    char **a = argv + 1;
    if (c == 0) return 1;
    if (c == 1) return a[0][0] ? 0 : 1;
    if (c == 2) {
        if (strcmp(a[0], "-z") == 0) return a[1][0] ? 1 : 0;
        if (strcmp(a[0], "-n") == 0) return a[1][0] ? 0 : 1;
        if (strcmp(a[0], "-e") == 0 || strcmp(a[0], "-f") == 0 || strcmp(a[0], "-d") == 0) {
            char path[CWD_MAX];
            resolve_path(a[1], path, sizeof(path));
            struct stat st;
            if (stat(path, &st) != 0) return 1;
            if (a[0][1] == 'f') return S_ISREG(st.st_mode) ? 0 : 1;
            if (a[0][1] == 'd') return S_ISDIR(st.st_mode) ? 0 : 1;
            return 0;   /* -e */
        }
        return 1;
    }
    if (c == 3) {
        const char *op = a[1];
        if (strcmp(op, "=")  == 0) return strcmp(a[0], a[2]) == 0 ? 0 : 1;
        if (strcmp(op, "!=") == 0) return strcmp(a[0], a[2]) != 0 ? 0 : 1;
        int x = atoi(a[0]), y = atoi(a[2]);
        if (strcmp(op, "-eq") == 0) return x == y ? 0 : 1;
        if (strcmp(op, "-ne") == 0) return x != y ? 0 : 1;
        if (strcmp(op, "-lt") == 0) return x <  y ? 0 : 1;
        if (strcmp(op, "-le") == 0) return x <= y ? 0 : 1;
        if (strcmp(op, "-gt") == 0) return x >  y ? 0 : 1;
        if (strcmp(op, "-ge") == 0) return x >= y ? 0 : 1;
        return 1;
    }
    return 1;
}

/* ----- command dispatch + sequencing ------------------------------------- */

static int cmd_source(int argc, char **argv);   /* defined after run_script */

static int is_builtin(const char *cmd)
{
    static const char *const b[] = { "cd", "pwd", "echo", "run", "exit", "help",
                                     "test", "[", "set", "source", ".", "break", "continue" };
    for (unsigned i = 0; i < sizeof(b) / sizeof(b[0]); i++)
        if (strcmp(cmd, b[i]) == 0) return 1;
    return 0;
}

/* Builtins only — output goes through sh_emit (redirectable). */
static int dispatch(int argc, char **argv)
{
    const char *cmd = argv[0];
    if      (strcmp(cmd, "cd")   == 0) return cmd_cd(argc, argv);
    else if (strcmp(cmd, "pwd")  == 0) { sh_emitln(s_cwd); return 0; }
    else if (strcmp(cmd, "echo") == 0) { cmd_echo(argc, argv); return 0; }
    else if (strcmp(cmd, "run")  == 0) return cmd_run(argc, argv);
    else if (strcmp(cmd, "exit") == 0) { shell_close_console(); duneos_exit(0); }
    else if (strcmp(cmd, "help") == 0) { cmd_help(); return 0; }
    else if (strcmp(cmd, "source") == 0 || strcmp(cmd, ".") == 0) return cmd_source(argc, argv);
    else if (strcmp(cmd, "break")    == 0) { s_loop_ctl = LOOP_BREAK;    return 0; }
    else if (strcmp(cmd, "continue") == 0) { s_loop_ctl = LOOP_CONTINUE; return 0; }
    else if (strcmp(cmd, "test") == 0 || strcmp(cmd, "[") == 0) return cmd_test(argc, argv);
    else if (strcmp(cmd, "set")  == 0) {
        for (int i = 0; i < s_nvars; i++) {
            char b[SH_VARNAME + SH_VARVAL + 2];
            snprintf(b, sizeof(b), "%s=%s", s_vars[i].name, s_vars[i].val);
            sh_emitln(b);
        }
        return 0;
    }
    return 0;
}

/* ----- pipelines & redirection (ADR 034, Model A — serialized via tmpfs) --- */

/* Strip <, >, >> and their filenames out of `in`, leaving the command in
 * `cmd_out`; record the in/out filenames + append flag. Redir filenames are not
 * variable-expanded in this pass (literal). */
static void parse_redirs(const char *in, char *cmd_out, int cmdsz,
                         char *infile, char *outfile, int *append)
{
    int co = 0;
    infile[0] = outfile[0] = '\0';
    *append = 0;
    const char *p = in;
    while (*p) {
        if (*p == '\'' || *p == '"') {
            char q = *p;
            if (co < cmdsz - 1) cmd_out[co++] = *p;
            p++;
            while (*p && *p != q) { if (co < cmdsz - 1) cmd_out[co++] = *p; p++; }
            if (*p) { if (co < cmdsz - 1) cmd_out[co++] = *p; p++; }
        } else if (*p == '<' || *p == '>') {
            char which = *p; p++;
            int app = 0;
            if (which == '>' && *p == '>') { app = 1; p++; }
            while (*p == ' ' || *p == '\t') p++;
            char fn[96]; int fo = 0;
            while (*p && *p != ' ' && *p != '\t' && *p != '<' && *p != '>') {
                if (fo < (int)sizeof(fn) - 1) fn[fo++] = *p;
                p++;
            }
            fn[fo] = '\0';
            if (which == '<') sh_strlcpy(infile, fn, 96);
            else { sh_strlcpy(outfile, fn, 96); *append = app; }
        } else {
            if (co < cmdsz - 1) cmd_out[co++] = *p;
            p++;
        }
    }
    cmd_out[co] = '\0';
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
} pipe_ws_t;

static int s_pipe_lvl;

/* Run one pipeline stage. `in_file` (a pipe scratch or `<` target) is appended
 * as the trailing argument for tools that read files; `out_fd` is where stdout
 * goes (>=0 file/scratch, -1 terminal). Returns the command's exit status. */
static int run_stage(char *stage, const char *in_file, int in_redir, int out_fd, char *scratch)
{
    char *argv[24];
    int   argc = expand_tokenize(stage, scratch, PIPE_SCRATCH, argv, 22);
    if (argc == 0) return s_status;
    const char *cmd = argv[0];
    if (in_file && in_file[0]) {
        if (in_redir && !is_builtin(cmd) && argc < 22) argv[argc++] = (char *)SHELL_STDIN_MARK;
        if (argc < 23) argv[argc++] = (char *)in_file;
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
        char msg[64];
        snprintf(msg, sizeof(msg), "%s: command not found", cmd);
        sh_outln(msg);
        return SHELL_EXIT_NOTFOUND;
    }
    return r;
}

/* Above fd 2: see shell_fd_guard.c — fd 1 is the children's stdout, and a
 * target there would be written back into shellpipe by file_sink. */
static int open_target(const char *path, int append)
{
    int fl = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
    return shell_open_above_stdio(path, fl, 0644);
}

extern int ioctl(int fd, unsigned long request, ...);

static void redir_close_fd(void *ctx, int fd) { (void)ctx; close(fd); }
static int  redir_unlink_path(void *ctx, const char *p) { (void)ctx; return unlink(p); }
static void redir_say(void *ctx, const char *line) { (void)ctx; sh_outln(line); }
static int  redir_truncate_fd(void *ctx, int fd, size_t size)
{
    (void)ctx;
    return ioctl(fd, TMPFS_IOC_TRUNCATE, &size);
}

/* A redirection target through expand_value, in place: the temporary is a frame
 * of its own, gone before the stage runs (the shell's stack is the scarce one). */
static __attribute__((noinline)) void expand_in_place(char *s, size_t n)
{
    char x[96];
    expand_value(s, x, sizeof(x));
    sh_strlcpy(s, x, n);
}

/* Is the whole pipeline one the streaming path can run? Decided on the raw text,
 * before any expansion could run a command: every stage names a bin plainly and
 * redirects only where shell_stream_redirs_ok allows. */
static __attribute__((noinline)) int pipeline_streamable(char **stages, int ns)
{
    if (ns < 2 || ns > SHELL_STREAM_MAX) return 0;
    for (int i = 0; i < ns; i++) {
        char cmd[256], rin[96], rout[96], word[48], path[CWD_MAX];
        int  app;
        parse_redirs(stages[i], cmd, sizeof(cmd), rin, rout, &app);
        if (!shell_stream_redirs_ok(i, ns, rin[0] != 0, rout[0] != 0)) return 0;
        if (!shell_plain_word(cmd, word, sizeof(word))) return 0;
        if (is_builtin(word) || !bin_path(word, path, sizeof(path))) return 0;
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
    parse_redirs(stage, ws->cmd, sizeof(ws->cmd), rin, rout, &app);
    expand_in_place(rin, sizeof(rin));

    int argc = expand_tokenize(ws->cmd, ws->scratch, PIPE_SCRATCH, argv, 22);
    if (argc == 0) return -EINVAL;
    const char *in = shell_stream_stage_input(idx, rin);
    if (in && idx == 0 && argc < 22) argv[argc++] = (char *)SHELL_STDIN_MARK;
    if (in && argc < 23) argv[argc++] = (char *)in;
    if (!bin_path(argv[0], path, sizeof(path))) {
        char m[CWD_MAX + 48];
        snprintf(m, sizeof(m), "%s: command not found", argv[0]);
        sh_outln(m);
        return -ENOENT;
    }
    if (pass_exec_args(argv[0], argc, argv)) return -EIO;
    int rc = duneos_child_spawn_piped(path, pid, up, 1);
    if (rc != 0) {
        char m[CWD_MAX + 48];
        snprintf(m, sizeof(m), "%s: cannot start (%s)", argv[0], strerror(-rc));
        sh_outln(m);
    }
    return rc;
}

/* The upstream stages are done once the last one is: wait for each, stopping
 * them first when `stop` (the last stage failed to start). */
static __attribute__((noinline)) void stream_reap(stream_ctx_t *st, int stop)
{
    if (stop) stream_stop_all(st);
    for (int i = 0; i < st->n; i++) {
        for (;;) {
            int code = 0;
            int rc   = duneos_child_wait(st->pids[i], &code, NULL, NULL, CHILD_POLL_MS);
            if (rc != -ETIMEDOUT) break;
            if (!stop && sh_poll_ctrl_c()) {
                sh_outln("^C");
                stream_stop_all(st);
                stop = 1;
            }
        }
    }
}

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
    char *stages[8];
    int   ns = 0;
    char *p = stmt;
    stages[ns++] = p;
    while (*p && ns < 8) {
        if (*p == '\'' || *p == '"') { char q = *p++; while (*p && *p != q) p++; if (*p) p++; continue; }
        if (*p == '|' && p[1] != '|') { *p++ = '\0'; stages[ns++] = p; continue; }
        p++;
    }

    char scratch_a[32], scratch_b[32];
    snprintf(scratch_a, sizeof(scratch_a), "/tmp/.pipe0_%d", s_capture_depth);
    snprintf(scratch_b, sizeof(scratch_b), "/tmp/.pipe1_%d", s_capture_depth);
    char in_file[64] = "";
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
                status = rc == -ENOENT ? SHELL_EXIT_NOTFOUND : SHELL_EXIT_NOEXEC;
                break;
            }
            stream.n++;
        }
        if (status == 0) {
            stream.up = stream.pids[ns - 2];
            sh_strlcpy(in_file, "/dev/shellpipe", sizeof(in_file));
        } else {
            first = ns;   /* nothing left to run: the stages started are stopped below */
        }
    }

    for (int i = first; i < ns; i++) {
        int last = (i == ns - 1);
        char rin[96], rout[96]; int app;
        char *cmd = ws->cmd;
        parse_redirs(stages[i], cmd, sizeof(ws->cmd), rin, rout, &app);
        /* Redirect filenames carry $vars/quotes like any word — expand them. */
        expand_in_place(rin, sizeof(rin));
        expand_in_place(rout, sizeof(rout));

        const char *stdin_file = rin[0] ? rin : (in_file[0] ? in_file : NULL);

        int  out_fd = -1;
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
            if (out_fd < 0) { sh_outln("shell: cannot open redirection target"); status = 1; break; }
        }

        s_sink_failed = 0;
        status = run_stage(cmd, stdin_file, rin[0] != 0, out_fd, ws->scratch);
        int failed = out_fd >= 0 && s_sink_failed;
        if (failed) {
            static const redir_ops_t ops = {
                NULL, redir_close_fd, redir_unlink_path, redir_truncate_fd, redir_say,
            };
            if (status == 0) status = 1;
            redir_write_failed(&ops, out_fd, rout[0] != 0, ws->out_path, app,
                               existed, pre_size, scratch_a, scratch_b);
        } else if (out_fd >= 0) {
            close(out_fd);
        }
        if (!pipeline_continues(failed)) break;

        /* Next stage reads this stage's scratch (only when we piped, not on `>`). */
        if (!last && !rout[0]) sh_strlcpy(in_file, out_name, sizeof(in_file));
        else in_file[0] = '\0';
    }

    stream_reap(&stream, status == SHELL_EXIT_NOEXEC || status == SHELL_EXIT_NOTFOUND);
    s_stream = outer;
    s_pipe_lvl--;
    free(ws);

    unlink(scratch_a);
    unlink(scratch_b);
    s_status = status;
}

/* `<cmd> [args] &` is `run -b <cmd> [args]`. */
static __attribute__((noinline)) int run_bg_stmt(char *stmt)
{
    char  scratch[512];
    char *argv[24];
    int   argc = expand_tokenize(stmt, scratch, sizeof(scratch), argv, 22);
    if (argc == 0) return 1;
    return run_app(1, argc, argv);
}

/* Run one statement (already ;/&&/|| separated): assignment or a pipeline. */
static void run_statement(char *stmt)
{
    while (*stmt == ' ' || *stmt == '\t') stmt++;
    char *end = stmt + strlen(stmt);
    while (end > stmt && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
    if (!*stmt) return;

    char *val;
    if (assign_split(stmt, &val)) {
        char v[SH_VARVAL];
        expand_value(val, v, sizeof(v));
        var_set(stmt, v);
        s_status = 0;
        return;
    }
    size_t cut = 0;
    shell_amp_t amp = shell_amp_scan(stmt, &cut);
    if (amp == SHELL_AMP_REFUSED) {
        sh_outln("shell: '&' must end a simple command (no pipe or redirection)");
        s_status = 1;
        return;
    }
    if (amp == SHELL_AMP_TRAILING) {
        stmt[cut] = '\0';
        s_status = run_bg_stmt(stmt);
        return;
    }
    run_pipeline(stmt);
}

/* Run one "segment" (no ';'/newline): split on top-level && / || and run each
 * statement with short-circuit. */
static void run_andor(char *seg)
{
    char *p = seg;
    int   run = 1;
    while (*p) {
        char *start = p;
        while (*p) {
            if (*p == '\'') { p++; while (*p && *p != '\'') p++; if (*p) p++; continue; }
            if (*p == '"')  { p++; while (*p && *p != '"')  p++; if (*p) p++; continue; }
            if ((p[0] == '&' && p[1] == '&') || (p[0] == '|' && p[1] == '|')) break;
            p++;
        }
        char  sep0 = p[0], sep1 = sep0 ? p[1] : 0;
        char *sepp = p, saved = *sepp;
        *sepp = '\0';
        if (run) run_statement(start);
        *sepp = saved;
        if      (sep0 == '&' && sep1 == '&') { run = (s_status == 0); p = sepp + 2; }
        else if (sep0 == '|' && sep1 == '|') { run = (s_status != 0); p = sepp + 2; }
        else break;
    }
}

/* ----- control flow: if / for / while (ADR 037) -------------------------- */
/* Operates on a list of `;`/newline-separated statements; control keywords lead
 * a statement (then/do/else inline bodies are split off during the scan). */

typedef struct { char **v; int n; } stmts_t;

/* If `s` begins with word `k`, return the rest (past following spaces), else NULL. */
static const char *kw(const char *s, const char *k)
{
    int l = (int)strlen(k);
    if (strncmp(s, k, l) == 0 && (s[l] == '\0' || s[l] == ' ' || s[l] == '\t')) {
        const char *r = s + l;
        while (*r == ' ' || *r == '\t') r++;
        return r;
    }
    return NULL;
}

static int is_term(const char *s)
{
    return kw(s, "fi") || kw(s, "done") || kw(s, "else") || kw(s, "elif") != NULL;
}

/* Run a statement string without mutating it (loop bodies re-run). */
static void run_stmt_str(const char *s)
{
    char tmp[256];
    sh_strlcpy(tmp, s, sizeof(tmp));
    run_andor(tmp);
}

/* Index of the fi/done that closes a block opened just before `start`. */
static int find_block_end(stmts_t *S, int start)
{
    int depth = 1;
    for (int j = start; j < S->n; j++) {
        const char *s = S->v[j];
        if (kw(s, "if") || kw(s, "for") || kw(s, "while")) depth++;
        else if (kw(s, "fi") || kw(s, "done")) { if (--depth == 0) return j; }
    }
    return S->n;
}

static int ctrl_exec(stmts_t *S, int i, int run);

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

/* The `for` loop: its word list lives only as long as the loop does, in a frame
 * of its own, so a statement that is not a `for` does not carry it. */
static __attribute__((noinline)) void ctrl_for(stmts_t *S, const char *var, const char *words,
                                               int body, int end)
{
    char  wbuf[256]; char *wv[32];
    int   wc = expand_tokenize(words, wbuf, sizeof(wbuf), wv, 32);
    for (int w = 0; w < wc; w++) {
        var_set(var, wv[w]);
        ctrl_run_range(S, body, end, 1);
        if (s_loop_ctl == LOOP_BREAK)    { s_loop_ctl = LOOP_NONE; break; }
        if (s_loop_ctl == LOOP_CONTINUE) { s_loop_ctl = LOOP_NONE; }
    }
}

static int ctrl_exec(stmts_t *S, int i, int run)
{
    char *s = S->v[i];
    const char *r;

    if ((r = kw(s, "if"))) {
        int cond = 0;
        if (run) { run_stmt_str(r); cond = (s_status == 0); }
        i++;
        if (i < S->n && kw(S->v[i], "then")) i++;
        i = ctrl_seq_until(S, i, run && cond);
        int taken = cond;
        while (i < S->n && (r = kw(S->v[i], "elif"))) {
            int c2 = 0;
            if (run && !taken) { run_stmt_str(r); c2 = (s_status == 0); }
            i++;
            if (i < S->n && kw(S->v[i], "then")) i++;
            i = ctrl_seq_until(S, i, run && !taken && c2);
            if (c2) taken = 1;
        }
        if (i < S->n && kw(S->v[i], "else")) { i++; i = ctrl_seq_until(S, i, run && !taken); }
        if (i < S->n && kw(S->v[i], "fi")) i++;
        return i;
    }

    if ((r = kw(s, "for"))) {
        char var[SH_VARNAME]; int vi = 0;
        const char *p = r;
        while (is_name_char(*p) && vi < SH_VARNAME - 1) var[vi++] = *p++;
        var[vi] = '\0';
        while (*p == ' ' || *p == '\t') p++;
        const char *words = kw(p, "in");
        i++;
        if (i < S->n && kw(S->v[i], "do")) i++;
        int body = i, end = find_block_end(S, i);
        if (run && var[0] && words) ctrl_for(S, var, words, body, end);
        i = end;
        if (i < S->n && kw(S->v[i], "done")) i++;
        return i;
    }

    if ((r = kw(s, "while"))) {
        i++;
        if (i < S->n && kw(S->v[i], "do")) i++;
        int body = i, end = find_block_end(S, i), guard = 0;
        while (run) {
            run_stmt_str(r);
            if (s_status != 0) break;
            ctrl_run_range(S, body, end, 1);
            if (s_loop_ctl == LOOP_BREAK)    { s_loop_ctl = LOOP_NONE; break; }
            if (s_loop_ctl == LOOP_CONTINUE) { s_loop_ctl = LOOP_NONE; }
            if (++guard > 100000) break;          /* runaway guard */
        }
        i = end;
        if (i < S->n && kw(S->v[i], "done")) i++;
        return i;
    }

    if (run) run_stmt_str(s);
    return i + 1;
}

/* Split `buf` into ;/newline statements (quote-aware, comments skipped, inline
 * then/do/else bodies split off) and run them through the control-flow engine. */
static void run_script(char *buf)
{
    char *stmts[192];
    int   n = 0;
    char *p = buf;
    while (*p && n < 190) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ';') p++;
        if (!*p) break;
        char *start = p;
        /* A quote does not cross a newline (line-oriented model) — otherwise an
         * unmatched ' or " (e.g. an apostrophe in a # comment) would swallow the
         * rest of the script up to the next matching quote. */
        while (*p) {
            if (*p == '\'') { p++; while (*p && *p != '\'' && *p != '\n') p++; if (*p == '\'') p++; continue; }
            if (*p == '"')  { p++; while (*p && *p != '"'  && *p != '\n') p++; if (*p == '"')  p++; continue; }
            if (*p == ';' || *p == '\n') break;
            p++;
        }
        char *sepp = p;
        if (*p) p++;
        *sepp = '\0';
        char *e = sepp;
        while (e > start && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) *--e = '\0';
        if (*start == '\0' || *start == '#') continue;

        /* Split an inline body off then/do/else so bodies are their own stmts. */
        const char *rest;
        int klen = kw(start, "then") ? 4 : kw(start, "do") ? 2 : kw(start, "else") ? 4 : 0;
        if (klen && (rest = start + klen) && start[klen] != '\0') {
            char *body = start + klen;
            while (*body == ' ' || *body == '\t') body++;
            start[klen] = '\0';
            stmts[n++] = start;
            if (*body && n < 190) stmts[n++] = body;
            continue;
        }
        stmts[n++] = start;
    }
    stmts_t S = { stmts, n };
    int i = 0;
    while (i < S.n) i = ctrl_exec(&S, i, 1);
    s_loop_ctl = LOOP_NONE;   /* don't leak a stray break/continue out of the script */
}

static void exec_line(char *line) { run_script(line); }

/* source / . — run a script file through the interpreter. */
static int s_source_depth = 0;

#define SOURCE_MAX 3072
#define SOURCE_CHUNK 192

/* The script in a malloc'd, NUL-terminated buffer that lives only while it runs
 * (the caller frees it), or NULL. read() validates its destination against the
 * app's bounds and the shell's malloc heap can fall outside them (EFAULT,
 * silently truncating to 0), so the bytes arrive through a small stack chunk
 * that is gone before the script runs. A longer script is truncated (`over`). */
static __attribute__((noinline)) char *read_script(int fd, int *over)
{
    char *buf = malloc(SOURCE_MAX);
    if (!buf) return NULL;
    char chunk[SOURCE_CHUNK];
    int  tot = 0, k;
    *over = 0;
    for (;;) {
        int want = SOURCE_MAX - 1 - tot;
        if (want <= 0) { *over = 1; break; }
        if (want > (int)sizeof(chunk)) want = (int)sizeof(chunk);
        k = (int)read(fd, chunk, (size_t)want);
        if (k <= 0) break;
        memcpy(buf + tot, chunk, (size_t)k);
        tot += k;
    }
    buf[tot] = '\0';
    return buf;
}

static int cmd_source(int argc, char **argv)
{
    if (argc < 2) { sh_outln("usage: source FILE"); return 1; }
    if (!shell_nest_ok(s_source_depth, SHELL_NEST_SOURCE_MAX)) {
        sh_outln("source: nested too deep");
        return 1;
    }
    char path[CWD_MAX];
    resolve_path(argv[1], path, sizeof(path));
    int fd = open(path, O_RDONLY);
    if (fd < 0) { char m[128]; snprintf(m, sizeof(m), "source: %s: %s", argv[1], strerror(errno)); sh_outln(m); return 1; }

    int   over = 0;
    char *buf  = read_script(fd, &over);
    close(fd);
    if (!buf) { sh_outln("source: out of memory"); return 1; }
    if (over) sh_outln("source: script truncated (max 3071 bytes)");
    s_source_depth++;
    run_script(buf);
    s_source_depth--;
    free(buf);
    return s_status;
}
