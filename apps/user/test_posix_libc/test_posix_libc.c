#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

extern void duneos_exit(int code);

static int s_checks;
static int s_failed;

static void check(const char *what, int ok)
{
    char line[96];
    s_checks++;
    if (!ok) s_failed++;
    int n = snprintf(line, sizeof(line), "%s %s\r\n", ok ? "ok  " : "FAIL", what);
    write(STDOUT_FILENO, line, (size_t)n);
}

static int s_thread_errno_seen = -1;

static void *errno_thread(void *arg)
{
    (void)arg;
    errno = EDOM;
    s_thread_errno_seen = errno;
    return NULL;
}

static int cmp_int(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

/* What the kernel's snprintf writes, value by value: apps take the family from it, so a change of the kernel's C
 * library must not change one character. A difference is printed. */
static void format(const char *want, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void format(const char *want, const char *fmt, ...)
{
    char    got[80];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(got, sizeof(got), fmt, ap);
    va_end(ap);
    s_checks++;
    if (n == (int)strlen(want) && !strcmp(got, want)) return;
    s_failed++;
    char line[200];
    n = snprintf(line, sizeof(line), "FAIL %s: [%s], not [%s], returned %d\r\n", fmt, got, want, n);
    write(STDOUT_FILENO, line, (size_t)(n < (int)sizeof(line) ? n : (int)sizeof(line) - 1));
}

static void formats(void)
{
    const char *volatile none = NULL;
    format("-9223372036854775808", "%lld", LLONG_MIN);
    format("18446744073709551615", "%llu", ULLONG_MAX);
    format("fedcba9876543210", "%llx", 0xfedcba9876543210ULL);
    format("01777777777777777777777", "%#llo", ULLONG_MAX);
    format("-2147483648 4294967295", "%ld %lu", LONG_MIN, ULONG_MAX);
    format("44 -200", "%hhd %hd", 300, -200);
    format("+7|-7| 7", "%+d|%+d|% d", 7, -7, 7);
    format("00042|42   |   42", "%05d|%-5d|%5d", 42, 42, 42);
    format("007|  +07", "%.3d|%+5.2d", 7, 7);
    format("ff FF 0xff 0377 0", "%x %X %#x %#o %#x", 255, 255, 255, 255, 0);
    format("A %", "%c %%", 'A');
    format("0x3fc90000", "%p", (void *)0x3fc90000);
    format("(null)|(nul", "%s|%.4s", none, none);
    format("  abc|abc  |ab", "%5s|%-5s|%.2s", "abc", "abc", "abc");
    format("   3.14|2.5", "%*.*f|%.*f", 7, 2, 3.14159, 1, 2.5);
    format("3.141593 -0.000000", "%f %f", 3.14159265358979, -0.0);
    format("0 2 2 4", "%.0f %.0f %.0f %.0f", 0.5, 1.5, 2.5, 3.5);
    format("2.67 1.01 0.2 0.3", "%.2f %.2f %.1f %.1f", 2.675, 1.005, 0.25, 0.35);
    format("0.1000000000 100000000000000000000.0", "%.10f %.1f", 0.1, 1e20);
    format("-003.142|3.14    |+1.0", "%08.3f|%-8.2f|%+.1f", -3.14159, 3.14159, 1.0);
    format("1.234568e+04 1E-10 0.e+00", "%e %.0E %#.0e", 12345.678, 1e-10, 0.0);
    format("0.0001 1e-05 1.23457e+06 100000", "%g %g %g %g", 0.0001, 0.00001, 1234567.0, 100000.0);
    format("0.1 3.14159265358979 1E+100", "%g %.15g %G", 0.1, 3.14159265358979, 1e100);
    format("1.79769e+308 4.94066e-324", "%g %g", 1.7976931348623157e308, 4.9406564584124654e-324);
    format("0x1.8p+0 -0x1p-3 0x1.99ap-4 0X1P+0", "%a %a %.3a %A", 1.5, -0.125, 0.1, 1.0);
    format("inf -INF nan", "%f %F %g", (double)INFINITY, -(double)INFINITY, (double)NAN);
#ifndef __arm__     /* the RP2350's kernel is built without them */
    format("two 1 two", "%2$s %1$d %2$s", 1, "two");
    format("  7 1.50", "%2$3d %1$.2f", 1.5, 7);
#endif

    char five[5] = "....";
    check("snprintf cuts and counts", snprintf(five, sizeof(five), "%lld", 1234567890123LL) == 13 && !strcmp(five, "1234"));
    check("snprintf of nothing", snprintf(five, 1, "%s", "abc") == 3 && !five[0]);

    int d = 0, x = 0, n = 0;
    long long big = 0;
    double    f = 0;
    float     g = 0;
    char      word[8] = "";
    check("sscanf", sscanf("42 ff -9000000000 2.5e3 0.25 words", "%d %x %lld %lf %f %4s%n", &d, &x, &big, &f, &g, word, &n)
                        == 6 && d == 42 && x == 255 && big == -9000000000LL && f == 2500.0 && g == 0.25f
                        && !strcmp(word, "word") && n == 33);
    check("sscanf sets", sscanf("key=12;", "%7[a-z]=%*d%c", word, five) == 2 && !strcmp(word, "key") && five[0] == ';');
}

void app_main(void)
{
    formats();
    int v[] = {5, 3, 9, 1, 7, 2, 8};
    qsort(v, 7, sizeof(v[0]), cmp_int);
    check("qsort", v[0] == 1 && v[3] == 5 && v[6] == 9);
    int key = 7;
    int *hit = bsearch(&key, v, 7, sizeof(v[0]), cmp_int);
    check("bsearch", hit == &v[4]);

    check("strpbrk", strpbrk("hello world", "ow") == &"hello world"[4]);
    check("strspn", strspn("aabbc", "ab") == 4);
    check("strcspn", strcspn("hello", "l") == 2);
    check("memchr", memchr("abcdef", 'd', 6) == &"abcdef"[3]);
    check("strcasecmp", strcasecmp("DuneOS", "duneos") == 0);
    check("strncasecmp", strncasecmp("DuneX", "duneY", 4) == 0);

    char buf[32];
    strcpy(buf, "a,b;c");
    char *save = NULL;
    char *t1 = strtok_r(buf, ",;", &save);
    char *t2 = strtok_r(NULL, ",;", &save);
    char *t3 = strtok_r(NULL, ",;", &save);
    check("strtok_r", t1 && t2 && t3 && !strcmp(t1, "a") && !strcmp(t2, "b")
                          && !strcmp(t3, "c"));
    strcpy(buf, "x y");
    char *k1 = strtok(buf, " ");
    char *k2 = strtok(NULL, " ");
    check("strtok", k1 && k2 && !strcmp(k1, "x") && !strcmp(k2, "y"));

    check("ctype", isalpha('q') && !isalpha('1') && isdigit('7') && isspace('\t')
                       && toupper('a') == 'A' && tolower('Z') == 'z'
                       && isxdigit('f') && ispunct('!'));

    char *end;
    errno = 0;
    check("strtoll", strtoll("-9000000000", &end, 10) == -9000000000LL && !*end);
    check("strtoull", strtoull("0xFFFFFFFFFF", &end, 0) == 0xFFFFFFFFFFULL);
    errno = 0;
    check("strtoll ERANGE", strtoll("99999999999999999999", NULL, 10) == LLONG_MAX
                                && errno == ERANGE);
    check("atoll", atoll("123456789012") == 123456789012LL);
    check("atol", atol("-42") == -42);

    char *d = strdup("copy");
    check("strdup", d && !strcmp(d, "copy"));
    free(d);

    srand(1);
    int r1 = rand();
    srand(1);
    check("rand", r1 == rand() && r1 >= 0);

    volatile long long big = 1LL << 40;
    volatile int sh = 3;
    check("64-bit shift", (big >> sh) == (1LL << 37) && (big << sh) == (1LL << 43));
    volatile unsigned long long m = 3000000000ULL;
    check("64-bit multiply", m * 3 == 9000000000ULL);
    volatile double a = 1.5, b = 2.25;
    check("soft double", a * b == 3.375 && a + b == 3.75 && (int)(b / a) == 1);

    div_t q = div(17, 5);
    ldiv_t lq = ldiv(-17, 5);
    check("div", q.quot == 3 && q.rem == 2 && lq.quot == -3 && lq.rem == -2
                     && abs(-4) == 4 && labs(-5L) == 5);

    char *num_end;
    errno = 0;
    double huge = strtod("1e999", &num_end);
    check("strtod ERANGE", huge == HUGE_VAL && errno == ERANGE);
    check("strtod", strtod("-2.5e2xyz", &num_end) == -250.0
                        && !strcmp(num_end, "xyz"));
    check("strtof", strtof("1.5", &num_end) == 1.5f && !*num_end);
    check("atof", atof("0.25") == 0.25);
    errno = 0;
    check("strtoimax", strtoimax("-123456789012", &num_end, 10) == -123456789012LL
                           && !*num_end);
    errno = 0;
    check("strtoimax ERANGE", strtoimax("99999999999999999999", NULL, 10) == INTMAX_MAX
                                  && errno == ERANGE);
    check("strtoumax", strtoumax("0x1FFFFFFFFF", &num_end, 16) == 0x1FFFFFFFFFULL);
    char msg[48];
    check("strerror_r", strerror_r(ENOENT, msg, sizeof(msg)) == 0 && msg[0] != '\0');

    errno = ERANGE;
    pthread_t th;
    check("pthread_create", pthread_create(&th, NULL, errno_thread, NULL) == 0);
    pthread_join(th, NULL);
    check("errno per task", s_thread_errno_seen == EDOM && errno == ERANGE);

    char line[64];
    int n = snprintf(line, sizeof(line), "test_posix_libc: %d checks, %d failed\r\n",
                     s_checks, s_failed);
    write(STDOUT_FILENO, line, (size_t)n);
    duneos_exit(s_failed);
}
