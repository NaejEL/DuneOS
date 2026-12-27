/* The time of day across a restart, deep sleep and a timer that drifts (platform/esp_idf/esp_libc/clock.c). */
#include <errno.h>
#include <stdint.h>
#include <sys/time.h>
#include <time.h>

#include "duneos/osal.h"
#include "tassert.h"

/* clock.c is built with its functions renamed, so the PC's own stay. */
int  dune_gettime(clockid_t, struct timespec *);
int  dune_settime(clockid_t, const struct timespec *);
int  dune_getres(clockid_t, struct timespec *);
int  dune_gettimeofday(struct timeval *, void *);
int  dune_settimeofday(const struct timeval *, const struct timezone *);
int  dune_usleep(unsigned us);
void esp_libc_time_init(void);
void esp_sync_timekeeping_timers(void);

uint32_t       fake_kept[2];
static int64_t g_timer, g_slow;
static int64_t g_delayed, g_busy;

int64_t  esp_system_get_time(void)   { return g_timer; }
uint64_t esp_rtc_get_time_us(void)   { return (uint64_t)g_slow; }
void     esp_rom_delay_us(uint32_t us) { g_busy += us; g_timer += us; }
void     osal_critical_enter_safe(osal_spinlock_t *l) { (void)l; }
void     osal_critical_exit_safe(osal_spinlock_t *l)  { (void)l; }
uint32_t osal_ticks_to_ms(uint32_t t) { return t; }

/* A tick early each time, as a delay may be. */
void osal_delay_ms(uint32_t ms)
{
    g_delayed += ms;
    g_timer += (int64_t)ms * 1000 - 700;
}

static void pass(int64_t us) { g_timer += us; g_slow += us; }

static int64_t now(void)
{
    struct timeval tv;
    CHECK_INT(dune_gettimeofday(&tv, NULL), 0);
    return (int64_t)tv.tv_sec * 1000000 + tv.tv_usec;
}

static int64_t mono(void)
{
    struct timespec ts;
    CHECK_INT(dune_gettime(CLOCK_MONOTONIC, &ts), 0);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

int main(void)
{
    g_slow = 350000;            /* the slow clock ran in the bootloader */
    g_timer = 1000;
    esp_libc_time_init();
    CHECK(now() == 350000);     /* 1970 and what the slow clock counted */
    pass(2000000);
    CHECK(now() == 2350000 && mono() == 2001000);

    struct timeval set = { .tv_sec = 1798000000, .tv_usec = 250000 };
    CHECK_INT(dune_settimeofday(&set, NULL), 0);
    CHECK(now() == 1798000000250000);
    pass(1500000);
    CHECK(now() == 1798000001750000 && mono() == 3501000);

    /* The slow clock is less exact: at a restart the date it keeps is made that of the timer. */
    g_timer += 400;
    esp_sync_timekeeping_timers();
    CHECK(now() == 1798000001750400);
    g_slow += 10000000;         /* deep sleep: the timer starts again */
    g_timer = 900;
    esp_libc_time_init();
    CHECK(now() == 1798000011750400 && mono() == 900);

    struct timespec ts = { .tv_sec = 1900000000, .tv_nsec = 123456789 };
    CHECK_INT(dune_settime(CLOCK_REALTIME, &ts), 0);
    CHECK_INT(dune_gettime(CLOCK_REALTIME, &ts), 0);
    CHECK(ts.tv_sec == 1900000000 && ts.tv_nsec == 123456000);
    CHECK_INT(dune_getres(CLOCK_MONOTONIC, &ts), 0);
    CHECK(ts.tv_sec == 0 && ts.tv_nsec == 1000);

    errno = 0;
    CHECK(dune_settime(CLOCK_MONOTONIC, &ts) == -1 && errno == EINVAL);
    errno = 0;
    CHECK(dune_gettime(77, &ts) == -1 && errno == EINVAL);
    CHECK(dune_gettime(CLOCK_REALTIME, NULL) == -1);

    int64_t from = mono();
    dune_usleep(600);
    CHECK(mono() - from == 600 && g_busy == 600 && g_delayed == 0);
    from = mono();
    dune_usleep(5000);
    CHECK(mono() - from >= 5000 && g_busy == 600);
    return t_report("test_libc_clock");
}
