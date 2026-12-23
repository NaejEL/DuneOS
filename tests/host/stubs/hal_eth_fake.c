#include "hal_eth_fake.h"

#include <errno.h>
#include <string.h>

hal_eth_fake_t hal_eth_fake;

void hal_eth_fake_reset(void)
{
    memset(&hal_eth_fake, 0, sizeof(hal_eth_fake));
    static const uint8_t mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    memcpy(hal_eth_fake.mac, mac, sizeof(mac));
}

void hal_eth_fake_link(bool up, uint32_t speed, bool full)
{
    hal_eth_fake.up    = up;
    hal_eth_fake.speed = up ? speed : 0;
    hal_eth_fake.full  = up && full;
    if (hal_eth_fake.link_cb) hal_eth_fake.link_cb(up, speed, full);
}

void hal_eth_fake_rx(const uint8_t *frame, size_t len)
{
    if (hal_eth_fake.rx_cb) hal_eth_fake.rx_cb(frame, len);
}

int duneos_hal_eth_init(void)
{
    hal_eth_fake.init_calls++;
    if (hal_eth_fake.on_init) hal_eth_fake.on_init();
    return hal_eth_fake.init_rc;
}

int duneos_hal_eth_start(void)
{
    hal_eth_fake.start_calls++;
    return hal_eth_fake.start_rc;
}

int duneos_hal_eth_stop(void)
{
    return 0;
}

int duneos_hal_eth_get_mac(uint8_t mac[6])
{
    memcpy(mac, hal_eth_fake.mac, 6);
    return 0;
}

int duneos_hal_eth_get_link(bool *up, uint32_t *speed_mbps, bool *full_duplex)
{
    if (up) *up = hal_eth_fake.up;
    if (speed_mbps) *speed_mbps = hal_eth_fake.speed;
    if (full_duplex) *full_duplex = hal_eth_fake.full;
    return 0;
}

int duneos_hal_eth_get_ip(uint32_t *ip, uint32_t *gw, uint32_t *netmask)
{
    if (ip) *ip = hal_eth_fake.ip;
    if (gw) *gw = hal_eth_fake.gw;
    if (netmask) *netmask = hal_eth_fake.mask;
    return hal_eth_fake.ip ? 0 : -1;
}

int duneos_hal_eth_set_link_callback(duneos_hal_eth_link_cb_t cb)
{
    hal_eth_fake.link_cb = cb;
    return 0;
}

int duneos_hal_eth_set_rx_callback(duneos_hal_eth_rx_cb_t cb)
{
    hal_eth_fake.rx_cb = cb;
    return 0;
}

int duneos_hal_eth_tx(const uint8_t *frame, size_t len)
{
    hal_eth_fake.tx_calls++;
    hal_eth_fake.tx_bytes += len;
    memcpy(hal_eth_fake.tx_last, frame, len < sizeof(hal_eth_fake.tx_last) ? len : sizeof(hal_eth_fake.tx_last));
    return hal_eth_fake.tx_rc;
}
