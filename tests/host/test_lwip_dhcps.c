/*
 * The ESP-IDF DHCP-server glue (arch/xtensa_esp32s3/hal/hal_lwip_dhcps.c), compiled as shipped
 * against a stub dhcpserver component and the simulated TCP/IP thread (stubs/lwip/lwip_sim.c).
 *
 * One server per interface; no caller memory and no per-thread semaphore handed to lwIP (the
 * request travels in the driver's own block); an abandoned request completes by itself, writes
 * nothing into the dead caller's stack, refuses a second request with EBUSY until then, and no
 * call waits beyond the bound.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dhcpserver/dhcpserver.h"
#include "duneos/hal_lwip.h"
#include "duneos/osal.h"
#include "lwip/lwip_sim.h"
#include "tassert.h"

#define IP4(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define MASK24 IP4(255, 255, 255, 0)

/* ---- the stub dhcpserver ------------------------------------------------------------------- */

struct dhcps {
    bool       live;
    bool       started;
    struct netif *netif;
    ip4_addr_t first, last;
    dhcps_offer_t offer;
    uint32_t   mask;
};

static struct dhcps pool[4];
static int news, deletes, starts, stops;

dhcps_t *dhcps_new(void)
{
    for (int i = 0; i < 4; i++) {
        if (pool[i].live) continue;
        memset(&pool[i], 0, sizeof(pool[i]));
        pool[i].live = true;
        news++;
        return &pool[i];
    }
    return NULL;
}

void dhcps_delete(dhcps_t *d)
{
    d->live = false;
    deletes++;
}

err_t dhcps_start(dhcps_t *d, struct netif *netif, ip4_addr_t ip)
{
    (void)ip;
    lwip_sim_note(netif);
    d->started = true;
    d->netif   = netif;
    starts++;
    return ERR_OK;
}

err_t dhcps_stop(dhcps_t *d, struct netif *netif)
{
    (void)netif;
    d->started = false;
    stops++;
    return ERR_OK;
}

int dhcps_set_option_info(dhcps_t *d, uint8_t op, void *info, uint32_t len)
{
    switch (op) {
    case SUBNET_MASK:
        memcpy(&d->mask, info, sizeof(d->mask));
        break;
    case REQUESTED_IP_ADDRESS: {
        const dhcps_lease_t *l = info;
        d->first = l->start_ip;
        d->last  = l->end_ip;
        break;
    }
    case ROUTER_SOLICITATION_ADDRESS:
        d->offer = *(dhcps_offer_t *)info;
        break;
    default:
        break;
    }
    (void)len;
    return 0;
}

bool dhcp_search_ip_on_mac(dhcps_t *d, uint8_t *mac, ip4_addr_t *ip)
{
    if (mac[0] != 0xAA) return false;
    *ip = d->first;
    return true;
}

static struct dhcps *server_of(struct netif *n)
{
    for (int i = 0; i < 4; i++)
        if (pool[i].live && pool[i].started && pool[i].netif == n) return &pool[i];
    return NULL;
}

/* ---- the two interfaces ---------------------------------------------------------------------- */

static struct netif nif_a, nif_b;

/* ---- one server per interface ----------------------------------------------------------------- */

static void test_one_server_per_interface(void)
{
    CHECK_INT(hal_lwip_dhcps_start(&nif_a, IP4(192, 168, 4, 1), MASK24, IP4(192, 168, 4, 2),
                                   IP4(192, 168, 4, 9), 0), 0);
    CHECK_INT(news, 1);
    CHECK_INT(hal_lwip_dhcps_start(&nif_b, IP4(10, 0, 0, 1), MASK24, IP4(10, 0, 0, 20),
                                   IP4(10, 0, 0, 30), HAL_LWIP_DHCPS_ROUTER), 0);
    CHECK_INT(news, 2);

    struct dhcps *a = server_of(&nif_a), *b = server_of(&nif_b);
    CHECK(a && b && a != b);
    CHECK_INT(a->first.addr, IP4(192, 168, 4, 2));
    CHECK_INT(a->last.addr, IP4(192, 168, 4, 9));
    CHECK_INT(b->first.addr, IP4(10, 0, 0, 20));
    CHECK_INT(a->offer, 0);
    CHECK_INT(b->offer, OFFER_ROUTER);
    CHECK_INT(a->mask, MASK24);

    CHECK_INT(hal_lwip_dhcps_start(&nif_a, IP4(192, 168, 4, 1), MASK24, IP4(192, 168, 4, 2),
                                   IP4(192, 168, 4, 9), 0), -EEXIST);
    CHECK_INT(news, 2);

    uint32_t ip = 0;
    const uint8_t mac[6] = { 0xAA, 1, 2, 3, 4, 5 };
    CHECK_INT(hal_lwip_dhcps_lease(&nif_b, mac, &ip), 0);
    CHECK_INT(ip, IP4(10, 0, 0, 20));
    const uint8_t other[6] = { 0xBB, 1, 2, 3, 4, 5 };
    CHECK_INT(hal_lwip_dhcps_lease(&nif_b, other, &ip), -ENOENT);

    /* Stopping one leaves the other serving. */
    CHECK_INT(hal_lwip_dhcps_stop(&nif_a), 0);
    CHECK(server_of(&nif_a) == NULL);
    CHECK(server_of(&nif_b) != NULL);
    CHECK_INT(hal_lwip_dhcps_lease(&nif_a, mac, &ip), -ENOENT);
    CHECK_INT(hal_lwip_dhcps_lease(&nif_b, mac, &ip), 0);
    CHECK_INT(hal_lwip_dhcps_stop(&nif_a), 0);
    CHECK_INT(hal_lwip_dhcps_stop(&nif_b), 0);
    CHECK_INT(deletes, 2);
    CHECK_INT(hal_lwip_dhcps_start(NULL, 0, 0, 0, 0, 0), -EINVAL);
}

/* ---- no caller memory reaches lwIP ------------------------------------------------------------ */

#define STACK_BYTES (256u * 1024u)
static char s_stack[STACK_BYTES] __attribute__((aligned(4096)));

static int run_on_test_stack(void *(*fn)(void *), void *arg)
{
    pthread_attr_t at;
    pthread_attr_init(&at);
    if (pthread_attr_setstack(&at, s_stack, sizeof(s_stack)) != 0) return -1;
    pthread_t t;
    if (pthread_create(&t, &at, fn, arg) != 0) return -1;
    pthread_join(t, NULL);
    pthread_attr_destroy(&at);
    return 0;
}

static void *every_entry(void *unused)
{
    (void)unused;
    uint32_t ip;
    uint8_t mac[6] = { 0xAA, 0, 0, 0, 0, 0 };
    hal_lwip_dhcps_start(&nif_a, IP4(192, 168, 4, 1), MASK24, IP4(192, 168, 4, 2),
                         IP4(192, 168, 4, 9), 0);
    hal_lwip_dhcps_lease(&nif_a, mac, &ip);
    hal_lwip_dhcps_stop(&nif_a);
    return NULL;
}

static void test_no_caller_memory_reaches_lwip(void)
{
    lwip_sim.nseen = 0;
    lwip_sim.api_calls = 0;
    int cb = lwip_sim.callbacks;

    CHECK_INT(run_on_test_stack(every_entry, NULL), 0);

    CHECK_INT(lwip_sim.callbacks - cb, 3);
    CHECK(!lwip_sim_saw_within(s_stack, sizeof(s_stack)));
    CHECK_INT(lwip_sim.api_calls, 0);
}

/* ---- an abandoned request ----------------------------------------------------------------------- */

static volatile int g_rc;
static volatile uint32_t g_ms;

static void *timed_start(void *unused)
{
    (void)unused;
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    g_rc = hal_lwip_dhcps_start(&nif_a, IP4(192, 168, 4, 1), MASK24, IP4(192, 168, 4, 2),
                                IP4(192, 168, 4, 9), 0);
    clock_gettime(CLOCK_MONOTONIC, &b);
    g_ms = (uint32_t)((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000);
    return NULL;
}

static void test_abandoned_request(void)
{
    lwip_sim.defer = true;
    memset(s_stack, 0, sizeof(s_stack));
    CHECK_INT(run_on_test_stack(timed_start, NULL), 0);
    CHECK_INT(g_rc, -ETIMEDOUT);
    CHECK(g_ms >= HAL_LWIP_CALL_TIMEOUT_MS - 20);
    CHECK(g_ms < HAL_LWIP_CALL_TIMEOUT_MS + 300);
    CHECK_INT(lwip_sim.nq, 1);
    CHECK(server_of(&nif_a) == NULL);

    memset(s_stack, 0xA5, sizeof(s_stack));

    uint32_t t0 = osal_uptime_ms();
    CHECK_INT(hal_lwip_dhcps_stop(&nif_a), -EBUSY);
    CHECK(osal_uptime_ms() - t0 < HAL_LWIP_SLOT_WAIT_MS + 200);
    CHECK_INT(lwip_sim.nq, 1);

    lwip_sim.defer = false;
    CHECK_INT(lwip_sim_run_queued(), 1);

    int intact = 1;
    for (size_t i = 0; i < sizeof(s_stack); i++)
        if ((unsigned char)s_stack[i] != 0xA5) { intact = 0; break; }
    CHECK(intact);

    /* The abandoned start did its work on the TCP/IP side; the next request is served. */
    CHECK(server_of(&nif_a) != NULL);
    CHECK_INT(hal_lwip_dhcps_stop(&nif_a), 0);
    CHECK(server_of(&nif_a) == NULL);
}

/* ---- a caller deleted between claiming the slot and posting the request ----------------------- */

static void die_in_post(void)
{
    lwip_sim.on_callback = NULL;
    pthread_exit(NULL);
}

static void *dying_stop(void *unused)
{
    (void)unused;
    lwip_sim.on_callback = die_in_post;
    hal_lwip_dhcps_stop(&nif_a);
    return NULL;
}

static void test_dead_caller_does_not_wedge_the_slot(void)
{
    CHECK_INT(run_on_test_stack(dying_stop, NULL), 0);

    CHECK_INT(hal_lwip_dhcps_stop(&nif_a), -EBUSY);
    int other;
    CHECK_INT(hal_lwip_task_reap(&other), 0);
    CHECK_INT(hal_lwip_dhcps_stop(&nif_a), -EBUSY);
    CHECK_INT(hal_lwip_task_reap(osal_task_current()), 1);
    CHECK_INT(hal_lwip_task_reap(osal_task_current()), 0);
    CHECK_INT(hal_lwip_dhcps_stop(&nif_a), 0);
}

int main(void)
{
    test_one_server_per_interface();
    test_no_caller_memory_reaches_lwip();
    test_abandoned_request();
    test_dead_caller_does_not_wedge_the_slot();
    return t_report("test_lwip_dhcps");
}
