/*
 * shell_stubs.c — the definitions behind shell_stubs.h.
 */
#define SHELL_STUBS_IMPL
#include "shell_stubs.h"
#include "duneos/child_table.h"

out_buf_t  g_console;
out_buf_t *g_cur_out = &g_console;
int        g_ctrlc_in;

void out_append(const char *d, int n)
{
    out_buf_t *o = g_cur_out;
    if (o->len + n >= OUT_MAX) return;
    memcpy(o->buf + o->len, d, (size_t)n);
    o->len += n;
    o->buf[o->len] = '\0';
}

out_buf_t g_errlog;
int g_errlog_writes;

void errlog_append(const char *d, int n)
{
    if (g_errlog.len + n >= OUT_MAX) return;
    memcpy(g_errlog.buf + g_errlog.len, d, (size_t)n);
    g_errlog.len += n;
    g_errlog.buf[g_errlog.len] = '\0';
}

/* ----- the heap, counted -------------------------------------------------- */

int    g_live;
size_t g_bytes, g_peak;
int    g_efault;

#define HEAP_TRACK 64
static struct { char *p; size_t n; } g_blk[HEAP_TRACK];

static int in_heap(const void *p)
{
    for (int i = 0; i < HEAP_TRACK; i++)
        if (g_blk[i].p && (const char *)p >= g_blk[i].p && (const char *)p < g_blk[i].p + g_blk[i].n) return 1;
    return 0;
}

int g_malloc_fail;   /* N > 0: the Nth allocation from now, and every one after it, fails */

void *t_malloc(size_t n)
{
    if (g_malloc_fail > 0 && --g_malloc_fail == 0) g_malloc_fail = -1;
    if (g_malloc_fail < 0) return NULL;
    size_t *h = malloc(n + sizeof(size_t) * 2);
    if (!h) return NULL;
    h[0] = n;
    h[1] = 0;
    g_live++;
    g_bytes += n;
    if (g_bytes > g_peak) { g_peak = g_bytes; if (getenv("PEAKTRACE")) { fprintf(stderr, "peak %zu +%zu live=%d\n", g_peak, n, g_live); } }
    for (int i = 0; i < HEAP_TRACK; i++)
        if (!g_blk[i].p) { g_blk[i].p = (char *)(h + 2); g_blk[i].n = n; break; }
    return h + 2;
}

/* The variable table is a long-lived block of the shell, not a leak a test can mistake for
 * one: it counts in g_vars_live and not in g_live. */
int g_vars_live;
int g_vars_fail;   /* 1: the variable table cannot be taken, whatever the heap says */

void *t_vars_alloc(size_t n)
{
    if (g_vars_fail) return NULL;
    void *p = t_malloc(n);
    if (!p) return NULL;
    ((size_t *)p)[-1] = 1;
    g_live--;
    g_vars_live++;
    return p;
}

void t_free(void *p)
{
    if (!p) return;
    for (int i = 0; i < HEAP_TRACK; i++) if (g_blk[i].p == p) g_blk[i].p = NULL;
    g_bytes -= ((size_t *)p)[-2];
    if (((size_t *)p)[-1]) g_vars_live--;
    else g_live--;
    free((size_t *)p - 2);
}

/* ----- the filesystem: a sandbox directory -------------------------------- */

char g_root[256];

const char *real(const char *path, char *buf, size_t n)
{
    snprintf(buf, n, "%s%s", g_root, path);
    return buf;
}

int t_open(const char *path, int flags, ...)
{
    key_event();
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

int t_stat(const char *path, struct stat *st)
{
    char b[512];
    return stat(real(path, b, sizeof(b)), st);
}

/* The shipped help.txt as the flash image carries it, for the app a host build names. */
int stub_install_help(const char *app)
{
    FILE *in = fopen("../../apps/system/shell_core/help.txt", "r");
    if (!in) return -1;
    char p[512], d[320];
    snprintf(d, sizeof(d), "/share");
    mkdir(real(d, p, sizeof(p)), 0777);
    snprintf(d, sizeof(d), "/share/%s", app);
    mkdir(real(d, p, sizeof(p)), 0777);
    snprintf(d, sizeof(d), "/share/%s/help.txt", app);
    FILE *out = fopen(real(d, p, sizeof(p)), "w");
    if (!out) { fclose(in); return -1; }
    char buf[512];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, n, out);
    fclose(in);
    fclose(out);
    return 0;
}

int t_unlink(const char *path)
{
    char b[512];
    return unlink(real(path, b, sizeof(b)));
}

DIR *t_opendir(const char *path)
{
    char b[512];
    return opendir(real(path, b, sizeof(b)));
}

/* The app-bounds rule of the kernel's read(): a destination on the kernel heap
 * (a malloc of an app with no heap pool) is refused with EFAULT. */
ssize_t t_read(int fd, void *buf, size_t n)
{
    key_event();
    if (in_heap(buf)) { g_efault++; errno = EFAULT; return -1; }
    return read(fd, buf, n);
}

/* ----- the kernel calls the shell makes ------------------------------------ */

int  g_exited, g_exit_code;
void duneos_exit(int code) { g_exit_code = code; g_exited++; }
int  esp_get_free_heap_size(void) { return 100000; }

int  g_launches, g_launch_ok;
char g_launch_path[128];
static duneos_app_t *const k_app = (duneos_app_t *)&g_launches;
static duneos_app_manifest_t g_manifest;

int duneos_loader_load(const char *path, duneos_app_t **out)
{
    if (!g_launch_ok) return -1;
    const char *base = strrchr(path, '/');
    snprintf(g_manifest.name, sizeof(g_manifest.name), "%s", base ? base + 1 : path);
    char *dot = strstr(g_manifest.name, ".dap");
    if (dot) *dot = '\0';
    *out = k_app;
    return 0;
}
void duneos_loader_unload(duneos_app_t *app) { (void)app; }
int duneos_supervisor_launch(const char *path)
{
    if (!g_launch_ok) return -1;
    g_launches++;
    snprintf(g_launch_path, sizeof(g_launch_path), "%s", path);
    return 0;
}
int duneos_supervisor_list_slots(void *out, int count) { (void)out; (void)count; return 0; }
const duneos_app_manifest_t *duneos_loader_get_manifest(const duneos_app_t *app)
{
    return app == k_app ? &g_manifest : NULL;
}

char g_argv[MAX_ARGS][64];
char g_exec_cwd[256];
int  g_argc;
int  g_ext_status;
char g_ext_err[256];
char g_spawn_env[65536];

/* The shell reads PATH and HOME from the environment as well: the host's must
 * not leak into a test. */
__attribute__((constructor)) static void clear_host_env(void)
{
    unsetenv("PATH");
    unsetenv("HOME");
}
char g_child[64];
int  g_spawns;

/* The children the shell started, with their own pid, argv and scripted life:
 * "instant" ones (ext, cat, wc, ls, rec, sh) answer and end at their first wait;
 * "job" runs until the test ends it with child_end(), and delivers g_job_out
 * through the sink, 512 B per wait like the kernel's relay. */
ch_t g_ch[MAX_CH];
int  g_next_pid = 100;
char g_job_out[2048];
int  g_job_outlen;
char g_job_err[256];
int  g_stops[32], g_nstops;
int  g_wait_calls;
int  g_spawn_fail;
int  g_job_end_after;
int  g_wait_intr;     /* N > 0: the Nth wait on a running child is the one a Ctrl-C ends (the kernel stops it) */
int  g_kstops;
void (*g_wait_hook)(void);
int  g_live_at_spawn;
int  g_spawn_log[32], g_nlog;
int  g_last_upstream;
int  g_kills[32], g_kill_sigs[32], g_nkills;
int  g_select_after, g_select_fail;
char g_spawn_paths[32][128];
int (*g_sh_hook)(int argc, char **argv);
int  g_sh_hang;

int  g_key_at, g_key, g_key_typed, g_key_reader, g_key_spawns, g_key_out, g_stuck;
const int *g_key_outlen;
void (*g_key_hook)(void);
static int s_key_latch;           /* the owner's wait has not been told yet */

/* An instant child has ended by the time anybody looks: the key comes too late for it. */
void key_stop_foreground(void)
{
    for (int i = 0; i < MAX_CH; i++) {
        ch_t *c = &g_ch[i];
        if (c->used && !c->ended && !c->instant && !c->bg) { c->ended = 1; c->code = 130; }
    }
    s_key_latch = 1;
    g_key = 0;
}

void key_event(void)
{
    if (g_key_at <= 0 || --g_key_at) return;
    g_key = g_key_typed = 1;
    g_key_spawns = g_spawns;
    g_key_out = g_key_outlen ? *g_key_outlen : 0;
    if (g_key_hook) g_key_hook();
    else if (g_key_reader)
        for (int i = 0; i < MAX_CH; i++)
            if (g_ch[i].used && !g_ch[i].ended && !g_ch[i].instant && !g_ch[i].bg) { key_stop_foreground(); break; }
}

ch_t *ch_find(int pid)
{
    for (int i = 0; i < MAX_CH; i++) if (g_ch[i].used && g_ch[i].pid == pid) return &g_ch[i];
    return NULL;
}

int ch_live(void)
{
    int n = 0;
    for (int i = 0; i < MAX_CH; i++) n += g_ch[i].used;
    return n;
}

void child_end(int pid, int code)
{
    ch_t *c = ch_find(pid);
    if (c) { c->ended = 1; c->code = code; }
}

void ch_reset(void)
{
    memset(g_ch, 0, sizeof(g_ch));
    g_job_outlen = 0;
    g_job_err[0] = '\0';
    g_nstops = 0;
    g_wait_calls = 0;
    g_live_at_spawn = 0;
    g_nlog = 0;
    g_ctrlc_in = 0;
    g_spawns = 0;
    g_spawn_fail = 0;
    g_job_end_after = 0;
    g_wait_intr = g_kstops = 0;
    g_wait_hook = NULL;
    g_next_pid = 100;
    g_launches = 0;
    g_sh_hang = 0;
    g_last_upstream = 0;
    g_nkills = 0;
    g_select_after = g_select_fail = 0;
    g_key_at = g_key = g_key_typed = g_key_reader = g_stuck = s_key_latch = 0;
}

int duneos_child_spawn_piped(const char *path, int *pid, int upstream, int pipe_out)
{
    (void)pipe_out;
    key_event();
    g_last_upstream = upstream;
    const char *base = strrchr(path, '/');
    snprintf(g_child, sizeof(g_child), "%.60s", base ? base + 1 : path);
    char *dot = strstr(g_child, ".dap");
    if (dot) *dot = '\0';
    if (g_nlog < 32) snprintf(g_spawn_paths[g_nlog], sizeof(g_spawn_paths[0]), "%s", path);
    g_spawns++;

    char b[512];
    FILE *f = fopen(real("/tmp/.exec_args", b, sizeof(b)), "r");
    g_argc = 0;
    if (f) {
        char line[256];
        int  n = 0;
        if (fgets(g_exec_cwd, sizeof(g_exec_cwd), f)) g_exec_cwd[strcspn(g_exec_cwd, "\n")] = '\0';
        if (fgets(line, sizeof(line), f)) n = atoi(line);
        while (g_argc < n && g_argc < MAX_ARGS && fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\n")] = '\0';
            snprintf(g_argv[g_argc++], sizeof(g_argv[0]), "%.63s", line);
        }
        fclose(f);
    }

    extern char **environ;
    g_spawn_env[0] = '\0';
    for (char **e = environ; e && *e; e++) {
        if (strlen(g_spawn_env) + strlen(*e) + 2 >= sizeof(g_spawn_env)) break;
        strcat(g_spawn_env, *e);
        strcat(g_spawn_env, "\n");
    }

    if (g_spawn_fail) return -g_spawn_fail;
    struct stat pst;
    char        rb[512];
    if (stat(real(path, rb, sizeof(rb)), &pst) != 0) return -ENOENT;
    int live = ch_live();
    if (live + 1 > g_live_at_spawn) g_live_at_spawn = live + 1;
    ch_t *c = NULL;
    for (int i = 0; i < MAX_CH && !c; i++) if (!g_ch[i].used) c = &g_ch[i];
    if (!c || ch_live() >= 6) return -EBUSY;
    const ch_t *up = upstream > 0 ? ch_find(upstream) : NULL;
    int         bg = upstream == DUNEOS_CHILD_BACKGROUND || (up && up->bg);
    memset(c, 0, sizeof(*c));
    c->used = 1;
    c->bg = bg;
    c->pid = g_next_pid++;
    snprintf(c->name, sizeof(c->name), "%.31s", g_child);
    c->argc = g_argc;
    memcpy(c->argv, g_argv, sizeof(c->argv));
    c->instant = strcmp(g_child, "job") != 0 && !(g_sh_hang && strcmp(g_child, "sh") == 0);
    if (!c->instant) {
        memcpy(c->out, g_job_out, (size_t)g_job_outlen);
        c->outlen = g_job_outlen;
        g_job_outlen = 0;
        snprintf(c->err, sizeof(c->err), "%s", g_job_err);
        c->errlen = (int)strlen(c->err);
        g_job_err[0] = '\0';
        c->end_after = g_job_end_after;
        g_job_end_after = 0;
    }
    if (g_nlog < 32) g_spawn_log[g_nlog++] = c->pid;
    *pid = c->pid;
    key_event();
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
    if (strcmp(c->name, "sh") == 0 && g_sh_hook) {
        char *av[MAX_ARGS];
        for (int i = 0; i < c->argc; i++) av[i] = c->argv[i];
        out_buf_t *saved = g_cur_out;
        static out_buf_t shout;
        shout.len = 0;
        shout.buf[0] = '\0';
        g_cur_out = &shout;
        int rc = g_sh_hook(c->argc, av);
        g_cur_out = saved;
        c->outlen = shout.len < (int)sizeof(c->out) ? shout.len : (int)sizeof(c->out);
        memcpy(c->out, shout.buf, (size_t)c->outlen);
        c->ended = 1;
        c->code = rc;
        return;
    }
    if (strcmp(c->name, "ext") == 0) {
        for (int i = 1; i < c->argc; i++) {
            if (i > 1) strcat(line, " ");
            strcat(line, c->argv[i]);
        }
        strcat(line, "\n");
        snprintf(c->err, sizeof(c->err), "%s", g_ext_err);
        c->errlen = (int)strlen(c->err);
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

int duneos_child_wait_err(int pid, int *code, void (*sink)(const char *, int, void *), void *ctx,
                          void (*esink)(const char *, int, void *), void *ectx, uint32_t timeout_ms)
{
    g_wait_calls++;
    key_event();
    if (timeout_ms != 0 && !g_key_hook) {
        if (g_key) key_stop_foreground();
        if (s_key_latch) { s_key_latch = 0; return -EINTR; }
    }
    if (g_key_typed && g_wait_calls > 5000) {
        g_stuck = 1;
        for (int i = 0; i < MAX_CH; i++) g_ch[i].ended = 1;
    }
    if (g_wait_hook) { void (*h)(void) = g_wait_hook; g_wait_hook = NULL; h(); }
    ch_t *c = ch_find(pid);
    if (!c) return -ECHILD;
    if (g_wait_intr > 0 && !c->ended && --g_wait_intr == 0) {
        g_kstops++;
        for (int i = 0; i < MAX_CH; i++) if (g_ch[i].used && !g_ch[i].ended) { g_ch[i].ended = 1; g_ch[i].code = 130; }
        return -EINTR;
    }
    if (c->instant && !c->ended) instant_output(c);
    if (c->end_after && --c->end_after == 0) { c->ended = 1; c->code = 0; }
    if (c->outpos < c->outlen) {
        int n = c->outlen - c->outpos;
        if (n > 512) n = 512;
        if (sink) sink(c->out + c->outpos, n, ctx);
        c->outpos += n;
    }
    if (c->errlen) {
        if (esink) esink(c->err, c->errlen, ectx);
        else if (sink) sink(c->err, c->errlen, ctx);
        c->errlen = 0;
    }
    if (c->ended && c->outpos >= c->outlen) {
        *code = c->code;
        c->used = 0;
        key_event();
        return 0;
    }
    return -ETIMEDOUT;
}

int duneos_child_wait(int pid, int *code, void (*sink)(const char *, int, void *), void *ctx,
                      uint32_t timeout_ms)
{
    return duneos_child_wait_err(pid, code, sink, ctx, NULL, NULL, timeout_ms);
}

int g_ppid = 1;

int t_getppid(void) { return g_ppid; }

int t_kill(int pid, int sig)
{
    if (g_nkills < 32) { g_kills[g_nkills] = pid; g_kill_sigs[g_nkills++] = sig; }
    child_end(pid, 128 + sig);
    return 0;
}

int t_select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv)
{
    (void)n; (void)r; (void)w; (void)e; (void)tv;
    if (g_select_fail) return -1;
    if (g_select_after > 0 && --g_select_after == 0) return 1;
    return 0;
}

int duneos_child_stop(int pid)
{
    if (g_nstops < 32) g_stops[g_nstops++] = pid;
    child_end(pid, 130);
    return 0;
}

void shell_stubs_reset(void)
{
    g_malloc_fail = 0;
    g_vars_fail = 0;
    g_exited = 0;
    g_exit_code = 0;
    g_efault = 0;
    g_errlog_writes = 0;
    g_ext_status = 0;
    g_ext_err[0] = '\0';
    g_argc = 0;
    g_out_len = 0;
    g_out[0] = '\0';
    g_cur_out = &g_console;
    ch_reset();
}
