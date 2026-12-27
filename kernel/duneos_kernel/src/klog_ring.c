#include "duneos/klog_ring.h"
#include "duneos/klog.h"

#include <stdio.h>
#include <string.h>

static uint32_t check_word(uint32_t capacity)
{
    uint32_t h = KLOG_RING_MAGIC * 0x9E3779B1u;
    h ^= (KLOG_RING_VERSION << 7) + 0x85EBCA6Bu;
    h = (h << 13) | (h >> 19);
    h ^= capacity * 0xC2B2AE35u;
    return h ^ 0x5A17C0DEu;
}

bool klog_ring_hdr_ok(const klog_ring_hdr_t *h, uint32_t capacity)
{
    return h->magic == KLOG_RING_MAGIC
        && h->version == KLOG_RING_VERSION
        && h->capacity == capacity
        && h->check == check_word(capacity);
}

void klog_ring_hdr_reset(klog_ring_hdr_t *h, uint32_t capacity)
{
    h->magic     = KLOG_RING_MAGIC;
    h->version   = KLOG_RING_VERSION;
    h->capacity  = capacity;
    h->check     = check_word(capacity);
    h->write_abs = 0;
    h->boot_abs  = 0;
    h->prev_abs  = 0;
}

bool klog_ring_attach(const klog_ring_t *r)
{
    if (!klog_ring_hdr_ok(r->hdr, r->capacity)) {
        klog_ring_hdr_reset(r->hdr, r->capacity);
        return false;
    }
    /* A reset can cut a line short: closed here, the next boot's first line is its own. */
    size_t w = r->hdr->write_abs;
    if (w > 0 && r->data[(w - 1) % r->capacity] != '\n') klog_ring_put(r, '\n');
    r->hdr->prev_abs = r->hdr->boot_abs;
    r->hdr->boot_abs = r->hdr->write_abs;
    return true;
}

void klog_ring_put(const klog_ring_t *r, char c)
{
    r->data[r->hdr->write_abs % r->capacity] = c;
    r->hdr->write_abs++;
}

void klog_ring_append(const klog_ring_t *r, const char *data, size_t len)
{
    for (size_t i = 0; i < len; i++) klog_ring_put(r, data[i]);
}

size_t klog_ring_pos_write(const klog_ring_t *r)
{
    return r->hdr->write_abs;
}

size_t klog_ring_pos_oldest(const klog_ring_t *r)
{
    size_t w = r->hdr->write_abs;
    return (w > r->capacity) ? (w - r->capacity) : 0;
}

size_t klog_ring_copy(const klog_ring_t *r, size_t *abs_pos, char *buf,
                      size_t max_len)
{
    size_t oldest = klog_ring_pos_oldest(r);
    size_t newest = klog_ring_pos_write(r);

    if (*abs_pos < oldest || *abs_pos > newest) *abs_pos = oldest;

    size_t avail = newest - *abs_pos;
    size_t n     = (avail < max_len) ? avail : max_len;
    if (n == 0) return 0;

    size_t start = *abs_pos % r->capacity;
    size_t first = r->capacity - start;
    if (first > n) first = n;
    memcpy(buf, r->data + start, first);
    if (first < n) memcpy(buf + first, r->data, n - first);
    *abs_pos += n;
    return n;
}

static uint64_t number(const char *line, size_t n, size_t *i)
{
    uint64_t v = 0;
    while (*i < n && line[*i] >= '0' && line[*i] <= '9') v = v * 10 + (uint64_t)(line[(*i)++] - '0');
    return v;
}

/* "I (335) cpu_start: text", as the SDK writes its lines before the kernel runs, and its
 * watchdog in an interrupt. Any other shape (a panic, an assert) is a line with no head. */
static void sdk_head_parse(const char *line, size_t n, klog_head_t *out)
{
    if (n < 8 || !memchr("EWIDV", line[0], 5) || line[1] != ' ' || line[2] != '(') return;
    size_t   i  = 3;
    uint64_t ms = number(line, n, &i);
    if (i == 3 || i > 13 || i + 2 >= n || line[i] != ')' || line[i + 1] != ' ') return;

    size_t tag = i + 2, end = tag;
    while (end < n && line[end] > ' ' && line[end] != ':') end++;
    if (end == tag || end - tag > 32 || end + 1 >= n || line[end] != ':' || line[end + 1] != ' ') return;

    out->level   = line[0] == 'V' ? 'D' : line[0];
    out->timed   = true;
    out->ms      = ms;
    out->tag     = (uint16_t)tag;
    out->tag_len = (uint16_t)(end - tag);
    out->text    = (uint16_t)(end + 2);
}

void klog_head_parse(const char *line, size_t n, klog_head_t *out)
{
    memset(out, 0, sizeof(*out));
    out->level = 'I';
    if (n < 5 || line[0] != '[' || line[2] != ']') {
        sdk_head_parse(line, n, out);
        return;
    }

    size_t   i  = 3;
    uint64_t ms = number(line, n, &i);
    if (i == 3 || i >= n || line[i] != '[') return;
    const char *close = memchr(line + i, ']', n - i);
    if (!close || close + 1 >= line + n || close[1] != ' ') return;

    out->level   = line[1];
    out->timed   = true;
    out->ms      = ms;
    out->tag     = (uint16_t)(i + 1);
    out->tag_len = (uint16_t)(close - (line + i + 1));
    out->text    = (uint16_t)(close + 2 - line);
}

static char at(const klog_ring_t *r, size_t pos)
{
    return r->data[pos % r->capacity];
}

/* A head is "[L]", up to 20 digits, "[tag] ": a longer tag only loses the line's time. */
#define HEAD_MAX 72

static size_t read_head(const klog_ring_t *r, size_t pos, size_t end, char *buf, klog_head_t *h)
{
    size_t n = 0;
    while (n < HEAD_MAX && pos + n < end && at(r, pos + n) != '\n') {
        buf[n] = at(r, pos + n);
        n++;
    }
    klog_head_parse(buf, n, h);
    return n;
}

uint64_t klog_ring_line_ms(const klog_ring_t *r, size_t pos, size_t floor)
{
    size_t end = klog_ring_pos_write(r);
    char   buf[HEAD_MAX];
    for (;;) {
        klog_head_t h;
        read_head(r, pos, end, buf, &h);
        if (h.timed) return h.ms;
        if (pos <= floor) return 0;
        pos--;                                  /* the newline of the line before */
        while (pos > floor && at(r, pos - 1) != '\n') pos--;
    }
}

bool klog_ring_is_line_start(const klog_ring_t *r, size_t pos)
{
    return pos == 0 || (pos > klog_ring_pos_oldest(r) && at(r, pos - 1) == '\n');
}

size_t klog_ring_line_start(const klog_ring_t *r, size_t pos, size_t end)
{
    size_t oldest = klog_ring_pos_oldest(r);
    if (pos < oldest) pos = oldest;
    if (klog_ring_is_line_start(r, pos)) return pos;
    while (pos < end && at(r, pos) != '\n') pos++;
    return pos < end ? pos + 1 : end;
}

bool klog_ring_prev(const klog_ring_t *r, size_t *start, size_t *end)
{
    *end   = r->hdr->boot_abs;
    *start = klog_ring_line_start(r, r->hdr->prev_abs, *end);
    return *start < *end;
}

size_t klog_ring_prev_piece(const klog_ring_t *r, uint32_t *cursor, char *buf, size_t n)
{
    size_t start, end;
    if (!klog_ring_prev(r, &start, &end)) return 0;
    size_t pos = *cursor;
    if (pos < start) pos = start;               /* this boot has overwritten the rest */
    if (pos >= end) return 0;

    size_t o = 0;
    if (pos == start || at(r, pos - 1) == '\n') {
        char        head[HEAD_MAX];
        klog_head_t h;
        read_head(r, pos, end, head, &h);
        uint64_t ms = h.timed ? h.ms : klog_ring_line_ms(r, pos, start);
        o = (size_t)snprintf(buf, n, "[%5lu.%03u000] ", (unsigned long)(ms / 1000u),
                             (unsigned)(ms % 1000u));
        if (h.tag_len) o += (size_t)snprintf(buf + o, n - o, "%.*s: ", h.tag_len < 32 ? h.tag_len : 32,
                                             head + h.tag);
        pos += h.text;
    }
    while (o < n && pos < end) {
        char c = at(r, pos++);
        buf[o++] = c;
        if (c == '\n') break;
    }
    *cursor = (uint32_t)pos;
    return o;
}

static char level_of(int n)
{
    if (n <= 3) return 'E';
    if (n == 4) return 'W';
    if (n <= 6) return 'I';
    return 'D';
}

size_t klog_record_parse(const char *buf, size_t len, char *level, char *out, size_t outsz)
{
    *level = 'I';
    if (outsz == 0) return 0;
    out[0] = '\0';
    if (!buf) return 0;

    if (len >= 3 && buf[0] == '<' && buf[1] >= '0' && buf[1] <= '7' && buf[2] == '>') {
        *level = level_of(buf[1] - '0');
        buf += 3;
        len -= 3;
    }
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) len--;

    size_t cap = outsz - 1;
    if (cap > KLOG_REC_TEXT_MAX) cap = KLOG_REC_TEXT_MAX;
    size_t n = len < cap ? len : cap;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)buf[i];
        out[i] = (c < 0x20 || c == 0x7f) ? ' ' : (char)c;
    }
    out[n] = '\0';
    return n;
}

bool klog_rate_admit(klog_rate_t *r, uint32_t now_ms, uint32_t *dropped)
{
    *dropped = 0;
    if (!r->started || (uint32_t)(now_ms - r->window_start_ms) >= KLOG_RATE_WINDOW_MS) {
        r->started         = true;
        r->window_start_ms = now_ms;
        r->used            = 0;
    }
    if (r->used >= KLOG_RATE_MAX) {
        r->dropped++;
        return false;
    }
    r->used++;
    *dropped   = r->dropped;
    r->dropped = 0;
    return true;
}
