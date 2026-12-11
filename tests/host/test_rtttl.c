/*
 * AUDIO-02 — the RTTTL note-format decoder, from the SHIPPED sdk/audio/librtttl.c
 * (which renders through the SHIPPED sdk/audio/libtone.c). Every RTTTL string is
 * CONSTRUCTED inline here (LEG-38): no artefact is read.
 */

#include "duneos/audio_decode.h"
#include "tassert.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RATE 22050u

/* ----- an in-memory byte source over a NUL-terminated RTTTL string ------- */

typedef struct {
    const char *s;
    size_t      len;
    size_t      pos;
    size_t      cap;        /* max bytes per read; 0 = no cap */
} strsrc_t;

static int str_read(void *ctx, void *dst, size_t want, size_t *got)
{
    strsrc_t *m = ctx;
    size_t avail = m->len - m->pos;
    size_t n = want < avail ? want : avail;
    if (m->cap && n > m->cap) n = m->cap;
    memcpy(dst, m->s + m->pos, n);
    m->pos += n;
    *got = n;
    return 0;
}

static int str_seek(void *ctx, long off, int whence)
{
    strsrc_t *m = ctx;
    long np = (whence == AUDIO_SEEK_SET) ? off : (long)m->pos + off;
    if (np < 0 || (size_t)np > m->len) return -EINVAL;
    m->pos = (size_t)np;
    return 0;
}

static void dec_init(audio_decoder_t *d, strsrc_t *m, const char *s, size_t cap)
{
    memset(d, 0, sizeof(*d));
    d->ops = &audio_rtttl_ops;
    d->src.read = str_read;
    d->src.seek = str_seek;
    d->src.ctx  = m;
    m->s = s;
    m->len = strlen(s);
    m->pos = 0;
    m->cap = cap;
}

static int sign_changes(const int16_t *s, size_t n)
{
    int changes = 0;
    for (size_t i = 1; i < n; i++)
        if ((s[i] < 0) != (s[i - 1] < 0)) changes++;
    return changes;
}

/* frames for a note of denominator `denom` at `bpm`, undotted. */
static uint32_t frames_for(uint32_t bpm, uint32_t denom)
{
    return (uint32_t)((uint64_t)RATE * 240u / ((uint64_t)bpm * denom));
}

/* ----- (a) defaults parsed and read back from the state ------------------ */

static void test_defaults(void)
{
    strsrc_t m;
    audio_decoder_t d;
    dec_init(&d, &m, "test:d=4,o=5,b=63:c", 0);
    pcm_format_t fmt;
    CHECK_INT(audio_open(&d, &fmt), 0);
    CHECK_INT(d.u.rtttl.d_default, 4);
    CHECK_INT(d.u.rtttl.o_default, 5);
    CHECK_INT(d.u.rtttl.bpm, 63);
    CHECK_INT(fmt.channels, 1);
    CHECK_INT(fmt.rate, RATE);
    CHECK_INT(fmt.fmt, AUDIO_FMT_S16_LE);
}

/* ----- (b) note count, per-note length, and a rest renders silence ------- */

static void test_count_and_rest(void)
{
    /* eight equal quarter notes at 120 bpm */
    strsrc_t m;
    audio_decoder_t d;
    dec_init(&d, &m, "scale:d=4,o=5,b=120:c,d,e,f,g,a,b,c6", 0);
    pcm_format_t fmt;
    CHECK_INT(audio_open(&d, &fmt), 0);

    uint32_t per = frames_for(120, 4);
    size_t total = (size_t)per * 8;
    int16_t *buf = malloc((total + 64) * sizeof(int16_t));
    CHECK(buf != NULL);
    if (!buf) return;
    size_t got = 0;
    CHECK_INT(audio_read_pcm(&d, buf, total + 64, &got), 0);
    /* eight notes of `per` frames each, exact to the integer formula */
    CHECK_INT(got, (long)total);
    size_t got2 = 0;
    CHECK_INT(audio_read_pcm(&d, buf, 8, &got2), 0);
    CHECK_INT(got2, 0);            /* clean end-of-tune */
    free(buf);

    /* a single rest renders exactly `per` all-zero frames */
    dec_init(&d, &m, "r:d=4,o=5,b=120:4p", 0);
    CHECK_INT(audio_open(&d, &fmt), 0);
    int16_t *rbuf = malloc((per + 16) * sizeof(int16_t));
    CHECK(rbuf != NULL);
    if (!rbuf) return;
    got = 0;
    CHECK_INT(audio_read_pcm(&d, rbuf, per + 16, &got), 0);
    CHECK_INT(got, (long)per);
    int nonzero = 0;
    for (size_t i = 0; i < per; i++) if (rbuf[i] != 0) nonzero++;
    CHECK_INT(nonzero, 0);
    free(rbuf);
}

/* single-note length, exact to ±1 frame */
static void one_note_len(const char *tune, uint32_t expect)
{
    strsrc_t m;
    audio_decoder_t d;
    dec_init(&d, &m, tune, 0);
    pcm_format_t fmt;
    CHECK_INT(audio_open(&d, &fmt), 0);
    int16_t *buf = malloc((expect + 64) * sizeof(int16_t));
    CHECK(buf != NULL);
    if (!buf) return;
    size_t got = 0;
    CHECK_INT(audio_read_pcm(&d, buf, expect + 64, &got), 0);
    CHECK(got + 1 >= expect && got <= expect + 1);
    free(buf);
}

/* ----- (c) a dotted note is 1.5x its base duration ----------------------- */

static void test_duration_and_dot(void)
{
    uint32_t q = frames_for(120, 4);    /* quarter */
    uint32_t e = frames_for(120, 8);    /* eighth  */
    one_note_len("x:d=4,o=5,b=120:4c", q);
    one_note_len("x:d=4,o=5,b=120:8c", e);
    one_note_len("x:d=4,o=5,b=120:4c.", q * 3u / 2u);   /* dotted quarter */
    one_note_len("x:d=4,o=5,b=120:8c.", e * 3u / 2u);   /* dotted eighth  */
}

/* ----- (d) rendered frequency matches the equal-tempered value ----------- */

static void test_frequency(void)
{
    /* one whole note 'a' at octave 5 and 60 bpm: 440<<1 = 880 Hz, 4 s long */
    strsrc_t m;
    audio_decoder_t d;
    dec_init(&d, &m, "f:d=1,o=5,b=60:a", 0);
    pcm_format_t fmt;
    CHECK_INT(audio_open(&d, &fmt), 0);
    uint32_t n = frames_for(60, 1);     /* 88200 frames = 4 s */
    int16_t *buf = malloc(n * sizeof(int16_t));
    CHECK(buf != NULL);
    if (!buf) return;
    size_t got = 0;
    CHECK_INT(audio_read_pcm(&d, buf, n, &got), 0);
    CHECK_INT(got, (long)n);

    int changes = sign_changes(buf, got);
    /* a sine crosses zero twice per cycle: ~2 * 880 * (got / RATE) */
    long expect = 2L * 880 * (long)got / (long)RATE;
    CHECK(changes >= expect - 3 && changes <= expect + 3);
    free(buf);
}

/* ----- (e) chunked read is identical to one full read -------------------- */

static void test_streaming_identity(void)
{
    const char *tune = "tune:d=8,o=5,b=140:c,e,g,8p,c6,4a,16b,p,g.";
    uint32_t cap = frames_for(1, 1); /* safe upper bound per note */
    size_t room = (size_t)cap * 16;
    int16_t *whole = malloc(room * sizeof(int16_t));
    int16_t *chunk = malloc(room * sizeof(int16_t));
    CHECK(whole && chunk);
    if (!whole || !chunk) { free(whole); free(chunk); return; }

    strsrc_t m;
    audio_decoder_t d;
    pcm_format_t fmt;

    dec_init(&d, &m, tune, 0);
    CHECK_INT(audio_open(&d, &fmt), 0);
    size_t tw = 0, got = 0;
    CHECK_INT(audio_read_pcm(&d, whole, room, &got), 0);
    tw = got;

    dec_init(&d, &m, tune, 5 /* drip bytes */);
    CHECK_INT(audio_open(&d, &fmt), 0);
    size_t tc = 0;
    for (;;) {
        got = 0;
        int rc = audio_read_pcm(&d, chunk + tc, 11, &got);
        CHECK_INT(rc, 0);
        if (got == 0) break;
        tc += got;
    }
    CHECK_INT(tw, (long)tc);
    CHECK(tw > 0);
    CHECK(memcmp(whole, chunk, tw * sizeof(int16_t)) == 0);
    free(whole);
    free(chunk);
}

/* ----- (f) a malformed note token is rejected, bounded ------------------- */

static void test_malformed(void)
{
    int16_t out[64];
    size_t got = 0;

    /* leading bad token */
    {
        strsrc_t m;
        audio_decoder_t d;
        dec_init(&d, &m, "m:d=4,o=5,b=120:z", 0);
        pcm_format_t fmt;
        CHECK_INT(audio_open(&d, &fmt), 0);
        CHECK_INT(audio_read_pcm(&d, out, 64, &got), -EINVAL);
        CHECK(m.pos <= m.len);          /* never read past the string */
    }
    /* a bad token after a good note: a big read reports the error */
    {
        strsrc_t m;
        audio_decoder_t d;
        dec_init(&d, &m, "m:d=16,o=5,b=200:c,#,e", 0);
        pcm_format_t fmt;
        CHECK_INT(audio_open(&d, &fmt), 0);
        int seen_err = 0;
        for (int i = 0; i < 1000; i++) {
            got = 0;
            int rc = audio_read_pcm(&d, out, 64, &got);
            if (rc == -EINVAL) { seen_err = 1; break; }
            CHECK_INT(rc, 0);
            if (got == 0) break;
        }
        CHECK_INT(seen_err, 1);
        CHECK(m.pos <= m.len);
    }
}

int main(void)
{
    test_defaults();
    test_count_and_rest();
    test_duration_and_dot();
    test_frequency();
    test_streaming_identity();
    test_malformed();
    return t_report("test_rtttl");
}
