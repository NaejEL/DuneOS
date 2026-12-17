/*
 * libdune — the environment (POSIX-04).
 *
 * `environ` and its strings belong to the app and come from its allocator; the
 * kernel keeps none. A child starts with a copy of its parent's environment
 * (the kernel writes `environ` before app_main), every other start with none.
 *
 * PicoLibc's own getenv/setenv/unsetenv are not used: unsetenv there never
 * frees the string, so a loop of setenv/unsetenv grows the heap for good. Here
 * every string of the array is the app's own allocation and unsetenv, or an
 * overwrite, frees it.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

struct __lock;
extern struct __lock __lock___libc_recursive_mutex;
void __retarget_lock_acquire_recursive(struct __lock *lock);
void __retarget_lock_release_recursive(struct __lock *lock);

#define ENV_LOCK()   __retarget_lock_acquire_recursive(&__lock___libc_recursive_mutex)
#define ENV_UNLOCK() __retarget_lock_release_recursive(&__lock___libc_recursive_mutex)

static char *s_none[1] = { NULL };

char **environ = s_none;

/* The array this unit allocated, once it has grown the environment. */
static char **s_mine;
static size_t s_mine_cap;

static int name_ok(const char *name)
{
    return name && name[0] != '\0' && !strchr(name, '=');
}

static size_t count(void)
{
    size_t n = 0;
    while (environ && environ[n]) n++;
    return n;
}

/* The index of `name`, or -1. */
static long find(const char *name, size_t len)
{
    for (size_t i = 0; environ && environ[i]; i++)
        if (strncmp(environ[i], name, len) == 0 && environ[i][len] == '=')
            return (long)i;
    return -1;
}

/* Room for one more entry and the terminator, in an array that is ours. */
static int grow(size_t n)
{
    if (environ == s_mine && s_mine_cap >= n + 2) return 0;
    size_t cap = n + 2;
    char **arr = environ == s_mine ? realloc(s_mine, cap * sizeof(*arr))
                                   : malloc(cap * sizeof(*arr));
    if (!arr) return -1;
    if (environ != s_mine) {
        if (n) memcpy(arr, environ, n * sizeof(*arr));
        arr[n] = NULL;
    }
    s_mine     = arr;
    s_mine_cap = cap;
    environ    = arr;
    return 0;
}

char *getenv(const char *name)
{
    if (!name_ok(name)) return NULL;
    char *value = NULL;
    ENV_LOCK();
    long i = find(name, strlen(name));
    if (i >= 0) value = strchr(environ[i], '=') + 1;
    ENV_UNLOCK();
    return value;
}

int setenv(const char *name, const char *value, int overwrite)
{
    if (!name_ok(name) || !value) {
        errno = EINVAL;
        return -1;
    }
    const size_t nlen = strlen(name);
    const size_t vlen = strlen(value);
    int rc = 0;

    ENV_LOCK();
    long i = find(name, nlen);
    if (i >= 0 && !overwrite) goto out;

    char *entry = malloc(nlen + vlen + 2);
    if (!entry) {
        errno = ENOMEM;
        rc = -1;
        goto out;
    }
    memcpy(entry, name, nlen);
    entry[nlen] = '=';
    memcpy(entry + nlen + 1, value, vlen + 1);

    if (i >= 0) {
        free(environ[i]);
        environ[i] = entry;
        goto out;
    }
    size_t n = count();
    if (grow(n) != 0) {
        free(entry);
        errno = ENOMEM;
        rc = -1;
        goto out;
    }
    environ[n]     = entry;
    environ[n + 1] = NULL;
out:
    ENV_UNLOCK();
    return rc;
}

int unsetenv(const char *name)
{
    if (!name_ok(name)) {
        errno = EINVAL;
        return -1;
    }
    const size_t len = strlen(name);
    ENV_LOCK();
    long i;
    while ((i = find(name, len)) >= 0) {
        free(environ[i]);
        for (char **p = &environ[i]; (*p = *(p + 1)) != NULL; p++) {}
    }
    ENV_UNLOCK();
    return 0;
}
