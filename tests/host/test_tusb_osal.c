/* TinyUSB's OS layer (src/drivers/usb/tusb), the shipped source over the host backend of the OSAL. */
#include "tusb_osal.h"

#include "duneos/osal.h"

#include <errno.h>
#include <stdatomic.h>

#include "tassert.h"

static atomic_int  s_sections;
static const char *s_section;

int duneos_liveness_guard_enter(const char *name, uint32_t budget_ms)
{
    (void)budget_ms;
    s_section = name;
    return ++s_sections;
}

void duneos_liveness_guard_leave(int token) { (void)token; s_sections--; }

static void test_queue(void)
{
    typedef struct { uint8_t b[12]; } ev_t;
    void *q = duneos_tusb_queue_create(4, sizeof(ev_t));
    ev_t e = { { 0 } }, got;
    CHECK(q != NULL);
    CHECK(duneos_tusb_queue_empty(q));
    CHECK(!duneos_tusb_queue_receive(q, &got, 0));
    for (int i = 0; i < 4; i++) {
        e.b[0] = (uint8_t)i;
        CHECK(duneos_tusb_queue_send(q, &e, i & 1));
    }
    CHECK(!duneos_tusb_queue_empty(q));
    CHECK(!duneos_tusb_queue_send(q, &e, true));       /* full: an interrupt never waits */
    uint32_t t0 = osal_uptime_ms();
    CHECK(!duneos_tusb_queue_send(q, &e, false));      /* and a task not for ever */
    CHECK(osal_uptime_ms() - t0 < 3000);
    for (int i = 0; i < 4; i++) {
        CHECK(duneos_tusb_queue_receive(q, &got, 0));
        CHECK_INT(got.b[0], i);
    }
    CHECK(duneos_tusb_queue_empty(q));
    duneos_tusb_queue_destroy(q);
}

static void     *s_mutex;
static osal_sem_t s_held, s_release;

static void holder(void *arg)
{
    (void)arg;
    duneos_tusb_mutex_lock(s_mutex, DUNEOS_TUSB_FOREVER);
    osal_sem_give(s_held);
    osal_sem_take(s_release, 5000);
    osal_delay_ms(50);
    duneos_tusb_mutex_unlock(s_mutex);
    osal_task_delete(NULL);
}

static void test_mutex(void)
{
    s_mutex = duneos_tusb_mutex_create();
    CHECK(duneos_tusb_mutex_lock(s_mutex, DUNEOS_TUSB_FOREVER));
    CHECK(s_section == NULL);                          /* a free lock costs no section */
    CHECK(duneos_tusb_mutex_unlock(s_mutex));

    s_held = osal_sem_create_binary();
    s_release = osal_sem_create_binary();
    osal_task_config_t cfg = { .name = "holder", .func = holder, .stack_size = 16384, .priority = 3,
                               .core_id = OSAL_CORE_ANY };
    CHECK_INT(osal_task_create(&cfg, NULL), 0);
    CHECK_INT(osal_sem_take(s_held, 5000), 0);
    CHECK(!duneos_tusb_mutex_lock(s_mutex, 20));
    osal_sem_give(s_release);
    CHECK(duneos_tusb_mutex_lock(s_mutex, DUNEOS_TUSB_FOREVER));   /* the wait is bounded by a section */
    CHECK_STR(s_section ? s_section : "", "usb/lock");
    CHECK_INT(s_sections, 0);
    CHECK(duneos_tusb_mutex_unlock(s_mutex));
}

static atomic_int s_served;
static bool init_ok(void)   { return true; }
static bool init_bad(void)  { return false; }
static bool init_hung(void) { for (;;) osal_delay_ms(5); return true; }
static void serve(void)     { s_served++; osal_delay_ms(1); }

static void test_task(void)
{
    CHECK_INT(duneos_tusb_task_start(16384, init_bad, serve), -EIO);
    CHECK_INT(s_served, 0);
    CHECK_INT(duneos_tusb_task_start(16384, init_hung, serve), -ETIMEDOUT);
    CHECK_INT(s_served, 0);
    CHECK_INT(duneos_tusb_task_start(16384, init_ok, serve), 0);
    osal_delay_ms(100);
    CHECK(s_served > 1);
}

static atomic_int s_ticks;
static void on_tick(void *arg) { (void)arg; s_ticks++; }

static void test_timer(void)
{
    CHECK_INT(duneos_tusb_timer_start("once", 20, false, on_tick), 0);
    osal_delay_ms(200);
    CHECK_INT(s_ticks, 1);
    CHECK_INT(duneos_tusb_timer_start("again", 20, true, on_tick), 0);
    osal_delay_ms(200);
    CHECK(s_ticks > 3);
}

static void test_memory(void)
{
    void *p = duneos_tusb_dma_alloc(64, 8192);
    CHECK(p && ((uintptr_t)p & 63u) == 0);
    duneos_tusb_free(p);
    p = duneos_tusb_alloc(1024);
    CHECK(p != NULL);
    duneos_tusb_free(p);
}

int main(void)
{
    test_queue();
    test_mutex();
    test_task();
    test_timer();
    test_memory();
    return t_report("test_tusb_osal");
}
