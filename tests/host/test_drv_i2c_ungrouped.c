/*
 * drv_i2c.c on a board with no pin group, from the shipped source: the bus is up
 * from registration, the ioctl path reaches the bus layer, and I2C_RESET re-inits
 * the bus (the grouped build has its own cases in test_pinmux).
 */

#include <errno.h>

#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/i2c_ioctl.h"
#include "tassert.h"

static const duneos_dev_driver_t *s_drv;
static int s_init, s_reinit, s_transfer;

int duneos_dev_register(const duneos_dev_driver_t *d) { s_drv = d; return 0; }
void _duneos_driver_record(int prio, duneos_driver_init_fn fn, const char *name) { (void)prio; (void)fn; (void)name; }

int  i2c_bus_init(void)   { s_init++; return 0; }
void i2c_bus_deinit(void) { }
int  i2c_bus_reinit(void) { s_reinit++; return 0; }
int  i2c_transfer(const struct i2c_msg *msgs, int num) { (void)msgs; s_transfer++; return num; }

#include "drv_i2c.c"

int main(void)
{
    drv_i2c_register();
    CHECK(s_drv != NULL);
    CHECK_INT(s_init, 1);
    CHECK(s_drv->open == NULL);

    duneos_devfd_t fd = { .open = true, .drv = s_drv };
    CHECK_INT(s_drv->ioctl(&fd, I2C_RESET, NULL), 0);
    CHECK_INT(s_reinit, 1);

    char b = 0;
    CHECK_INT((int)s_drv->write(&fd, &b, 1), 1);
    CHECK_INT(s_transfer, 1);
    return t_report("test_drv_i2c_ungrouped");
}
