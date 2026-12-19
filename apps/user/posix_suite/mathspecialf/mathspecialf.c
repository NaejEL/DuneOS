#include <math.h>

#include "../harness/psx.h"

#include "../harness/psx_math.h"

PSX_CASE(math_special_f, "erff,erfcf,tgammaf,lgammaf")
{
    PSX_CHECK(NF(erff(of(0.5f)), 0.5204999f));
    PSX_CHECK(NF(erfcf(of(0.5f)), 0.4795001f));
    PSX_CHECK(NF(tgammaf(of(5.0f)), 24.0f));
    PSX_CHECK(NF(lgammaf(of(5.0f)), 3.1780539f));
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_math_special_f,
};

PSX_MAIN("posixts_mathspecialf", s_cases)
