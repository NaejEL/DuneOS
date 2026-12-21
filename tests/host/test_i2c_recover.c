/*
 * Bus recovery: the shipped clocking sequence over stubbed pins, and the shipped i2c_bus.c, with a
 * stub HAL that fails the test when a transfer reaches a handle a reinit has already freed.
 */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/hal_i2c.h"
#include "duneos/osal.h"
#include "tassert.h"

#include "../../kernel/duneos_kernel/src/drivers/i2c_recover.c"
#include "../../kernel/duneos_kernel/src/drivers/i2c_bus.c"

typedef enum { EV_SCL_LOW, EV_SCL_HIGH, EV_SDA_LOW, EV_SDA_HIGH } ev_t;

typedef struct {
    int      free_after;       /* SDA reads high once this many rising SCL edges happened; -1 never */
    ev_t     ev[64];
    int      n;
    int      scl, sda_pulled, rising;
    unsigned delay_total;
} pins_t;

static void p_scl(void *c, int level)
{
    pins_t *p = c;
    if (level && !p->scl) p->rising++;
    p->scl = level;
    p->ev[p->n++] = level ? EV_SCL_HIGH : EV_SCL_LOW;
}

static void p_sda(void *c, int level)
{
    pins_t *p = c;
    p->sda_pulled = !level;
    p->ev[p->n++] = level ? EV_SDA_HIGH : EV_SDA_LOW;
}

static int p_read(void *c)
{
    pins_t *p = c;
    if (p->sda_pulled) return 0;
    return p->free_after >= 0 && p->rising >= p->free_after;
}

static void p_delay(void *c, unsigned us)
{
    ((pins_t *)c)->delay_total += us;
}

static int run_sequence(pins_t *p, int free_after)
{
    memset(p, 0, sizeof(*p));
    p->free_after = free_after;
    p->scl = 1;
    i2c_recover_ops_t ops = { p, p_scl, p_sda, p_read, p_delay };
    return i2c_recover(&ops);
}

/* Clock pulses before the STOP: the SCL pulls before the first SDA pull, less the STOP's own. */
static int clocks_before_stop(const pins_t *p)
{
    int clocks = 0;
    for (int i = 0; i < p->n && p->ev[i] != EV_SDA_LOW; i++)
        if (p->ev[i] == EV_SCL_LOW) clocks++;
    return clocks - 1;
}

static bool ends_with_stop(const pins_t *p)
{
    return p->n >= 3 && p->ev[p->n - 1] == EV_SDA_HIGH && p->ev[p->n - 2] == EV_SCL_HIGH &&
           p->ev[p->n - 3] == EV_SDA_LOW;
}

static void test_sequence_clocks_until_sda_is_free_then_stops(void)
{
    pins_t p;
    for (int k = 1; k <= 8; k++) {
        CHECK_INT(run_sequence(&p, k), 0);
        CHECK_INT(clocks_before_stop(&p), k);
        CHECK(ends_with_stop(&p));
        CHECK(p.delay_total <= 1000u);
    }

    CHECK_INT(run_sequence(&p, 0), 0);
    CHECK_INT(clocks_before_stop(&p), 0);
    CHECK(ends_with_stop(&p));
    CHECK(p.delay_total <= 1000u);

    CHECK_INT(run_sequence(&p, -1), -EIO);
    CHECK_INT(clocks_before_stop(&p), 9);
    CHECK(ends_with_stop(&p));
    CHECK(p.delay_total <= 1000u);
}

/* The stub HAL: a handle is a live allocation; a deinit frees it, and any use of a freed one is a failure. */
struct duneos_hal_i2c { int live; };

static int g_recovers, g_inits, g_use_after_free;

duneos_hal_i2c_t *duneos_hal_i2c_init(const duneos_hal_i2c_config_t *cfg)
{
    (void)cfg;
    g_inits++;
    duneos_hal_i2c_t *h = malloc(sizeof(*h));
    h->live = 1;
    return h;
}

void duneos_hal_i2c_deinit(duneos_hal_i2c_t *h)
{
    h->live = 0;
    free(h);
}

int duneos_hal_i2c_recover(int sda_pin, int scl_pin)
{
    (void)sda_pin; (void)scl_pin;
    g_recovers++;
    return 0;
}

int duneos_hal_i2c_write_read(duneos_hal_i2c_t *h, uint16_t addr, const uint8_t *tx, uint16_t txl, uint8_t *rx,
                              uint16_t rxl)
{
    (void)addr; (void)tx; (void)txl; (void)rx; (void)rxl;
    if (h->live != 1) g_use_after_free++;
    for (volatile int i = 0; i < 200; i++) { }
    if (h->live != 1) g_use_after_free++;
    return 0;
}

int duneos_hal_i2c_probe(duneos_hal_i2c_t *h, uint16_t addr)
{
    (void)h; (void)addr;
    return 0;
}

static void *transfer_thread(void *arg)
{
    volatile bool *stop = arg;
    uint8_t b = 1;
    struct i2c_msg m = { .addr = 0x56, .flags = 0, .len = 1, .buf = &b };
    while (!*stop) (void)i2c_transfer(&m, 1);
    return NULL;
}

static void test_a_reinit_never_frees_a_handle_a_transfer_uses(void)
{
    CHECK_INT(i2c_bus_init(), 0);
    CHECK_INT(g_inits, 1);
    volatile bool stop = false;
    pthread_t t;
    CHECK_INT(pthread_create(&t, NULL, transfer_thread, (void *)&stop), 0);
    for (int i = 0; i < 1000; i++) CHECK_INT(i2c_bus_reinit(), 0);
    stop = true;
    pthread_join(t, NULL);
    CHECK_INT(g_use_after_free, 0);
    CHECK_INT(g_recovers, 1000);
    CHECK_INT(g_inits, 1001);
    i2c_bus_deinit();
}

int main(void)
{
    test_sequence_clocks_until_sda_is_free_then_stops();
    test_a_reinit_never_frees_a_handle_a_transfer_uses();
    return t_report("test_i2c_recover");
}
