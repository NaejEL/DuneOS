#include "duneos/pm_lock.h"

#include <errno.h>
#include <string.h>

static uint32_t type_index(uint32_t bit)
{
    return bit == PM_LOCK_CPU ? 0u : 1u;
}

static bool valid_handle(const pm_lock_t *l, int h)
{
    return h >= 0 && h < PM_HOLDERS_MAX && l->holder[h].used;
}

static bool valid_mask(uint32_t mask)
{
    return mask != 0 && (mask & ~PM_LOCK_ALL) == 0;
}

void pm_lock_init(pm_lock_t *l)
{
    memset(l, 0, sizeof *l);
}

int pm_lock_open(pm_lock_t *l, const char *name)
{
    for (int h = 0; h < PM_HOLDERS_MAX; h++) {
        pm_lock_holder_t *s = &l->holder[h];
        if (s->used)
            continue;
        memset(s, 0, sizeof *s);
        s->used = true;
        if (name) {
            strncpy(s->name, name, sizeof s->name - 1);
        }
        return h;
    }
    return -EMFILE;
}

static void drop_types(pm_lock_t *l, pm_lock_holder_t *s, uint32_t mask)
{
    for (uint32_t bit = PM_LOCK_CPU; bit <= PM_LOCK_DISPLAY; bit <<= 1) {
        if ((mask & bit) && (s->mask & bit)) {
            s->mask &= (uint8_t)~bit;
            l->count[type_index(bit)]--;
        }
    }
}

int pm_lock_close(pm_lock_t *l, int h)
{
    if (!valid_handle(l, h))
        return -EBADF;
    drop_types(l, &l->holder[h], PM_LOCK_ALL);
    l->holder[h].used = false;
    return 0;
}

int pm_lock_acquire(pm_lock_t *l, int h, uint32_t mask)
{
    if (!valid_handle(l, h))
        return -EBADF;
    if (!valid_mask(mask))
        return -EINVAL;
    pm_lock_holder_t *s = &l->holder[h];
    for (uint32_t bit = PM_LOCK_CPU; bit <= PM_LOCK_DISPLAY; bit <<= 1) {
        if ((mask & bit) && !(s->mask & bit)) {
            s->mask |= (uint8_t)bit;
            l->count[type_index(bit)]++;
        }
    }
    return 0;
}

int pm_lock_release(pm_lock_t *l, int h, uint32_t mask)
{
    if (!valid_handle(l, h))
        return -EBADF;
    if (!valid_mask(mask))
        return -EINVAL;
    drop_types(l, &l->holder[h], mask);
    return 0;
}

uint32_t pm_lock_count(const pm_lock_t *l, uint32_t type)
{
    if (type != PM_LOCK_CPU && type != PM_LOCK_DISPLAY)
        return 0;
    return l->count[type_index(type)];
}

uint32_t pm_lock_report(const pm_lock_t *l, pm_holder_t *out, uint32_t cap)
{
    uint32_t n = 0;
    for (int h = 0; h < PM_HOLDERS_MAX; h++) {
        const pm_lock_holder_t *s = &l->holder[h];
        if (!s->used || s->mask == 0)
            continue;
        if (n < cap) {
            out[n].mask = s->mask;
            memcpy(out[n].name, s->name, sizeof out[n].name);
        }
        n++;
    }
    return n;
}
