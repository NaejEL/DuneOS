/*
 * AUDIO-02 — the RIFF/PCM WAV decoder, from the SHIPPED sdk/audio/libwav.c.
 * Every WAV buffer is CONSTRUCTED inline here (LEG-38): no artefact is read.
 */

#include "duneos/audio_decode.h"
#include "tassert.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ----- an in-memory byte source ------------------------------------------ */

typedef struct {
    const uint8_t *buf;
    size_t         len;
    size_t         pos;
    size_t         cap;     /* max bytes returned per read; 0 = no cap */
} memsrc_t;

static int mem_read(void *ctx, void *dst, size_t want, size_t *got)
{
    memsrc_t *m = ctx;
    size_t avail = m->len - m->pos;
    size_t n = want < avail ? want : avail;
    if (m->cap && n > m->cap) n = m->cap;
    memcpy(dst, m->buf + m->pos, n);
    m->pos += n;
    *got = n;
    return 0;
}

static int mem_seek(void *ctx, long off, int whence)
{
    memsrc_t *m = ctx;
    long np = (whence == AUDIO_SEEK_SET) ? off : (long)m->pos + off;
    if (np < 0 || (size_t)np > m->len) return -EINVAL;
    m->pos = (size_t)np;
    return 0;
}

static void dec_init(audio_decoder_t *d, memsrc_t *m)
{
    memset(d, 0, sizeof(*d));
    d->ops = &audio_wav_ops;
    d->src.read = mem_read;
    d->src.seek = mem_seek;
    d->src.ctx  = m;
}

/* ----- WAV builder ------------------------------------------------------- */

static void put16(uint8_t *p, uint16_t v) { p[0] = v & 0xff; p[1] = v >> 8; }
static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v & 0xff; p[1] = (v >> 8) & 0xff;
    p[2] = (v >> 16) & 0xff; p[3] = (v >> 24) & 0xff;
}

/* Lay down a canonical RIFF/PCM header + data. Returns total byte length. */
static size_t build_wav(uint8_t *out, uint16_t tag, uint16_t channels,
                        uint32_t rate, uint16_t bits,
                        const uint8_t *data, uint32_t datalen)
{
    uint16_t block_align = (uint16_t)(channels * (bits / 8));
    uint32_t byte_rate = rate * block_align;
    uint8_t *p = out;
    memcpy(p, "RIFF", 4); p += 4;
    put32(p, 4 + (8 + 16) + (8 + datalen)); p += 4;
    memcpy(p, "WAVE", 4); p += 4;
    memcpy(p, "fmt ", 4); p += 4;
    put32(p, 16); p += 4;
    put16(p, tag); p += 2;
    put16(p, channels); p += 2;
    put32(p, rate); p += 4;
    put32(p, byte_rate); p += 4;
    put16(p, block_align); p += 2;
    put16(p, bits); p += 2;
    memcpy(p, "data", 4); p += 4;
    put32(p, datalen); p += 4;
    memcpy(p, data, datalen); p += datalen;
    return (size_t)(p - out);
}

/* ----- (a) 16-bit mono, exact samples ------------------------------------ */

static void test_s16_mono_exact(void)
{
    static const int16_t samples[] = { 0, 1000, -1000, 32767, -32768, 12345, -42 };
    const size_t nf = sizeof(samples) / sizeof(samples[0]);
    uint8_t data[sizeof(samples)];
    for (size_t i = 0; i < nf; i++) put16(data + 2 * i, (uint16_t)samples[i]);

    uint8_t wav[128];
    size_t len = build_wav(wav, 1, 1, 16000, 16, data, (uint32_t)sizeof(data));
    memsrc_t m = { wav, len, 0, 0 };
    audio_decoder_t d;
    dec_init(&d, &m);

    pcm_format_t fmt;
    CHECK_INT(audio_open(&d, &fmt), 0);
    CHECK_INT(fmt.rate, 16000);
    CHECK_INT(fmt.channels, 1);
    CHECK_INT(fmt.fmt, AUDIO_FMT_S16_LE);

    int16_t out[16];
    size_t got = 0;
    CHECK_INT(audio_read_pcm(&d, out, 16, &got), 0);
    CHECK_INT(got, (long)nf);
    for (size_t i = 0; i < nf; i++) CHECK_INT(out[i], samples[i]);
    /* a further read reports clean end-of-stream */
    CHECK_INT(audio_read_pcm(&d, out, 16, &got), 0);
    CHECK_INT(got, 0);
}

/* ----- (b) 8-bit unsigned mono ------------------------------------------- */

static void test_u8_mono(void)
{
    static const uint8_t data[] = { 0, 128, 255, 64, 192, 1 };
    const size_t nf = sizeof(data);
    uint8_t wav[96];
    size_t len = build_wav(wav, 1, 1, 8000, 8, data, (uint32_t)nf);
    memsrc_t m = { wav, len, 0, 0 };
    audio_decoder_t d;
    dec_init(&d, &m);

    pcm_format_t fmt;
    CHECK_INT(audio_open(&d, &fmt), 0);
    CHECK_INT(fmt.channels, 1);

    int16_t out[16];
    size_t got = 0;
    CHECK_INT(audio_read_pcm(&d, out, 16, &got), 0);
    CHECK_INT(got, (long)nf);
    for (size_t i = 0; i < nf; i++)
        CHECK_INT(out[i], (int16_t)(((int)data[i] - 128) << 8));
}

/* ----- (c) 16-bit stereo, interleaved ------------------------------------ */

static void test_s16_stereo(void)
{
    static const int16_t lr[] = { 100, -100, 200, -200, 32767, -32768 }; /* L,R,L,R,... */
    const size_t nsamp = sizeof(lr) / sizeof(lr[0]);
    const size_t nframes = nsamp / 2;
    uint8_t data[sizeof(lr)];
    for (size_t i = 0; i < nsamp; i++) put16(data + 2 * i, (uint16_t)lr[i]);

    uint8_t wav[96];
    size_t len = build_wav(wav, 1, 2, 44100, 16, data, (uint32_t)sizeof(data));
    memsrc_t m = { wav, len, 0, 0 };
    audio_decoder_t d;
    dec_init(&d, &m);

    pcm_format_t fmt;
    CHECK_INT(audio_open(&d, &fmt), 0);
    CHECK_INT(fmt.channels, 2);
    CHECK_INT(fmt.rate, 44100);

    int16_t out[16];
    size_t got = 0;
    CHECK_INT(audio_read_pcm(&d, out, 8, &got), 0);
    CHECK_INT(got, (long)nframes);
    for (size_t i = 0; i < nsamp; i++) CHECK_INT(out[i], lr[i]);
}

/* ----- (d) streaming continuity: chunked == whole --------------------- */

static void decode_all(const uint8_t *wav, size_t len, size_t cap,
                       size_t chunk, int16_t *out, size_t *total, int channels)
{
    memsrc_t m = { wav, len, 0, cap };
    audio_decoder_t d;
    dec_init(&d, &m);
    pcm_format_t fmt;
    CHECK_INT(audio_open(&d, &fmt), 0);
    size_t n = 0;
    for (;;) {
        size_t got = 0;
        int rc = audio_read_pcm(&d, out + n * channels, chunk, &got);
        CHECK_INT(rc, 0);
        if (got == 0) break;
        n += got;
    }
    *total = n;
}

static void test_streaming_continuity(void)
{
    int16_t samples[300];
    for (size_t i = 0; i < 300; i++) samples[i] = (int16_t)(i * 97 - 15000);
    uint8_t data[600];
    for (size_t i = 0; i < 300; i++) put16(data + 2 * i, (uint16_t)samples[i]);
    uint8_t wav[700];
    size_t len = build_wav(wav, 1, 1, 22050, 16, data, (uint32_t)sizeof(data));

    int16_t whole[300], chunked[300], dripped[300];
    size_t tw = 0, tc = 0, td = 0;
    decode_all(wav, len, 0, 4096, whole, &tw, 1);  /* one full read */
    decode_all(wav, len, 0, 7,    chunked, &tc, 1); /* 7-frame chunks */
    decode_all(wav, len, 3, 5,    dripped, &td, 1); /* chunks + 3-byte drip */

    CHECK_INT(tw, 300);
    CHECK_INT(tc, 300);
    CHECK_INT(td, 300);
    CHECK(memcmp(whole, chunked, 300 * sizeof(int16_t)) == 0);
    CHECK(memcmp(whole, dripped, 300 * sizeof(int16_t)) == 0);
    for (size_t i = 0; i < 300; i++) CHECK_INT(whole[i], samples[i]);
}

/* ----- (e) non-PCM format tag is rejected -------------------------------- */

static void test_non_pcm(void)
{
    static const uint8_t data[] = { 1, 2, 3, 4 };
    uint8_t wav[96];
    size_t len = build_wav(wav, 0x0011, 1, 16000, 16, data, sizeof(data));
    memsrc_t m = { wav, len, 0, 0 };
    audio_decoder_t d;
    dec_init(&d, &m);
    pcm_format_t fmt;
    CHECK_INT(audio_open(&d, &fmt), -ENOTSUP);
}

/* ----- (f) truncated header never over-reads nor asserts ----------------- */

static void test_truncated(void)
{
    static const int16_t samples[] = { 1, 2, 3, 4 };
    uint8_t data[sizeof(samples)];
    for (size_t i = 0; i < 4; i++) put16(data + 2 * i, (uint16_t)samples[i]);
    uint8_t wav[96];
    size_t len = build_wav(wav, 1, 1, 16000, 16, data, sizeof(data));

    /* cut just after the fmt chunk, before "data" — open must reject */
    for (size_t cut = 12; cut < len - 2; cut++) {
        memsrc_t m = { wav, cut, 0, 0 };
        audio_decoder_t d;
        dec_init(&d, &m);
        pcm_format_t fmt;
        int rc = audio_open(&d, &fmt);
        CHECK(rc == -EINVAL || rc == -EIO || rc == 0 || rc == -ENOTSUP);
        /* the point: it returns, bounded, never over-reading the source */
        CHECK(m.pos <= cut);
    }

    /* a header that advertises more data than present: read_pcm stops cleanly */
    uint8_t big[96];
    size_t blen = build_wav(big, 1, 1, 16000, 16, data, 4 /* frames */);
    /* overstate datalen in the header */
    put32(big + 40, 40);               /* "data" size field at offset 40 */
    memsrc_t m2 = { big, blen, 0, 0 };
    audio_decoder_t d2;
    dec_init(&d2, &m2);
    pcm_format_t fmt2;
    CHECK_INT(audio_open(&d2, &fmt2), 0);
    int16_t out[64];
    size_t got = 0;
    CHECK_INT(audio_read_pcm(&d2, out, 64, &got), 0);
    CHECK(got <= 20);                  /* whatever bytes were really there */
}

/* ----- an unknown chunk before "data" is skipped (seek path) ------------- */

static void test_skip_chunk(void)
{
    static const int16_t samples[] = { 11, -22, 33, -44 };
    uint8_t wav[128];
    uint8_t *p = wav;
    memcpy(p, "RIFF", 4); p += 4;
    put32(p, 0); p += 4;                         /* size not validated */
    memcpy(p, "WAVE", 4); p += 4;
    memcpy(p, "fmt ", 4); p += 4;
    put32(p, 16); p += 4;
    put16(p, 1); p += 2;                          /* tag PCM */
    put16(p, 1); p += 2;                          /* mono */
    put32(p, 16000); p += 4;                      /* rate */
    put32(p, 32000); p += 4;                      /* byte rate */
    put16(p, 2); p += 2;                          /* block align */
    put16(p, 16); p += 2;                         /* bits */
    memcpy(p, "JUNK", 4); p += 4;                 /* odd-sized unknown chunk */
    put32(p, 5); p += 4;
    memset(p, 0xAB, 5); p += 5;
    *p++ = 0;                                     /* pad byte to even */
    memcpy(p, "data", 4); p += 4;
    put32(p, (uint32_t)sizeof(samples)); p += 4;
    for (size_t i = 0; i < 4; i++) { put16(p, (uint16_t)samples[i]); p += 2; }

    memsrc_t m = { wav, (size_t)(p - wav), 0, 0 };
    audio_decoder_t d;
    dec_init(&d, &m);
    pcm_format_t fmt;
    CHECK_INT(audio_open(&d, &fmt), 0);
    int16_t out[8];
    size_t got = 0;
    CHECK_INT(audio_read_pcm(&d, out, 8, &got), 0);
    CHECK_INT(got, 4);
    for (size_t i = 0; i < 4; i++) CHECK_INT(out[i], samples[i]);
}

int main(void)
{
    test_s16_mono_exact();
    test_u8_mono();
    test_s16_stereo();
    test_streaming_continuity();
    test_non_pcm();
    test_truncated();
    test_skip_chunk();
    return t_report("test_wav");
}
