#include <math.h>

#include "../harness/psx.h"
#include "../harness/psx_math.h"

PSX_CASE(math_lgamma, "lgamma")
{
    PSX_CHECK(ND(lgamma(o(5.0)), 3.1780538303479458));
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_math_lgamma,
};

PSX_MAIN("posixts_mathlgamma", s_cases)
