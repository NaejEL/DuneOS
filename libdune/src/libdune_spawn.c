/*
 * libdune — processes the nommu way (POSIX-05, ADR 066).
 *
 * posix_spawn starts the program as a foreground child of the caller: the
 * kernel gives it its own task, stack and manifest, and the same call carries
 * the argument block, the environment and the standard-stream actions. The
 * file-action and attribute objects are plain storage here; the kernel applies
 * them once, at spawn. waitpid and getpid are kernel exports under their POSIX
 * names; wait is waitpid(-1, ...).
 */

#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#include "duneos/spawn_core.h"

/* Kernel exports (symbols.c). */
extern int duneos_spawn(int *pid, const char *file, const duneos_spawn_req_t *req);

struct __posix_spawn_file_actions {
    int                    n;
    int                    cap;
    duneos_spawn_action_t *act;
};

struct __posix_spawnattr {
    short              flags;
    pid_t              pgroup;
    sigset_t           sigdefault;
    sigset_t           sigmask;
    int                policy;
    struct sched_param param;
};

#define KNOWN_FLAGS (POSIX_SPAWN_RESETIDS | POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSCHEDPARAM | \
                     POSIX_SPAWN_SETSCHEDULER | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK)

/* ----- file actions ------------------------------------------------------- */

int posix_spawn_file_actions_init(posix_spawn_file_actions_t *fa)
{
    if (!fa) return EINVAL;
    *fa = calloc(1, sizeof(**fa));
    return *fa ? 0 : ENOMEM;
}

int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t *fa)
{
    if (!fa || !*fa) return EINVAL;
    for (int i = 0; i < (*fa)->n; i++) free((void *)(*fa)->act[i].path);
    free((*fa)->act);
    free(*fa);
    *fa = NULL;
    return 0;
}

static int add_action(posix_spawn_file_actions_t *fa, const duneos_spawn_action_t *a)
{
    if (!fa || !*fa) return EINVAL;
    int rc = duneos_spawn_action_check(a);
    if (rc != 0) return -rc;

    struct __posix_spawn_file_actions *f = *fa;
    if (f->n == f->cap) {
        int ncap = f->cap ? f->cap * 2 : 4;
        duneos_spawn_action_t *grown = realloc(f->act, (size_t)ncap * sizeof(*grown));
        if (!grown) return ENOMEM;
        f->act = grown;
        f->cap = ncap;
    }
    f->act[f->n] = *a;
    if (a->kind == DUNEOS_SPAWN_ACT_OPEN) {
        char *copy = strdup(a->path);
        if (!copy) return ENOMEM;
        f->act[f->n].path = copy;
    }
    f->n++;
    return 0;
}

int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t *fa, int fd,
                                     const char *path, int oflag, mode_t mode)
{
    duneos_spawn_action_t a = { .kind = DUNEOS_SPAWN_ACT_OPEN, .fd = fd, .oflag = oflag,
                                .mode = (int)mode, .path = path };
    return add_action(fa, &a);
}

int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t *fa, int fd, int newfd)
{
    duneos_spawn_action_t a = { .kind = DUNEOS_SPAWN_ACT_DUP2, .fd = newfd, .src = fd };
    return add_action(fa, &a);
}

int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t *fa, int fd)
{
    duneos_spawn_action_t a = { .kind = DUNEOS_SPAWN_ACT_CLOSE, .fd = fd };
    return add_action(fa, &a);
}

/* ----- attributes: storage, flags other than 0 refused at spawn ----------- */

int posix_spawnattr_init(posix_spawnattr_t *at)
{
    if (!at) return EINVAL;
    *at = calloc(1, sizeof(**at));
    return *at ? 0 : ENOMEM;
}

int posix_spawnattr_destroy(posix_spawnattr_t *at)
{
    if (!at || !*at) return EINVAL;
    free(*at);
    *at = NULL;
    return 0;
}

#define ATTR_OR_FAIL(at) do { if (!(at) || !*(at)) return EINVAL; } while (0)

int posix_spawnattr_getflags(const posix_spawnattr_t *at, short *flags)
{
    ATTR_OR_FAIL(at);
    *flags = (*at)->flags;
    return 0;
}

int posix_spawnattr_setflags(posix_spawnattr_t *at, short flags)
{
    ATTR_OR_FAIL(at);
    if (flags & ~KNOWN_FLAGS) return EINVAL;
    (*at)->flags = flags;
    return 0;
}

int posix_spawnattr_getpgroup(const posix_spawnattr_t *at, pid_t *pg)
{
    ATTR_OR_FAIL(at);
    *pg = (*at)->pgroup;
    return 0;
}

int posix_spawnattr_setpgroup(posix_spawnattr_t *at, pid_t pg)
{
    ATTR_OR_FAIL(at);
    (*at)->pgroup = pg;
    return 0;
}

int posix_spawnattr_getschedparam(const posix_spawnattr_t *at, struct sched_param *p)
{
    ATTR_OR_FAIL(at);
    *p = (*at)->param;
    return 0;
}

int posix_spawnattr_setschedparam(posix_spawnattr_t *at, const struct sched_param *p)
{
    ATTR_OR_FAIL(at);
    (*at)->param = *p;
    return 0;
}

int posix_spawnattr_getschedpolicy(const posix_spawnattr_t *at, int *policy)
{
    ATTR_OR_FAIL(at);
    *policy = (*at)->policy;
    return 0;
}

int posix_spawnattr_setschedpolicy(posix_spawnattr_t *at, int policy)
{
    ATTR_OR_FAIL(at);
    (*at)->policy = policy;
    return 0;
}

int posix_spawnattr_getsigdefault(const posix_spawnattr_t *at, sigset_t *set)
{
    ATTR_OR_FAIL(at);
    *set = (*at)->sigdefault;
    return 0;
}

int posix_spawnattr_setsigdefault(posix_spawnattr_t *at, const sigset_t *set)
{
    ATTR_OR_FAIL(at);
    (*at)->sigdefault = *set;
    return 0;
}

int posix_spawnattr_getsigmask(const posix_spawnattr_t *at, sigset_t *set)
{
    ATTR_OR_FAIL(at);
    *set = (*at)->sigmask;
    return 0;
}

int posix_spawnattr_setsigmask(posix_spawnattr_t *at, const sigset_t *set)
{
    ATTR_OR_FAIL(at);
    (*at)->sigmask = *set;
    return 0;
}

/* ----- spawn and wait ----------------------------------------------------- */

static int spawn_with(pid_t *pid, const char *file, uint32_t flags,
                      const posix_spawn_file_actions_t *fa, const posix_spawnattr_t *at,
                      char *const argv[], char *const envp[])
{
    duneos_spawn_req_t req = {
        .flags      = flags,
        .attr_flags = (at && *at) ? (*at)->flags : 0,
        .argv       = argv,
        .envp       = envp,
    };
    if (fa && *fa) {
        req.actions   = (*fa)->act;
        req.n_actions = (*fa)->n;
    }
    int child = 0;
    int rc = duneos_spawn(&child, file, &req);
    if (rc != 0) return -rc;
    if (pid) *pid = child;
    return 0;
}

int posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *fa,
                const posix_spawnattr_t *at, char *const argv[], char *const envp[])
{
    return spawn_with(pid, path, 0, fa, at, argv, envp);
}

int posix_spawnp(pid_t *pid, const char *file, const posix_spawn_file_actions_t *fa,
                 const posix_spawnattr_t *at, char *const argv[], char *const envp[])
{
    return spawn_with(pid, file, DUNEOS_SPAWN_SEARCH, fa, at, argv, envp);
}

pid_t wait(int *status)
{
    return waitpid(-1, status, 0);
}
