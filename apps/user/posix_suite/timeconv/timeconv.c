#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../harness/psx.h"

#define NSEC_PER_SEC 1000000000L

static void use_utc(void)
{
    setenv("TZ", "UTC0", 1);
    tzset();
}

PSX_CASE(time_gm, "gmtime,gmtime_r,time,difftime")
{
    time_t stamp = 1000000000;
    struct tm tmv, copy;
    struct tm *g = gmtime(&stamp);
    PSX_REQUIRE(g != NULL);
    copy = *g;
    PSX_CHECK(copy.tm_year == 101 && copy.tm_mon == 8 && copy.tm_mday == 9);
    PSX_CHECK(copy.tm_hour == 1 && copy.tm_min == 46 && copy.tm_sec == 40);
    PSX_CHECK(copy.tm_wday == 0 && copy.tm_yday == 251);
    PSX_CHECK(gmtime_r(&stamp, &tmv) == &tmv);
    PSX_CHECK(tmv.tm_sec == copy.tm_sec && tmv.tm_yday == copy.tm_yday && tmv.tm_hour == copy.tm_hour);
    struct timespec wall;
    PSX_REQUIRE(clock_gettime(CLOCK_REALTIME, &wall) == 0);
    time_t now = time(NULL);
    PSX_CHECK(now >= wall.tv_sec && now - wall.tv_sec <= 2);
    time_t via_ptr = 0;
    time_t ret = time(&via_ptr);
    PSX_CHECK(ret == via_ptr && ret >= now);
    PSX_CHECK(difftime(stamp + 90, stamp) == 90.0);
    PSX_CHECK(difftime(stamp, stamp + 5) == -5.0);
    return PSX_PASS;
}

PSX_CASE(time_local, "localtime,localtime_r,mktime,tzset,setenv,getenv,unsetenv")
{
    use_utc();
    PSX_CHECK(strcmp(getenv("TZ"), "UTC0") == 0);
    time_t stamp = 1700000000;
    struct tm tmv;
    PSX_CHECK(localtime_r(&stamp, &tmv) == &tmv);
    PSX_CHECK(tmv.tm_year == 123 && tmv.tm_mon == 10 && tmv.tm_mday == 14);
    PSX_CHECK(tmv.tm_hour == 22 && tmv.tm_min == 13 && tmv.tm_sec == 20);
    struct tm *l = localtime(&stamp);
    PSX_REQUIRE(l != NULL);
    PSX_CHECK(l->tm_hour == 22);
    struct tm back = tmv;
    back.tm_isdst = 0;
    PSX_CHECK(mktime(&back) == stamp);
    struct tm norm = { .tm_year = 100, .tm_mon = 0, .tm_mday = 32, .tm_hour = 0 };
    time_t t = mktime(&norm);
    PSX_CHECK(t != (time_t)-1);
    PSX_CHECK(norm.tm_mon == 1 && norm.tm_mday == 1);
    PSX_CHECK(unsetenv("TZ") == 0);
    PSX_CHECK(getenv("TZ") == NULL);
    return PSX_PASS;
}

PSX_CASE(time_format, "asctime,asctime_r,ctime,ctime_r,strftime,tzset,setenv")
{
    use_utc();
    time_t zero = 0;
    struct tm tmv;
    gmtime_r(&zero, &tmv);
    char buf[64];
    PSX_CHECK(asctime_r(&tmv, buf) == buf);
    PSX_CHECK(strcmp(buf, "Thu Jan  1 00:00:00 1970\n") == 0);
    PSX_CHECK(strcmp(asctime(&tmv), "Thu Jan  1 00:00:00 1970\n") == 0);
    PSX_CHECK(ctime_r(&zero, buf) == buf);
    PSX_CHECK(strcmp(buf, "Thu Jan  1 00:00:00 1970\n") == 0);
    PSX_CHECK(strcmp(ctime(&zero), "Thu Jan  1 00:00:00 1970\n") == 0);
    time_t stamp = 1000000000;
    gmtime_r(&stamp, &tmv);
    size_t n = strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S %j %a %b", &tmv);
    PSX_CHECK(n > 0);
    PSX_CHECK(strcmp(buf, "2001-09-09 01:46:40 252 Sun Sep") == 0);
    PSX_CHECK(strftime(buf, 4, "%Y-%m-%d", &tmv) == 0);
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_time_gm,
    &psx_d_time_local,
    &psx_d_time_format,
};

PSX_MAIN("posixts_timeconv", s_cases)
