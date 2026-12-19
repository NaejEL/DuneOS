#include <math.h>

#include "../harness/psx.h"
#include "../harness/psx_math.h"

PSX_CASE(math_area_hyperbolic, "asinh,acosh,atanh")
{
    PSX_CHECK(ND(asinh(o(1.0)), 0.881373587019543));
    PSX_CHECK(ND(acosh(o(2.0)), 1.3169578969248166));
    PSX_CHECK(ND(atanh(o(0.5)), 0.5493061443340548));
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_math_area_hyperbolic,
};

PSX_MAIN("posixts_mathahyp", s_cases)
