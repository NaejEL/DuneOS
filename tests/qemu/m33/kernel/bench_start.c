/* The kernel on QEMU: the start of both cores and the platform's answers. A restart, a panic or a kernel fault ends
 * the run with a status run_kernel.py reads. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "duneos/boot.h"
#include "duneos/dheap_regions.h"
#include "duneos/osal.h"
#include "duneos/platform.h"
#include "duneos/sys_backend.h"
#include "duneos_posix.h"
#include "dsched_armv8m.h"
#include "semihost.h"

#define BOOT_STACK   8192u
#define IDLE_STACK   1024u
#define EXIT_RESTART 0
#define EXIT_PANIC   3

extern uint32_t __stack_bottom_core0, __stack_bottom_core1;
const void *qemu_vectors1(void);
void qemu_clock_init(void);
void qemu_core_irqs(void);
void qemu_release_core1(const void *vectors1);
void qemu_main(unsigned core) __attribute__((noreturn));

static uint8_t s_idle[DSCHED_NUM_CORES][IDLE_STACK] __attribute__((aligned(16)));
static void (*s_put)(char c);

int  arm_app_fault(uint32_t *frame, uint32_t exc_return, uint32_t exception);
void fault_c(uint32_t exc_return, uint32_t *frame, uint32_t ipsr);
void duneos_reboot_download(void);

static void __attribute__((noreturn)) die(const char *text)
{
    sh_puts("[bench] panic: ");
    sh_puts(text);
    sh_puts("\n");
    sh_exit(EXIT_PANIC);
}

void fault_c(uint32_t exc_return, uint32_t *frame, uint32_t ipsr)
{
    if (dsched_arm_stack_fault(exc_return) || arm_app_fault(frame, exc_return, ipsr & 0x1FFu)) return;
    char text[160];
    snprintf(text, sizeof(text), "exception %u in task %s, pc %08x lr %08x cfsr %08x bfar %08x", (unsigned)(ipsr & 0x1FFu),
             osal_task_name(NULL), (unsigned)frame[6], (unsigned)frame[5], (unsigned)DSCHED_ARM_SCS(DSCHED_ARM_CFSR),
             (unsigned)DSCHED_ARM_SCS(0x0D38u));
    die(text);
}

void Unexpected_Handler(void);
void Unexpected_Handler(void) { die("unexpected interrupt"); }
void dsched_arm_report(const char *why) { die(why); }
void abort(void)                        { die("abort"); }

void __assert_func(const char *file, int line, const char *func, const char *expr)
{
    char text[160];
    snprintf(text, sizeof(text), "assert %s:%d %s: %s", file, line, func ? func : "?", expr ? expr : "");
    die(text);
}

void osal_dsched_panic_print(const char *fmt, ...)
{
    char line[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    sh_puts(line);
    for (const char *p = line; *p && s_put; p++) s_put(*p);
}

void duneos_sys_restart(void)
{
    sh_puts("[bench] restart\n");
    sh_exit(EXIT_RESTART);
}

void duneos_hal_sleep_enter(void);
void duneos_hal_sleep_enter(void) { duneos_sys_restart(); }
void duneos_reboot_download(void) { duneos_sys_restart(); }

uint32_t duneos_sys_free_heap(void)
{
    osal_mem_info_t info;
    osal_mem_info(OSAL_MEM_ANY, &info);
    return (uint32_t)info.total_free;
}

bool duneos_sys_restarted(void)                            { return false; }
void duneos_sys_capture_panic_output(void (*put)(char c))  { s_put = put; }

void                        duneos_platform_early_console(void)     {}
duneos_reset_cause_t        duneos_platform_reset_cause(void)       { return DUNEOS_RESET_OTHER; }
uint32_t                    duneos_platform_boot_stack_bytes(void)  { return BOOT_STACK; }
const duneos_vfs_backend_t *duneos_platform_console_backend(void)   { return &duneos_posix_console; }
int                         duneos_platform_jtag_take(void *b, size_t n) { (void)b; (void)n; return 0; }

/* The watchdog of the board, in software: a core that does not beat for BITE_MS ends the run. */
#define BITE_MS 3000u

static volatile uint32_t s_beat_ms[DSCHED_NUM_CORES];

static void beat_task(void *arg)
{
    for (;;) {
        s_beat_ms[(uintptr_t)arg] = osal_uptime_ms();
        osal_delay_ms(20);
    }
}

static void watch(void *arg)
{
    (void)arg;
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++)
        if (s_beat_ms[c] && osal_uptime_ms() - s_beat_ms[c] > BITE_MS) die(c ? "core 1 stopped beating" : "core 0 stopped beating");
}

extern uint8_t __heap_start[], __heap_end[];

bool duneos_posix_heap_start(void)
{
    const dheap_piece_t all = { (uintptr_t)__heap_start, (uintptr_t)__heap_end, (uintptr_t)__heap_end, { { DHEAP_DEFAULT, 0, 0 } } };
    return dheap_regions_add(&all);
}

static void start_watchdog(void)
{
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        osal_task_config_t cfg = { .name = "beat", .func = beat_task, .arg = (void *)(uintptr_t)c, .stack_size = 1024,
                                   .priority = DUNEOS_SYS_BEAT_PRIORITY, .core_id = (int)c };
        if (osal_task_create(&cfg, NULL) != 0) die("no heartbeat");
    }
    osal_timer_start(osal_timer_create("watchdog", 500, true, watch, NULL));
}

static void boot_task(void *arg)
{
    (void)arg;
    duneos_posix_stdio_open();
    duneos_boot_run();
    osal_task_delete(NULL);
}

extern void (*__init_array_start[])(void);
extern void (*__init_array_end[])(void);

void qemu_main(unsigned core)
{
    dsched_arm_core_init(core, (uint32_t)(uintptr_t)(core ? &__stack_bottom_core1 : &__stack_bottom_core0) + 32u);
    qemu_core_irqs();
    if (core == 0u) {
        for (void (**ctor)(void) = __init_array_start; ctor < __init_array_end; ctor++) (*ctor)();
        qemu_clock_init();
        if (!duneos_posix_heap_start()) die("no heap");
        dsched_init(osal_dsched_hooks());
        if (osal_dsched_start() != 0) die("no timer service");
        osal_task_config_t cfg = { .name = "main", .func = boot_task, .stack_size = BOOT_STACK, .priority = 2 };
        if (osal_task_create(&cfg, NULL) != 0) die("no boot task");
        start_watchdog();
#if DSCHED_NUM_CORES > 1
        qemu_release_core1(qemu_vectors1());
#endif
        (void)dsched_port_irq_off();
    } else {
        __asm__ volatile("cpsie i");
    }
    dsched_start(s_idle[core], IDLE_STACK);
    for (;;) {
    }
}
