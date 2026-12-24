/*
 * DuneOS /dev/raw80211 — raw 802.11 frame injection driver.
 *
 * write(fd, frame, len) → hal_wifi_raw_tx(iface, frame, len)
 *
 * Interface selection:
 *   Default: WIFI_IF_STA — works while wpa_supplicant maintains a STA connection.
 *   WIFI_IF_AP: requires WiFi to be in APSTA or AP mode; the kernel does NOT
 *   automatically switch mode.  Start wpa_supplicant in APSTA mode, or have the
 *   app call duneos_wifi_init() with explicit mode management if needed.
 *
 * The open() callback checks that WiFi has been started; if not, it returns
 * ENODEV immediately rather than hanging. The radio is reached only through
 * hal_wifi.h; the blob-internal frame-check override lives in the backend
 * (arch/xtensa_esp32s3/hal/hal_raw80211.c).
 *
 * Permission model: any app that opens /dev/raw80211 and has
 * DUNEOS_PERM_NET_RAW in its manifest can inject frames.  The permission
 * check is advisory today (enforced by convention, not by hardware MMU).
 */

#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/raw80211_ioctl.h"
#include "duneos/klog.h"
#include "duneos/hal_wifi.h"
#include "duneos/net_stack.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define TAG "duneos/raw80211"

typedef struct {
    uint8_t iface;   /* DUNEOS_WIFI_IF_STA or DUNEOS_WIFI_IF_AP */
    bool    holds;   /* this descriptor holds the radio up */
} raw80211_priv_t;

_Static_assert(sizeof(raw80211_priv_t) <= DUNEOS_DEV_PRIV_SIZE,
               "raw80211_priv_t exceeds DUNEOS_DEV_PRIV_SIZE");

static int raw80211_open(duneos_devfd_t *fd, int flags)
{
    (void)flags;
    raw80211_priv_t *p = (raw80211_priv_t *)fd->priv;
    p->iface = DUNEOS_WIFI_IF_STA;
    p->holds = false;

    /* The backend rejects a frame with "not started" if WiFi is not
     * initialised; catch it early here. */
    if (hal_wifi_raw_ready() != 0) {
        klog_w(TAG, "open: WiFi not started — call duneos_wifi_init() first");
        errno = ENODEV;
        return -1;
    }
    if (duneos_wifi_raw_acquire() != 0) {
        errno = ENODEV;
        return -1;
    }
    p->holds = true;
    return 0;
}

static int raw80211_close(duneos_devfd_t *fd)
{
    raw80211_priv_t *p = (raw80211_priv_t *)fd->priv;
    if (p->holds) {
        p->holds = false;
        duneos_wifi_raw_release();
    }
    return 0;
}

static ssize_t raw80211_write(duneos_devfd_t *fd, const void *buf, size_t len)
{
    raw80211_priv_t *p = (raw80211_priv_t *)fd->priv;

    int rc = hal_wifi_raw_tx(p->iface == DUNEOS_WIFI_IF_AP ? HAL_WIFI_IF_AP
                                                           : HAL_WIFI_IF_STA,
                             buf, len);
    if (rc == 0) return (ssize_t)len;
    errno = rc == -ENODEV ? ENODEV : rc == -ENXIO ? ENXIO : EIO;
    return -1;
}

static int raw80211_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    raw80211_priv_t *p = (raw80211_priv_t *)fd->priv;
    switch (cmd) {
    case RAW80211_SET_IFACE: {
        int req = *(int *)arg;
        if (req != DUNEOS_WIFI_IF_STA && req != DUNEOS_WIFI_IF_AP) {
            errno = EINVAL;
            return -1;
        }
        p->iface = (uint8_t)req;
        return 0;
    }
    case RAW80211_GET_IFACE:
        *(int *)arg = (int)p->iface;
        return 0;
    default:
        errno = ENOTTY;
        return -1;
    }
}

static const duneos_dev_driver_t s_drv_raw80211 = {
    .name  = "raw80211",
    .open  = raw80211_open,
    .close = raw80211_close,
    .write = raw80211_write,
    .ioctl = raw80211_ioctl,
};

void drv_raw80211_register(void)
{
    duneos_dev_register(&s_drv_raw80211);
}

DUNEOS_DRIVER_REGISTER(5, drv_raw80211_register);
