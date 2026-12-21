#include <math.h>

#include "../harness/psx.h"
#include "../harness/psx_math.h"

PSX_CASE(math_exp_log, "exp,exp2,expm1,log,log2,log10,log1p")
{
    PSX_CHECK(ND(exp(o(1.0)), 2.718281828459045));
    PSX_CHECK(ND(exp2(o(10.0)), 1024.0));
    PSX_CHECK(ND(expm1(o(0.5)), 0.6487212707001282));
    PSX_CHECK(ND(log(o(2.718281828459045)), 1.0));
    PSX_CHECK(ND(log2(o(1024.0)), 10.0));
    PSX_CHECK(ND(log10(o(1000.0)), 3.0));
    PSX_CHECK(ND(log1p(o(0.5)), 0.4054651081081644));
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_math_exp_log,
};

PSX_MAIN("posixts_mathexp", s_cases)
