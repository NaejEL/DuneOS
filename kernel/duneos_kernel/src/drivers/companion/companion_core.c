#include "companion_core.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>

#include "duneos/hal_companion.h"
#include "duneos/liveness_guard.h"

#ifndef O_ACCMODE
#define O_ACCMODE (O_RDONLY | O_WRONLY | O_RDWR)
#endif

static void copy_str(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

void companion_init(companion_dev_t *d, const companion_desc_t *desc, unsigned idx)
{
    memset(d, 0, sizeof(*d));
    d->desc  = desc;
    d->idx   = idx;
    d->state = COMPANION_STATE_IDLE;
}

int companion_open(companion_dev_t *d, int oflags)
{
    if ((oflags & O_ACCMODE) == O_RDONLY)
        return 0;
    if (d->updater_open)
        return -EBUSY;
    d->updater_open = true;
    return 0;
}

static void forget(companion_dev_t *d)
{
    d->state   = COMPANION_STATE_IDLE;
    d->size    = 0;
    d->written = 0;
}

int companion_abort(companion_dev_t *d)
{
    if (d->state == COMPANION_STATE_IDLE)
        return 0;
    hal_companion_update_abort(d->idx);
    forget(d);
    return 0;
}

void companion_close(companion_dev_t *d, int oflags)
{
    if ((oflags & O_ACCMODE) == O_RDONLY)
        return;
    d->updater_open = false;
    if (d->state == COMPANION_STATE_WRITING)
        companion_abort(d);
    else
        forget(d);
}

/* One backend call inside its own liveness section. */
#define GUARDED(rc, name, budget, call)                       \
    do {                                                      \
        int _t = duneos_liveness_guard_enter(name, budget);   \
        (rc) = (call);                                        \
        duneos_liveness_guard_leave(_t);                      \
    } while (0)

static int read_running(companion_dev_t *d)
{
    bool valid = false;
    uint16_t major = 0, minor = 0, patch = 0;
    int rc;

    GUARDED(rc, "companion/info", COMPANION_BUDGET_INFO_MS,
            hal_companion_get_version(d->idx, &valid, &major, &minor, &patch));
    if (rc != 0)
        return rc;
    d->running_valid = valid;
    d->running.major = valid ? major : 0;
    d->running.minor = valid ? minor : 0;
    d->running.patch = valid ? patch : 0;
    return 0;
}

int companion_get_info(companion_dev_t *d, companion_info_t *out)
{
    /* While the chip takes an image the version read at BEGIN stands: no request is made. */
    if (d->state == COMPANION_STATE_IDLE) {
        int rc = read_running(d);
        if (rc != 0)
            return rc;
    }

    const companion_desc_t *c = d->desc;
    companion_version_t pinned = {0, 0, 0};

    memset(out, 0, sizeof(*out));
    copy_str(out->id, sizeof(out->id), c->id);
    copy_str(out->chip, sizeof(out->chip), c->chip);
    copy_str(out->role, sizeof(out->role), c->role);
    copy_str(out->backend, sizeof(out->backend), c->backend);
    copy_str(out->image, sizeof(out->image), c->image);
    copy_str(out->pinned, sizeof(out->pinned), c->pinned);
    companion_version_parse(c->pinned, &pinned);
    if (d->running_valid)
        companion_version_format(&d->running, out->running);
    out->running_valid = d->running_valid ? 1 : 0;
    out->max_size = c->max_size;
    out->written  = d->written;
    out->size     = d->size;
    out->state    = d->state;
    out->recovery = c->recovery;
    out->verdict  = companion_verdict(d->running_valid, &d->running, &pinned);
    return 0;
}

int companion_begin(companion_dev_t *d, uint32_t size)
{
    if (d->state != COMPANION_STATE_IDLE)
        return -EBUSY;
    if (size == 0 || size > d->desc->max_size)
        return -EINVAL;

    int rc = read_running(d);
    if (rc != 0)
        return rc;

    GUARDED(rc, "companion/begin", COMPANION_BUDGET_BEGIN_MS,
            hal_companion_update_begin(d->idx, size));
    if (rc != 0)
        return rc;
    d->state   = COMPANION_STATE_WRITING;
    d->size    = size;
    d->written = 0;
    return 0;
}

ssize_t companion_write(companion_dev_t *d, const void *buf, size_t len)
{
    if (d->state != COMPANION_STATE_WRITING)
        return -EINVAL;
    if (len == 0)
        return 0;
    size_t n = len > COMPANION_CHUNK_MAX ? COMPANION_CHUNK_MAX : len;
    if (n > d->size - d->written)
        return -EFBIG;

    int rc;
    GUARDED(rc, "companion/write", COMPANION_BUDGET_WRITE_MS,
            hal_companion_update_write(d->idx, buf, n));
    if (rc != 0) {
        companion_abort(d);
        return rc;
    }
    d->written += (uint32_t)n;
    return (ssize_t)n;
}

int companion_end(companion_dev_t *d)
{
    if (d->state != COMPANION_STATE_WRITING || d->written == 0 || d->written != d->size)
        return -EINVAL;

    int rc;
    GUARDED(rc, "companion/end", COMPANION_BUDGET_END_MS, hal_companion_update_end(d->idx));
    if (rc != 0) {
        companion_abort(d);
        return rc;
    }
    d->state = COMPANION_STATE_WRITTEN;
    return 0;
}

int companion_activate(companion_dev_t *d)
{
    if (d->state != COMPANION_STATE_WRITTEN)
        return -EINVAL;
    if (companion_activate_needed(d->running_valid, &d->running)) {
        int rc;
        GUARDED(rc, "companion/activate", COMPANION_BUDGET_ACTIVATE_MS,
                hal_companion_update_activate(d->idx));
        if (rc != 0)
            return rc;
    }
    d->state = COMPANION_STATE_ACTIVATED;
    return 0;
}

int companion_reset(companion_dev_t *d)
{
    if (d->state == COMPANION_STATE_WRITING)
        return -EBUSY;
    int rc;
    GUARDED(rc, "companion/reset", COMPANION_BUDGET_RESET_MS, hal_companion_reset(d->idx));
    return rc;
}
