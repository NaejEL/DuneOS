#include <math.h>

#include "../harness/psx.h"
#include "../harness/psx_math.h"

PSX_CASE(math_arc, "asin,acos,atan,atan2")
{
    PSX_CHECK(ND(asin(o(0.5)), 0.5235987755982989));
    PSX_CHECK(ND(acos(o(0.5)), 1.0471975511965979));
    PSX_CHECK(ND(atan(o(1.0)), 0.7853981633974483));
    PSX_CHECK(ND(atan2(o(1.0), o(-1.0)), 2.356194490192345));
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_math_arc,
};

PSX_MAIN("posixts_mathatan", s_cases)
