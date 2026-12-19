#include <math.h>

#include "../harness/psx.h"

#include "../harness/psx_math.h"

PSX_CASE(math_round, "ceil,floor,trunc,round,rint,nearbyint,lround,llround,lrint,llrint,fabs")
{
    PSX_CHECK(ceil(o(1.2)) == 2.0 && ceil(o(-1.2)) == -1.0);
    PSX_CHECK(floor(o(1.8)) == 1.0 && floor(o(-1.2)) == -2.0);
    PSX_CHECK(trunc(o(-1.7)) == -1.0 && trunc(o(1.7)) == 1.0);
    PSX_CHECK(round(o(2.5)) == 3.0 && round(o(-2.5)) == -3.0 && round(o(2.4)) == 2.0);
    PSX_CHECK(rint(o(2.5)) == 2.0 && rint(o(3.5)) == 4.0);
    PSX_CHECK(nearbyint(o(2.5)) == 2.0 && nearbyint(o(3.5)) == 4.0);
    PSX_CHECK(lround(o(2.5)) == 3L && lround(o(-2.5)) == -3L);
    PSX_CHECK(llround(o(2.5)) == 3LL && llround(o(-2.5)) == -3LL);
    PSX_CHECK(lrint(o(2.5)) == 2L && lrint(o(3.5)) == 4L);
    PSX_CHECK(llrint(o(2.5)) == 2LL && llrint(o(3.5)) == 4LL);
    PSX_CHECK(fabs(o(-3.5)) == 3.5 && fabs(o(3.5)) == 3.5);
    return PSX_PASS;
}

PSX_CASE(math_round_f, "ceilf,floorf,truncf,roundf,rintf,nearbyintf,lroundf,llroundf,lrintf,llrintf,fabsf")
{
    PSX_CHECK(ceilf(of(1.2f)) == 2.0f && ceilf(of(-1.2f)) == -1.0f);
    PSX_CHECK(floorf(of(1.8f)) == 1.0f && floorf(of(-1.2f)) == -2.0f);
    PSX_CHECK(truncf(of(-1.7f)) == -1.0f);
    PSX_CHECK(roundf(of(2.5f)) == 3.0f && roundf(of(-2.5f)) == -3.0f);
    PSX_CHECK(rintf(of(2.5f)) == 2.0f && rintf(of(3.5f)) == 4.0f);
    PSX_CHECK(nearbyintf(of(2.5f)) == 2.0f);
    PSX_CHECK(lroundf(of(2.5f)) == 3L && llroundf(of(-2.5f)) == -3LL);
    PSX_CHECK(lrintf(of(2.5f)) == 2L && llrintf(of(3.5f)) == 4LL);
    PSX_CHECK(fabsf(of(-3.5f)) == 3.5f);
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_math_round,
    &psx_d_math_round_f,
};

PSX_MAIN("posixts_mathround", s_cases)
