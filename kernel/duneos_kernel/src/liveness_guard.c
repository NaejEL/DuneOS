#include "duneos/liveness_guard.h"
#include "duneos/liveness.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "esp_attr.h"
#include "esp_system.h"

#include "duneos/supervisor.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#ifdef CONFIG_DUNEOS_LIVENESS_TEST_HOOK
#include <sys/stat.h>
#include <unistd.h>
#endif

#define CHECK_PERIOD_MS 500u
#define CHECK_STACK_BYTES 2048u
/* Above every app (2) and the supervisor, below the ESP-IDF timer and IPC tasks:
 * a blocked kernel path must be reportable even while a lower task spins. */
#define CHECK_PRIORITY  ((uint8_t)(osal_max_priority() - 3))
#define REPORT_MAGIC    0x4C495645u
#define REPORT_NAME_MAX 24

static const char *TAG = "duneos/liveness";

static duneos_liveness_t s_live;
static osal_spinlock_t   s_mux = OSAL_SPINLOCK_INIT;
static bool              s_started;
static const char       *s_fired_name;
static volatile bool     s_rebooting;

/* Survives esp_restart(); the magic tells a real record from power-on garbage. */
static RTC_NOINIT_ATTR struct {
    uint32_t magic;
    char     name[REPORT_NAME_MAX];
} s_report;

/* Called with s_mux held: record the name only, the reboot happens outside. */
static void on_expired(const char *name, void *ctx)
{
    (void)ctx;
    if (!s_fired_name) s_fired_name = name;
}

/* Runs in a task that may be the only thing still working: no klog, no heap, the
 * RTC record first, then one ROM print, then the reset. */
static void checker_task(void *arg)
{
    (void)arg;
    for (;;) {
        osal_delay_ms(CHECK_PERIOD_MS);
        osal_critical_enter(&s_mux);
        duneos_liveness_check(&s_live, osal_uptime_ms());
        const char *name = s_fired_name;
        osal_critical_exit(&s_mux);
        if (!name) continue;

        strncpy(s_report.name, name, REPORT_NAME_MAX - 1);
        s_report.name[REPORT_NAME_MAX - 1] = '\0';
        s_report.magic = REPORT_MAGIC;
        osal_panic_print("[KERN] liveness: section '%s' made no progress, rebooting\n", name);
        s_rebooting = true;
        esp_restart();
    }
}

void duneos_liveness_guard_start(void)
{
    if (s_started) return;
    s_started = true;
    duneos_liveness_init(&s_live, on_expired, NULL);

    osal_task_config_t cfg = {
        .name            = "duneos_live",
        .func            = checker_task,
        .arg             = NULL,
        .stack_size      = CHECK_STACK_BYTES,
        .priority        = CHECK_PRIORITY,
        .use_psram_stack = false,
        .core_id         = OSAL_CORE_ANY,
        .static_tcb      = NULL,
        .static_stack    = NULL,
    };
    if (osal_task_create(&cfg, NULL) != 0)
        klog_w(TAG, "checker task not started: blocked kernel paths will not reboot the board");
}

int duneos_liveness_guard_enter(const char *name, uint32_t budget_ms)
{
    osal_critical_enter(&s_mux);
    int token = duneos_liveness_enter(&s_live, name, osal_uptime_ms(), budget_ms);
    osal_critical_exit(&s_mux);
    return token;
}

void duneos_liveness_guard_progress(int token)
{
    osal_critical_enter(&s_mux);
    duneos_liveness_progress(&s_live, token, osal_uptime_ms());
    osal_critical_exit(&s_mux);
    duneos_supervisor_io_progress();
}

void duneos_liveness_guard_leave(int token)
{
    osal_critical_enter(&s_mux);
    duneos_liveness_leave(&s_live, token);
    osal_critical_exit(&s_mux);
    duneos_supervisor_io_progress();
}

void duneos_liveness_guard_expire(const char *app)
{
    snprintf(s_report.name, REPORT_NAME_MAX, "stop/%s", app ? app : "?");
    s_report.magic = REPORT_MAGIC;
    osal_panic_print("[KERN] liveness: stop of '%s' stuck in a kernel section, rebooting\n",
                     app ? app : "?");
    s_rebooting = true;
    esp_restart();
    for (;;) {
    }
}

bool duneos_liveness_guard_rebooting(void)
{
    return s_rebooting;
}

const char *duneos_liveness_guard_take_boot_report(void)
{
    static char name[REPORT_NAME_MAX];
    if (s_report.magic != REPORT_MAGIC) return NULL;
    s_report.magic = 0;
    if (esp_reset_reason() != ESP_RST_SW) return NULL;
    memcpy(name, s_report.name, sizeof name);
    name[sizeof name - 1] = '\0';
    return name;
}

#ifdef CONFIG_DUNEOS_LIVENESS_TEST_HOOK
void duneos_liveness_guard_test_hook(void)
{
    static const char path[] = "/sd/.liveness_block";
    struct stat st;
    if (stat(path, &st) != 0) return;
    unlink(path);
    klog_w(TAG, "test hook: blocking inside section 'test/hook'");
    duneos_liveness_guard_enter("test/hook", DUNEOS_LIVENESS_TEST_HOOK_MS);
    for (;;) osal_delay_ms(1000);
}
#endif
