/*
 * librtttl — Nokia/Flipper RTTTL ringtone decoder for /dev/dsp (SPEC-audio-02).
 *
 * Parses the "name:defaults:notes" text and renders it monophonically through
 * libtone to S16 PCM (22050 Hz mono, ~25% full scale by default — Q4). The
 * note list is consumed one token at a time from the caller's source; nothing
 * larger than one input window and one PCM chunk is ever live. A malformed note
 * token is rejected with -EINVAL and no read runs past the supplied bytes
 * (AC4f). Pure: no fd, no allocation, no float, no ESP-IDF.
 */

#include "duneos/audio_decode.h"

#include <errno.h>
#include <string.h>

#define RTTTL_DEFAULT_RATE 22050u
#define RTTTL_DEFAULT_AMP  8192       /* ~25% of full scale (speaker safety) */

/* Equal-tempered pitch classes at octave 4, in Hz (c c# d d# e f f# g g# a a# b).
 * a4 = 440 Hz; higher/lower octaves are an exact doubling, so a shift suffices. */
static const uint16_t s_note_oct4[12] = {
    262, 277, 294, 311, 330, 349, 370, 392, 415, 440, 466, 494,
};

static int fill(rtttl_state_t *r, audio_source_t *src)
{
    if (r->buf_pos < r->buf_len) return 0;
    if (r->eof || r->err) return 0;
    size_t got = 0;
    int rc = src->read(src->ctx, r->buf, sizeof(r->buf), &got);
    if (rc < 0) { r->err = rc; return rc; }
    r->buf_pos = 0;
    r->buf_len = (uint16_t)got;
    if (got == 0) r->eof = 1;
    return 0;
}

/* Current byte (0..255), or -1 at end-of-stream or after a source error. */
static int cur(rtttl_state_t *r, audio_source_t *src)
{
    if (fill(r, src) < 0) return -1;
    return (r->buf_pos < r->buf_len) ? r->buf[r->buf_pos] : -1;
}

static void adv(rtttl_state_t *r)
{
    if (r->buf_pos < r->buf_len) r->buf_pos++;
}

static int is_sep(int c)
{
    return c == ',' || c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int rtttl_probe(const uint8_t *head, size_t n)
{
    size_t i = 0;
    while (i < n && head[i] != ':') i++;
    if (i >= n) return 0;                       /* no name separator */
    for (size_t j = i + 1; j < n; j++) {
        if (head[j] == ':') return 1;           /* defaults separator */
        int lc = head[j] | 0x20;
        if ((lc == 'd' || lc == 'o' || lc == 'b') &&
            j + 1 < n && head[j + 1] == '=')
            return 1;                           /* a defaults token */
    }
    return 0;
}

static int rtttl_open(audio_decoder_t *st, pcm_format_t *fmt)
{
    rtttl_state_t *r = &st->u.rtttl;
    audio_source_t *src = &st->src;
    memset(r, 0, sizeof(*r));

    r->rate      = st->rtttl_rate ? st->rtttl_rate : RTTTL_DEFAULT_RATE;
    r->amplitude = st->rtttl_amplitude ? st->rtttl_amplitude : RTTTL_DEFAULT_AMP;
    r->d_default = 4;
    r->o_default = 6;
    r->bpm       = 63;

    /* name — everything up to the first ':' */
    for (;;) {
        int c = cur(r, src);
        if (c < 0) return r->err ? r->err : -EINVAL;
        adv(r);
        if (c == ':') break;
    }

    /* defaults — "d=N,o=N,b=N" up to the next ':' */
    for (;;) {
        int c = cur(r, src);
        if (c < 0) return r->err ? r->err : -EINVAL;
        if (c == ':') { adv(r); break; }
        if (is_sep(c)) { adv(r); continue; }
        int key = c | 0x20;
        adv(r);
        if (cur(r, src) != '=') {
            while ((c = cur(r, src)) >= 0 && c != ',' && c != ':') adv(r);
            continue;
        }
        adv(r);                                 /* '=' */
        uint32_t val = 0;
        int have = 0;
        while ((c = cur(r, src)) >= '0' && c <= '9') {
            val = val * 10u + (uint32_t)(c - '0');
            have = 1;
            adv(r);
            if (val > 100000u) break;
        }
        if (have) {
            if (key == 'd') r->d_default = (uint16_t)val;
            else if (key == 'o') r->o_default = (uint16_t)val;
            else if (key == 'b') r->bpm = (uint16_t)val;
        }
    }
    if (r->bpm == 0) r->bpm = 63;
    if (r->d_default == 0) r->d_default = 4;

    fmt->rate     = r->rate;
    fmt->channels = 1;
    fmt->fmt      = AUDIO_FMT_S16_LE;
    r->note_frames_left = 0;
    r->note_is_rest = 0;
    return 0;
}

/* Parse and arm the next note. Returns 0 on a note, 1 at end-of-tune, -errno
 * on a malformed token or a source error. */
static int parse_next_note(audio_decoder_t *st)
{
    rtttl_state_t *r = &st->u.rtttl;
    audio_source_t *src = &st->src;
    int c;

    while ((c = cur(r, src)) >= 0 && is_sep(c)) adv(r);
    if (c < 0) return r->err ? r->err : 1;

    uint32_t denom = 0;
    int have_denom = 0;
    while ((c = cur(r, src)) >= '0' && c <= '9') {
        denom = denom * 10u + (uint32_t)(c - '0');
        have_denom = 1;
        adv(r);
        if (denom > 100000u) return -EINVAL;
    }
    if (!have_denom) denom = r->d_default;
    if (denom == 0) return -EINVAL;

    c = cur(r, src);
    if (c < 0) return r->err ? r->err : -EINVAL;
    int rest = 0, semitone = 0;
    switch (c | 0x20) {
    case 'p': rest = 1; break;
    case 'c': semitone = 0; break;
    case 'd': semitone = 2; break;
    case 'e': semitone = 4; break;
    case 'f': semitone = 5; break;
    case 'g': semitone = 7; break;
    case 'a': semitone = 9; break;
    case 'b': semitone = 11; break;
    default: return -EINVAL;
    }
    adv(r);

    int dotted = 0;
    c = cur(r, src);
    if (c == '#') { semitone++; adv(r); c = cur(r, src); }
    if (c == '.') { dotted = 1; adv(r); c = cur(r, src); }
    uint32_t octave = r->o_default;
    if (c >= '0' && c <= '9') { octave = (uint32_t)(c - '0'); adv(r); c = cur(r, src); }
    if (c == '.') { dotted = 1; adv(r); }

    uint32_t frames =
        (uint32_t)((uint64_t)r->rate * 240u / ((uint64_t)r->bpm * denom));
    if (dotted) frames = frames * 3u / 2u;

    r->note_frames_left = frames;
    r->note_is_rest = rest;
    if (!rest) {
        if (octave > 9) {
            r->note_is_rest = 1;                /* out-of-range octave -> silence */
        } else {
            /* octave is bounded to 0..9, so the shift count stays < 32 (no UB);
             * a default octave from an oversized `o=` token lands here too. */
            semitone %= 12;
            uint32_t base = s_note_oct4[semitone];
            uint32_t freq = (octave >= 4) ? (base << (octave - 4))
                                          : (base >> (4 - octave));
            if (tone_init(&r->tone, TONE_SINE, freq, r->rate, r->amplitude) < 0)
                r->note_is_rest = 1;            /* out of range -> silence */
        }
    }
    return 0;
}

static int rtttl_read_pcm(audio_decoder_t *st, int16_t *out, size_t max_frames,
                          size_t *got)
{
    rtttl_state_t *r = &st->u.rtttl;
    size_t produced = 0;

    while (produced < max_frames) {
        if (r->note_frames_left == 0) {
            int rc = parse_next_note(st);
            if (rc == 1) break;
            if (rc < 0) return rc;
        }
        size_t n = max_frames - produced;
        if (n > r->note_frames_left) n = r->note_frames_left;
        if (r->note_is_rest)
            memset(out + produced, 0, n * sizeof(int16_t));
        else
            tone_render(&r->tone, out + produced, n);
        r->note_frames_left -= (uint32_t)n;
        produced += n;
    }

    *got = produced;
    return 0;
}

static void rtttl_close(audio_decoder_t *st)
{
    (void)st;
}

const audio_decoder_ops_t audio_rtttl_ops = {
    .probe    = rtttl_probe,
    .open     = rtttl_open,
    .read_pcm = rtttl_read_pcm,
    .close    = rtttl_close,
};
