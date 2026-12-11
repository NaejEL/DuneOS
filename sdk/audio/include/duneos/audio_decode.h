#pragma once

/*
 * audio_decode — one small interface for the file-format decoders that feed
 * /dev/dsp (ADR 049). A decoder classifies a file by its header (probe),
 * reads its format (open), then yields interleaved S16_LE PCM on demand
 * (read_pcm) and releases nothing it did not own (close).
 *
 * Pure: no fd, no allocation, no float, no ESP-IDF, no FreeRTOS. Host-compiled
 * and host-tested (tests/host/test_wav.c, tests/host/test_rtttl.c). The decoder
 * state is caller-owned; the bytes arrive through a caller-supplied read/seek
 * callback pair (SPEC-audio-02 Q3), so this layer holds no fd and a host test
 * feeds it an in-memory buffer (LEG-38).
 *
 * Errors follow ADR 001: 0 on success, -errno on failure. read_pcm returns 0
 * with *got > 0 while data remains, 0 with *got == 0 at end-of-stream, and
 * -errno on a decode error.
 */

#include <stddef.h>
#include <stdint.h>

#include "duneos/tone.h"

/* The only sample format this layer emits; it is what /dev/dsp accepts. */
typedef enum {
    AUDIO_FMT_S16_LE = 0,
} audio_fmt_t;

typedef struct {
    uint32_t rate;       /* sample rate in Hz */
    uint16_t channels;   /* 1 (mono) or 2 (stereo), interleaved */
    uint16_t fmt;        /* audio_fmt_t — always AUDIO_FMT_S16_LE */
} pcm_format_t;

/* whence values for audio_source_t.seek — the POSIX constants, so an app can
 * wire seek() straight to lseek() without translation. */
#define AUDIO_SEEK_SET 0
#define AUDIO_SEEK_CUR 1

/*
 * The byte source. read() fills up to `want` bytes and reports how many in
 * *got; *got < want (0 included) means end-of-stream was reached. seek() moves
 * the read cursor. Both return 0 on success, -errno on failure. A decoder uses
 * only AUDIO_SEEK_SET and AUDIO_SEEK_CUR.
 */
typedef struct {
    int (*read)(void *ctx, void *buf, size_t want, size_t *got);
    int (*seek)(void *ctx, long offset, int whence);
    void *ctx;
} audio_source_t;

/* ----- per-decoder state (caller-owned, no allocation) ------------------- */

/* Canonical RIFF/PCM WAV, decoded a window at a time (never the whole file). */
typedef struct {
    uint32_t bytes_left;    /* data-chunk bytes not yet pulled from the source */
    uint16_t block_align;   /* bytes per frame = channels * (bits / 8)         */
    uint16_t bits;          /* 8 or 16                                         */
    uint16_t channels;      /* 1 or 2                                          */
    uint16_t buf_len;       /* valid bytes in buf                              */
    uint16_t buf_pos;       /* consumed bytes in buf                           */
    uint8_t  buf[256];      /* the one decode window                           */
} wav_state_t;

/* Nokia/Flipper RTTTL ringtone text, rendered monophonic through libtone. */
typedef struct {
    uint8_t  buf[64];       /* input window pulled from the source             */
    uint16_t buf_len;
    uint16_t buf_pos;
    int      eof;
    int      err;           /* a source read error, latched for the parser     */
    uint16_t d_default;     /* parsed default duration denominator             */
    uint16_t o_default;     /* parsed default octave                           */
    uint16_t bpm;           /* parsed beats per minute                         */
    uint32_t rate;          /* render rate (Hz)                                */
    int16_t  amplitude;     /* render peak amplitude                           */
    tone_t   tone;          /* oscillator carried across notes and chunks      */
    uint32_t note_frames_left;
    int      note_is_rest;
} rtttl_state_t;

typedef struct audio_decoder audio_decoder_t;

/*
 * The interface every decoder implements.
 *   probe()    — classify header bytes by magic; 1 if recognized, 0 if not.
 *                Reads only the caller's buffer, never the source.
 *   open()     — the source is positioned at byte 0; read the format into *fmt.
 *   read_pcm() — fill up to max_frames interleaved frames (fmt.channels samples
 *                each) into out; report frames produced in *got.
 *   close()    — release the decoder (no-op today; present for symmetry).
 */
typedef struct {
    int  (*probe)(const uint8_t *head, size_t n);
    int  (*open)(audio_decoder_t *st, pcm_format_t *fmt);
    int  (*read_pcm)(audio_decoder_t *st, int16_t *out, size_t max_frames,
                     size_t *got);
    void (*close)(audio_decoder_t *st);
} audio_decoder_ops_t;

struct audio_decoder {
    const audio_decoder_ops_t *ops;
    audio_source_t             src;
    union {
        wav_state_t   wav;
        rtttl_state_t rtttl;
    } u;
    /* RTTTL render settings, applied by open(). The app sets these before
     * audio_open() for the note formats; WAV ignores them. */
    uint32_t rtttl_rate;
    int16_t  rtttl_amplitude;
};

/* The Tier-1 decoders (SPEC-audio-02). */
extern const audio_decoder_ops_t audio_wav_ops;
extern const audio_decoder_ops_t audio_rtttl_ops;

/*
 * Optional extension-free fallback: pick the decoder whose probe() recognizes
 * these header bytes, or NULL. Defined in audio_decode.c, which an app lists in
 * its `sources:` only if it wants magic-based dispatch. The audio_player app
 * does not use it — it dispatches on file extension and calls ops->probe()
 * directly — so it does not compile audio_decode.c.
 */
const audio_decoder_ops_t *audio_probe(const uint8_t *head, size_t n);

/* Thin wrappers over st->ops, for readers that prefer calls to pointers. */
static inline int audio_open(audio_decoder_t *st, pcm_format_t *fmt)
{
    return st->ops->open(st, fmt);
}
static inline int audio_read_pcm(audio_decoder_t *st, int16_t *out,
                                 size_t max_frames, size_t *got)
{
    return st->ops->read_pcm(st, out, max_frames, got);
}
static inline void audio_close(audio_decoder_t *st)
{
    st->ops->close(st);
}
