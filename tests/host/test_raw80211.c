/*
 * kernel/duneos_kernel/src/drivers/net/drv_raw80211.c — /dev/raw80211 compiled
 * from the shipped source against a fake hal_wifi: open fails with ENODEV while
 * the radio is not started, write maps the backend's -ENODEV / -ENXIO / other to
 * ENODEV / ENXIO / EIO, and the interface selector reaches the HAL.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

#include "duneos/dev_driver.h"
#include "duneos/hal_wifi.h"
#include "duneos/klog.h"
#include "duneos/net_stack.h"
#include "duneos/raw80211_ioctl.h"
#include "tassert.h"

static const duneos_dev_driver_t *s_drv;

static struct {
    int ready_rc;
    int tx_rc;
    int tx_iface;
    size_t tx_len;
    int tx_calls;
    int acquire_rc, held;
} g;

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag; (void)fmt;
}

void _duneos_driver_record(int prio, void (*init)(void), const char *name)
{
    (void)prio; (void)init; (void)name;
}

int duneos_dev_register(const duneos_dev_driver_t *drv)
{
    s_drv = drv;
    return 0;
}

int hal_wifi_raw_ready(void) { return g.ready_rc; }

int hal_wifi_raw_tx(int iface, const void *frame, size_t len)
{
    (void)frame;
    g.tx_calls++;
    g.tx_iface = iface;
    g.tx_len = len;
    return g.tx_rc;
}

int duneos_wifi_raw_acquire(void)
{
    if (g.acquire_rc == 0) g.held++;
    return g.acquire_rc;
}

void duneos_wifi_raw_release(void) { g.held--; }

void drv_raw80211_register(void);

int main(void)
{
    drv_raw80211_register();
    CHECK(s_drv != NULL);
    CHECK_STR(s_drv->name, "raw80211");

    duneos_devfd_t fd;
    memset(&fd, 0, sizeof(fd));
    fd.drv = s_drv;

    g.ready_rc = -ENODEV;
    errno = 0;
    CHECK_INT(s_drv->open(&fd, 0), -1);
    CHECK_INT(errno, ENODEV);

    CHECK_INT(g.held, 0);

    g.ready_rc = 0;
    g.acquire_rc = -ENODEV;
    errno = 0;
    CHECK_INT(s_drv->open(&fd, 0), -1);
    CHECK_INT(errno, ENODEV);
    CHECK_INT(g.held, 0);

    g.acquire_rc = 0;
    CHECK_INT(s_drv->open(&fd, 0), 0);
    CHECK_INT(g.held, 1);

    static const uint8_t frame[24] = { 0xC0 };
    g.tx_rc = 0;
    CHECK_INT(s_drv->write(&fd, frame, sizeof frame), sizeof frame);
    CHECK_INT(g.tx_iface, HAL_WIFI_IF_STA);
    CHECK_INT(g.tx_len, sizeof frame);

    int req = DUNEOS_WIFI_IF_AP;
    CHECK_INT(s_drv->ioctl(&fd, RAW80211_SET_IFACE, &req), 0);
    CHECK_INT(s_drv->write(&fd, frame, sizeof frame), sizeof frame);
    CHECK_INT(g.tx_iface, HAL_WIFI_IF_AP);

    int got = -1;
    CHECK_INT(s_drv->ioctl(&fd, RAW80211_GET_IFACE, &got), 0);
    CHECK_INT(got, DUNEOS_WIFI_IF_AP);

    req = 7;
    errno = 0;
    CHECK_INT(s_drv->ioctl(&fd, RAW80211_SET_IFACE, &req), -1);
    CHECK_INT(errno, EINVAL);

    g.tx_rc = -ENODEV;
    errno = 0;
    CHECK_INT(s_drv->write(&fd, frame, sizeof frame), -1);
    CHECK_INT(errno, ENODEV);

    g.tx_rc = -ENXIO;
    errno = 0;
    CHECK_INT(s_drv->write(&fd, frame, sizeof frame), -1);
    CHECK_INT(errno, ENXIO);

    g.tx_rc = -EBUSY;
    errno = 0;
    CHECK_INT(s_drv->write(&fd, frame, sizeof frame), -1);
    CHECK_INT(errno, EIO);

    errno = 0;
    CHECK_INT(s_drv->ioctl(&fd, 0x7fff, NULL), -1);
    CHECK_INT(errno, ENOTTY);

    CHECK(s_drv->close != NULL);
    CHECK_INT(s_drv->close(&fd), 0);
    CHECK_INT(g.held, 0);
    CHECK_INT(s_drv->close(&fd), 0);
    CHECK_INT(g.held, 0);

    return t_report("test_raw80211");
}
