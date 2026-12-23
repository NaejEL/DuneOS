/*
 * drv_eth.c from the shipped source, against a fake Ethernet HAL and a counting
 * netdev_stack_start (NET-CORE-02a): the stack is started before the HAL, a failed start
 * registers nothing and logs once, and /dev/eth0 keeps the answers apps built against
 * <duneos/eth_ioctl.h> rely on.
 */

#include <errno.h>
#include <stdarg.h>

#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/eth_ioctl.h"
#include "duneos/netdev.h"
#include "hal_eth_fake.h"
#include "tassert.h"

static const duneos_dev_driver_t *s_drv;
static int s_errs;

int duneos_dev_register(const duneos_dev_driver_t *d) { s_drv = d; return 0; }
void _duneos_driver_record(int prio, duneos_driver_init_fn fn, const char *name) { (void)prio; (void)fn; (void)name; }

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)tag; (void)fmt;
    if (level == 'E' || level == 'e') s_errs++;
}

static int s_stack_calls, s_stack_rc, s_stack_calls_at_hal_init;

int netdev_stack_start(void)
{
    s_stack_calls++;
    return s_stack_rc;
}

static void note_hal_init(void) { s_stack_calls_at_hal_init = s_stack_calls; }

#include "drv_eth.c"

static void fresh(void)
{
    hal_eth_fake_reset();
    hal_eth_fake.on_init = note_hal_init;
    s_drv = NULL;
    s_errs = 0;
    s_stack_calls = s_stack_rc = 0;
    s_stack_calls_at_hal_init = -1;
}

static void test_the_stack_starts_before_the_hal_and_the_node_registers(void)
{
    fresh();
    drv_eth_register();
    CHECK_INT(s_stack_calls, 1);
    CHECK_INT(s_stack_calls_at_hal_init, 1);
    CHECK_INT(hal_eth_fake.init_calls, 1);
    CHECK_INT(hal_eth_fake.start_calls, 1);
    CHECK(s_drv != NULL);
    CHECK_INT(s_errs, 0);
}

static void test_a_failed_stack_start_registers_nothing_and_logs_once(void)
{
    fresh();
    s_stack_rc = -ETIMEDOUT;
    drv_eth_register();
    CHECK_INT(s_stack_calls, 1);
    CHECK_INT(hal_eth_fake.init_calls, 0);
    CHECK_INT(hal_eth_fake.start_calls, 0);
    CHECK(s_drv == NULL);
    CHECK_INT(s_errs, 1);
}

static void test_the_ioctls_answer_as_before(void)
{
    fresh();
    hal_eth_fake.up    = true;
    hal_eth_fake.speed = 100;
    hal_eth_fake.full  = true;
    drv_eth_register();
    CHECK(s_drv != NULL);
    duneos_devfd_t fd = { .open = true, .drv = s_drv };

    uint8_t mac[6] = { 0 };
    CHECK_INT(s_drv->ioctl(&fd, ETH_GET_MAC, mac), 0);
    CHECK_INT(memcmp(mac, hal_eth_fake.mac, 6), 0);

    eth_link_status_t st = { 0 };
    CHECK_INT(s_drv->ioctl(&fd, ETH_GET_LINK_STATUS, &st), 0);
    CHECK(st.up);
    CHECK_INT(st.speed_mbps, 100);
    CHECK(st.full_duplex);

    hal_eth_fake.up    = false;
    hal_eth_fake.speed = 0;
    hal_eth_fake.full  = false;
    CHECK_INT(s_drv->ioctl(&fd, ETH_GET_LINK_STATUS, &st), 0);
    CHECK(!st.up);
    CHECK_INT(st.speed_mbps, 0);

    errno = 0;
    CHECK_INT(s_drv->ioctl(&fd, 0x7f, mac), -1);
    CHECK_INT(errno, ENOTTY);
    errno = 0;
    CHECK_INT(s_drv->ioctl(&fd, ETH_GET_MAC, NULL), -1);
    CHECK_INT(errno, EFAULT);
}

int main(void)
{
    test_the_stack_starts_before_the_hal_and_the_node_registers();
    test_a_failed_stack_start_registers_nothing_and_logs_once();
    test_the_ioctls_answer_as_before();
    return t_report("test_drv_eth");
}
