/*
 * rtos_port.c — the scheduler core under ESP-IDF on the ESP32-S3: what FreeRTOS's port and its start gave the rest of
 * ESP-IDF, over dsched and the Xtensa port (arch/xtensa_lx7/sched, chained to ESP-IDF's vectors).
 */
#include <string.h>

#include "rtos_internal.h"

#include "boot_guard.h"
#include "dsched_esp32s3.h"
#include "dsched_xtensa.h"
#include "duneos/klog.h"
#include "duneos/twdt_report.h"

#include "esp_cpu.h"
#include "freertos/freertos_debug.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_private/esp_ipc_isr.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "hal/crosscore_int_ll.h"
#include "soc/extmem_reg.h"
#include "soc/interrupts.h"
#include "soc/periph_defs.h"
#include "xt_utils.h"
#include "xtensa_api.h"
#include "xtensa_context.h"

#if !CONFIG_IDF_TARGET_ESP32S3 || portNUM_PROCESSORS != DSCHED_NUM_CORES
#error "written for the two cores of the ESP32-S3"
#endif

/* 352 bytes used on a full CardPuter image. The hooks never wait; one that did would be a fault here anyway. */
#define IDLE_STACK 768

static StackType_t s_irq_stack[portNUM_PROCESSORS][configISR_STACK_SIZE] __attribute__((aligned(64)));
static StackType_t s_idle_stack[portNUM_PROCESSORS][IDLE_STACK] __attribute__((aligned(16)));

/* Read by ESP-IDF's app_startup.c. */
volatile unsigned port_xSchedulerRunning[portNUM_PROCESSORS];
volatile unsigned port_uxCoreStartupDone[portNUM_PROCESSORS];

static bool s_caches_shown;

static inline __attribute__((always_inline)) bool caches_on(void)
{
    return (REG_READ(EXTMEM_ICACHE_CTRL_REG) & EXTMEM_ICACHE_ENABLE) != 0u &&
           (REG_READ(EXTMEM_DCACHE_CTRL_REG) & EXTMEM_DCACHE_ENABLE) != 0u;
}

/* --- Start ----------------------------------------------------------------------------------- */

/* From the first task ESP-IDF makes, in a constructor of its own, long before the start of the scheduler. */
void rtos_ready(void)
{
    static bool done;
    if (!done) {
        done = true;
        dsched_init(osal_dsched_hooks());
    }
}

static void start_this_core(void)
{
    const unsigned c = xPortGetCoreID();
    ESP_ERROR_CHECK(esp_intr_alloc(ETS_SYSTIMER_TARGET0_INTR_SOURCE + c, ESP_INTR_FLAG_LEVEL1 | ESP_INTR_FLAG_IRAM,
                                   (intr_handler_t)dsched_esp32s3_timer_irq, NULL, NULL));
    memset(s_irq_stack[c], 0xA5, configISR_STACK_SIZE);
    dsched_xtensa_core_init(c, (uint32_t)s_irq_stack[c], (uint32_t)(s_irq_stack[c] + configISR_STACK_SIZE), 0);
    dsched_esp32s3_alarm_start();
    esp_ipc_isr_init();
    port_xSchedulerRunning[c] = 1;
    xthal_window_spill();
    dsched_start(s_idle_stack[c], IDLE_STACK);
}

static uint32_t irq_stack_free(unsigned c)
{
    uint32_t n = 0;
    while (n < configISR_STACK_SIZE && s_irq_stack[c][n] == 0xA5u) {
        n++;
    }
    return n;
}

void rtos_report_stacks(void)
{
    dsched_esp32s3_alarm_t alarm[portNUM_PROCESSORS];
    dsched_esp32s3_alarm(0, &alarm[0]);
    dsched_esp32s3_alarm(1, &alarm[1]);
    klog_i("sched", "free stack: idle %u and %u of %u, interrupts %u and %u of %u, timers %u of %u; pulse late at most %u and %u us",
           (unsigned)dsched_task_stack_free(&dsched_g.core[0].idle),
           (unsigned)dsched_task_stack_free(&dsched_g.core[1].idle), IDLE_STACK, (unsigned)irq_stack_free(0),
           (unsigned)irq_stack_free(1), (unsigned)configISR_STACK_SIZE,
           (unsigned)dsched_task_stack_free(dsched_g.service), OSAL_DSCHED_SERVICE_STACK, (unsigned)alarm[0].late_us,
           (unsigned)alarm[1].late_us);
}

/* PS.UM is how the port tells a task from a handler; the start-up code runs with whatever it was given. */
static void as_a_task(void)
{
    uint32_t ps = PS_INTLEVEL(XCHAL_EXCM_LEVEL) | PS_UM | PS_WOE;
    __asm__ volatile("wsr.ps %0\n\trsync" : : "a"(ps) : "memory");
}

void vTaskStartScheduler(void)
{
    as_a_task();
    rtos_ready();
    ESP_ERROR_CHECK(osal_dsched_start() == 0 ? ESP_OK : ESP_FAIL);
    boot_guard_watch();
    s_caches_shown = caches_on();
    if (!s_caches_shown) {
        ESP_EARLY_LOGW("sched", "the state of the flash caches cannot be read here: switches are not checked");
    }
    start_this_core();
}

BaseType_t xPortStartScheduler(void)
{
    as_a_task();
    start_this_core();
    return pdFALSE;
}

/* The C library's thread-local variables, errno among them: a copy of the initial image at the top of the stack. The
 * compiler reads them at THREADPTR + 8 rounded up to the section's alignment (Xtensa's TLS layout). */
uintptr_t dsched_xtensa_tls(uintptr_t top, uint32_t *threadptr)
{
    extern int  _tls_section_alignment;
    extern char _thread_local_data_start, _thread_local_data_end, _thread_local_bss_end;
    const size_t init = (size_t)(&_thread_local_data_end - &_thread_local_data_start);
    const size_t all = (size_t)(&_thread_local_bss_end - &_thread_local_data_start);
    const uintptr_t align = (uintptr_t)&_tls_section_alignment;
    top = (top - all) & ~(uintptr_t)15u;
    memcpy((void *)top, &_thread_local_data_start, init);
    memset((char *)top + init, 0, all - init);
    *threadptr = (uint32_t)(top - ((8u + align - 1u) & ~(align - 1u)));
    return top;
}

/* --- Interrupts ------------------------------------------------------------------------------ */

typedef struct { void (*fn)(void *); void *arg; } line_t;
extern line_t _xt_interrupt_table[];

static volatile uint32_t s_ipi[portNUM_PROCESSORS];

/* The table ESP-IDF's allocator fills. The directed interrupt of the scheduler travels with ESP-IDF's own. */
void IRAM_ATTR dsched_xtensa_line(unsigned line)
{
    const unsigned c = xPortGetCoreID();
    const line_t *l = &_xt_interrupt_table[line * portNUM_PROCESSORS + c];
    __asm__ volatile("wsr.intclear %0" : : "a"(1u << line));
    l->fn(l->arg);
    if (s_ipi[c] != 0u) {
        s_ipi[c] = 0u;
        __asm__ volatile("memw");
        dsched_on_ipi();
    }
}

/* The code that turns the caches off holds the switch back first (vTaskSuspendAll). This proves it at each switch, on
 * the chip: the emulator does not show the state of the caches. */
void IRAM_ATTR dsched_xtensa_check_switch(void)
{
    if (s_caches_shown && !caches_on()) {
        static const DRAM_ATTR char text[] = "E sched: a switch with the flash cache off\n";
        esp_rom_printf(text);
        __builtin_trap();
    }
}

void IRAM_ATTR dsched_port_ipi(unsigned core)
{
    s_ipi[core] = 1u;
    __asm__ volatile("memw");
    crosscore_int_ll_trigger_interrupt(core);
}

void IRAM_ATTR dsched_esp32s3_pulse(void)
{
    extern void esp_vApplicationTickHook(void);
    esp_vApplicationTickHook();
}

/* Handlers of levels 2 and 3 would cut into the scheduler's own, so every handler written in C gets level 1. */
static bool level_one(int source, int *flags)
{
    if ((*flags & ESP_INTR_FLAG_LEVELMASK) != 0 && (*flags & ESP_INTR_FLAG_LEVEL1) == 0 &&
        (*flags & ESP_INTR_FLAG_LOWMED) != 0) {
        ESP_EARLY_LOGE("sched", "interrupt source %d asks for level 2 or 3 only (flags 0x%x): refused", source,
                       *flags);
        return false;
    }
    if ((*flags & ESP_INTR_FLAG_LEVELMASK) == 0 || (*flags & ESP_INTR_FLAG_LEVEL1) != 0) {
        *flags = (*flags & ~ESP_INTR_FLAG_LEVELMASK) | ESP_INTR_FLAG_LEVEL1;
    }
    return true;
}

esp_err_t __real_esp_intr_alloc_info(const esp_intr_alloc_info_t *info, intr_handle_t *out);

esp_err_t __wrap_esp_intr_alloc_info(const esp_intr_alloc_info_t *info, intr_handle_t *out)
{
    esp_intr_alloc_info_t i = *info;
    return level_one(i.source, &i.flags) ? __real_esp_intr_alloc_info(&i, out) : ESP_ERR_NOT_SUPPORTED;
}

/* The three calls below end in the same function of ESP-IDF, inside one file, where the linker redirects nothing. */
esp_err_t __wrap_esp_intr_alloc_intrstatus_bind(int source, int flags, uint32_t reg, uint32_t mask, intr_handler_t fn,
                                                void *arg, intr_handle_t shared, intr_handle_t *out)
{
    const esp_intr_alloc_info_t i = {
        .source = source, .flags = flags, .intrstatusreg = reg, .intrstatusmask = mask, .handler = fn, .arg = arg,
        .bind_by.handle = shared,
    };
    return __wrap_esp_intr_alloc_info(&i, out);
}

esp_err_t __wrap_esp_intr_alloc_intrstatus(int source, int flags, uint32_t reg, uint32_t mask, intr_handler_t fn,
                                           void *arg, intr_handle_t *out)
{
    return __wrap_esp_intr_alloc_intrstatus_bind(source, flags, reg, mask, fn, arg, NULL, out);
}

esp_err_t __wrap_esp_intr_alloc_bind(int source, int flags, intr_handler_t fn, void *arg, intr_handle_t shared,
                                     intr_handle_t *out)
{
    return __wrap_esp_intr_alloc_intrstatus_bind(source, flags, 0, 0, fn, arg, shared, out);
}

esp_err_t __wrap_esp_intr_alloc(int source, int flags, intr_handler_t fn, void *arg, intr_handle_t *out)
{
    return __wrap_esp_intr_alloc_intrstatus_bind(source, flags, 0, 0, fn, arg, NULL, out);
}

bool IRAM_ATTR rtos_isr_level_ok(void)
{
    uint32_t ps;
    __asm__ volatile("rsr.ps %0" : "=a"(ps));
    if ((ps & PS_INTLEVEL_MASK) <= XCHAL_EXCM_LEVEL) {
        return true;
    }
    static const DRAM_ATTR char text[] = "E sched: a FreeRTOS call at interrupt level %u, from 0x%08x: refused\n";
    esp_rom_printf(text, (unsigned)(ps & PS_INTLEVEL_MASK),
                   (unsigned)(((uintptr_t)__builtin_return_address(0) & 0x3FFFFFFFu) | 0x40000000u));
    return false;
}

BaseType_t IRAM_ATTR xPortInIsrContext(void)
{
    return port_xSchedulerRunning[xPortGetCoreID()] != 0u && dsched_port_in_irq();
}

BaseType_t IRAM_ATTR xPortInterruptedFromISRContext(void)
{
    return xPortInIsrContext();
}

void IRAM_ATTR vPortAssertIfInISR(void)
{
    configASSERT(xPortInIsrContext() == 0);
}

/* --- Critical sections ----------------------------------------------------------------------- *
 * One nesting count and one saved level per core, whatever locks are taken: sections of different locks may end in any
 * order, and the first one entered decides the level the last exit gives back. */

static struct { uint32_t depth, level; } s_critical[portNUM_PROCESSORS];

/* ESP-IDF's spinlock (spinlock.h): some of its code takes the same words with its own functions. Written again because
 * its checks carry strings in flash, which this code may not read. A broken lock is an illegal instruction here. */
static inline __attribute__((always_inline)) bool spin_take(spinlock_t *lock, uint32_t me, int32_t cycles)
{
    if (lock->owner == me) {
        lock->count++;
        return true;
    }
    if (!esp_cpu_compare_and_set(&lock->owner, SPINLOCK_FREE, me)) {
        const uint32_t start = esp_cpu_get_cycle_count();
        do {
            if (cycles != SPINLOCK_WAIT_FOREVER && esp_cpu_get_cycle_count() - start >= (uint32_t)cycles) {
                return false;
            }
        } while (!esp_cpu_compare_and_set(&lock->owner, SPINLOCK_FREE, me));
    }
    if (lock->count != 0u) {
        __builtin_trap();
    }
    lock->count = 1u;
    return true;
}

BaseType_t IRAM_ATTR __attribute__((optimize("-O2"))) xPortEnterCriticalTimeout(portMUX_TYPE *mux, BaseType_t timeout)
{
    uint32_t level = portSET_INTERRUPT_MASK_FROM_ISR();
    if (!spin_take(mux, xt_utils_get_raw_core_id(), timeout)) {
        portCLEAR_INTERRUPT_MASK_FROM_ISR(level);
        return pdFAIL;
    }
    const BaseType_t c = xPortGetCoreID();
    if (s_critical[c].depth++ == 0u) {
        s_critical[c].level = level;
    }
    return pdPASS;
}

void IRAM_ATTR __attribute__((optimize("-O2"))) vPortExitCritical(portMUX_TYPE *mux)
{
    const BaseType_t c = xPortGetCoreID();
    if (mux->owner != xt_utils_get_raw_core_id() || mux->count == 0u || s_critical[c].depth == 0u) {
        __builtin_trap();
    }
    if (--mux->count == 0u) {
        __asm__ volatile("memw" : : : "memory");
        mux->owner = SPINLOCK_FREE;
    }
    if (--s_critical[c].depth == 0u) {
        portCLEAR_INTERRUPT_MASK_FROM_ISR(s_critical[c].level);
    }
}

/* The kernel's, through the OSAL. */
void IRAM_ATTR osal_dsched_critical_enter(osal_spinlock_t *lock)
{
    (void)xPortEnterCriticalTimeout(lock, portMUX_NO_TIMEOUT);
}

void IRAM_ATTR osal_dsched_critical_exit(osal_spinlock_t *lock)
{
    vPortExitCritical(lock);
}

/* --- Yield, hold, state ---------------------------------------------------------------------- */

void vPortYield(void)
{
    dsched_yield();
}

/* A wake made in a handler has asked for the switch already. */
void IRAM_ATTR _frxt_setup_switch(void)
{
}

void IRAM_ATTR vTaskSuspendAll(void)
{
    if (port_xSchedulerRunning[xPortGetCoreID()] != 0u) {
        dsched_xtensa_hold();
    }
}

BaseType_t IRAM_ATTR xTaskGetSchedulerState(void)
{
    if (port_xSchedulerRunning[0] == 0u) {
        return taskSCHEDULER_NOT_STARTED;
    }
    return port_xSchedulerRunning[xPortGetCoreID()] != 0u && dsched_xtensa_is_held() ? taskSCHEDULER_SUSPENDED
                                                                                    : taskSCHEDULER_RUNNING;
}

/* --- Idle, panic ----------------------------------------------------------------------------- */

/* ESP-IDF's idle hooks feed the task watchdog; its function then waits for an interrupt. */
void dsched_port_idle_wait(void)
{
    extern void esp_vApplicationIdleHook(void);
    esp_vApplicationIdleHook();
    __asm__ volatile("rsil a2, 3" : : : "a2", "memory");
}

void dsched_port_panic(const char *why)
{
    esp_system_abort(why);
}

/* For the record of the task watchdog, in its interrupt. */
const char *twdt_running_task(int cpu, uint8_t *prio)
{
    const dsched_task_t *t = dsched_g.core[cpu].cur;
    if (t == NULL) {
        return NULL;
    }
    *prio = t->base <= DSCHED_LEVEL_ORDINARY ? 0u : (uint8_t)(t->base - 1u);
    return t->name;
}

BaseType_t vTaskGetSnapshot(TaskHandle_t task, TaskSnapshot_t *out)
{
    (void)task;
    (void)out;
    return pdFALSE;
}
