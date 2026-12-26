/*
 * The SDK-neutral boot sequence (ADR 065). Compiled in place by each SDK's entry
 * component; it reaches the SDK only through duneos/platform.h.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// First: a board with GPIO expanders defines DUNEOS_GPIO_DIR_INPUT as a macro, which breaks the enum.
#include "duneos/hal_gpio.h"
#include "duneos/hal_sleep.h"
#include "board_config.h"
#include "duneos/abi.h"
#include "duneos/ambient.h"
#include "duneos/boot.h"
#include "duneos/hal_heap_map.h"
#include "duneos/init.h"
#include "duneos/klog.h"
#include "duneos/liveness_guard.h"
#include "duneos/loader.h"
#include "duneos/meminfo.h"
#include "duneos/osal.h"
#include "duneos/platform.h"
#include "duneos/supervisor.h"
#include "duneos/task.h"
#include "duneos/twdt_report.h"
#include "duneos/vfs.h"
#ifdef CONFIG_DUNEOS_HEAP_REGION_DUMP
#include "duneos/heap_regions.h"
#endif

static const char *TAG = "duneos";

static void kernel_idle(void)
{
    klog_i(TAG, "kernel idle");
    while (1) duneos_task_delay_ms(5000);
}

/* BRICK-01: a watchdog now reboots a wedged board by design, so the next boot
 * must say why it happened — nothing else survives the reset. */
static void log_previous_reset(void)
{
    const duneos_reset_cause_t cause = duneos_platform_reset_cause();
    const char *why = NULL;
    switch (cause) {
    case DUNEOS_RESET_TASK_WDT: why = "task watchdog"; break;
    case DUNEOS_RESET_INT_WDT:  why = "interrupt watchdog"; break;
    case DUNEOS_RESET_PANIC:    why = "panic"; break;
    default: break;
    }
    if (cause == DUNEOS_RESET_DEEP_SLEEP) {
        int pin = -1;
        switch (duneos_hal_sleep_wake(&pin)) {
        case DUNEOS_SLEEP_WAKE_PIN:
            klog_i(TAG, "previous reset: deep sleep wake (pin %d)", pin);
            break;
        case DUNEOS_SLEEP_WAKE_TIMER:
            klog_i(TAG, "previous reset: deep sleep wake (timer)");
            break;
        default:
            klog_i(TAG, "previous reset: deep sleep wake");
            break;
        }
    }
    const char *section = duneos_liveness_guard_take_boot_report();
    char twdt[TWDT_LINE_MAX];
    const bool have_twdt = twdt_hook_take_boot_line(twdt, sizeof(twdt));
    if (section)
        klog_w(TAG, "previous reset: liveness watchdog, section '%s'", section);
    else if (why && have_twdt && cause == DUNEOS_RESET_TASK_WDT)
        klog_w(TAG, "%s", twdt);
    else if (why)
        klog_w(TAG, "previous reset: %s", why);
}

/* Launch all services defined in /init.yaml (and /sd/init.yaml).
 * Returns the number of services successfully started, or -1 on config error. */
static int launch_from_init_yaml(void)
{
    duneos_init_config_t cfg;
    int rc = duneos_init_load(&cfg);

    if (rc == -ENOENT) {
        klog_i(TAG, "no init.yaml — using autoboot fallback");
        return -1;
    }
    if (rc != 0) {
        klog_w(TAG, "init.yaml load error: %s — using autoboot fallback",
               strerror(-rc));
        return -1;
    }

    /* duneos_init_run() handles immediate vs deferred launches and registers
     * an exit observer for the `after:` dependency mechanism. Returns the
     * total number of scheduled services (immediate + deferred). */
    return duneos_init_run(&cfg);
}

/* LEG-37: main_task runs the whole boot — the LittleFS and SD mounts and the
 * loader scan of every .dap — and an overflow here lands in the adjacent heap,
 * surfacing as TLSF corruption thousands of instructions later rather than as a
 * stack report. The init.yaml launch is the deepest point, so the mark is taken
 * right after it. It is published as ambient state (ADR 027) rather than logged:
 * the margin stays one `free` away instead of costing a line on every boot.
 *
 * The total is the platform's real stack size, NOT the configured one: an SDK may
 * add to what the board asks for (the ESP-IDF entry adds 512 B, see its
 * duneos_platform_boot_stack_bytes). The high-water mark reports free space against
 * that real size, so subtracting the configured value instead understates both the
 * stack and the peak. */
static void publish_boot_stack_mark(void)
{
    size_t free_bytes = osal_task_stack_high_water(NULL);
    uint32_t total    = duneos_platform_boot_stack_bytes();

    ambient_stack_t st = {
        .total = total,
        .peak  = (free_bytes < (size_t)total) ? (uint32_t)(total - free_bytes) : 0,
    };

    mkdir(AMBIENT_STATE_DIR, 0755);
    int fd = open(AMBIENT_STACK_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        klog_w(TAG, "cannot publish %s: %s", AMBIENT_STACK_PATH, strerror(errno));
        return;
    }
    if (write(fd, &st, sizeof(st)) != (ssize_t)sizeof(st))
        klog_w(TAG, "short write to %s", AMBIENT_STACK_PATH);
    close(fd);
}

/* Legacy single-app boot: scan /bin, /sd/bin and /sd/apps, honour /sd/autoboot if present.
 * The list is a heap block for the length of the call, not a static: 12928 B of
 * permanent .bss for a path taken only when /init.yaml is missing (RAM-02).
 * supervisor_launch copies the path into the slot, so the block can go after it. */
static int launch_autoboot(void)
{
    const size_t bytes = sizeof(duneos_app_info_t) * DUNEOS_MAX_APPS;
    duneos_app_info_t *apps = malloc(bytes);
    if (!apps) {
        klog_e(TAG, "alloc failed: autoboot app list %u B", (unsigned)bytes);
        return 0;
    }

    int count = 0;
    duneos_loader_scan(apps, DUNEOS_MAX_APPS, &count);

    if (count == 0) {
        free(apps);
        klog_w(TAG, "no apps found in /bin, /sd/bin or /sd/apps");
        return 0;
    }

    const duneos_app_info_t *target = duneos_loader_select(apps, count);
    klog_i(TAG, "autoboot: launching '%s' v%s",
           target->meta.name, target->meta.version);

    int rc = duneos_supervisor_launch(target->path);
    free(apps);
    if (rc != 0) {
        klog_e(TAG, "launch failed: %s", strerror(-rc));
        return 0;
    }
    return 1;
}

static void log_heap_map(void)
{
    char line[96];
    int level = hal_heap_map_report(line, sizeof(line));
    if (level < 0)
        klog_e(TAG, "%s", line);
    else if (level > 0)
        klog_i(TAG, "%s", line);
}

void duneos_boot_run(void)
{
    hal_heap_map_init();

    /* Baseline before DuneOS does anything → IDF/FreeRTOS startup heap cost. */
    duneos_meminfo_mark(0);

    /* First thing: capture the ROM-level print output into the klog ring —
     * panic/assert output is unreadable otherwise on boards with no UART0 header. */
    klog_capture_rom_output();

    duneos_liveness_guard_start();

    duneos_platform_early_console();

#ifdef DUNEOS_BOARD_HOLD_LOW_PINS
    {
        static const int hold_low[] = DUNEOS_BOARD_HOLD_LOW_PINS;
        for (unsigned i = 0; i < sizeof(hold_low) / sizeof(hold_low[0]); i++) {
            duneos_hal_gpio_set_dir(hold_low[i], DUNEOS_GPIO_DIR_OUTPUT);
            duneos_hal_gpio_set_level(hold_low[i], 0);
        }
    }
#endif

#ifdef DUNEOS_BOARD_PWR_EN_PIN
    /* Raise the peripheral rail before any bus comes up. The 50 ms is the
     * card's power-up ramp, not decoration: SD needs a clean rail before CMD0. */
    duneos_hal_gpio_set_dir(DUNEOS_BOARD_PWR_EN_PIN, DUNEOS_GPIO_DIR_OUTPUT);
    duneos_hal_gpio_set_level(DUNEOS_BOARD_PWR_EN_PIN, 1);
    osal_delay_ms(50);
#endif

    /* duneos_vfs_init() calls drv_usb_preinit() as its very first action,
     * which brings up TinyUSB and CDC.  Log the banner after that so the
     * message reliably reaches /dev/ttyACM0 in USB CDC console mode. */
    if (duneos_vfs_init() != 0) {
        klog_e(TAG, "VFS init failed — see the error above; kernel idle");
        kernel_idle();
        return;
    }

    klog_i(TAG, "DuneOS " DUNEOS_VERSION_STRING " (ABI v%d)", DUNEOS_ABI_VERSION);
    log_heap_map();
    log_previous_reset();
#ifdef CONFIG_DUNEOS_LIVENESS_TEST_HOOK
    duneos_liveness_guard_test_hook();
#endif

    duneos_loader_init();

    if (duneos_supervisor_init() != 0) {
        klog_e(TAG, "supervisor init failed");
        kernel_idle();
        return;
    }

    /* Baseline after kernel init, before any service → DuneOS kernel cost is
     * (entry − kernel); everything after is running services (apps + WiFi). */
    duneos_meminfo_mark(1);
#ifdef CONFIG_DUNEOS_HEAP_REGION_DUMP
    duneos_heap_regions_log("kernel-ready");
#endif

    int launched = launch_from_init_yaml();
    if (launched < 0) {
        /* init.yaml absent or unparseable — fall back to legacy autoboot */
        launched = launch_autoboot();
    }

    /* Before the "nothing to run" bail-out: launch_autoboot() also returns 0
     * when duneos_supervisor_launch() fails, which happens only after a full
     * duneos_loader_load() — the deepest chain of the boot. Publishing after
     * the bail-out would lose the mark on exactly the boots that reach furthest. */
    publish_boot_stack_mark();
#ifdef CONFIG_DUNEOS_HEAP_REGION_DUMP
    duneos_heap_regions_log("boot-set");
#endif

    if (launched == 0) {
        klog_w(TAG, "nothing to run");
        kernel_idle();
        return;
    }

    /* RAM-03: nothing here waits for the services. Returning lets the SDK entry
     * free the boot task (the ESP-IDF entry lets its main task end); the
     * supervisor, init and the loader keep their own state. */
}
