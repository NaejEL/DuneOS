/*
 * audio_decode — the optional extension-free decoder registry (SPEC-audio-02).
 * Apps that dispatch on file extension (e.g. audio_player) do not compile this
 * file; an app that wants magic-based dispatch lists it in its `sources:` and
 * calls audio_probe(), which asks each decoder's probe() in turn. Binary magic
 * (WAV) is tried before the text heuristic (RTTTL). Pure: no fd, no ESP-IDF.
 */

#include "duneos/audio_decode.h"

static const audio_decoder_ops_t *const s_decoders[] = {
    &audio_wav_ops,
    &audio_rtttl_ops,
};

const audio_decoder_ops_t *audio_probe(const uint8_t *head, size_t n)
{
    for (size_t i = 0; i < sizeof(s_decoders) / sizeof(s_decoders[0]); i++)
        if (s_decoders[i]->probe(head, n))
            return s_decoders[i];
    return NULL;
}
