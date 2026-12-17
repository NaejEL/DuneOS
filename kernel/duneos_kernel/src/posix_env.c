#include "duneos/posix_env.h"

#include <errno.h>
#include <string.h>

int duneos_env_encode(char *const *envp, uint8_t *out, size_t cap, size_t *len)
{
    size_t used = 0;
    if (!out || !len || cap < DUNEOS_ENV_MAX) return -EINVAL;
    *len = 0;
    for (size_t i = 0; envp && envp[i]; i++) {
        const char *e = envp[i];
        /* One byte past what still fits finds the overflow without reading on. */
        size_t n = strnlen(e, DUNEOS_ENV_MAX - used + 1);
        if (n == 0 || !memchr(e, '=', n)) return -EINVAL;
        if (n + 1 > DUNEOS_ENV_MAX - used) return -E2BIG;
        memcpy(out + used, e, n + 1);
        used += n + 1;
    }
    *len = used;
    return 0;
}

int duneos_env_decode(const uint8_t *blk, size_t len, const char **out, size_t max,
                      size_t *count)
{
    size_t n = 0, off = 0;
    if (!count) return -EINVAL;
    *count = 0;
    if (len && !blk) return -EINVAL;
    if (len > DUNEOS_ENV_MAX) return -EINVAL;
    while (off < len) {
        const char *e = (const char *)blk + off;
        const char *end = memchr(e, '\0', len - off);
        if (!end || !memchr(e, '=', (size_t)(end - e))) return -EINVAL;
        if (n >= max) return -E2BIG;
        if (out) out[n] = e;
        n++;
        off += (size_t)(end - e) + 1;
    }
    *count = n;
    return 0;
}
