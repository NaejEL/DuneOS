/*
 * The WiFi driver over a companion: drv_wifi.c down to the frames on the link, the shipped sources against
 * a simulated ESP32-C6 (c6_sim_wifi.h) and a simulated TCP/IP thread. test_hosted.c has the details of the
 * lower half; here, what an app sees when the companion misbehaves.
 */
#include "c6_sim_port.h"
#include "duneos/hal_lwip.h"
#include "duneos/klog.h"
#include "duneos/net_stack.h"
#include "duneos/netdev.h"
#include "duneos/osal.h"
#include "duneos/wifi.h"
#include "lwip/lwip_sim.h"
#include "tassert.h"

#include <stdarg.h>

void klog_write(char level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }

void osal_mem_info(uint32_t flags, osal_mem_info_t *out)
{
    (void)flags;
    memset(out, 0, sizeof *out);
    out->total_free = out->largest_free = 300 * 1024;
}

struct pbuf *pbuf_alloc(int layer, u16_t length, int type) { (void)layer; (void)length; (void)type; return NULL; }
struct pbuf *pbuf_clone(int layer, int type, struct pbuf *p) { (void)layer; (void)type; (void)p; return NULL; }
err_t pbuf_take(struct pbuf *p, const void *data, u16_t len) { (void)p; (void)data; (void)len; return ERR_MEM; }
void  pbuf_free(struct pbuf *p) { (void)p; }

int  hal_lwip_start(void) { return 0; }
int  duneos_getpid(void) { return 2; }
bool duneos_supervisor_signal_point(void) { return false; }
bool duneos_supervisor_stop_pending(void) { return false; }
bool duneos_supervisor_stop_overdue(void) { return false; }
void duneos_supervisor_io_enter(void) {}
void duneos_supervisor_io_leave(void) {}

/* A network that gives an address as soon as the station has joined it. */
static atomic_bool s_quit;
static void *dhcp(void *arg)
{
    bool was = false;
    while (!atomic_load(&s_quit)) {
        c6_lock();
        bool is = fw.connected;
        c6_unlock();
        struct netif *n = lwip_sim_find("wl");
        if (is && !was && n) {
            osal_delay_ms(20);
            lwip_sim_bind(n, 0x3201a8c0, 0x00ffffff, 0x0101a8c0);
        }
        was = is;
        osal_delay_ms(1);
    }
    return arg;
}

static bool is_connected(void)
{
    duneos_net_info_t i;
    return duneos_wifi_get_info(&i) == 0 && i.ssid[0];
}

/* What ifconfig shows as RUNNING. */
static bool carrier(void)
{
    netdev_info_t i;
    return netdev_info(netdev_find("wlan0"), &i) == 0 && i.carrier;
}

static bool link_down_within(int ms)
{
    for (; ms > 0 && is_connected(); ms--) osal_delay_ms(1);
    return !is_connected();
}

int main(void)
{
    static const world_ap_t home = { "duneos-test", "made-up key 1", { 2, 0, 0, 0, 0, 1 }, -44, 6, 3 };
    fw.world[0] = home;
    fw.world_n = 1;
    c6_reset();
    pthread_t t;
    pthread_create(&t, NULL, dhcp, NULL);

    /* no companion: an error, and a later try finds it */
    port_starts();
    atomic_store(&s_gone, true);
    CHECK_INT(duneos_wifi_init(), -1);
    CHECK_INT(duneos_wifi_init(), -1);
    CHECK(c6.resets == 1);                  /* the one of this test */
    atomic_store(&s_gone, false);
    osal_delay_ms(120);
    CHECK_INT(duneos_wifi_init(), 0);

    duneos_wifi_ap_t ap[4];
    CHECK_INT(duneos_wifi_scan(ap, 4), 1);
    CHECK_STR(ap[0].ssid, "duneos-test");

    CHECK_INT(duneos_wifi_sta_connect("duneos-test", "wrong", 3000), -1);
    CHECK_INT(duneos_wifi_sta_connect("duneos-test", "made-up key 1", 5000), 0);
    CHECK(is_connected() && carrier());

    /* it restarts by itself: the link is seen down, and the next connection sets it up again */
    fw_reset();
    CHECK(link_down_within(3000));
    CHECK_INT(duneos_wifi_sta_connect("duneos-test", "made-up key 1", 5000), 0);
    CHECK(is_connected());

    /* it is gone, then back */
    atomic_store(&s_gone, true);
    c6_lock();
    c6.alive = false;
    c6_unlock();
    CHECK(link_down_within(3000));
    CHECK_INT(duneos_wifi_sta_connect("duneos-test", "made-up key 1", 5000), -1);
    CHECK(duneos_wifi_scan(ap, 4) < 0);
    CHECK(!carrier());
    atomic_store(&s_gone, false);
    osal_delay_ms(120);
    CHECK_INT(duneos_wifi_sta_connect("duneos-test", "made-up key 1", 5000), 0);

    /* released with its last user, and taken up again */
    CHECK_INT(duneos_wifi_sta_disconnect(), 0);
    duneos_wifi_ap_reap(2);
    CHECK(!fw.started);
    CHECK_INT(duneos_wifi_init(), 0);
    CHECK_INT(duneos_wifi_sta_connect("duneos-test", "made-up key 1", 5000), 0);

    CHECK_INT(fw.crashes, 0);
    atomic_store(&s_quit, true);
    pthread_join(t, NULL);
    fw_end();
    return t_report("test_wifi_hosted");
}
