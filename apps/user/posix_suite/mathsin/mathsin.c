#include <math.h>

#include "../harness/psx.h"
#include "../harness/psx_math.h"

PSX_CASE(math_sin_cos_tan, "sin,cos,tan")
{
    PSX_CHECK(ND(sin(o(0.5235987755982988)), 0.5));
    PSX_CHECK(ND(cos(o(1.0471975511965976)), 0.5));
    PSX_CHECK(ND(tan(o(0.7853981633974483)), 1.0));
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_math_sin_cos_tan,
};

PSX_MAIN("posixts_mathsin", s_cases)
