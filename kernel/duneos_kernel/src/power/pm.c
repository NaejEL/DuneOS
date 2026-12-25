#include "duneos/pm.h"

#include "duneos/hal_gpio.h"
#include "duneos/hal_sleep.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/platform.h"
#include "duneos/pm_lock.h"
#include "duneos/pm_suspend.h"
#include "duneos/supervisor.h"
#include "duneos/vfs.h"
#include "screen_power.h"
#include "board_config.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#if DUNEOS_HAS_SD
#include "duneos/sd_admin.h"
#endif

static const char *TAG = "duneos/pm";

#define RELEASE_POLL_MS  10u

static pm_lock_t    s_lock;
static osal_mutex_t s_mutex;
static uint32_t     s_boot_wake;
static bool         s_display_held;

static void apply_display_lock_locked(void)
{
    bool held = pm_lock_count(&s_lock, PM_LOCK_DISPLAY) > 0;
    if (held == s_display_held)
        return;
    s_display_held = held;
    screen_power_set_display_lock(held);
}

void duneos_pm_init(void)
{
    pm_lock_init(&s_lock);
    s_mutex = osal_mutex_create();
    if (!s_mutex)
        klog_e(TAG, "no mutex, wake locks disabled");

#ifdef DUNEOS_POWER_WAKE_PIN
    /* Once, before the input driver arms its buttons: configuring a pin clears its interrupt,
     * so the suspend path never configures it again (it only reads the level). */
    duneos_hal_gpio_set_dir(DUNEOS_POWER_WAKE_PIN, DUNEOS_GPIO_DIR_INPUT);
    duneos_hal_gpio_set_pull(DUNEOS_POWER_WAKE_PIN,
                             DUNEOS_POWER_WAKE_ACTIVE_LOW ? DUNEOS_GPIO_PULL_UP
                                                          : DUNEOS_GPIO_PULL_DOWN);
#endif

    int pin = -1;
    s_boot_wake = pm_boot_wake(duneos_platform_reset_cause(), duneos_hal_sleep_wake(&pin));
}

int duneos_pm_open(const char *name)
{
    if (!s_mutex)
        return -ENODEV;
    osal_mutex_lock(s_mutex);
    int h = pm_lock_open(&s_lock, name);
    osal_mutex_unlock(s_mutex);
    return h;
}

void duneos_pm_close(int h)
{
    if (h < 0 || !s_mutex)
        return;
    osal_mutex_lock(s_mutex);
    pm_lock_close(&s_lock, h);
    apply_display_lock_locked();
    osal_mutex_unlock(s_mutex);
}

int duneos_pm_acquire(int h, uint32_t mask)
{
    if (h < 0 || !s_mutex)
        return 0;
    osal_mutex_lock(s_mutex);
    int rc = pm_lock_acquire(&s_lock, h, mask);
    apply_display_lock_locked();
    osal_mutex_unlock(s_mutex);
    return rc;
}

int duneos_pm_release(int h, uint32_t mask)
{
    if (h < 0 || !s_mutex)
        return 0;
    osal_mutex_lock(s_mutex);
    int rc = pm_lock_release(&s_lock, h, mask);
    apply_display_lock_locked();
    osal_mutex_unlock(s_mutex);
    return rc;
}

void duneos_pm_status(pm_status_t *out)
{
    memset(out, 0, sizeof *out);
    osal_mutex_lock(s_mutex);
    out->cpu_count     = pm_lock_count(&s_lock, PM_LOCK_CPU);
    out->display_count = pm_lock_count(&s_lock, PM_LOCK_DISPLAY);
    out->holder_count  = pm_lock_report(&s_lock, out->holder, PM_HOLDERS_REPORT);
    osal_mutex_unlock(s_mutex);
    out->screen_off = screen_power_query_off() ? 1u : 0u;
#ifdef DUNEOS_POWER_WAKE_PIN
    out->wake_pin        = DUNEOS_POWER_WAKE_PIN;
    out->wake_active_low = DUNEOS_POWER_WAKE_ACTIVE_LOW;
#else
    out->wake_pin = -1;
#endif
    out->boot_wake = s_boot_wake;
}

#ifdef DUNEOS_POWER_WAKE_PIN

static bool wake_pin_active(void)
{
    int level = duneos_hal_gpio_get_level(DUNEOS_POWER_WAKE_PIN);
    if (level < 0)
        return false;
    return (level == 0) == (DUNEOS_POWER_WAKE_ACTIVE_LOW != 0);
}

/* A wake pin still pressed at the moment of sleep would wake the chip at once:
 * wait for it to read inactive for a stretch, and give up if it never does. */
static int wait_wake_pin_quiet(void)
{
    const uint64_t t0 = duneos_hal_monotonic_us();
    uint64_t quiet_since = 0;
    bool quiet = false;
    for (;;) {
        const uint64_t now = duneos_hal_monotonic_us();
        if (wake_pin_active()) {
            quiet = false;
        } else if (!quiet) {
            quiet = true;
            quiet_since = now;
        } else if ((now - quiet_since) / 1000u >= PM_WAKE_QUIET_MS) {
            return 0;
        }
        if ((now - t0) / 1000u >= PM_WAKE_GIVE_UP_MS)
            return -EBUSY;
        if (duneos_supervisor_stop_pending())
            return -EINTR;
        duneos_supervisor_io_progress();
        osal_delay_ms(RELEASE_POLL_MS);
    }
}

#if DUNEOS_HAS_SD
/* The same path as the SD eject of /dev/sdctl, so no FAT write is in flight when
 * the chip powers down. A card that is not there or already ejected is fine; a
 * file left open or an MTP session refuses the sleep unless it is forced. */
static int quiesce_sd(uint32_t flags, bool *unmounted)
{
    *unmounted = false;
    sd_admin_state_t st = {
        .permitted      = true,
        .mounted        = duneos_vfs_sd_mounted(),
        .msc_registered = duneos_vfs_sd_msc_registered(),
        .msc_host_owns  = duneos_vfs_sd_host_owns(),
    };
    int rc = sd_admin_begin(SD_ADMIN_EJECT, &st);
    if (rc == 0) {
        rc = duneos_vfs_sd_eject();
        sd_admin_end();
    }
    if (rc == 0) {
        *unmounted = true;
        return 0;
    }
    if (rc == -ENODEV || rc == -EALREADY)
        return 0;
    if (flags & PM_SUSPEND_FORCE) {
        klog_w(TAG, "SD not unmounted before sleep (%d): forced", rc);
        return 0;
    }
    klog_w(TAG, "sleep refused: SD cannot be unmounted (%d)", rc);
    return -EAGAIN;
}

/* Best effort, after quiesce_sd unmounted the card for a sleep that did not happen;
 * a card the user ejected on purpose beforehand is left alone. */
static void restore_sd(void)
{
    sd_admin_state_t st = { .permitted = true };
    if (sd_admin_begin(SD_ADMIN_REMOUNT, &st) == 0) {
        duneos_vfs_sd_remount();
        sd_admin_end();
    }
}
#endif

static void log_cpu_holders(void)
{
    pm_holder_t h[PM_HOLDERS_REPORT];
    osal_mutex_lock(s_mutex);
    uint32_t n = pm_lock_report(&s_lock, h, PM_HOLDERS_REPORT);
    osal_mutex_unlock(s_mutex);
    if (n > PM_HOLDERS_REPORT)
        n = PM_HOLDERS_REPORT;
    char names[PM_HOLDERS_REPORT * (PM_HOLDER_NAME_MAX + 1) + 1];
    size_t used = 0;
    names[0] = '\0';
    for (uint32_t i = 0; i < n; i++) {
        if (!(h[i].mask & PM_LOCK_CPU))
            continue;
        used += (size_t)snprintf(names + used, sizeof names - used, "%s%.*s",
                                 used ? "," : "", PM_HOLDER_NAME_MAX, h[i].name);
    }
    klog_w(TAG, "sleep refused: CPU lock held by %s", names);
}

#endif /* DUNEOS_POWER_WAKE_PIN */

static uint32_t cpu_lock_count(void)
{
    osal_mutex_lock(s_mutex);
    uint32_t cpu = pm_lock_count(&s_lock, PM_LOCK_CPU);
    osal_mutex_unlock(s_mutex);
    return cpu;
}

int duneos_pm_suspend(uint32_t flags, uint32_t timer_s)
{
    uint32_t cpu = cpu_lock_count();

#ifdef DUNEOS_POWER_WAKE_PIN
    const bool have_wake_pin = true;
#else
    const bool have_wake_pin = false;
#endif
    int rc = pm_suspend_decide(have_wake_pin, cpu, flags, timer_s);
#ifdef DUNEOS_POWER_WAKE_PIN
    if (rc == -EBUSY)
        log_cpu_holders();
    if (rc != 0)
        return rc;

    rc = wait_wake_pin_quiet();
    if (rc != 0) {
        klog_w(TAG, "sleep refused: the wake pin stays active");
        return rc;
    }

#if DUNEOS_HAS_SD
    bool sd_unmounted = false;
    rc = quiesce_sd(flags, &sd_unmounted);
    if (rc != 0)
        return rc;
    duneos_supervisor_io_progress();
#endif

    /* The pin wait and the unmount take time: a CPU lock taken meanwhile (audio
     * opened, an MTP session) still refuses. The card is put back, best effort,
     * and nothing is armed yet. */
    rc = pm_suspend_decide(true, cpu_lock_count(), flags, timer_s);
    if (rc == 0 && duneos_supervisor_stop_pending())
        rc = -EINTR;
    if (rc != 0) {
        if (rc == -EBUSY)
            log_cpu_holders();
#if DUNEOS_HAS_SD
        if (sd_unmounted)
            restore_sd();
#endif
        return rc;
    }

    /* Armed after the card is unmounted, not before, so a refusal above leaves the wake
     * source unarmed; the pad itself stays with its driver until the sleep starts. */
    rc = duneos_hal_sleep_arm_pin(DUNEOS_POWER_WAKE_PIN, DUNEOS_POWER_WAKE_ACTIVE_LOW != 0);
    if (rc == 0 && timer_s > 0)
        rc = duneos_hal_sleep_arm_timer(timer_s);
    if (rc != 0)
        klog_e(TAG, "sleep refused: cannot arm the wake source (%d)", rc);
    /* The last place a sleep can still be refused: a stop sent to the caller during the
     * unmount ends it here, with nothing armed and the card back. */
    if (rc == 0 && duneos_supervisor_stop_pending())
        rc = -EINTR;
    if (rc != 0) {
        duneos_hal_sleep_disarm();
#if DUNEOS_HAS_SD
        if (sd_unmounted)
            restore_sd();
#endif
        return rc;
    }

    screen_power_panel_off();
    klog_i(TAG, "deep sleep: wake on GPIO%d%s", DUNEOS_POWER_WAKE_PIN,
           timer_s ? " or timer" : "");
#if DUNEOS_HAS_SD
    /* Deep sleep runs no shutdown handler: wait for the SD command in flight like a restart
     * does (SD-WAKE-01). After an eject there is none; a forced sleep may have a card still
     * mounted. The lock is kept, the board powers down. */
    duneos_vfs_sd_quiesce();
#endif
    duneos_hal_sleep_enter();
#else
    return rc != 0 ? rc : -ENOTSUP;
#endif
}
