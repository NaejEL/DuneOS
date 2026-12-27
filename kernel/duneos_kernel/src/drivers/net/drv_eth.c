/*
 * The wired link's bring-up: the Ethernet HAL (duneos/hal_eth.h), `eth0` on the interface
 * registry (eth_netif.c), then the deprecated node /dev/eth0 (duneos/eth_ioctl.h).
 */

#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/hal_eth.h"
#include "duneos/eth_ioctl.h"
#include "duneos/net.h"
#include "duneos/netdev.h"
#include "duneos/klog.h"
#include "eth_netif.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define TAG "duneos/eth"

static int eth_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    (void)fd;
    if (!arg) { errno = EFAULT; return -1; }

    switch (cmd) {
    case ETH_GET_MAC: {
        int rc = duneos_hal_eth_get_mac((uint8_t *)arg);
        if (rc == 0) return 0;
        errno = -rc;
        return -1;
    }
    case ETH_GET_LINK_STATUS: {
        eth_link_status_t *st = arg;
        return duneos_hal_eth_get_link(&st->up, &st->speed_mbps, &st->full_duplex);
    }
    default:
        errno = ENOTTY;
        return -1;
    }
}

static void fmt_ipv4(char *out, size_t n, uint32_t addr)
{
    /* addr is stored octet-0 in the low byte (network order). */
    snprintf(out, n, "%lu.%lu.%lu.%lu",
             (unsigned long)(addr        & 0xff),
             (unsigned long)((addr >>  8) & 0xff),
             (unsigned long)((addr >> 16) & 0xff),
             (unsigned long)((addr >> 24) & 0xff));
}

/* Exported (PERM_NET), deprecated (see net.h): fill *info with /dev/eth0's current IPv4 config. */
int duneos_eth_get_info(duneos_net_info_t *info)
{
    if (!info) { errno = EINVAL; return -1; }

    netdev_info_t in;
    if (netdev_info(netdev_find("eth0"), &in) != 0 || in.ip == 0) return -1;

    memset(info, 0, sizeof(*info));
    fmt_ipv4(info->ip,      sizeof(info->ip),      in.ip);
    fmt_ipv4(info->gw,      sizeof(info->gw),      in.gw);
    fmt_ipv4(info->netmask, sizeof(info->netmask), in.mask);
    snprintf(info->mac, sizeof(info->mac), "%02x:%02x:%02x:%02x:%02x:%02x",
             in.mac[0], in.mac[1], in.mac[2], in.mac[3], in.mac[4], in.mac[5]);
    return 0;
}

static duneos_dev_driver_t s_eth_driver = {
    .name  = "eth0",
    .ioctl = eth_ioctl,
};

static void drv_eth_register(void)
{
    int rc = duneos_hal_eth_init();
    if (rc != 0) {
        klog_e(TAG, "no Ethernet: the controller or its PHY did not start (%d)", rc);
        return;
    }
    /* Before the start: the first link event finds its callback and the running stack. */
    rc = eth_netif_attach();
    if (rc != 0) {
        klog_e(TAG, "no Ethernet: eth0 is not registered (%d)", rc);
        return;
    }
    rc = duneos_hal_eth_start();
    if (rc != 0) klog_e(TAG, "eth0 does not start (%d)", rc);
    if (duneos_dev_register(&s_eth_driver) < 0) klog_e(TAG, "/dev/eth0 is not registered");
}

DUNEOS_DRIVER_REGISTER(5, drv_eth_register);
