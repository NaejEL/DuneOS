/*
 * clock.c — the two clocks. CLOCK_MONOTONIC is the high-resolution timer, which starts again at every wake from deep
 * sleep. CLOCK_REALTIME is the chip's slow clock, which does not, plus the date it was at zero: two registers a reset
 * and deep sleep keep hold that date, so the time of day survives both. The timer gives the microseconds, and its
 * distance to the slow clock is measured at boot and after each sleep.
 */
#include <errno.h>
#include <stdint.h>
#include <sys/time.h>
#include <sys/times.h>
#include <time.h>
#include <unistd.h>

#include "duneos/osal.h"
#include "esp_private/system_internal.h"
#include "esp_rom_sys.h"
#include "esp_rtc_time.h"
#include "rom/rtc.h"
#include "soc/rtc.h"

#define US 1000000

static osal_spinlock_t s_lock = OSAL_SPINLOCK_INIT;
static int64_t         s_timer_to_slow_us;

static int64_t kept_date(void)
{
    return (int64_t)((uint64_t)REG_READ(RTC_BOOT_TIME_HIGH_REG) << 32 | REG_READ(RTC_BOOT_TIME_LOW_REG));
}

static void keep_date(int64_t us)
{
    REG_WRITE(RTC_BOOT_TIME_LOW_REG, (uint32_t)us);
    REG_WRITE(RTC_BOOT_TIME_HIGH_REG, (uint32_t)((uint64_t)us >> 32));
}

static int64_t real_us(void)
{
    osal_critical_enter_safe(&s_lock);
    const int64_t us = kept_date() + s_timer_to_slow_us + esp_system_get_time();
    osal_critical_exit_safe(&s_lock);
    return us;
}

static void set_real_us(int64_t us)
{
    osal_critical_enter_safe(&s_lock);
    keep_date(us - s_timer_to_slow_us - esp_system_get_time());
    osal_critical_exit_safe(&s_lock);
}

void esp_libc_time_init(void)
{
    s_timer_to_slow_us = (int64_t)esp_rtc_get_time_us() - esp_system_get_time();
}

/* ESP-IDF calls it before a restart and a sleep: the date of the slow clock becomes the one the timer showed. */
void esp_sync_timekeeping_timers(void)
{
    const int64_t slow = (int64_t)esp_rtc_get_time_us();
    osal_critical_enter_safe(&s_lock);
    const int64_t now = (int64_t)slow - esp_system_get_time();
    keep_date(kept_date() + s_timer_to_slow_us - now);
    s_timer_to_slow_us = now;
    osal_critical_exit_safe(&s_lock);
}

static int invalid(void)
{
    errno = EINVAL;
    return -1;
}

int clock_gettime(clockid_t clock, struct timespec *ts)
{
    if (!ts || (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC)) return invalid();
    const int64_t us = clock == CLOCK_REALTIME ? real_us() : esp_system_get_time();
    ts->tv_sec  = (time_t)(us / US);
    ts->tv_nsec = (long)(us % US) * 1000;
    return 0;
}

int clock_getres(clockid_t clock, struct timespec *res)
{
    if (!res || (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC)) return invalid();
    *res = (struct timespec){ .tv_nsec = 1000 };
    return 0;
}

int clock_settime(clockid_t clock, const struct timespec *ts)
{
    if (!ts || clock != CLOCK_REALTIME) return invalid();
    set_real_us((int64_t)ts->tv_sec * US + ts->tv_nsec / 1000);
    return 0;
}

int gettimeofday(struct timeval *restrict tv, void *restrict tz)
{
    (void)tz;
    if (tv) {
        const int64_t us = real_us();
        tv->tv_sec  = (time_t)(us / US);
        tv->tv_usec = (suseconds_t)(us % US);
    }
    return 0;
}

int settimeofday(const struct timeval *tv, const struct timezone *tz)
{
    (void)tz;
    if (tv) set_real_us((int64_t)tv->tv_sec * US + tv->tv_usec);
    return 0;
}

int usleep(useconds_t us)
{
#ifdef OSAL_BACKEND_FREERTOS_ESP_IDF
    /* A delay in ticks may end one tick early: the clock decides. Less than a tick is a busy wait. */
    const uint32_t tick = osal_ticks_to_ms(1) * 1000u;
    if (us < tick) {
        esp_rom_delay_us(us);
        return 0;
    }
    const int64_t until = esp_system_get_time() + us;
    for (int64_t left = us; left > 0; left = until - esp_system_get_time())
        osal_delay_ms((uint32_t)((left + 999) / 1000));
#else
    osal_sleep_us(us);
#endif
    return 0;
}

unsigned int sleep(unsigned int seconds)
{
    while (seconds) {                       /* usleep()'s argument ends at 71 minutes */
        const unsigned int part = seconds < 3600 ? seconds : 3600;
        usleep(part * US);
        seconds -= part;
    }
    return 0;
}
