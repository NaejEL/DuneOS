#include "duneos/xymodem.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define SOH 0x01
#define STX 0x02
#define EOT 0x04
#define ACK 0x06
#define NAK 0x15
#define CAN 0x18
#define SUB 0x1A

#define CRC_TRIES 16   /* 'C' first; the checksum is asked for after that (XMODEM only) */
#define PAD_MIN   3    /* BusyBox: this many trailing SUB are padding, fewer are data */

typedef enum { EV_DATA, EV_EOT, EV_CAN, EV_TIMEOUT, EV_BAD, EV_JUNK, EV_LINE } event_t;

typedef struct {
    const xym_line_t *line;
    const xym_file_t *file;
    int      ymodem;
    int      crc;
    int      open;           /* the file side holds a temporary file */
    int64_t  size;           /* -1: unknown, the SUB padding is cut as BusyBox does */
    int64_t  written;
    uint32_t held, held_last;
    uint8_t  seq;            /* the block number of the last block taken */
    uint8_t  blk_seq;
    uint32_t hdr_id;         /* the header the open file came with */
    int      blk_len;
    uint8_t  pad[64];        /* SUB fill, off the stack */
    uint8_t  buf[XYM_BLOCK_MAX + 5];
} rx_t;

const char *xym_status_text(xym_status_t s)
{
    switch (s) {
    case XYM_OK:            return "done";
    case XYM_ERR_CANCELLED: return "the sender cancelled";
    case XYM_ERR_ERRORS:    return "too many bad blocks";
    case XYM_ERR_SILENT:    return "the sender went silent";
    case XYM_ERR_FILE:      return "cannot write the file";
    case XYM_ERR_SIZE:      return "size differs from the header";
    case XYM_ERR_LINE:      return "line error";
    }
    return "error";
}

uint16_t xym_crc16(const uint8_t *p, size_t n)
{
    uint16_t crc = 0;
    while (n--) {
        crc ^= (uint16_t)(*p++ << 8);
        for (int i = 0; i < 8; i++) crc = (crc & 0x8000) ? (uint16_t)(crc << 1 ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

int xym_name_refused(const char *name)
{
    size_t n = strnlen(name, XYM_NAME_MAX + 1);
    if (n == 0 || n > XYM_NAME_MAX || name[0] == '/') return 1;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)name[i] < 0x20 || name[i] == '\\') return 1;
    for (const char *p = name; *p;) {
        const char *e = strchr(p, '/');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len == 2 && p[0] == '.' && p[1] == '.') return 1;
        p += len + (e ? 1 : 0);
        if (!e) break;
    }
    return 0;
}

static int put(rx_t *s, uint8_t b)
{
    return s->line->write(s->line->ctx, &b, 1) == 1 ? 0 : -1;
}

static void cancel(rx_t *s)
{
    for (int i = 0; i < 5; i++) put(s, CAN);
}

/* Drains the line until it is quiet. Whether anything but more EOTs was dropped. */
static int purge(rx_t *s)
{
    int other = 0;
    for (int i = 0; i < XYM_PURGE_READS; i++) {
        int n = s->line->read(s->line->ctx, s->buf, 64, XYM_QUIET_MS);
        if (n <= 0) break;
        while (n-- > 0) other |= s->buf[n] != EOT;
    }
    return other;
}

static uint32_t block_id(const rx_t *s)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < s->blk_len; i++) h = (h ^ s->buf[2 + i]) * 16777619u;
    return h;
}

static int read_exact(rx_t *s, uint8_t *p, int n)
{
    while (n > 0) {
        int got = s->line->read(s->line->ctx, p, n, XYM_BODY_MS);
        if (got <= 0) return -1;
        p += got;
        n -= got;
    }
    return 0;
}

static event_t recv_block(rx_t *s, uint32_t hdr_ms)
{
    uint8_t c;
    int size;
    unsigned junk = 0;
    for (;;) {
        if (++junk > XYM_JUNK_MAX) return EV_JUNK;
        int n = s->line->read(s->line->ctx, &c, 1, hdr_ms);
        if (n < 0) return EV_LINE;
        if (n == 0) return EV_TIMEOUT;
        if (c == SOH) { size = 128; break; }
        if (c == STX) { size = 1024; break; }
        if (c == EOT) return EV_EOT;
        if (c == CAN) {
            if (s->line->read(s->line->ctx, &c, 1, XYM_BODY_MS) == 1 && c == CAN) return EV_CAN;
        }
    }

    int total = 2 + size + (s->crc ? 2 : 1);
    if (read_exact(s, s->buf, total) != 0) return EV_BAD;
    if ((uint8_t)(s->buf[0] ^ s->buf[1]) != 0xFF) return EV_BAD;
    const uint8_t *d = s->buf + 2;
    if (s->crc) {
        uint16_t want = (uint16_t)(d[size] << 8 | d[size + 1]);
        if (xym_crc16(d, (size_t)size) != want) return EV_BAD;
    } else {
        uint8_t sum = 0;
        for (int i = 0; i < size; i++) sum = (uint8_t)(sum + d[i]);
        if (sum != d[size]) return EV_BAD;
    }
    s->blk_seq = s->buf[0];
    s->blk_len = size;
    return EV_DATA;
}

static int emit(rx_t *s, const uint8_t *p, size_t n)
{
    if (n == 0) return 0;
    if (s->file->write(s->file->ctx, p, n) != 0) return -1;
    s->written += (int64_t)n;
    return 0;
}

static int emit_pad(rx_t *s, uint32_t count)
{
    memset(s->pad, SUB, sizeof(s->pad));
    while (count) {
        uint32_t n = count < sizeof(s->pad) ? count : (uint32_t)sizeof(s->pad);
        if (emit(s, s->pad, n) != 0) return -1;
        count -= n;
    }
    return 0;
}

static int deliver(rx_t *s, const uint8_t *p, int n)
{
    if (s->size >= 0) {
        int64_t left = s->size - s->written;
        if (left <= 0) return 0;
        return emit(s, p, (size_t)(left < n ? left : n));
    }
    int t = 0;
    while (t < n && p[n - 1 - t] == SUB) t++;
    if (t == n) {
        s->held += (uint32_t)n;
        s->held_last = (uint32_t)n;
        return 0;
    }
    if (emit_pad(s, s->held) != 0) return -1;
    s->held = s->held_last = (uint32_t)t;
    return emit(s, p, (size_t)(n - t));
}

static int finish_file(rx_t *s)
{
    if (s->size < 0) {
        uint32_t pad = s->held_last >= PAD_MIN ? s->held - s->held_last : s->held;
        if (emit_pad(s, pad) != 0) return XYM_ERR_FILE;
    } else if (s->written != s->size) {
        return XYM_ERR_SIZE;
    }
    int rc = s->file->commit(s->file->ctx);
    s->open = 0;
    return rc == 0 ? XYM_OK : XYM_ERR_FILE;
}

static void drop_file(rx_t *s)
{
    if (s->open) s->file->abort(s->file->ctx);
    s->open = 0;
}

static int begin_file(rx_t *s, const char *name, int64_t size)
{
    s->size = size;
    s->written = 0;
    s->held = s->held_last = 0;
    s->seq = 0;
    if (s->file->open(s->file->ctx, name, size) != 0) return -1;
    s->open = 1;
    return 0;
}

/* The header block of a YMODEM file: the name, then the length in decimal. */
static int parse_header(const rx_t *s, const char **name, int64_t *size)
{
    const uint8_t *d = s->buf + 2;
    const uint8_t *nul = memchr(d, 0, (size_t)s->blk_len);
    if (!nul) return -1;
    *name = (const char *)d;
    *size = -1;
    const uint8_t *q = nul + 1;
    if (q < d + s->blk_len && *q >= '0' && *q <= '9') {
        int64_t v = 0;
        for (; q < d + s->blk_len && *q >= '0' && *q <= '9'; q++) {
            v = v * 10 + (*q - '0');
            if (v > 0x7fffffffLL) return -1;
        }
        *size = v;
    }
    return 0;
}

static xym_status_t fail(rx_t *s, xym_status_t why, int tell_sender)
{
    if (tell_sender) cancel(s);
    drop_file(s);
    return why;
}

/* One file (XMODEM) or the whole batch (YMODEM), in the one loop that owns the
 * handshake, the error counts and the timeouts. */
static xym_status_t run(rx_t *s, int *files)
{
    int started = 0, tries = 0, errors = 0, silent = 0, eot = 0;
    int want_header = s->ymodem;   /* YMODEM: block 0 comes first */
    int skip_start = 0;

    for (;;) {
        uint32_t hdr_ms = XYM_HDR_MS;
        if (!started) {
            if (tries >= XYM_START_TRIES) return fail(s, XYM_ERR_SILENT, 1);
            if (!skip_start) {
                int crc = s->ymodem || tries < CRC_TRIES;
                s->crc = crc;
                if (put(s, crc ? 'C' : NAK) != 0) return fail(s, XYM_ERR_LINE, 0);
                tries++;
            }
            skip_start = 0;
            hdr_ms = XYM_START_MS;
        }

        event_t ev = recv_block(s, hdr_ms);
        if (ev == EV_LINE) return fail(s, XYM_ERR_LINE, 0);
        if (ev == EV_CAN) return fail(s, XYM_ERR_CANCELLED, 0);

        if (ev == EV_TIMEOUT) {
            if (started) {
                if (++silent >= XYM_SILENT_MAX) return fail(s, XYM_ERR_SILENT, 1);
                if (put(s, NAK) != 0) return fail(s, XYM_ERR_LINE, 0);
            }
            continue;
        }
        silent = 0;

        if (ev == EV_JUNK) {   /* nothing to drain: the line is still talking, the next wait counts too */
            if (++errors >= XYM_ERRORS_MAX) return fail(s, XYM_ERR_ERRORS, 1);
            if (started && put(s, NAK) != 0) return fail(s, XYM_ERR_LINE, 0);
            continue;
        }

        /* An EOT comes alone: one with bytes behind it is a piece of a block whose start was lost. */
        if (ev == EV_BAD || (ev == EV_EOT && purge(s))) {
            purge(s);
            if (++errors >= XYM_ERRORS_MAX) return fail(s, XYM_ERR_ERRORS, 1);
            if (started && put(s, NAK) != 0) return fail(s, XYM_ERR_LINE, 0);
            continue;
        }

        if (ev == EV_EOT) {
            if (want_header) {
                if (put(s, ACK) != 0 || put(s, 'C') != 0) return fail(s, XYM_ERR_LINE, 0);
                continue;
            }
            started = 1;
            if (!eot) {
                eot = 1;
                if (put(s, NAK) != 0) return fail(s, XYM_ERR_LINE, 0);
                continue;
            }
            int rc = finish_file(s);
            if (rc != XYM_OK) return fail(s, (xym_status_t)rc, 1);
            if (put(s, ACK) != 0) return XYM_ERR_LINE;
            if (!s->ymodem) return XYM_OK;
            (*files)++;
            want_header = 1;
            started = 0; tries = 0; errors = 0; eot = 0;
            if (put(s, 'C') != 0) return XYM_ERR_LINE;
            tries = 1;
            skip_start = 1;
            continue;
        }

        started = 1;
        eot = 0;

        if (want_header) {
            if (s->blk_seq != 0) {
                purge(s);
                if (++errors >= XYM_ERRORS_MAX) return fail(s, XYM_ERR_ERRORS, 1);
                put(s, NAK);
                continue;
            }
            const char *name;
            int64_t size;
            if (s->buf[2] == 0) {
                put(s, ACK);
                return XYM_OK;
            }
            if (parse_header(s, &name, &size) != 0 || xym_name_refused(name))
                return fail(s, XYM_ERR_FILE, 1);
            if (begin_file(s, name, size) != 0) return fail(s, XYM_ERR_FILE, 1);
            s->hdr_id = block_id(s);
            want_header = 0;
            errors = 0;
            if (put(s, ACK) != 0 || put(s, 'C') != 0) return fail(s, XYM_ERR_LINE, 0);
            continue;
        }

        /* A sender one step ahead has passed on to its next file: what follows is not this one's. */
        uint8_t next = (uint8_t)(s->seq + 1);
        int past_end = s->blk_seq == next && s->size >= 0 && s->written >= s->size;
        int other_header = s->ymodem && s->blk_seq == 0 && s->seq == 0 && block_id(s) != s->hdr_id;
        if (past_end || other_header) return fail(s, XYM_ERR_SIZE, 1);

        if (s->blk_seq == next) {
            if (deliver(s, s->buf + 2, s->blk_len) != 0) return fail(s, XYM_ERR_FILE, 1);
            s->seq = next;
            errors = 0;
            if (put(s, ACK) != 0) return fail(s, XYM_ERR_LINE, 0);
        } else if (s->blk_seq == s->seq) {
            if (put(s, ACK) != 0) return fail(s, XYM_ERR_LINE, 0);
            if (s->ymodem && s->seq == 0 && put(s, 'C') != 0) return fail(s, XYM_ERR_LINE, 0);
        } else {
            purge(s);
            if (++errors >= XYM_ERRORS_MAX) return fail(s, XYM_ERR_ERRORS, 1);
            if (put(s, NAK) != 0) return fail(s, XYM_ERR_LINE, 0);
        }
    }
}

xym_status_t xym_recv_xmodem(const xym_line_t *line, const xym_file_t *file, const char *name)
{
    rx_t *s = calloc(1, sizeof(*s));
    if (!s) return XYM_ERR_FILE;
    s->line = line;
    s->file = file;
    int files = 0;
    xym_status_t st = begin_file(s, name, -1) != 0 ? XYM_ERR_FILE : run(s, &files);
    free(s);
    return st;
}

xym_status_t xym_recv_batch(const xym_line_t *line, const xym_file_t *file, int *files)
{
    rx_t *s = calloc(1, sizeof(*s));
    if (!s) return XYM_ERR_FILE;
    s->line = line;
    s->file = file;
    s->ymodem = 1;
    s->crc = 1;
    *files = 0;
    xym_status_t st = run(s, files);
    free(s);
    return st;
}
