/*
 * The shipped ll_rtc_intr.c over a model of the RTC block's three interrupt registers. One thread is one
 * core; an interrupt is a call.
 */
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "tassert.h"

#include "ll_rtc_intr.c"

static _Atomic uint32_t g_raw, g_ena;
static intr_handler_t   g_isr;
static int              g_lines, g_refuse, g_no_memory, g_flags;
static atomic_int       g_blocks;
static _Thread_local int t_held, t_core;
static pthread_mutex_t  g_lock = PTHREAD_MUTEX_INITIALIZER;

uint32_t REG_READ(int reg)
{
    CHECK(reg != RTC_CNTL_INT_CLR_REG);
    return reg == RTC_CNTL_INT_ENA_REG ? g_ena : g_raw & g_ena;
}
void REG_WRITE(int reg, uint32_t value)
{
    if (reg == RTC_CNTL_INT_ENA_REG) g_ena = value;
    else if (reg == RTC_CNTL_INT_CLR_REG) atomic_fetch_and(&g_raw, ~value);
}
int osal_core_id(void) { return t_core; }
void osal_critical_enter(osal_spinlock_t *l) { CHECK(l == &s_lock && !t_held); pthread_mutex_lock(&g_lock); t_held = 1; }
void osal_critical_exit(osal_spinlock_t *l)  { CHECK(l == &s_lock && t_held); t_held = 0; pthread_mutex_unlock(&g_lock); }
void osal_critical_enter_isr(osal_spinlock_t *l) { osal_critical_enter(l); }
void osal_critical_exit_isr(osal_spinlock_t *l)  { osal_critical_exit(l); }
void *osal_mem_alloc(size_t n, uint32_t flags)
{
    CHECK(flags == OSAL_MEM_INTERNAL && !t_held);
    if (g_no_memory) return NULL;
    atomic_fetch_add(&g_blocks, 1);
    return malloc(n);
}
void osal_mem_free(void *p)
{
    CHECK(!t_held);
    if (!p) return;
    atomic_fetch_sub(&g_blocks, 1);
    memset(p, 0xDD, sizeof(user_t));
    free(p);
}
esp_err_t ll_intr_alloc(int source, int flags, intr_handler_t fn, void *arg, intr_handle_t *h)
{
    CHECK(source == ETS_RTC_CORE_INTR_SOURCE && t_held && !arg);
    CHECK(g_ena == 0 && g_raw == 0);        /* nothing of before the boot comes in */
    if (g_refuse) return ESP_ERR_NOT_FOUND;
    g_lines++;
    g_flags = flags;
    g_isr = fn;
    *h = (intr_handle_t)&g_lines;
    return ESP_OK;
}

static void event(uint32_t bits)
{
    atomic_fetch_or(&g_raw, bits);
    if (g_raw & g_ena) g_isr(NULL);
}

static int g_ran[4];
static uint32_t g_raw_inside;
static void count(void *arg) { CHECK(!t_held); g_ran[(intptr_t)arg]++; g_raw_inside = g_raw; }
static void other(void *arg) { g_ran[(intptr_t)arg]++; }

static void test_nothing_is_left_of_a_refusal(void)
{
    g_raw = 0xFFFF;
    g_no_memory = 1;
    CHECK_INT(__wrap_rtc_isr_register(count, NULL, 1, 0), ESP_ERR_NO_MEM);
    g_no_memory = 0;
    g_refuse = 1;
    CHECK_INT(__wrap_rtc_isr_register(count, NULL, 1, 0), ESP_ERR_NOT_FOUND);
    g_refuse = 0;
    CHECK(g_blocks == 0 && !s_users && s_core == -1);
    CHECK_INT(__wrap_rtc_isr_deregister(count, NULL), ESP_ERR_INVALID_STATE);
    __wrap_rtc_isr_noniram_disable(0);      /* a flash write before the first user */
    __wrap_rtc_isr_noniram_enable(0);
}

static void test_each_event_has_its_handlers(void)
{
    t_core = 1;
    CHECK_INT(__wrap_rtc_isr_register(count, (void *)1, 0x2, RTC_INTR_FLAG_IRAM), ESP_OK);
    CHECK_INT(__wrap_rtc_isr_register(count, (void *)2, 0xC, 0), ESP_OK);
    CHECK_INT(__wrap_rtc_isr_register(other, (void *)3, 0x4, 0), ESP_OK);
    t_core = 0;
    CHECK(g_lines == 1 && g_flags == ESP_INTR_FLAG_IRAM && g_blocks == 3);
    g_ena = 0xE;
    event(0x2);
    CHECK(g_ran[1] == 1 && g_ran[2] == 0 && g_ran[3] == 0);
    CHECK(g_raw_inside == 0x2 && g_raw == 0);       /* cleared once its handler has seen it */
    event(0x4 | 0x2);
    CHECK(g_ran[1] == 2 && g_ran[2] == 1 && g_ran[3] == 1 && g_raw == 0);
    /* While the flash is written, on the line's core only: the events whose handlers are in internal RAM. */
    __wrap_rtc_isr_noniram_disable(0);
    CHECK_INT(g_ena, 0xE);
    __wrap_rtc_isr_noniram_disable(1);
    CHECK_INT(g_ena, 0x2);
    event(0x8);
    CHECK_INT(g_ran[2], 1);
    event(0x2);
    CHECK_INT(g_ran[1], 3);
    __wrap_rtc_isr_noniram_enable(0);
    CHECK_INT(g_ena, 0x2);
    __wrap_rtc_isr_noniram_enable(1);
    CHECK(g_ena == 0xE && s_cut == 0);
    event(0);
    CHECK_INT(g_ran[2], 2);                         /* it waited */
    /* The middle one of the list leaves, then the others; the argument counts as much as the function. */
    CHECK_INT(__wrap_rtc_isr_deregister(count, (void *)9), ESP_ERR_INVALID_STATE);
    CHECK_INT(__wrap_rtc_isr_deregister(count, (void *)2), ESP_OK);
    event(0x4);
    CHECK(g_ran[2] == 2 && g_ran[3] == 2);
    CHECK_INT(__wrap_rtc_isr_deregister(other, (void *)3), ESP_OK);
    CHECK_INT(s_keep, 0x2);
    CHECK_INT(__wrap_rtc_isr_deregister(count, (void *)1), ESP_OK);
    CHECK(g_blocks == 0 && s_keep == 0);
    event(0x4);
    CHECK(g_ran[3] == 2 && g_raw == 0);
    /* An event that had a handler in internal RAM and now has one in the flash. */
    CHECK_INT(__wrap_rtc_isr_register(count, (void *)1, 0x2, RTC_INTR_FLAG_IRAM), ESP_OK);
    CHECK_INT(__wrap_rtc_isr_register(other, (void *)3, 0x2, 0), ESP_OK);
    CHECK_INT(s_keep, 0);
    CHECK_INT(__wrap_rtc_isr_deregister(count, (void *)1), ESP_OK);
    CHECK_INT(__wrap_rtc_isr_deregister(other, (void *)3), ESP_OK);
}

/* Handlers come and go on one core while the events fire on the other. */
#define ROUNDS 5000
static atomic_int g_stop, g_wrong;
typedef struct { atomic_int here; } seat_t;
static void seated(void *arg)
{
    seat_t *s = arg;
    if (!atomic_load(&s->here)) atomic_fetch_add(&g_wrong, 1);
    for (volatile int i = 0; i < 40; i++) { }
    if (!atomic_load(&s->here)) atomic_fetch_add(&g_wrong, 1);
}
static void *fires(void *arg)
{
    (void)arg;
    while (!atomic_load(&g_stop)) event(0x1);
    return NULL;
}
static void *comes_and_goes(void *arg)
{
    static seat_t seats[2][ROUNDS];
    seat_t *s = seats[(intptr_t)arg];
    for (int i = 0; i < ROUNDS; i++) {
        atomic_store(&s[i].here, 1);
        if (__wrap_rtc_isr_register(seated, &s[i], 0x1, 0) != ESP_OK) atomic_fetch_add(&g_wrong, 1);
        for (volatile int n = 0; n < 100; n++) { }
        if (__wrap_rtc_isr_deregister(seated, &s[i]) != ESP_OK) atomic_fetch_add(&g_wrong, 1);
        atomic_store(&s[i].here, 0);
    }
    return NULL;
}
static void test_leaving_while_the_event_fires(void)
{
    g_ena = 0x1;
    pthread_t isr, task[2];
    pthread_create(&isr, NULL, fires, NULL);
    for (intptr_t i = 0; i < 2; i++) pthread_create(&task[i], NULL, comes_and_goes, (void *)i);
    for (int i = 0; i < 2; i++) pthread_join(task[i], NULL);
    atomic_store(&g_stop, 1);
    pthread_join(isr, NULL);
    CHECK_INT(atomic_load(&g_wrong), 0);
    CHECK(g_blocks == 0 && !s_users && !s_running);
}

int main(void)
{
    test_nothing_is_left_of_a_refusal();
    test_each_event_has_its_handlers();
    test_leaving_while_the_event_fires();
    return t_report("test_hal_ll_rtc_intr");
}
