#include "enc_reconcile.h"

#define GRAY_POSITIONS  4u

uint32_t enc_gray_pos(uint32_t ab)
{
    switch (ab & (ENC_LEVEL_A | ENC_LEVEL_B)) {
    case 0:                           return 0;
    case ENC_LEVEL_A:                 return 1;
    case ENC_LEVEL_A | ENC_LEVEL_B:   return 2;
    default:                          return 3;
    }
}

void enc_reconcile(enc_decode_t *d, uint32_t ab_park, uint32_t ab_resume,
                   int32_t count_now)
{
    uint32_t advanced = (enc_gray_pos(ab_resume) - enc_gray_pos(ab_park)) % GRAY_POSITIONS;
    uint32_t residue  = advanced % (uint32_t)d->per_detent;
    d->ref = count_now - (int32_t)residue;
}
