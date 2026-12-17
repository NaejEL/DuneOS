#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <limits.h>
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

void app_main(void)
{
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
