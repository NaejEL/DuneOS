#include <math.h>

#include "../harness/psx.h"

#include "../harness/psx_math.h"

PSX_CASE(math_exp_log_f, "expf,exp2f,expm1f,logf,log2f,log10f,log1pf,powf,sqrtf,cbrtf,hypotf")
{
    PSX_CHECK(NF(expf(of(1.0f)), 2.7182817f));
    PSX_CHECK(NF(exp2f(of(10.0f)), 1024.0f));
    PSX_CHECK(NF(expm1f(of(0.5f)), 0.64872127f));
    PSX_CHECK(NF(logf(of(2.7182817f)), 1.0f));
    PSX_CHECK(NF(log2f(of(1024.0f)), 10.0f));
    PSX_CHECK(NF(log10f(of(1000.0f)), 3.0f));
    PSX_CHECK(NF(log1pf(of(0.5f)), 0.40546510f));
    PSX_CHECK(NF(powf(of(2.0f), of(0.5f)), 1.4142135f));
    PSX_CHECK(NF(sqrtf(of(2.0f)), 1.4142135f));
    PSX_CHECK(NF(cbrtf(of(27.0f)), 3.0f));
    PSX_CHECK(NF(hypotf(of(3.0f), of(4.0f)), 5.0f));
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_math_exp_log_f,
};

PSX_MAIN("posixts_mathexpf", s_cases)
