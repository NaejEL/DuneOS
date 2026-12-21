#include <math.h>

#include "../harness/psx.h"
#include "../harness/psx_math.h"

PSX_CASE(math_hyperbolic, "sinh,cosh,tanh")
{
    PSX_CHECK(ND(sinh(o(1.0)), 1.1752011936438014));
    PSX_CHECK(ND(cosh(o(1.0)), 1.5430806348152437));
    PSX_CHECK(ND(tanh(o(1.0)), 0.7615941559557649));
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_math_hyperbolic,
};

PSX_MAIN("posixts_mathhyp", s_cases)
