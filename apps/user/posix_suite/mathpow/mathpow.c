#include <math.h>

#include "../harness/psx.h"
#include "../harness/psx_math.h"

PSX_CASE(math_pow_root, "pow,sqrt,cbrt,hypot")
{
    PSX_CHECK(ND(pow(o(2.0), o(0.5)), 1.4142135623730951));
    PSX_CHECK(ND(pow(o(2.0), o(10.0)), 1024.0));
    PSX_CHECK(ND(sqrt(o(2.0)), 1.4142135623730951));
    PSX_CHECK(ND(cbrt(o(27.0)), 3.0));
    PSX_CHECK(ND(hypot(o(3.0), o(4.0)), 5.0));
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_math_pow_root,
};

PSX_MAIN("posixts_mathpow", s_cases)
