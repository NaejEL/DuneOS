#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef SEEK_DATA
#define SEEK_DATA 3
#endif

/*
 * /dev/kmsg (ADR 019): reads return Linux records "pri,seq,ts_us,-;text\n", one per
 * read(), over the klog ring, which stays plain "[L][tag] text\n" lines. Deviations
 * from Linux: ts_us is the monotonic time the line was written, kept for the last
 * KLOG_STAMPS lines of this boot only (0 for older lines, a previous boot's and ROM
 * panic output); the writer's tag rides on a continuation line " TAG=<tag>\n" of the
 * same record; the facility is always 0 and pri is the severity only. A reader that
 * has caught up blocks until the next line, or gets -EAGAIN with O_NONBLOCK, as on
 * Linux (`dmesg` opens it non-blocking and stops there).
 */

/* Per-fd cursor: absolute ring position of a line start. `fresh` marks a position
 * that may sit inside a line (the oldest byte after a wrap, or a SEEK_END while a
 * line is being written): the first line is then skipped. */
typedef struct {
    size_t  pos;
    uint8_t fresh;
} klog_priv_t;

_Static_assert(sizeof(klog_priv_t) <= DUNEOS_DEV_PRIV_SIZE, "klog_priv_t too large");

#define KMSG_LINE_MAX 192

/* Sequence numbers come from counting the ring's lines from a checkpoint, so the
 * ring itself stays free of counters. */
static osal_mutex_t s_seq_lock;
static size_t       s_cp_pos;
static uint32_t     s_cp_seq;
static uint32_t     s_next_seq;

static const duneos_dev_driver_t s_drv_klog;

static void kmsg_wake(void)
{
    duneos_dev_select_notify(&s_drv_klog);
}

static int kmsg_init(void)
{
    s_seq_lock = osal_mutex_create();
    if (!s_seq_lock) return -1;
    klog_set_listener(kmsg_wake);
    return 0;
}

/* Length, newline included, of the complete line starting at pos; 0 when it is
 * still being written. */
static size_t line_len(size_t pos)
{
    size_t end = klog_ring_write_pos();
    char   chunk[64];
    size_t off = 0;

    while (pos + off < end) {
        size_t at = pos + off;
        size_t n  = klog_ring_read(&at, chunk, sizeof(chunk));
        if (n == 0) return 0;
        for (size_t i = 0; i < n; i++)
            if (chunk[i] == '\n') return off + i + 1;
        off += n;
    }
    return 0;
}

static uint32_t count_lines(size_t from, size_t to)
{
    char     chunk[64];
    uint32_t lines = 0;

    while (from < to) {
        size_t at = from;
        size_t n  = klog_ring_read(&at, chunk, sizeof(chunk));
        if (n == 0) break;
        if (from + n > to) n = to - from;
        for (size_t i = 0; i < n; i++)
            if (chunk[i] == '\n') lines++;
        from += n;
    }
    return lines;
}

/* Called with s_seq_lock held; `pos` is a line start inside the ring. */
static uint32_t seq_of(size_t pos)
{
    if (s_cp_pos < klog_ring_oldest()) {
        s_cp_pos = pos;
        s_cp_seq = s_next_seq;
    } else if (pos >= s_cp_pos) {
        s_cp_seq += count_lines(s_cp_pos, pos);
        s_cp_pos = pos;
    } else {
        return s_cp_seq - count_lines(pos, s_cp_pos);
    }
    return s_cp_seq;
}

static unsigned severity_of(char level)
{
    switch (level) {
    case 'E': return 3;
    case 'W': return 4;
    case 'D': return 7;
    default:  return 6;
    }
}

/* Append `text` as Linux does: control characters and the backslash as \xNN. */
static size_t put_escaped(char *out, size_t room, const char *text, size_t n)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c < 0x20 || c == 0x7f || c == '\\') {
            char esc[5];
            if (o + 4 > room) return (size_t)-1;
            snprintf(esc, sizeof(esc), "\\x%02x", c);
            memcpy(out + o, esc, 4);
            o += 4;
        } else {
            if (o + 1 > room) return (size_t)-1;
            out[o++] = (char)c;
        }
    }
    return o;
}

static void align_cursor(klog_priv_t *p, size_t oldest)
{
    if (p->pos < oldest) {
        p->pos   = oldest;
        p->fresh = oldest > 0;
    }
    if (p->fresh) {
        size_t n = line_len(p->pos);
        if (n == 0) return;
        p->pos  += n;
        p->fresh = 0;
    }
}

static int kmsg_open(duneos_devfd_t *fd, int flags)
{
    (void)flags;
    klog_priv_t *p = (klog_priv_t *)fd->priv;
    p->pos   = klog_ring_oldest();
    p->fresh = p->pos > 0;
    return 0;
}

static ssize_t kmsg_read(duneos_devfd_t *fd, void *buf, size_t len)
{
    klog_priv_t *p   = (klog_priv_t *)fd->priv;
    ssize_t      ret = -EAGAIN;

    osal_mutex_lock(s_seq_lock);
    align_cursor(p, klog_ring_oldest());
    size_t n = p->fresh ? 0 : line_len(p->pos);
    if (n == 0) goto out;

    char   line[KMSG_LINE_MAX];
    size_t keep = n - 1;                       /* without the newline */
    if (keep > sizeof(line)) keep = sizeof(line);
    size_t at = p->pos;
    if (klog_ring_read(&at, line, keep) != keep) {
        ret = -EIO;
        goto out;
    }

    char   level = 'I';
    const char *tag = NULL, *msg = line;
    size_t tag_len = 0, msg_len = keep;
    if (keep >= 5 && line[0] == '[' && line[2] == ']' && line[3] == '[') {
        const char *close = memchr(line + 4, ']', keep - 4);
        if (close && close + 1 < line + keep && close[1] == ' ') {
            level   = line[1];
            tag     = line + 4;
            tag_len = (size_t)(close - tag);
            msg     = close + 2;
            msg_len = keep - (size_t)(msg - line);
        }
    }

    unsigned pri = severity_of(level);
    uint32_t seq = seq_of(p->pos);

    char *out = (char *)buf;
    uint64_t ts_us = 0;
    (void)klog_line_time_us(p->pos, &ts_us);
    int   h   = snprintf(out, len, "%u,%u,%llu,-;", pri, (unsigned)seq,
                         (unsigned long long)ts_us);
    if (h < 0 || (size_t)h >= len) { ret = -EINVAL; goto out; }
    size_t o = (size_t)h;
    size_t e = put_escaped(out + o, len - o, msg, msg_len);
    if (e == (size_t)-1 || o + e + 1 > len) { ret = -EINVAL; goto out; }
    o += e;
    out[o++] = '\n';
    if (tag && tag_len > 0) {
        if (o + 5 + tag_len + 1 > len) { ret = -EINVAL; goto out; }
        memcpy(out + o, " TAG=", 5);
        memcpy(out + o + 5, tag, tag_len);
        o += 5 + tag_len;
        out[o++] = '\n';
    }

    p->pos += n;
    if (seq + 1 > s_next_seq) s_next_seq = seq + 1;
    ret = (ssize_t)o;
out:
    osal_mutex_unlock(s_seq_lock);
    return ret;
}

static bool kmsg_readable(duneos_devfd_t *fd)
{
    klog_priv_t *p = (klog_priv_t *)fd->priv;

    osal_mutex_lock(s_seq_lock);
    align_cursor(p, klog_ring_oldest());
    bool ready = !p->fresh && line_len(p->pos) != 0;
    osal_mutex_unlock(s_seq_lock);
    return ready;
}

/* Linux's kmsg lseek: SEEK_SET 0 and SEEK_DATA go to the oldest record, SEEK_END to
 * the next one to be written, SEEK_CUR 0 is a no-op; every offset is 0. */
static off_t kmsg_lseek(duneos_devfd_t *fd, off_t off, int whence)
{
    klog_priv_t *p = (klog_priv_t *)fd->priv;

    switch (whence) {
    case SEEK_SET:
        if (off != 0) return -EINVAL;
        /* fall through */
    case SEEK_DATA:
        p->pos   = klog_ring_oldest();
        p->fresh = p->pos > 0;
        return 0;
    case SEEK_END: {
        if (off != 0) return -EINVAL;
        size_t w = klog_ring_write_pos();
        char   last = '\n';
        if (w > 0) {
            size_t at = w - 1;
            if (klog_ring_read(&at, &last, 1) != 1) last = '\n';
        }
        p->pos   = w;
        p->fresh = last != '\n';
        return 0;
    }
    case SEEK_CUR:
        return off == 0 ? 0 : -EINVAL;
    default:
        return -EINVAL;
    }
}

#define RATE_TASKS 8

typedef struct {
    const void *task;
    klog_rate_t rate;
} rate_slot_t;

static rate_slot_t     s_rate[RATE_TASKS];
static unsigned        s_rate_next;
static osal_spinlock_t s_rate_mux = OSAL_SPINLOCK_INIT;

/* The budget is per task, not per fd: an app cannot widen it by opening the node again. */
static bool rate_admit(const void *task, uint32_t now_ms, uint32_t *dropped)
{
    osal_critical_enter(&s_rate_mux);
    rate_slot_t *slot = NULL;
    for (unsigned i = 0; i < RATE_TASKS; i++) {
        if (s_rate[i].task == task) {
            slot = &s_rate[i];
            break;
        }
    }
    if (!slot) {
        slot = &s_rate[s_rate_next++ % RATE_TASKS];
        slot->task = task;
        slot->rate = (klog_rate_t){0};
    }
    bool ok = klog_rate_admit(&slot->rate, now_ms, dropped);
    osal_critical_exit(&s_rate_mux);
    return ok;
}

/* A write is one record, prefixed with the writing app's name. The whole length is
 * reported as consumed, truncated or dropped, so a writer never retries. */
static ssize_t klog_write_dev(duneos_devfd_t *fd, const void *buf, size_t len)
{
    (void)fd;
    if (!buf) return -1;
    osal_task_t self = osal_task_current();
    const char *tag  = osal_task_name(self);
    if (!tag || !tag[0]) tag = "app";

    char text[KLOG_REC_TEXT_MAX + 1];
    char level;
    size_t n = klog_record_parse((const char *)buf, len, &level, text, sizeof(text));
    if (n == 0) return (ssize_t)len;

    uint32_t dropped;
    if (!rate_admit(self, (uint32_t)(duneos_hal_monotonic_us() / 1000u), &dropped)) {
        return (ssize_t)len;
    }
    if (dropped) klog_w(tag, "%u records dropped (rate limit)", (unsigned)dropped);
    switch (level) {
    case 'E': klog_e(tag, "%s", text); break;
    case 'W': klog_w(tag, "%s", text); break;
    case 'D': klog_d(tag, "%s", text); break;
    default:  klog_i(tag, "%s", text); break;
    }
    return (ssize_t)len;
}

static const duneos_dev_driver_t s_drv_klog = {
    .name  = "kmsg",
    .init  = kmsg_init,
    .open  = kmsg_open,
    .read  = kmsg_read,
    .write = klog_write_dev,
    .lseek = kmsg_lseek,
    .readable = kmsg_readable,
};

void drv_klog_register(void)
{
    duneos_dev_register(&s_drv_klog);
}

DUNEOS_DRIVER_REGISTER(5, drv_klog_register);
