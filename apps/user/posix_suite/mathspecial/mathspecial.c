#include <math.h>

#include "../harness/psx.h"
#include "../harness/psx_math.h"

PSX_CASE(math_erf, "erf,erfc")
{
    PSX_CHECK(ND(erf(o(0.5)), 0.5204998778130465));
    PSX_CHECK(ND(erfc(o(0.5)), 0.4795001221869535));
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_math_erf,
};

PSX_MAIN("posixts_mathspecial", s_cases)
