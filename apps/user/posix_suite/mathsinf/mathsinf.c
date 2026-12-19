#include <math.h>

#include "../harness/psx.h"
#include "../harness/psx_math.h"

PSX_CASE(math_sin_arc_f, "sinf,cosf,tanf,asinf,acosf,atanf,atan2f")
{
    PSX_CHECK(NF(sinf(of(0.5235988f)), 0.5f));
    PSX_CHECK(NF(cosf(of(1.0471976f)), 0.5f));
    PSX_CHECK(NF(tanf(of(0.7853982f)), 1.0f));
    PSX_CHECK(NF(asinf(of(0.5f)), 0.5235988f));
    PSX_CHECK(NF(acosf(of(0.5f)), 1.0471976f));
    PSX_CHECK(NF(atanf(of(1.0f)), 0.7853982f));
    PSX_CHECK(NF(atan2f(of(1.0f), of(-1.0f)), 2.3561945f));
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_math_sin_arc_f,
};

PSX_MAIN("posixts_mathsinf", s_cases)
