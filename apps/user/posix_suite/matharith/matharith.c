#include <math.h>

#include "../harness/psx.h"

#include "../harness/psx_math.h"

PSX_CASE(math_arith, "fmod,remainder,remquo,copysign,fmax,fmin,fdim,modf,frexp,ldexp,scalbn,scalbln,ilogb,logb,nan")
{
    PSX_CHECK(fmod(o(7.0), o(3.0)) == 1.0 && fmod(o(-7.0), o(3.0)) == -1.0);
    PSX_CHECK(remainder(o(7.0), o(3.0)) == 1.0 && remainder(o(8.0), o(3.0)) == -1.0);
    int q = 0;
    PSX_CHECK(remquo(o(10.0), o(3.0), &q) == 1.0 && (q & 7) == 3);
    PSX_CHECK(copysign(o(3.0), o(-0.0)) == -3.0 && copysign(o(-3.0), o(1.0)) == 3.0);
    PSX_CHECK(fmax(o(1.0), o(2.0)) == 2.0 && fmin(o(1.0), o(2.0)) == 1.0);
    PSX_CHECK(fdim(o(5.0), o(3.0)) == 2.0 && fdim(o(3.0), o(5.0)) == 0.0);
    double ip = 0;
    double frac = modf(o(3.75), &ip);
    PSX_CHECK(frac == 0.75 && ip == 3.0);
    int e = 0;
    PSX_CHECK(frexp(o(8.0), &e) == 0.5 && e == 4);
    PSX_CHECK(ldexp(o(0.5), 4) == 8.0);
    PSX_CHECK(scalbn(o(1.0), 10) == 1024.0 && scalbln(o(1.0), 10L) == 1024.0);
    PSX_CHECK(ilogb(o(8.0)) == 3 && logb(o(8.0)) == 3.0);
    double not_a_number = nan("");
    PSX_CHECK(not_a_number != not_a_number);
    return PSX_PASS;
}

PSX_CASE(math_arith_f, "fmodf,remainderf,remquof,copysignf,fmaxf,fminf,fdimf,fmaf,modff,frexpf,ldexpf,scalbnf,scalblnf,ilogbf,logbf,nanf")
{
    PSX_CHECK(fmodf(of(7.0f), of(3.0f)) == 1.0f);
    PSX_CHECK(remainderf(of(8.0f), of(3.0f)) == -1.0f);
    int q = 0;
    PSX_CHECK(remquof(of(10.0f), of(3.0f), &q) == 1.0f && (q & 7) == 3);
    PSX_CHECK(copysignf(of(3.0f), of(-1.0f)) == -3.0f);
    float (*volatile fmaxp)(float, float) = fmaxf;
    float (*volatile fminp)(float, float) = fminf;
    PSX_CHECK(fmaxp(of(1.0f), of(2.0f)) == 2.0f && fminp(of(1.0f), of(2.0f)) == 1.0f);
    PSX_CHECK(fdimf(of(5.0f), of(3.0f)) == 2.0f);
    PSX_CHECK(fmaf(of(2.0f), of(3.0f), of(4.0f)) == 10.0f);
    float ip = 0;
    PSX_CHECK(modff(of(3.75f), &ip) == 0.75f && ip == 3.0f);
    int e = 0;
    PSX_CHECK(frexpf(of(8.0f), &e) == 0.5f && e == 4);
    PSX_CHECK(ldexpf(of(0.5f), 4) == 8.0f);
    PSX_CHECK(scalbnf(of(1.0f), 10) == 1024.0f && scalblnf(of(1.0f), 10L) == 1024.0f);
    PSX_CHECK(ilogbf(of(8.0f)) == 3 && logbf(of(8.0f)) == 3.0f);
    float not_a_number = nanf("");
    PSX_CHECK(not_a_number != not_a_number);
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_math_arith,
    &psx_d_math_arith_f,
};

PSX_MAIN("posixts_matharith", s_cases)
