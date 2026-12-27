#include "bala_rec.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "duneos/abi.h"

void bala_recw_init(bala_recw_t *w, const bala_rec_io_t *io, const bala_conf_t *conf, const float K[BALA_NX],
                    const char *build, bala_ring_t *ring, char *buf)
{
    memset(w, 0, sizeof(*w));
    w->io = *io;
    w->conf = conf;
    for (int i = 0; i < BALA_NX; i++) w->K[i] = K[i];
    w->build = build;
    w->ring = ring;
    w->buf = buf;
    w->cap = (unsigned)bala_rec_buf_bytes(conf);
    w->fd = -1;
    w->path[0] = '-';
}

void bala_recw_note(bala_recw_t *w, const char *note)
{
    w->note = note;
}

static void say(bala_recw_t *w, const char *line)
{
    if (w->io.log) w->io.log(w->io.ctx, line);
}

static void fail(bala_recw_t *w, const char *step, int err)
{
    char line[64];
    snprintf(line, sizeof(line), "bala: rec failed: %s errno %d", step, err < 0 ? -err : err);
    say(w, line);
    if (w->fd >= 0) (void)w->io.close(w->io.ctx, w->fd);
    w->fd = -1;
    w->state = BALA_REC_FAILED;
}

static bool flush(bala_recw_t *w)
{
    if (w->len == 0) return true;
    bool ok = true;
    if (w->fd >= 0) {
        int n = w->io.write(w->io.ctx, w->fd, w->buf, w->len);
        if (n != (int)w->len) {
            fail(w, "write", n < 0 ? n : EIO);
            ok = false;
        }
    }
    if (w->io.live) {
        for (unsigned off = 0; off < w->len; off += BALA_REC_LIVE_PIECE) {
            unsigned n = w->len - off;
            w->io.live(w->io.ctx, w->buf + off, n < BALA_REC_LIVE_PIECE ? n : BALA_REC_LIVE_PIECE);
        }
    }
    if (w->fd >= 0) w->part_bytes += w->len;
    w->len = 0;
    return ok;
}

static void put(bala_recw_t *w, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void put(bala_recw_t *w, const char *fmt, ...)
{
    if (w->len + BALA_REC_ROW_MAX > w->cap && !flush(w)) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(w->buf + w->len, w->cap - w->len, fmt, ap);
    va_end(ap);
    if (n > 0 && (unsigned)n < w->cap - w->len) w->len += (unsigned)n;
}

static int micro(char *b, size_t n, float v)
{
    int m = (int)(v >= 0.0f ? v * 1e6f + 0.5f : v * 1e6f - 0.5f);
    int a = m < 0 ? -m : m;
    return snprintf(b, n, "%s%d.%06d", m < 0 ? "-" : "", a / 1000000, a % 1000000);
}

/* The conf text is made at the tail of the buffer and copied forward with a `# ` in front of each
 * line: the copy never overtakes the text because BALA_REC_BUF_MIN leaves room for the prefixes. */
static void header(bala_recw_t *w)
{
    char *text = w->buf + w->cap - BALA_CONF_TEXT_MAX;
    int n = bala_conf_write(w->conf, text, BALA_CONF_TEXT_MAX);
    if (n < 0) {
        fail(w, "header", -n);
        return;
    }
    w->live_hdr = true;
    w->len = (unsigned)snprintf(w->buf, w->cap, "# bala run %04u part %u\n# conf\n", w->run, w->part);
    const char *in = text;
    const char *end = text + n;
    while (in < end) {
        const char *nl = memchr(in, '\n', (size_t)(end - in));
        size_t ln = nl ? (size_t)(nl - in) + 1 : (size_t)(end - in);
        w->buf[w->len++] = '#';
        w->buf[w->len++] = ' ';
        memmove(w->buf + w->len, in, ln);
        w->len += (unsigned)ln;
        in += ln;
    }
    (void)flush(w);
    char k[BALA_NX][16];
    for (int i = 0; i < BALA_NX; i++) micro(k[i], sizeof(k[i]), w->K[i]);
    put(w, "# build %s\n# version %s\n# abi %d\n# rate_hz %d\n", w->build, DUNEOS_VERSION_STRING,
        DUNEOS_ABI_VERSION, w->conf->rate_hz);
    put(w, "# K %s %s %s %s %s\n", k[0], k[1], k[2], k[3], k[4]);
    if (w->note && w->note[0]) put(w, "# conf_note %s\n", w->note);
    put(w, "t_ms,mode,fault,lean_cdeg,rate_cdps,pos_mm,vel_mmps,u_l,u_r,c_l,c_r,gain_pct,"
           "trim_user_cdeg,trim_learned_cdeg,cmd_speed,cmd_turn,src,dt_us\n");
    (void)flush(w);
}

static bool open_part(bala_recw_t *w)
{
    for (;;) {
        snprintf(w->path, sizeof(w->path), BALA_REC_DIR "/%04u-%u.csv", w->run, w->part);
        int fd = w->io.open(w->io.ctx, w->path);
        if (fd >= 0) {
            w->fd = fd;
            break;
        }
        if (fd != -EEXIST || w->part > 0 || w->run >= 9999) {
            fail(w, "open", fd);
            return false;
        }
        w->run++;
    }
    char line[64];
    snprintf(line, sizeof(line), "bala: rec %s", w->path);
    say(w, line);
    w->part_bytes = 0;
    w->part_rows = 0;
    w->since_sync = 0;
    header(w);
    return w->state != BALA_REC_FAILED;
}

void bala_recw_open(bala_recw_t *w)
{
    if (!w->io.is_dir(w->io.ctx, "/sd")) {
        say(w, "bala: rec skipped: no SD");
        w->state = BALA_REC_SKIPPED;
        return;
    }
    int rc = w->io.mkdir(w->io.ctx, BALA_REC_DIR);
    if (rc == 0 && !w->io.is_dir(w->io.ctx, BALA_REC_DIR)) rc = -EIO;
    if (rc < 0 && rc != -EEXIST) {
        fail(w, "mkdir", rc);
        return;
    }
    w->state = BALA_REC_ON;
    (void)open_part(w);
}

static void row(bala_recw_t *w, const bala_rec_sample_t *s)
{
    put(w, "%u,%s,%u,%d,%d,%d,%d,%d,%d,%d,%d,%u,%d,%d,%d,%d,%u,%u\n", (unsigned)s->t_ms,
        bala_mode_name((bala_mode_t)s->mode), (unsigned)s->fault, s->lean_cdeg, s->rate_cdps, s->pos_mm,
        s->vel_mmps, s->u_l, s->u_r, s->c_l, s->c_r, (unsigned)s->gain_pct, s->trim_user_cdeg,
        s->trim_learned_cdeg, s->cmd_speed, s->cmd_turn, (unsigned)s->src, (unsigned)s->dt_us);
    w->rows++;
    w->part_rows++;
    w->since_sync++;
}

static bool sync_file(bala_recw_t *w)
{
    w->since_sync = 0;
    int fd = w->io.reopen(w->io.ctx, w->fd, w->path);
    if (fd < 0) {
        w->fd = -1;
        fail(w, "sync", fd);
        return false;
    }
    w->fd = fd;
    return true;
}

static void end_part(bala_recw_t *w, bool last)
{
    if (last) put(w, "# end rows=%u drops=%u\n", w->part_rows, (unsigned)bala_ring_drops(w->ring));
    else put(w, "# cont\n");
    bool kept = w->fd >= 0;
    if (!flush(w)) return;
    if (kept) {
        int rc = w->io.close(w->io.ctx, w->fd);
        w->fd = -1;
        if (rc < 0) {
            fail(w, "close", rc);
            return;
        }
    }
    if (last) {
        char line[96];
        snprintf(line, sizeof(line), "bala: rec %s closed rows=%u drops=%u", w->path, w->part_rows, (unsigned)bala_ring_drops(w->ring));
        say(w, line);
    }
}

void bala_recw_service(bala_recw_t *w)
{
    bool live_only = w->state == BALA_REC_SKIPPED || w->state == BALA_REC_FAILED;
    if (w->state != BALA_REC_ON && !(live_only && w->io.live)) return;
    if (live_only && !w->live_hdr) {
        header(w);
    }
    unsigned limit = (unsigned)w->conf->rec_chunk;
    bala_rec_sample_t s;
    /* A tick that finds more than a quarter of the ring waiting writes another chunk, up to
     * BALA_REC_CHUNKS_MAX: the interface may turn slower than the control rate fills one chunk. */
    for (unsigned k = 0; k < BALA_REC_CHUNKS_MAX; k++) {
        w->len = 0;
        while (w->len + BALA_REC_ROW_MAX <= limit && bala_ring_pop(w->ring, &s)) row(w, &s);
        if (!flush(w)) return;
        if ((__atomic_load_n(&w->ring->head, __ATOMIC_ACQUIRE) - w->ring->tail) * 4u < w->ring->cap) break;
    }
    if (w->fd >= 0 && w->io.reopen && w->since_sync * 1000u >= (unsigned)w->conf->rate_hz * BALA_REC_SYNC_MS &&
        !sync_file(w))
        return;
    if (live_only || w->part_bytes < (unsigned)w->conf->rec_split_kb * 1024u) return;
    end_part(w, false);
    if (w->state != BALA_REC_ON) return;
    w->part++;
    (void)open_part(w);
}

void bala_recw_close(bala_recw_t *w)
{
    if (w->state == BALA_REC_OFF || w->state == BALA_REC_CLOSED) return;
    bala_rec_sample_t s;
    w->len = 0;
    while (bala_ring_pop(w->ring, &s)) row(w, &s);
    end_part(w, true);
    if (w->state == BALA_REC_ON) w->state = BALA_REC_CLOSED;
}

void bala_recw_sync(bala_recw_t *w)
{
    if (w->state != BALA_REC_ON) return;
    bala_rec_sample_t s;
    for (;;) {
        w->len = 0;
        while (w->len + BALA_REC_ROW_MAX <= (unsigned)w->conf->rec_chunk && bala_ring_pop(w->ring, &s)) row(w, &s);
        if (w->len == 0) break;
        if (!flush(w)) return;
    }
    if (w->fd >= 0 && w->io.reopen) (void)sync_file(w);
}

size_t bala_live_cut(const char *p, size_t n)
{
    const char *nl = memchr(p, '\n', n);
    return nl ? (size_t)(nl + 1 - p) : n;
}
