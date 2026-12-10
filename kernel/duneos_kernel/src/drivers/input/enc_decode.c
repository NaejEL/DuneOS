#include "enc_decode.h"

void enc_decode_init(enc_decode_t *d, int32_t per_detent, int32_t count)
{
    d->ref        = count;
    d->per_detent = per_detent > 0 ? per_detent : 1;
}

int32_t enc_decode_feed(enc_decode_t *d, int32_t count)
{
    /* Unsigned subtraction: the hardware accumulator is free-running and may
     * wrap; the distance from the reference stays small either way. */
    int32_t diff    = (int32_t)((uint32_t)count - (uint32_t)d->ref);
    int32_t detents = diff / d->per_detent;

    d->ref = (int32_t)((uint32_t)d->ref + (uint32_t)(detents * d->per_detent));
    return detents;
}
