/*
 * POSIX-02: the pure libc functions libdune defines inside the app, compiled
 * from the SHIPPED sources. The Makefile renames them (dune_*) so the host
 * libc's own versions are never the ones under test.
 */

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "tassert.h"

static void test_strtoll(void)
{
    char *end;

    errno = 0;
    CHECK(strtoll("-9000000000", &end, 10) == -9000000000LL);
    CHECK_INT(*end, 0);
    CHECK_INT(errno, 0);

    CHECK(strtoll("  +42xyz", &end, 10) == 42);
    CHECK_STR(end, "xyz");
    CHECK(strtoll("0x1F", &end, 0) == 31);
    CHECK(strtoll("0755", &end, 0) == 493);
    CHECK(strtoll("zz", &end, 36) == 1295);
    CHECK(strtoll("ff", &end, 16) == 255);

    const char *none = "abc";
    CHECK(strtoll(none, &end, 10) == 0);
    CHECK(end == none);
    CHECK(strtoll("0x", &end, 16) == 0);
    CHECK_INT(*end, 'x');

    errno = 0;
    CHECK(strtoll("9223372036854775807", NULL, 10) == LLONG_MAX);
    CHECK_INT(errno, 0);
    errno = 0;
    CHECK(strtoll("9223372036854775808", NULL, 10) == LLONG_MAX);
    CHECK_INT(errno, ERANGE);
    errno = 0;
    CHECK(strtoll("-9223372036854775808", NULL, 10) == LLONG_MIN);
    CHECK_INT(errno, 0);
    errno = 0;
    CHECK(strtoll("-9223372036854775809", NULL, 10) == LLONG_MIN);
    CHECK_INT(errno, ERANGE);
    errno = 0;
    CHECK(strtoll("1", NULL, 1) == 0);
    CHECK_INT(errno, EINVAL);
}

static void test_strtoull(void)
{
    errno = 0;
    CHECK(strtoull("18446744073709551615", NULL, 10) == ULLONG_MAX);
    CHECK_INT(errno, 0);
    errno = 0;
    CHECK(strtoull("18446744073709551616", NULL, 10) == ULLONG_MAX);
    CHECK_INT(errno, ERANGE);
    CHECK(strtoull("0xFFFFFFFFFF", NULL, 0) == 0xFFFFFFFFFFULL);
    CHECK(strtoull("-1", NULL, 10) == ULLONG_MAX);
}

static void test_atol_family(void)
{
    CHECK(atoll("123456789012") == 123456789012LL);
    CHECK_INT(atol("-42"), -42);
    CHECK_INT(atol("  7 apples"), 7);
}

static void test_strtok(void)
{
    char a[] = "a,b;;c";
    CHECK_STR(strtok(a, ",;"), "a");
    CHECK_STR(strtok(NULL, ",;"), "b");
    CHECK_STR(strtok(NULL, ",;"), "c");
    CHECK(strtok(NULL, ",;") == NULL);
    char b[] = "x y";
    CHECK_STR(strtok(b, " "), "x");
}

static void test_rand(void)
{
    srand(1);
    int first = rand();
    int second = rand();
    srand(1);
    CHECK_INT(rand(), first);
    CHECK_INT(rand(), second);
    CHECK(first != second);
    srand(0);
    int z = rand();
    CHECK(z >= 0 && z <= RAND_MAX);
    CHECK(z != 0);
    srand(12345);
    for (int i = 0; i < 1000; i++) {
        int r = rand();
        CHECK(r >= 0 && r <= RAND_MAX);
    }
}

static void test_strdup(void)
{
    char *d = strdup("copy");
    CHECK(d != NULL);
    CHECK_STR(d, "copy");
    free(d);

    char *n = strndup("abcdef", 3);
    CHECK_STR(n, "abc");
    free(n);
    n = strndup("ab", 10);
    CHECK_STR(n, "ab");
    free(n);
}

int main(void)
{
    test_strtoll();
    test_strtoull();
    test_atol_family();
    test_strtok();
    test_rand();
    test_strdup();
    return t_report("test_libdune_str");
}
