/*
 * osal_timing.c — how long the scheduler's calls take, read on the chip's cycle counter and written with the
 * conformance results: the same calls of osal.h on every backend, so two kernels compare on one board.
 */
#include <stdint.h>
#include <stdio.h>

#include "esp_cpu.h"
#include "esp_rom_sys.h"

#include "duneos/diag_irq.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

/* esp_flash.h, whose component the kernel does not require. 0 is a success. */
int esp_flash_read(void *chip, void *buffer, uint32_t address, uint32_t length);

#define ROUNDS   2000u
#define FLASH_ROUNDS 300u
#define PRIORITY 20      /* over the services: what is measured is not interrupted by them */
#define LAST     (OSAL_NUM_CORES - 1)

void osal_wake_run(void);

typedef struct {
    osal_sem_t   ping, pong, ready;
    volatile uint32_t stamp, sum, worst;
    volatile unsigned count;
} bench_t;

static void result(const char *what, uint32_t cycles, unsigned count, uint32_t worst)
{
    const uint32_t mhz = esp_rom_get_cpu_ticks_per_us();
    char line[112];
    snprintf(line, sizeof line, "OSAL-TIMING %s: %u ns, worst %u ns", what,
             (unsigned)((uint64_t)cycles * 1000u / mhz / count), (unsigned)((uint64_t)worst * 1000u / mhz));
    klog_i("osal_time", "%s", line);
    printf("%s\n", line);              /* the emulator's console */
}

static void echo(void *arg)
{
    bench_t *b = arg;
    osal_sem_give(b->ready);
    for (unsigned i = 0; i < ROUNDS; i++) {
        osal_sem_take(b->ping, OSAL_WAIT_FOREVER);
        osal_sem_give(b->pong);
    }
    osal_sem_give(b->ready);
    osal_task_delete(NULL);
}

/* One round: this task wakes the other and waits, the other does the same, two switches. */
static void round_trip(bench_t *b, const char *what, int core)
{
    const osal_task_config_t cfg = { .name = "echo", .func = echo, .arg = b, .stack_size = 3072, .priority = PRIORITY,
                                     .core_id = core };
    if (osal_task_create(&cfg, NULL) != 0) {
        return;
    }
    osal_sem_take(b->ready, OSAL_WAIT_FOREVER);
    uint32_t sum = 0, worst = 0;
    for (unsigned i = 0; i < ROUNDS; i++) {
        const uint32_t t0 = esp_cpu_get_cycle_count();
        osal_sem_give(b->ping);
        osal_sem_take(b->pong, OSAL_WAIT_FOREVER);
        const uint32_t t = esp_cpu_get_cycle_count() - t0;
        sum += t;
        worst = t > worst ? t : worst;
    }
    osal_sem_take(b->ready, OSAL_WAIT_FOREVER);
    result(what, sum, ROUNDS, worst);
}

static void on_irq(void *arg)
{
    bench_t *b = arg;
    bool woken = false;
    osal_sem_give_from_isr(b->ping, &woken);
    osal_yield_from_isr(woken);
}

static void irq_waiter(void *arg)
{
    bench_t *b = arg;
    for (unsigned i = 0; i < ROUNDS; i++) {
        osal_sem_take(b->ping, OSAL_WAIT_FOREVER);
        const uint32_t t = esp_cpu_get_cycle_count() - b->stamp;
        b->sum += t;
        b->worst = t > b->worst ? t : b->worst;
        osal_sem_give(b->pong);
    }
    osal_sem_give(b->ready);
    osal_task_delete(NULL);
}

/* From the instruction that raises an interrupt to the first one of the task it wakes, on this core. */
static void irq_to_task(bench_t *b, int core)
{
    const osal_task_config_t cfg = { .name = "irqwait", .func = irq_waiter, .arg = b, .stack_size = 3072,
                                     .priority = PRIORITY + 1, .core_id = core };
    if (!duneos_diag_irq_start(on_irq, b)) {
        return;
    }
    if (osal_task_create(&cfg, NULL) == 0) {
        for (unsigned i = 0; i < ROUNDS; i++) {
            b->stamp = esp_cpu_get_cycle_count();
            duneos_diag_irq_raise();
            osal_sem_take(b->pong, OSAL_WAIT_FOREVER);
        }
        osal_sem_take(b->ready, OSAL_WAIT_FOREVER);
        result("interrupt to task", b->sum, ROUNDS, b->worst);
    }
    duneos_diag_irq_stop();
}

/* A pair of calls that nobody else wants: no switch. */
#define PAIR(what, first, second)                                       \
    do {                                                                \
        uint32_t sum = 0, worst = 0;                                    \
        for (unsigned i = 0; i < ROUNDS; i++) {                         \
            const uint32_t t0 = esp_cpu_get_cycle_count();              \
            (void)(first);                                              \
            (void)(second);                                             \
            const uint32_t t = esp_cpu_get_cycle_count() - t0;          \
            sum += t;                                                   \
            worst = t > worst ? t : worst;                              \
        }                                                               \
        result(what, sum, ROUNDS, worst);                               \
    } while (0)

/* The kernel's part of a flash operation: the other core stopped, the caches off and back. The read itself is four
 * bytes. */
static void flash_reads(void)
{
    uint32_t sum = 0, worst = 0, word;
    for (unsigned i = 0; i < FLASH_ROUNDS; i++) {
        const uint32_t t0 = esp_cpu_get_cycle_count();
        if (esp_flash_read(NULL, &word, 0x1000, sizeof word) != 0) {
            return;
        }
        const uint32_t t = esp_cpu_get_cycle_count() - t0;
        sum += t;
        worst = t > worst ? t : worst;
    }
    result("flash read of 4 bytes", sum, FLASH_ROUNDS, worst);
}

static void bench(void *arg)
{
    osal_sem_t done = arg;
    bench_t b = { .ping = osal_sem_create_binary(), .pong = osal_sem_create_binary(),
                  .ready = osal_sem_create_binary() };
    osal_mutex_t mutex = osal_mutex_create();
    osal_queue_t queue = osal_queue_create(4, sizeof(uint32_t));
    uint32_t word = 0;
    PAIR("mutex, lock and unlock", osal_mutex_lock(mutex), osal_mutex_unlock(mutex));
    PAIR("semaphore, give and take", osal_sem_give(b.ping), osal_sem_take(b.ping, 0));
    PAIR("queue, send and receive", osal_queue_send(queue, &word, 0), osal_queue_receive(queue, &word, 0));
    round_trip(&b, "round trip on one core", LAST);
#if OSAL_NUM_CORES > 1
    round_trip(&b, "round trip between the cores", 0);
#endif
    irq_to_task(&b, LAST);
    flash_reads();
    osal_queue_destroy(queue);
    osal_mutex_destroy(mutex);
    osal_sem_destroy(b.ping);
    osal_sem_destroy(b.pong);
    osal_sem_destroy(b.ready);
    osal_sem_give(done);
    osal_task_delete(NULL);
}

void osal_timing_run(void)
{
    osal_sem_t done = osal_sem_create_binary();
    const osal_task_config_t cfg = { .name = "bench", .func = bench, .arg = done, .stack_size = 4096,
                                     .priority = PRIORITY, .core_id = LAST };
    if (done != NULL && osal_task_create(&cfg, NULL) == 0) {
        osal_sem_take(done, OSAL_WAIT_FOREVER);
    }
    osal_sem_destroy(done);
    osal_wake_run();
}
