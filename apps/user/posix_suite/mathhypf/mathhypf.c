#include <math.h>

#include "../harness/psx.h"
#include "../harness/psx_math.h"

PSX_CASE(math_hyperbolic_f, "sinhf,coshf,tanhf,asinhf,acoshf,atanhf")
{
    PSX_CHECK(NF(sinhf(of(1.0f)), 1.1752012f));
    PSX_CHECK(NF(coshf(of(1.0f)), 1.5430807f));
    PSX_CHECK(NF(tanhf(of(1.0f)), 0.7615942f));
    PSX_CHECK(NF(asinhf(of(1.0f)), 0.8813736f));
    PSX_CHECK(NF(acoshf(of(2.0f)), 1.3169579f));
    PSX_CHECK(NF(atanhf(of(0.5f)), 0.5493061f));
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_math_hyperbolic_f,
};

PSX_MAIN("posixts_mathhypf", s_cases)
