#include "duneos/spawn_core.h"
#include "duneos/fs_perm.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

int duneos_exit_signal(int code)
{
    switch (code) {
    case 130: return SIGINT;
    case 143: return SIGTERM;
    case 137: return SIGKILL;
    case 125: return SIGKILL;
    case 126: return SIGSEGV;
    case 127: return SIGSEGV;
    default:  return SIGKILL;
    }
}

int duneos_wait_status(int code, bool forced)
{
    if (!forced) return (code & 0xff) << 8;
    return duneos_exit_signal(code) & 0x7f;
}

bool duneos_exit_is_kernel_end(int code, bool crashed)
{
    return crashed && code == 127;
}

static bool has_break(const char *s)
{
    return strchr(s, '\n') != NULL || strchr(s, '\r') != NULL;
}

int duneos_spawn_args_encode(const char *cwd, char *const *argv, char *out, size_t cap,
                             size_t *len)
{
    if (!cwd || !argv || !argv[0] || !out || !len) return -EINVAL;
    *len = 0;
    if (cap > DUNEOS_SPAWN_ARGS_MAX + 1) cap = DUNEOS_SPAWN_ARGS_MAX + 1;
    if (has_break(cwd)) return -EINVAL;

    int argc = 0;
    while (argv[argc]) {
        if (has_break(argv[argc])) return -EINVAL;
        argc++;
    }

    int n = snprintf(out, cap, "%s\n%d\n", cwd, argc);
    if (n < 0 || (size_t)n >= cap) return -E2BIG;
    size_t used = (size_t)n;
    for (int i = 0; i < argc; i++) {
        size_t l = strlen(argv[i]);
        if (l + 1 >= cap - used) return -E2BIG;
        memcpy(out + used, argv[i], l);
        used += l;
        out[used++] = '\n';
    }
    out[used] = '\0';
    *len = used;
    return 0;
}

void duneos_stdio_plan_init(duneos_stdio_plan_t *p)
{
    memset(p, 0, sizeof(*p));
    for (int i = 0; i < DUNEOS_SPAWN_FDS; i++) p->map[i] = DUNEOS_STDIO_DEFAULT;
}

/* A file[] entry no fd names: one always exists, since the target about to take
 * the new one gives up its own. */
static int free_file(const duneos_stdio_plan_t *p, int target)
{
    for (int f = 0; f < DUNEOS_SPAWN_FDS; f++) {
        bool used = false;
        for (int fd = 0; fd < DUNEOS_SPAWN_FDS; fd++)
            if (fd != target && p->map[fd] == f) used = true;
        if (!used) return f;
    }
    return 0;
}

int duneos_stdio_plan_apply(duneos_stdio_plan_t *p, const duneos_spawn_action_t *a,
                            bool (*holds)(int fd, void *ctx), void *ctx)
{
    int rc = duneos_spawn_action_check(a);
    if (rc != 0) return rc;

    switch (a->kind) {
    case DUNEOS_SPAWN_ACT_OPEN: {
        int f = free_file(p, a->fd);
        duneos_stdio_file_t *e = &p->file[f];
        memset(e, 0, sizeof(*e));
        e->kind  = DUNEOS_SPAWN_ACT_OPEN;
        e->oflag = a->oflag;
        e->mode  = a->mode;
        memcpy(e->path, a->path, strlen(a->path) + 1);
        p->map[a->fd] = (int8_t)f;
        return 0;
    }
    case DUNEOS_SPAWN_ACT_DUP2:
        if (a->src == a->fd) return 0;
        if (a->src < DUNEOS_SPAWN_FDS) {
            int m = p->map[a->src];
            if (a->src == 1 && a->fd == 2 && m == DUNEOS_STDIO_DEFAULT) m = DUNEOS_STDIO_STDOUT;
            p->map[a->fd] = (int8_t)m;
            return 0;
        }
        if (!holds || !holds(a->src, ctx)) return -EBADF;
        {
            int f = free_file(p, a->fd);
            duneos_stdio_file_t *e = &p->file[f];
            memset(e, 0, sizeof(*e));
            e->kind = DUNEOS_SPAWN_ACT_DUP2;
            e->src  = a->src;
            p->map[a->fd] = (int8_t)f;
        }
        return 0;
    default:
        p->map[a->fd] = DUNEOS_STDIO_CLOSED;
        return 0;
    }
}

int duneos_stdio_plan_build(duneos_stdio_plan_t *p, const duneos_spawn_action_t *acts, int n,
                            bool (*holds)(int fd, void *ctx), void *ctx)
{
    duneos_stdio_plan_init(p);
    for (int i = 0; i < n; i++) {
        int rc = duneos_stdio_plan_apply(p, &acts[i], holds, ctx);
        if (rc != 0) return rc;
    }
    return 0;
}

int duneos_stdio_plan_check(const duneos_stdio_plan_t *p, uint32_t perms)
{
    for (int fd = 0; fd < DUNEOS_SPAWN_FDS; fd++) {
        int m = p->map[fd];
        if (m < 0) continue;
        const duneos_stdio_file_t *e = &p->file[m];
        if (e->kind != DUNEOS_SPAWN_ACT_OPEN) continue;
        int rc = duneos_fs_perm_check(perms, DUNEOS_FS_OP_OPEN, e->path, e->oflag);
        if (rc != 0) return -EACCES;
    }
    return 0;
}

bool duneos_stdio_plan_is_default(const duneos_stdio_plan_t *p)
{
    for (int fd = 0; fd < DUNEOS_SPAWN_FDS; fd++)
        if (p->map[fd] != DUNEOS_STDIO_DEFAULT) return false;
    return true;
}

static bool has_suffix(const char *s, const char *suffix)
{
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && strcmp(s + n - m, suffix) == 0;
}

const char *duneos_spawn_path_entry(const char *entry)
{
    return entry && strncmp(entry, "PATH=", 5) == 0 ? entry + 5 : NULL;
}

const char *duneos_spawn_path_of(char *const *env)
{
    for (size_t i = 0; env && env[i]; i++) {
        const char *v = duneos_spawn_path_entry(env[i]);
        if (v) return v;
    }
    return NULL;
}

int duneos_spawn_resolve(const char *file, bool search, const char *path,
                         bool (*exists)(const char *path, void *ctx), void *ctx, char *out, size_t cap)
{
    if (!file || !file[0] || !out || cap == 0) return -EINVAL;

    if (!search || strchr(file, '/')) {
        if (strlen(file) >= cap) return -ENAMETOOLONG;
        strcpy(out, file);
        return 0;
    }
    const char *suffix = (has_suffix(file, ".dap") || has_suffix(file, ".elf")) ? "" : ".dap";
    const char *p = path && path[0] ? path : DUNEOS_SPAWN_DEFAULT_PATH;
    for (;;) {
        const char *e = strchr(p, ':');
        int len = e ? (int)(e - p) : (int)strlen(p);
        if (len > 0) {
            int n = snprintf(out, cap, "%.*s/%s%s", len, p, file, suffix);
            if (n < 0 || (size_t)n >= cap) return -ENAMETOOLONG;
            if (exists && exists(out, ctx)) return 0;
        }
        if (!e) return -ENOENT;
        p = e + 1;
    }
}

int duneos_spawn_admit(bool is_app_task, bool captured, int attr_flags)
{
    if (!is_app_task || captured) return EPERM;
    if (attr_flags != 0) return EINVAL;
    return 0;
}

int duneos_spawn_stage_errno(int rc)
{
    if (rc == -ENOSPC || rc == -EMFILE || rc == -ENFILE) return -EAGAIN;
    return rc;
}

int duneos_spawn_errno(int kernel_rc)
{
    if (kernel_rc >= 0) return 0;
    if (kernel_rc == -EBUSY || kernel_rc == -EMFILE) return -EAGAIN;
    return kernel_rc;
}
