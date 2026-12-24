#include "gpio_v2.h"

#include "duneos/gpio_ioctl.h"
#include "duneos/hal_time.h"
#include "duneos/osal.h"
#include "duneos/supervisor.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>

#define F_EDGES   (GPIO_V2_LINE_FLAG_EDGE_RISING | GPIO_V2_LINE_FLAG_EDGE_FALLING)
#define F_BIASES  (GPIO_V2_LINE_FLAG_BIAS_PULL_UP | GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN | \
                   GPIO_V2_LINE_FLAG_BIAS_DISABLED)
#define F_UNSUPPORTED (GPIO_V2_LINE_FLAG_OPEN_DRAIN | GPIO_V2_LINE_FLAG_OPEN_SOURCE | \
                       GPIO_V2_LINE_FLAG_EVENT_CLOCK_REALTIME | GPIO_V2_LINE_FLAG_EVENT_CLOCK_HTE)
#define F_KNOWN   (GPIO_V2_LINE_FLAG_ACTIVE_LOW | GPIO_V2_LINE_FLAG_INPUT | \
                   GPIO_V2_LINE_FLAG_OUTPUT | F_EDGES | F_BIASES | F_UNSUPPORTED)

typedef struct {
    const gpio_v2_chip_ops_t *ops;       /* NULL = the slot is free */
    void                     *ctx;
    uint32_t                  seqno;
    uint16_t                  flags[GPIO_V2_REQ_LINES];   /* bits 0..10 of the line flags */
    uint8_t                   line[GPIO_V2_REQ_LINES];
    uint8_t                   n;
    uint8_t                   pending;   /* live events in the ring, capped by GPIO_V2_EV_PER_REQ */
} req_t;

/* The ISR fills these 8-byte entries, so the ring holds the low 32 bits of the
 * timestamp; read() restores the high ones from the clock. */
typedef struct {
    uint32_t ts_us;
    uint8_t  req;
    uint8_t  idx;
    uint8_t  id;
    uint8_t  live;
} event_t;

static req_t           s_req[GPIO_V2_REQ_MAX];
static event_t         s_ring[GPIO_V2_EV_RING];
static unsigned        s_head, s_tail;
static osal_spinlock_t s_lock = OSAL_SPINLOCK_INIT;

static void edge_isr(void *arg);

/* A device callback reports failure as -1 with errno. */
static int fail(int err)
{
    errno = err;
    return -1;
}

static int ret(int rc)
{
    return rc < 0 ? fail(-rc) : rc;
}

/* ----- request table ----------------------------------------------------- */

/* Claims a slot and its lines at once, so two requests never share a line. */
static int claim(const gpio_v2_chip_t *chip, const uint32_t *offsets, unsigned n)
{
    int found = -ENOMEM;
    osal_critical_enter(&s_lock);
    for (unsigned i = 0; i < GPIO_V2_REQ_MAX && found != -EBUSY; i++) {
        const req_t *r = &s_req[i];
        if (r->ops != chip->ops || r->ctx != chip->ctx) continue;
        for (unsigned k = 0; k < r->n; k++)
            for (unsigned j = 0; j < n; j++)
                if (r->line[k] == offsets[j]) found = -EBUSY;
    }
    if (found != -EBUSY) {
        for (unsigned i = 0; i < GPIO_V2_REQ_MAX; i++) {
            req_t *r = &s_req[i];
            if (r->ops) continue;
            memset(r, 0, sizeof(*r));
            r->ops = chip->ops;
            r->ctx = chip->ctx;
            r->n   = (uint8_t)n;
            for (unsigned j = 0; j < n; j++) r->line[j] = (uint8_t)offsets[j];
            found = (int)i;
            break;
        }
    }
    osal_critical_exit(&s_lock);
    return found;
}

static void ring_drop_request(unsigned req)
{
    for (unsigned k = s_tail; k != s_head; k = (k + 1) % GPIO_V2_EV_RING)
        if (s_ring[k].req == req) s_ring[k].live = 0;
    while (s_tail != s_head && !s_ring[s_tail].live) s_tail = (s_tail + 1) % GPIO_V2_EV_RING;
}

static void release(unsigned idx)
{
    req_t *r = &s_req[idx];
    for (unsigned i = 0; i < r->n; i++)
        if (r->flags[i] & F_EDGES) r->ops->set_edge(r->ctx, r->line[i], 0, NULL, NULL);

    osal_critical_enter(&s_lock);
    ring_drop_request(idx);
    r->ops = NULL;
    osal_critical_exit(&s_lock);
}

/* ----- configuration ----------------------------------------------------- */

static int flags_check(uint64_t f)
{
    if (f & ~(uint64_t)F_KNOWN) return -EINVAL;
    if (f & F_UNSUPPORTED) return -ENOTSUP;
    if ((f & GPIO_V2_LINE_FLAG_INPUT) && (f & GPIO_V2_LINE_FLAG_OUTPUT)) return -EINVAL;
    if ((f & F_EDGES) && (f & GPIO_V2_LINE_FLAG_OUTPUT)) return -EINVAL;
    uint64_t b = f & F_BIASES;
    if (b & (b - 1)) return -EINVAL;
    if (b && !(f & (GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_OUTPUT | F_EDGES))) return -EINVAL;
    return 0;
}

/* Per-line flags and initial output values from a request's config: the
 * default flags, then each attribute for the lines in its mask, first match
 * winning as in Linux. An edge implies an input. */
static int resolve(const struct gpio_v2_line_config *c, unsigned n,
                   uint16_t *out_flags, uint64_t *out_values)
{
    for (unsigned i = 0; i < 5; i++)
        if (c->padding[i]) return -EINVAL;
    if (c->num_attrs > GPIO_V2_LINE_NUM_ATTRS_MAX) return -EINVAL;

    const uint64_t valid = (n >= 64) ? ~0ULL : (1ULL << n) - 1;
    uint64_t seen_flags = 0, seen_values = 0;
    uint64_t flags[GPIO_V2_REQ_LINES];
    for (unsigned i = 0; i < n; i++) flags[i] = c->flags;
    *out_values = 0;

    for (unsigned a = 0; a < c->num_attrs; a++) {
        const struct gpio_v2_line_config_attribute *at = &c->attrs[a];
        if (at->attr.padding || at->mask == 0 || (at->mask & ~valid)) return -EINVAL;
        if (at->attr.id == GPIO_V2_LINE_ATTR_ID_DEBOUNCE) return -ENOTSUP;
        if (at->attr.id == GPIO_V2_LINE_ATTR_ID_FLAGS) {
            for (unsigned i = 0; i < n; i++) {
                if (!(at->mask & (1ULL << i)) || (seen_flags & (1ULL << i))) continue;
                flags[i] = at->attr.flags;
                seen_flags |= 1ULL << i;
            }
        } else if (at->attr.id == GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES) {
            uint64_t fresh = at->mask & ~seen_values;
            *out_values |= at->attr.values & fresh;
            seen_values |= at->mask;
        } else {
            return -EINVAL;
        }
    }

    for (unsigned i = 0; i < n; i++) {
        if (flags[i] & F_EDGES) flags[i] |= GPIO_V2_LINE_FLAG_INPUT;
        int rc = flags_check(flags[i]);
        if (rc < 0) return rc;
        out_flags[i] = (uint16_t)flags[i];
    }
    return 0;
}

static int apply(unsigned idx, const uint16_t *fl, uint64_t values)
{
    req_t *r = &s_req[idx];
    const gpio_v2_chip_ops_t *ops = r->ops;

    for (unsigned i = 0; i < r->n; i++) {
        unsigned ln = r->line[i];
        uint16_t f  = fl[i];
        int rc;

        if (r->flags[i] & F_EDGES) {
            rc = ops->set_edge(r->ctx, ln, 0, NULL, NULL);
            if (rc < 0) return rc;
            r->flags[i] &= (uint16_t)~F_EDGES;
        }

        if (f & GPIO_V2_LINE_FLAG_OUTPUT) {
            int v = (int)((values >> i) & 1u);
            if (f & GPIO_V2_LINE_FLAG_ACTIVE_LOW) v ^= 1;
            rc = ops->set(r->ctx, ln, v);
            if (rc < 0) return rc;
            rc = ops->set_dir(r->ctx, ln, true);
            if (rc < 0) return rc;
        } else if (f & GPIO_V2_LINE_FLAG_INPUT) {
            rc = ops->set_dir(r->ctx, ln, false);
            if (rc < 0) return rc;
        }

        if (f & F_BIASES) {
            int bias = (f & GPIO_V2_LINE_FLAG_BIAS_PULL_UP)   ? GPIO_V2_BIAS_UP
                     : (f & GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN) ? GPIO_V2_BIAS_DOWN
                                                              : GPIO_V2_BIAS_NONE;
            rc = ops->set_bias(r->ctx, ln, bias);
            if (rc < 0) return rc;
        }

        r->flags[i] = (uint16_t)(f & ~F_EDGES);
        if (f & F_EDGES) {
            if (!ops->set_edge) return -ENOTSUP;
            unsigned edges = ((f & GPIO_V2_LINE_FLAG_EDGE_RISING)  ? GPIO_V2_EDGE_RISING  : 0) |
                             ((f & GPIO_V2_LINE_FLAG_EDGE_FALLING) ? GPIO_V2_EDGE_FALLING : 0);
            rc = ops->set_edge(r->ctx, ln, edges, edge_isr,
                               (void *)(uintptr_t)((idx << 8) | i));
            if (rc < 0) return rc;
            r->flags[i] = f;
        }
    }
    return 0;
}

/* ----- edge events ------------------------------------------------------- */

static void edge_isr(void *arg)
{
    unsigned a = (unsigned)(uintptr_t)arg;
    unsigned idx = a >> 8, i = a & 0xFFu;
    const req_t *r = &s_req[idx];
    if (!r->ops) return;

    uint16_t f = r->flags[i];
    unsigned id;
    if ((f & F_EDGES) == F_EDGES)
        id = r->ops->get(r->ctx, r->line[i]) > 0 ? GPIO_V2_LINE_EVENT_RISING_EDGE
                                                 : GPIO_V2_LINE_EVENT_FALLING_EDGE;
    else
        id = (f & GPIO_V2_LINE_FLAG_EDGE_RISING) ? GPIO_V2_LINE_EVENT_RISING_EDGE
                                                 : GPIO_V2_LINE_EVENT_FALLING_EDGE;

    osal_critical_enter_isr(&s_lock);
    unsigned next = (s_head + 1) % GPIO_V2_EV_RING;
    if (next != s_tail && s_req[idx].pending < GPIO_V2_EV_PER_REQ) {
        s_req[idx].pending++;
        event_t *e = &s_ring[s_head];
        e->ts_us = (uint32_t)duneos_hal_monotonic_us();
        e->req   = (uint8_t)idx;
        e->idx   = (uint8_t)i;
        e->id    = (uint8_t)id;
        e->live  = 1;
        s_head   = next;
    }
    osal_critical_exit_isr(&s_lock);

    int woken = 0;
    duneos_dev_select_notify_isr(&gpio_v2_line_driver, &woken);
    osal_yield_from_isr(woken != 0);
}

static bool line_readable(duneos_devfd_t *fd)
{
    unsigned idx = fd->priv[0];
    bool any = false;
    osal_critical_enter(&s_lock);
    for (unsigned k = s_tail; k != s_head && !any; k = (k + 1) % GPIO_V2_EV_RING)
        any = s_ring[k].live && s_ring[k].req == idx;
    osal_critical_exit(&s_lock);
    return any;
}

static ssize_t line_read(duneos_devfd_t *fd, void *buf, size_t len)
{
    unsigned idx = fd->priv[0];
    size_t room = len / sizeof(struct gpio_v2_line_event);
    if (room == 0) return fail(EINVAL);

    req_t *r = &s_req[idx];
    struct gpio_v2_line_event *out = buf;
    size_t count = 0;

    osal_critical_enter(&s_lock);
    uint64_t now = duneos_hal_monotonic_us();
    for (unsigned k = s_tail; k != s_head && count < room; k = (k + 1) % GPIO_V2_EV_RING) {
        event_t *e = &s_ring[k];
        if (!e->live || e->req != idx) continue;
        uint64_t ts = (now & ~0xFFFFFFFFULL) | e->ts_us;
        if (ts > now) ts -= 1ULL << 32;
        memset(&out[count], 0, sizeof(out[count]));
        out[count].timestamp_ns = ts * 1000u;
        out[count].id           = e->id;
        out[count].offset       = r->line[e->idx];
        out[count].seqno        = ++r->seqno;
        out[count].line_seqno   = out[count].seqno;
        e->live = 0;
        if (r->pending) r->pending--;
        count++;
    }
    while (s_tail != s_head && !s_ring[s_tail].live) s_tail = (s_tail + 1) % GPIO_V2_EV_RING;
    osal_critical_exit(&s_lock);

    if (count == 0) return fail(EAGAIN);
    return (ssize_t)(count * sizeof(struct gpio_v2_line_event));
}

/* ----- line-request fd --------------------------------------------------- */

static int line_values_get(const req_t *r, struct gpio_v2_line_values *lv)
{
    uint64_t all  = (r->n >= 64) ? ~0ULL : (1ULL << r->n) - 1;
    uint64_t mask = lv->mask ? (lv->mask & all) : all;
    uint64_t bits = 0;
    for (unsigned i = 0; i < r->n; i++) {
        if (!(mask & (1ULL << i))) continue;
        int v = r->ops->get(r->ctx, r->line[i]);
        if (v < 0) return v;
        if (r->flags[i] & GPIO_V2_LINE_FLAG_ACTIVE_LOW) v ^= 1;
        bits |= (uint64_t)(v & 1) << i;
    }
    lv->bits = bits;
    return 0;
}

static int line_values_set(const req_t *r, const struct gpio_v2_line_values *lv)
{
    uint64_t all = (r->n >= 64) ? ~0ULL : (1ULL << r->n) - 1;
    if (lv->mask == 0) return -EINVAL;
    uint64_t mask = lv->mask & all;
    for (unsigned i = 0; i < r->n; i++)
        if ((mask & (1ULL << i)) && !(r->flags[i] & GPIO_V2_LINE_FLAG_OUTPUT)) return -EPERM;
    for (unsigned i = 0; i < r->n; i++) {
        if (!(mask & (1ULL << i))) continue;
        int v = (int)((lv->bits >> i) & 1u);
        if (r->flags[i] & GPIO_V2_LINE_FLAG_ACTIVE_LOW) v ^= 1;
        int rc = r->ops->set(r->ctx, r->line[i], v);
        if (rc < 0) return rc;
    }
    return 0;
}

static int line_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    unsigned idx = fd->priv[0];
    req_t *r = &s_req[idx];
    if (!arg) return fail(EFAULT);

    switch ((unsigned)cmd) {
    case GPIO_V2_LINE_GET_VALUES_IOCTL:
        return ret(line_values_get(r, arg));
    case GPIO_V2_LINE_SET_VALUES_IOCTL:
        return ret(line_values_set(r, arg));
    case GPIO_V2_LINE_SET_CONFIG_IOCTL: {
        uint16_t fl[GPIO_V2_REQ_LINES];
        uint64_t values;
        int rc = resolve(arg, r->n, fl, &values);
        if (rc == 0) rc = apply(idx, fl, values);
        return ret(rc);
    }
    default:
        return fail(ENOTTY);
    }
}

static int line_close(duneos_devfd_t *fd)
{
    release(fd->priv[0]);
    return 0;
}

const duneos_dev_driver_t gpio_v2_line_driver = {
    .name     = "gpio-line",
    .read     = line_read,
    .ioctl    = line_ioctl,
    .close    = line_close,
    .readable = line_readable,
};

/* ----- chip fd ----------------------------------------------------------- */

static void copy_name(char *dst, const char *src)
{
    strncpy(dst, src, GPIO_MAX_NAME_SIZE - 1);
    dst[GPIO_MAX_NAME_SIZE - 1] = '\0';
}

static int get_line(const gpio_v2_chip_t *chip, struct gpio_v2_line_request *rq)
{
    unsigned n = rq->num_lines;
    if (n == 0 || n > GPIO_V2_LINES_MAX) return -EINVAL;
    if (n > GPIO_V2_REQ_LINES) return -ENOTSUP;
    for (unsigned i = 0; i < 5; i++)
        if (rq->padding[i]) return -EINVAL;
    for (unsigned i = 0; i < n; i++) {
        if (rq->offsets[i] >= chip->lines) return -EINVAL;
        for (unsigned j = 0; j < i; j++)
            if (rq->offsets[j] == rq->offsets[i]) return -EBUSY;
    }

    uint16_t fl[GPIO_V2_REQ_LINES];
    uint64_t values;
    int rc = resolve(&rq->config, n, fl, &values);
    if (rc < 0) return rc;

    int idx = claim(chip, rq->offsets, n);
    if (idx < 0) return idx;

    rc = apply((unsigned)idx, fl, values);
    if (rc == 0) {
        uint8_t slot = (uint8_t)idx;
        rc = duneos_dev_anon_open(&gpio_v2_line_driver, O_RDWR, &slot, sizeof(slot));
        if (rc >= 0) duneos_supervisor_track_fd(rc);
    }
    if (rc < 0) {
        release((unsigned)idx);
        return rc;
    }
    rq->fd = rc;
    return 0;
}

static int line_info(const gpio_v2_chip_t *chip, struct gpio_v2_line_info *li)
{
    if (li->offset >= chip->lines) return -EINVAL;
    uint32_t off = li->offset;
    memset(li, 0, sizeof(*li));
    li->offset = off;

    osal_critical_enter(&s_lock);
    for (unsigned i = 0; i < GPIO_V2_REQ_MAX; i++) {
        const req_t *r = &s_req[i];
        if (r->ops != chip->ops || r->ctx != chip->ctx) continue;
        for (unsigned k = 0; k < r->n; k++)
            if (r->line[k] == off) li->flags = r->flags[k] | GPIO_V2_LINE_FLAG_USED;
    }
    osal_critical_exit(&s_lock);
    return 0;
}

int gpio_v2_chip_ioctl(const gpio_v2_chip_t *chip, unsigned cmd, void *arg)
{
    if (cmd != GPIO_GET_CHIPINFO_IOCTL && cmd != GPIO_V2_GET_LINEINFO_IOCTL &&
        cmd != GPIO_V2_GET_LINE_IOCTL)
        return -ENOTTY;
    if (!arg) return -EFAULT;

    switch (cmd) {
    case GPIO_GET_CHIPINFO_IOCTL: {
        struct gpiochip_info *info = arg;
        memset(info, 0, sizeof(*info));
        copy_name(info->name, chip->name);
        copy_name(info->label, chip->name);
        info->lines = chip->lines;
        return 0;
    }
    case GPIO_V2_GET_LINEINFO_IOCTL:
        return line_info(chip, arg);
    default:
        return get_line(chip, arg);
    }
}
