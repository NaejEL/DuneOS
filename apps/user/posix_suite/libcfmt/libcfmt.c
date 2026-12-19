#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <locale.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "../harness/psx.h"

#define LOC psx_locale()

PSX_CASE(libc_convert, "atoi,atol,atoll,strtol,strtoll,strtoul,strtoull,strtoimax,strtoumax")
{
    char *end;
    PSX_CHECK(atoi("  -42xyz") == -42 && atoi("x") == 0);
    PSX_CHECK(atol("123456") == 123456L);
    PSX_CHECK(atoll("-123456789012") == -123456789012LL);
    PSX_CHECK(strtol("0x1f", &end, 16) == 31 && *end == '\0');
    PSX_CHECK(strtol("077", &end, 0) == 63);
    PSX_CHECK(strtol("12abc", &end, 10) == 12 && strcmp(end, "abc") == 0);
    PSX_CHECK(strtol("zz", &end, 36) == 1295);
    errno = 0;
    PSX_CHECK(strtol("99999999999999999999", NULL, 10) == LONG_MAX && errno == ERANGE);
    errno = 0;
    PSX_CHECK(strtoll("-9000000000", &end, 10) == -9000000000LL && errno == 0);
    errno = 0;
    PSX_CHECK(strtoll("99999999999999999999", NULL, 10) == LLONG_MAX && errno == ERANGE);
    PSX_CHECK(strtoul("4294967295", &end, 10) == 4294967295UL);
    PSX_CHECK(strtoull("0xFFFFFFFFFF", &end, 0) == 0xFFFFFFFFFFULL);
    errno = 0;
    PSX_CHECK(strtoull("99999999999999999999", NULL, 10) == ULLONG_MAX && errno == ERANGE);
    PSX_CHECK(strtoimax("-123456789012", &end, 10) == -123456789012LL && *end == '\0');
    errno = 0;
    PSX_CHECK(strtoimax("99999999999999999999", NULL, 10) == INTMAX_MAX && errno == ERANGE);
    PSX_CHECK(strtoumax("0x1FFFFFFFFF", &end, 16) == 0x1FFFFFFFFFULL);
    return PSX_PASS;
}

PSX_CASE(libc_float_parse, "strtod,strtof,atof")
{
    char *end;
    PSX_CHECK(strtod("-2.5e2xyz", &end) == -250.0 && strcmp(end, "xyz") == 0);
    PSX_CHECK(strtod("0.125", &end) == 0.125 && *end == '\0');
    errno = 0;
    PSX_CHECK(strtod("1e999", &end) > 1e300 && errno == ERANGE);
    PSX_CHECK(strtof("1.5", &end) == 1.5f && *end == '\0');
    PSX_CHECK(strtof("-0.25", NULL) == -0.25f);
    PSX_CHECK(atof("0.25") == 0.25);
    PSX_CHECK(atof("3") == 3.0);
    return PSX_PASS;
}

static int vformat(char *out, size_t n, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(out, n, fmt, ap);
    va_end(ap);
    return r;
}

static int vformat_unbounded(char *out, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsprintf(out, fmt, ap);
    va_end(ap);
    return r;
}

PSX_CASE(libc_format, "snprintf,sprintf,vsnprintf,vsprintf,sscanf")
{
    char buf[48];
    volatile size_t four = 4;
    int n = snprintf(buf, sizeof(buf), "%d|%5.2f|%s|%c|%x", -7, 3.14159, "str", 'z', 255);
    PSX_CHECK(n == (int)strlen("-7| 3.14|str|z|ff"));
    PSX_CHECK(strcmp(buf, "-7| 3.14|str|z|ff") == 0);
    PSX_CHECK(snprintf(buf, four, "abcdef") == 6 && strcmp(buf, "abc") == 0);
    PSX_CHECK(snprintf(NULL, 0, "%d", 12345) == 5);
    PSX_CHECK(sprintf(buf, "%lld:%u", -5000000000LL, 42u) == 14 && strcmp(buf, "-5000000000:42") == 0);
    PSX_CHECK(vformat(buf, sizeof(buf), "%s-%03d", "n", 7) == 5 && strcmp(buf, "n-007") == 0);
    PSX_CHECK(vformat_unbounded(buf, "%ld", 99L) == 2 && strcmp(buf, "99") == 0);
    int a = 0, b = 0;
    char word[16] = "";
    PSX_CHECK(sscanf("12 -34 hello", "%d %d %15s", &a, &b, word) == 3);
    PSX_CHECK(a == 12 && b == -34 && strcmp(word, "hello") == 0);
    unsigned hex = 0;
    PSX_CHECK(sscanf("0x1F", "%x", &hex) == 1 && hex == 0x1F);
    PSX_CHECK(sscanf("nope", "%d", &a) == 0);
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_libc_convert,
    &psx_d_libc_float_parse,
    &psx_d_libc_format,
};

PSX_MAIN("posixts_libcfmt", s_cases)
