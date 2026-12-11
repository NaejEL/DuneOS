/*
 * libwav — canonical RIFF/PCM WAV decoder for /dev/dsp (ADR 049, SPEC-audio-02).
 *
 * 8-bit unsigned and 16-bit signed, mono or stereo, decoded one window at a
 * time: never the whole file in RAM (one wav_state_t::buf window plus the
 * caller's PCM buffer is all that is live). A non-PCM / compressed WAV (format
 * tag != 1) is rejected with -ENOTSUP; a header that ends before the data
 * chunk is rejected with -EINVAL, and no read ever runs past the bytes the
 * source hands back. Pure: no fd, no allocation, no float, no ESP-IDF.
 */

#include "duneos/audio_decode.h"

#include <errno.h>
#include <string.h>

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Fill exactly n bytes from the source, or fail. A short count (end-of-stream
 * before n) is -EINVAL: the header asked for more than the file holds. */
static int read_exact(audio_source_t *src, void *dst, size_t n)
{
    uint8_t *p = dst;
    while (n > 0) {
        size_t got = 0;
        int rc = src->read(src->ctx, p, n, &got);
        if (rc < 0) return rc;
        if (got == 0) return -EINVAL;
        p += got;
        n -= got;
    }
    return 0;
}

/* Advance the cursor by n bytes, via seek when available, else by reading and
 * discarding. Bounded by what the source yields. */
static int skip(audio_source_t *src, uint32_t n)
{
    if (src->seek && src->seek(src->ctx, (long)n, AUDIO_SEEK_CUR) == 0)
        return 0;
    uint8_t scratch[64];
    while (n > 0) {
        size_t want = n < sizeof(scratch) ? n : sizeof(scratch);
        size_t got = 0;
        int rc = src->read(src->ctx, scratch, want, &got);
        if (rc < 0) return rc;
        if (got == 0) return -EINVAL;
        n -= (uint32_t)got;
    }
    return 0;
}

static int wav_probe(const uint8_t *head, size_t n)
{
    return n >= 12 &&
           memcmp(head, "RIFF", 4) == 0 &&
           memcmp(head + 8, "WAVE", 4) == 0;
}

static int wav_open(audio_decoder_t *st, pcm_format_t *fmt)
{
    audio_source_t *src = &st->src;
    wav_state_t *w = &st->u.wav;
    memset(w, 0, sizeof(*w));

    uint8_t hdr[12];
    int rc = read_exact(src, hdr, sizeof(hdr));
    if (rc < 0) return rc;
    if (memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0)
        return -EINVAL;

    int have_fmt = 0;
    for (;;) {
        uint8_t ch[8];
        rc = read_exact(src, ch, sizeof(ch));
        if (rc < 0) return rc;                 /* truncated before data */
        uint32_t size = rd32(ch + 4);

        if (memcmp(ch, "fmt ", 4) == 0) {
            if (size < 16) return -EINVAL;
            uint8_t f[16];
            rc = read_exact(src, f, sizeof(f));
            if (rc < 0) return rc;
            uint16_t tag       = rd16(f);
            uint16_t channels  = rd16(f + 2);
            uint32_t rate      = rd32(f + 4);
            uint16_t bits      = rd16(f + 14);
            if (tag != 1) return -ENOTSUP;     /* non-PCM / compressed */
            if (channels < 1 || channels > 2) return -ENOTSUP;
            if (bits != 8 && bits != 16) return -ENOTSUP;
            w->channels    = channels;
            w->bits        = bits;
            w->block_align = (uint16_t)(channels * (bits / 8));
            fmt->rate     = rate;
            fmt->channels = channels;
            fmt->fmt      = AUDIO_FMT_S16_LE;
            have_fmt = 1;
            uint32_t extra = size - 16;
            if (extra) { rc = skip(src, extra + (extra & 1u)); if (rc < 0) return rc; }
        } else if (memcmp(ch, "data", 4) == 0) {
            if (!have_fmt) return -EINVAL;
            w->bytes_left = size;
            return 0;
        } else {
            rc = skip(src, size + (size & 1u));
            if (rc < 0) return rc;
        }
    }
}

static int wav_read_pcm(audio_decoder_t *st, int16_t *out, size_t max_frames,
                        size_t *got)
{
    wav_state_t *w = &st->u.wav;
    audio_source_t *src = &st->src;
    size_t produced = 0;

    while (produced < max_frames) {
        size_t avail = (size_t)(w->buf_len - w->buf_pos);
        if (avail < w->block_align) {
            if (avail && w->buf_pos)
                memmove(w->buf, w->buf + w->buf_pos, avail);
            w->buf_len = (uint16_t)avail;
            w->buf_pos = 0;
            if (w->bytes_left > 0) {
                size_t room = sizeof(w->buf) - w->buf_len;
                size_t want = w->bytes_left < room ? w->bytes_left : room;
                size_t n = 0;
                int rc = src->read(src->ctx, w->buf + w->buf_len, want, &n);
                if (rc < 0) return rc;
                w->buf_len = (uint16_t)(w->buf_len + n);
                if (n == 0) w->bytes_left = 0;              /* source ended */
                else        w->bytes_left -= (uint32_t)n;
            }
            avail = (size_t)(w->buf_len - w->buf_pos);
            if (avail < w->block_align) break;              /* end of stream */
        }
        const uint8_t *p = w->buf + w->buf_pos;
        for (uint16_t c = 0; c < w->channels; c++) {
            int16_t s;
            if (w->bits == 16) {
                s = (int16_t)rd16(p);
                p += 2;
            } else {
                s = (int16_t)((int)((int)*p - 128) << 8);
                p += 1;
            }
            out[produced * w->channels + c] = s;
        }
        w->buf_pos = (uint16_t)(w->buf_pos + w->block_align);
        produced++;
    }

    *got = produced;
    return 0;
}

static void wav_close(audio_decoder_t *st)
{
    (void)st;
}

const audio_decoder_ops_t audio_wav_ops = {
    .probe    = wav_probe,
    .open     = wav_open,
    .read_pcm = wav_read_pcm,
    .close    = wav_close,
};
