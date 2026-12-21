#include <math.h>

#include "../harness/psx.h"
#include "../harness/psx_math.h"

PSX_CASE(math_gamma, "tgamma")
{
    PSX_CHECK(ND(tgamma(o(5.0)), 24.0));
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_math_gamma,
};

PSX_MAIN("posixts_mathgamma", s_cases)
