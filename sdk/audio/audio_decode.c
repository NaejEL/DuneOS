/*
 * audio_decode — the extension-free decoder registry (SPEC-audio-02). The app
 * dispatches on file extension and confirms with the chosen decoder's probe();
 * this helper is the fallback that asks each decoder in turn. Binary magic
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
