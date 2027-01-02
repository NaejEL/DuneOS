/*
 * flash_stop.c — nothing reads the flash while one core writes it. ESP-IDF did this with a task on each core
 * (esp_ipc.c), whose stacks were there for it alone. Here the writer's core holds its switch back, and the other core
 * waits inside the handler of the scheduler's directed interrupt. On both, the interrupts whose handlers are in
 * internal RAM stay on: the radio's, the alarm's, which feeds the interrupt watchdog.
 */
#include "rtos_internal.h"

#include "flash_ask.h"

#include "dsched_xtensa.h"
#include "duneos/rtos_flash.h"

#include "esp_cpu.h"
#include "esp_intr_alloc.h"
#include "esp_ipc.h"
#include "esp_private/cache_utils.h"
#include "esp_system.h"

extern volatile unsigned port_xSchedulerRunning[];

/* The core that writes asks; the other one, and nobody else, turns ASKED into PARKED. */
enum { RUN, ASKED, PARKED };

#define RETRY_US 200u

static dsched_mutex_t s_lock;
static uint32_t s_cache;
static volatile uint32_t s_state;
static volatile unsigned s_target;

void __wrap_spi_flash_init_lock(void)
{
    dsched_mutex_init(&s_lock, false);
}

static inline __attribute__((always_inline)) bool state_change(uint32_t from, uint32_t to)
{
    return esp_cpu_compare_and_set(&s_state, from, to);
}

bool IRAM_ATTR dsched_xtensa_park_asked(void)
{
    return s_state == ASKED && s_target == (unsigned)xPortGetCoreID();
}

void IRAM_ATTR dsched_xtensa_park(void)
{
    esp_intr_noniram_disable();
    if (state_change(ASKED, PARKED)) {
        while (s_state == PARKED) {
        }
    }
    esp_intr_noniram_enable();
}

/* False when the other core did not answer: the request is withdrawn, to be made again after a switch, for which that
 * core may be waiting (the delete of a task that runs here). */
static bool park_other(unsigned c, uint32_t ask_us)
{
    const unsigned other = 1u - c;
    if (port_xSchedulerRunning[other] == 0u) {
        return true;
    }
    s_target = other;
    __asm__ volatile("memw" : : : "memory");
    s_state = ASKED;
    dsched_port_ipi(other);
    const uint64_t end = dsched_port_now_us() + ask_us;
    while (s_state != PARKED) {
        if (dsched_port_now_us() >= end && state_change(ASKED, RUN)) {
            return false;
        }
    }
    return true;
}

static void IRAM_ATTR __attribute__((noinline)) caches_off(unsigned c)
{
    esp_intr_noniram_disable();
    spi_flash_disable_cache(c, &s_cache);
}

static void IRAM_ATTR __attribute__((noinline)) caches_back(unsigned c)
{
    spi_flash_restore_cache(c, s_cache);
    __asm__ volatile("memw" : : : "memory");
    s_state = RUN;
    esp_intr_noniram_enable();
}

/* Before the scheduler, core 1 does not run from flash and core 0 has no other task. */
static bool one_task(void)
{
    return port_xSchedulerRunning[0] == 0u;
}

/* A task killed in the middle must not take the lock with it. A stop takes effect at a switch, and none happens on this
 * core from the lock to the unlock. */
static bool __attribute__((noinline)) stop_others(void)
{
    if (one_task()) {
        return true;
    }
    /* Interrupts stay on here, on both cores, whatever the wait. */
    uint32_t spent = 0u, ask = flash_ask_next(0u, 0u);
    for (;;) {
        dsched_xtensa_hold();
        if (dsched_mutex_lock(&s_lock, 0) == 0) {
            if (park_other(xPortGetCoreID(), ask)) {
                return true;
            }
            dsched_mutex_unlock(&s_lock);
            spent += ask;               /* not the time another task holds the flash: that core is at work */
            ask = flash_ask_next(ask, spent);
        }
        dsched_xtensa_release();
        if (ask == 0u) {
            return false;
        }
        dsched_sleep_us(RETRY_US);
    }
}

static void __attribute__((noinline)) let_others(void)
{
    if (!one_task()) {
        dsched_mutex_unlock(&s_lock);
        dsched_xtensa_release();
    }
}

/* These two are entered or left with the caches off, so they are in internal RAM; what they call beside the caches is
 * not, and runs with them on. */
bool IRAM_ATTR rtos_flash_stop(void)
{
    if (!stop_others()) {
        return false;
    }
    caches_off(xPortGetCoreID());
    return true;
}

void IRAM_ATTR rtos_flash_start(void)
{
    caches_back(xPortGetCoreID());
    let_others();
}

/* A write under a core that still reads the flash is not an answer. */
void IRAM_ATTR __wrap_spi_flash_disable_interrupts_caches_and_other_cpu(void)
{
    if (!rtos_flash_stop()) {
        esp_system_abort("flash: the other core does not answer");
    }
}

void IRAM_ATTR __wrap_spi_flash_enable_interrupts_caches_and_other_cpu(void)
{
    rtos_flash_start();
}

/* --- The other core stopped for a sleep --------------------------------------------------------- *
 * ESP-IDF's sleep code calls these with interrupts masked. It had a level 5 interrupt for them. */

esp_err_t __wrap_esp_ipc_isr_stall_other_cpu_safe(void)
{
    dsched_xtensa_hold();
    if (park_other(xPortGetCoreID(), FLASH_ASK_US)) {
        return ESP_OK;
    }
    dsched_xtensa_release();
    return ESP_FAIL;
}

void __wrap_esp_ipc_isr_stall_other_cpu(void)
{
    /* Interrupts are masked here: well under the interrupt watchdog's 300 ms. */
    for (unsigned tries = 0; __wrap_esp_ipc_isr_stall_other_cpu_safe() != ESP_OK; tries++) {
        if (tries >= 100000u / FLASH_ASK_US) {
            esp_system_abort("sleep: the other core does not answer");
        }
    }
}

void IRAM_ATTR __wrap_esp_ipc_isr_release_other_cpu(void)
{
    s_state = RUN;
    dsched_xtensa_release();
}

/* Between the two, ESP-IDF's nested stops do nothing. Here they do not nest. */
void IRAM_ATTR __wrap_esp_ipc_isr_stall_pause(void) {}
void IRAM_ATTR __wrap_esp_ipc_isr_stall_resume(void) {}
/* From a panic, which stops the other core by itself. */
void IRAM_ATTR __wrap_esp_ipc_isr_stall_abort(void) {}

/* --- A function on another core ---------------------------------------------------------------- *
 * ESP-IDF's drivers ask for it when an interrupt is freed or a pad set from the wrong core: rare, so a task is made for
 * each call, above every other. */

typedef struct {
    esp_ipc_func_t fn;
    void          *arg;
    osal_sem_t     begun, done;
} call_t;

#define CALL_STACK 2048

static void call_task(void *raw)
{
    call_t *c = raw;
    osal_sem_t done = c->done;
    esp_ipc_func_t fn = c->fn;
    void *arg = c->arg;
    if (c->begun != NULL) {
        osal_sem_give(c->begun);      /* the caller's record may be gone from here on */
    }
    fn(arg);
    if (done != NULL) {
        osal_sem_give(done);
    }
    osal_task_delete(NULL);
}

static esp_err_t call_on(uint32_t core, esp_ipc_func_t fn, void *arg, bool to_the_end)
{
    if (core >= portNUM_PROCESSORS || fn == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (port_xSchedulerRunning[core] == 0u) {
        return ESP_ERR_INVALID_STATE;
    }
    osal_sem_t sem = osal_sem_create_binary();
    if (sem == NULL) {
        return ESP_ERR_NO_MEM;
    }
    call_t c = { .fn = fn, .arg = arg, .begun = to_the_end ? NULL : sem, .done = to_the_end ? sem : NULL };
    const osal_task_config_t cfg = { .name = "on_core", .func = call_task, .arg = &c, .stack_size = CALL_STACK,
                                     .priority = (uint8_t)osal_max_priority(), .core_id = (int)core };
    int r = osal_task_create(&cfg, NULL);
    if (r == 0) {
        osal_sem_take(sem, OSAL_WAIT_FOREVER);
    }
    osal_sem_destroy(sem);
    return r == 0 ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t __wrap_esp_ipc_call_blocking(uint32_t core, esp_ipc_func_t fn, void *arg)
{
    return call_on(core, fn, arg, true);
}

esp_err_t __wrap_esp_ipc_call(uint32_t core, esp_ipc_func_t fn, void *arg)
{
    return call_on(core, fn, arg, false);
}
