/*
 * drv_eth.c from the shipped source, against a fake Ethernet HAL and a fake registry: eth0 is on
 * the registry between the HAL's init and its start, a failure registers nothing and logs once,
 * and /dev/eth0 and duneos_eth_get_info keep the answers apps built against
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

static int s_attach_rc, s_attach_calls, s_init_at_attach, s_start_at_attach;

int eth_netif_attach(void)
{
    s_attach_calls++;
    s_init_at_attach  = hal_eth_fake.init_calls;
    s_start_at_attach = hal_eth_fake.start_calls;
    return s_attach_rc;
}

static netdev_info_t s_info;

int netdev_find(const char *name)
{
    return strcmp(name, "eth0") == 0 ? 2 : -ENODEV;
}

int netdev_info(int h, netdev_info_t *out)
{
    if (h != 2) return -ENODEV;
    *out = s_info;
    return 0;
}

#include "drv_eth.c"

static void fresh(void)
{
    hal_eth_fake_reset();
    memset(&s_info, 0, sizeof(s_info));
    s_drv = NULL;
    s_errs = 0;
    s_attach_calls = s_attach_rc = s_init_at_attach = s_start_at_attach = 0;
}

static void test_eth0_is_registered_between_init_and_start(void)
{
    fresh();
    drv_eth_register();
    CHECK_INT(s_attach_calls, 1);
    CHECK_INT(s_init_at_attach, 1);
    CHECK_INT(s_start_at_attach, 0);
    CHECK_INT(hal_eth_fake.start_calls, 1);
    CHECK(s_drv != NULL);
    CHECK_INT(s_errs, 0);
}

static void test_a_controller_that_does_not_start_registers_nothing(void)
{
    fresh();
    hal_eth_fake.init_rc = -EIO;
    drv_eth_register();
    CHECK_INT(s_attach_calls, 0);
    CHECK_INT(hal_eth_fake.start_calls, 0);
    CHECK(s_drv == NULL);
    CHECK_INT(s_errs, 1);
}

static void test_a_failed_attach_registers_nothing_and_logs_once(void)
{
    fresh();
    s_attach_rc = -ETIMEDOUT;
    drv_eth_register();
    CHECK_INT(hal_eth_fake.start_calls, 0);
    CHECK(s_drv == NULL);
    CHECK_INT(s_errs, 1);
}

static void test_the_old_getter_answers_from_the_registry(void)
{
    fresh();
    duneos_net_info_t in;
    CHECK_INT(duneos_eth_get_info(&in), -1);
    s_info.ip   = 0x0901a8c0;
    s_info.gw   = 0x0101a8c0;
    s_info.mask = 0x00ffffff;
    memcpy(s_info.mac, hal_eth_fake.mac, 6);
    CHECK_INT(duneos_eth_get_info(&in), 0);
    CHECK_STR(in.ip, "192.168.1.9");
    CHECK_STR(in.gw, "192.168.1.1");
    CHECK_STR(in.netmask, "255.255.255.0");
    CHECK_STR(in.mac, "02:11:22:33:44:55");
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
    test_eth0_is_registered_between_init_and_start();
    test_a_controller_that_does_not_start_registers_nothing();
    test_a_failed_attach_registers_nothing_and_logs_once();
    test_the_old_getter_answers_from_the_registry();
    test_the_ioctls_answer_as_before();
    return t_report("test_drv_eth");
}
