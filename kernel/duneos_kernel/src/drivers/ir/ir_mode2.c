#include "ir_mode2.h"

#include "duneos/lirc_ioctl.h"

static uint32_t clamp_us(uint32_t us)
{
    return us > LIRC_VALUE_MASK ? LIRC_VALUE_MASK : us;
}

void ir_mode2_init(ir_mode2_t *m, uint32_t *buf, size_t cap, bool active_low)
{
    m->buf        = buf;
    m->cap        = cap;
    m->head       = 0;
    m->tail       = 0;
    m->count      = 0;
    m->active_low = active_low;
    m->pending    = false;
    m->dropping   = false;
    m->pend       = 0;
    m->resume     = false;
    m->woken      = false;
}

void ir_mode2_set_resume(ir_mode2_t *m, bool on)
{
    m->resume = on;
}

bool ir_mode2_wake_due(ir_mode2_t *m, size_t threshold)
{
    if (threshold == 0 || m->woken || m->count < threshold) return false;
    m->woken = true;
    return true;
}

static void push(ir_mode2_t *m, uint32_t word)
{
    /* A frame that starts on a ring still full of the last OVERFLOW is lost
     * whole: that marker already tells the reader samples are missing. */
    if (m->dropping && m->resume && m->count <= m->cap / 2) m->dropping = false;
    if (m->dropping || m->count >= m->cap) return;
    if (m->count + 1 >= m->cap) {
        word = LIRC_MODE2_OVERFLOW;
        m->dropping = true;
    }
    m->buf[m->head] = word;
    m->head = (m->head + 1) % m->cap;
    m->count++;
}

void ir_mode2_feed(ir_mode2_t *m, int level, uint32_t duration_us)
{
    if (duration_us == 0) return;
    bool low = (level == 0);
    uint32_t type = (low == m->active_low) ? LIRC_MODE2_PULSE : LIRC_MODE2_SPACE;

    if (m->pending && LIRC_MODE2(m->pend) == type) {
        uint32_t sum = LIRC_VALUE(m->pend) + clamp_us(duration_us);
        m->pend = type | clamp_us(sum);
        return;
    }
    if (m->pending) push(m, m->pend);
    m->pend    = type | clamp_us(duration_us);
    m->pending = true;
}

void ir_mode2_end(ir_mode2_t *m, uint32_t timeout_us)
{
    if (m->dropping) {
        m->dropping = false;
        m->pending  = false;
        return;
    }
    if (!m->pending) return;
    push(m, m->pend);
    m->pending = false;
    push(m, LIRC_MODE2_TIMEOUT | clamp_us(timeout_us));
    /* An OVERFLOW raised by this flush already closes the frame: the next one
     * must not inherit the drop. */
    m->dropping = false;
}

size_t ir_mode2_count(const ir_mode2_t *m)
{
    return m->count;
}

size_t ir_mode2_pop(ir_mode2_t *m, uint32_t *out, size_t max)
{
    size_t n = 0;
    while (n < max && m->count > 0) {
        out[n++] = m->buf[m->tail];
        m->tail = (m->tail + 1) % m->cap;
        m->count--;
    }
    if (m->woken && m->count == 0) m->woken = false;
    return n;
}
