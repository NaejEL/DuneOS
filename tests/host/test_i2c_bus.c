/* The shipped i2c_bus.c over a stub HAL that fails the test when a transfer reaches a handle a reinit freed. */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>

#include "duneos/hal_i2c.h"
#include "duneos/osal.h"
#include "tassert.h"

#include "../../kernel/duneos_kernel/src/drivers/i2c_bus.c"

/* The stub HAL: a handle is a live allocation; a deinit frees it, and any use of a freed one is a failure. */
struct duneos_hal_i2c { int live; };

static int g_inits, g_use_after_free;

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
    CHECK_INT(g_inits, 1001);
    i2c_bus_deinit();
}

int main(void)
{
    test_a_reinit_never_frees_a_handle_a_transfer_uses();
    return t_report("test_i2c_bus");
}
