/*
 * The network stack of the kernel, whole: third_party/lwip with DuneOS's configuration, its operating
 * system layer, timers, pools, address check, hooks and DHCP server, on the OSAL's pthread backend.
 *
 * Two interfaces share a wire in one process: `ap` serves DHCP, `sta` is a client of it. A socket
 * bound to one interface reaches the other through the wire, which loses frames when asked to.
 */
#define _POSIX_C_SOURCE 200809L
#include "duneos/hal_lwip.h"
#include "duneos/osal.h"

#include "lwip/acd.h"
#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/netif.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/priv/tcpip_priv.h"
#include "lwip/prot/dhcp.h"
#include "lwip/sockets.h"
#include "lwip/tcpip.h"
#include "lwip/timeouts.h"

#include "tassert.h"

#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

#define IP4N(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define AP_IP     IP4N(192, 168, 4, 1)
#define MASK24    IP4N(255, 255, 255, 0)
#define POOL(n)   IP4N(192, 168, 4, n)
#define SECOND_MS 1000u

/* --- what the kernel gives lwIP ------------------------------------------------------------- */

uint64_t duneos_hal_monotonic_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

void duneos_hal_random_fill(void *buf, size_t len)
{
    static uint32_t x = 2463534242u;
    for (uint8_t *b = buf; len--; b++) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        *b = (uint8_t)x;
    }
}

/* --- the wire --------------------------------------------------------------------------------- */

static struct netif s_ap, s_sta;
static atomic_uint  s_lose_every;           /* 0: none */
static atomic_uint  s_frames, s_lost;
static atomic_int   s_drop_dhcp;            /* the next message of that type */
static atomic_uint  s_dhcp_seen[DHCP_INFORM + 1];
static atomic_bool  s_client_id_ok;
static atomic_uint  s_claimed;              /* the wire answers every ARP question about this address */

enum { DHCP_AT = SIZEOF_ETH_HDR + IP_HLEN + UDP_HLEN };

/* The type of a DHCP message, 0 for any other frame. */
static u8_t dhcp_type(const struct pbuf *p, bool *client_id)
{
    const struct dhcp_msg *m = (const void *)((const u8_t *)p->payload + DHCP_AT);
    if (p->len < DHCP_AT + DHCP_OPTIONS_OFS || m->cookie != PP_HTONL(DHCP_MAGIC_COOKIE)) return 0;
    u8_t type = 0;
    for (const u8_t *o = m->options, *end = (const u8_t *)p->payload + p->len; o + 1 < end && *o != DHCP_OPTION_END;
         o += *o == DHCP_OPTION_PAD ? 1 : 2 + o[1]) {
        if (*o == DHCP_OPTION_MESSAGE_TYPE) type = o[2];
        if (*o == DHCP_OPTION_CLIENT_ID)
            *client_id = o[1] == 1 + ETH_HWADDR_LEN && o[2] == 1 && memcmp(o + 3, m->chaddr, ETH_HWADDR_LEN) == 0;
    }
    return type;
}

/* The wire's own answer: another station has that address. */
static void claim(struct netif *to, struct pbuf *p)
{
    const struct etharp_hdr *q = (const void *)((const u8_t *)p->payload + SIZEOF_ETH_HDR);
    const struct eth_hdr *eth = p->payload;
    uint32_t asked;
    memcpy(&asked, &q->dipaddr, sizeof(asked));
    if (eth->type != PP_HTONS(ETHTYPE_ARP) || q->opcode != PP_HTONS(ARP_REQUEST) || !asked || asked != s_claimed) return;
    struct pbuf *a = pbuf_clone(PBUF_RAW, PBUF_RAM, p);
    struct etharp_hdr *r = (void *)((u8_t *)a->payload + SIZEOF_ETH_HDR);
    static const u8_t other[ETH_HWADDR_LEN] = { 2, 0, 0, 0, 0, 99 };
    r->opcode = PP_HTONS(ARP_REPLY);
    memcpy(&r->sipaddr, &asked, sizeof(asked));
    memcpy(&r->shwaddr, other, sizeof(other));
    if (tcpip_input(a, to) != ERR_OK) pbuf_free(a);
}

static err_t wire(struct netif *from, struct pbuf *p)
{
    struct netif *to = from == &s_ap ? &s_sta : &s_ap;
    const unsigned n = ++s_frames;
    bool id = false;
    const u8_t type = dhcp_type(p, &id);
    if (type <= DHCP_INFORM) s_dhcp_seen[type]++;
    if (type == DHCP_DISCOVER) s_client_id_ok = id;
    if (from == &s_sta) claim(from, p);
    if (type && type == s_drop_dhcp) {
        s_drop_dhcp = 0;
        return ERR_OK;
    }
    if (s_lose_every && n % s_lose_every == 0) {
        s_lost++;
        return ERR_OK;
    }
    struct pbuf *q = pbuf_clone(PBUF_RAW, PBUF_RAM, p);
    if (q && tcpip_input(q, to) != ERR_OK) pbuf_free(q);
    return ERR_OK;
}

static err_t link_init(struct netif *n)
{
    n->name[0] = n == &s_ap ? 'a' : 's';
    n->name[1] = 't';
    n->mtu = 1500;
    n->hwaddr_len = ETH_HWADDR_LEN;
    memcpy(n->hwaddr, (const u8_t[]){ 2, 0, 0, 0, 0, n == &s_ap ? 1 : 2 }, ETH_HWADDR_LEN);
    n->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET | NETIF_FLAG_LINK_UP;
    n->output = etharp_output;
    n->linkoutput = wire;
    return ERR_OK;
}

/* --- calls made on lwIP's thread ---------------------------------------------------------------- */

typedef struct { struct tcpip_api_call_data call; int op; uint32_t out; } core_t;
enum { UP, DHCP_START, DHCP_STOP, ADDRESS, SLEEP, PCBS };

static unsigned pcb_count(void)
{
    unsigned n = 0;
    for (const struct tcp_pcb *p = tcp_active_pcbs; p; p = p->next) n++;
    for (const struct tcp_pcb *p = tcp_tw_pcbs; p; p = p->next) n++;
    return n;
}

static err_t on_core(struct tcpip_api_call_data *d)
{
    core_t *c = (core_t *)d;
    const ip4_addr_t ip = { .addr = AP_IP }, mask = { .addr = MASK24 };
    switch (c->op) {
    case UP:
        netif_add(&s_ap, &ip, &mask, IP4_ADDR_ANY4, NULL, link_init, tcpip_input);
        netif_add_noaddr(&s_sta, NULL, link_init, tcpip_input);
        netif_set_up(&s_ap);
        netif_set_up(&s_sta);
        break;
    case DHCP_START: return dhcp_start(&s_sta);
    case DHCP_STOP:  dhcp_release_and_stop(&s_sta); break;
    case ADDRESS:    c->out = dhcp_supplied_address(&s_sta) ? netif_ip4_addr(&s_sta)->addr : 0; break;
    case SLEEP:      c->out = sys_timeouts_sleeptime(); break;
    case PCBS:       c->out = pcb_count(); break;
    }
    return ERR_OK;
}

static uint32_t core(int op)
{
    core_t c = { .op = op };
    CHECK(tcpip_api_call(on_core, &c.call) == ERR_OK);
    return c.out;
}

/* --- DHCP ----------------------------------------------------------------------------------------- */

/* The time to an address, 0 when none came. */
static uint32_t wait_address(uint32_t limit_ms, uint32_t *ip)
{
    const uint32_t t0 = osal_uptime_ms();
    while (!(*ip = core(ADDRESS)))
        if (osal_uptime_ms() - t0 > limit_ms) return 0;
        else osal_delay_ms(5);
    return osal_uptime_ms() - t0 + 1;
}

static void test_dhcp(void)
{
    uint32_t ip = 0, leased = 0;
    CHECK_INT(hal_lwip_dhcps_start(&s_ap, AP_IP, MASK24, POOL(2), POOL(5), 0), 0);
    core(DHCP_START);
    const uint32_t ms = wait_address(4 * SECOND_MS, &ip);
    CHECK(ms >= SECOND_MS - 100 && ms < 2 * SECOND_MS);         /* the address check: one second */
    CHECK(ip == POOL(2) && s_client_id_ok);
    CHECK_INT(hal_lwip_dhcps_lease(&s_ap, s_sta.hwaddr, &leased), 0);
    CHECK(leased == ip);

    /* Released, and asked again: the same address. */
    core(DHCP_STOP);
    osal_delay_ms(20);
    CHECK_INT(hal_lwip_dhcps_lease(&s_ap, s_sta.hwaddr, &leased), -ENOENT);
    core(DHCP_START);
    CHECK(wait_address(4 * SECOND_MS, &ip) && ip == POOL(2));

    /* A lost request is repeated in half a second, not in two. */
    core(DHCP_STOP);
    s_drop_dhcp = DHCP_REQUEST;
    core(DHCP_START);
    const uint32_t again = wait_address(6 * SECOND_MS, &ip);
    CHECK(again > ms && again < ms + 1200);
    CHECK(s_drop_dhcp == 0);

    /* The server restarted and forgot: the station keeps its address at the next request. */
    CHECK_INT(hal_lwip_dhcps_stop(&s_ap), 0);
    CHECK_INT(hal_lwip_dhcps_start(&s_ap, AP_IP, MASK24, POOL(2), POOL(5), HAL_LWIP_DHCPS_ROUTER), 0);

    /* Someone has the address that is offered: refused, and the server gives another. */
    core(DHCP_STOP);
    s_claimed = POOL(2);
    core(DHCP_START);
    for (int i = 0; i < 400 && !s_dhcp_seen[DHCP_DECLINE]; i++) osal_delay_ms(5);
    CHECK_INT(s_dhcp_seen[DHCP_DECLINE], 1);
    CHECK(core(ADDRESS) == 0);
    core(DHCP_STOP);
    core(DHCP_START);
    CHECK(wait_address(4 * SECOND_MS, &ip) && ip == POOL(3));
    CHECK(netif_ip4_gw(&s_sta)->addr == AP_IP);
    s_claimed = 0;
}

/* --- timers ---------------------------------------------------------------------------------------- */

/* With an address and no connection, nothing wakes the thread more than once a second. */
static void test_an_idle_stack_sleeps(void)
{
    osal_delay_ms(1500);
    uint32_t longest = 0;
    for (int i = 0; i < 100; i++) {
        const uint32_t s = core(SLEEP);
        if (s > longest) longest = s;
        osal_delay_ms(10);
    }
    CHECK(longest > 900 && longest <= SECOND_MS);
}

/* --- TCP ------------------------------------------------------------------------------------------- */

static struct sockaddr_in at(uint32_t ip, uint16_t port)
{
    return (struct sockaddr_in){ .sin_family = AF_INET, .sin_port = lwip_htons(port), .sin_addr.s_addr = ip };
}

static int tcp_on(struct netif *n)
{
    struct ifreq ifr = { 0 };
    netif_index_to_name(netif_get_index(n), ifr.ifr_name);
    const int fd = lwip_socket(AF_INET, SOCK_STREAM, 0);
    const int on = 1;
    CHECK(fd >= 0 && lwip_setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &ifr, sizeof(ifr)) == 0);
    CHECK(lwip_setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == 0);
    return fd;
}

static int listen_at(uint16_t port)
{
    const int fd = tcp_on(&s_ap);
    const struct sockaddr_in a = at(AP_IP, port);
    CHECK(lwip_bind(fd, (const struct sockaddr *)&a, sizeof(a)) == 0 && lwip_listen(fd, 4) == 0);
    return fd;
}

static int connect_to(uint16_t port)
{
    const int fd = tcp_on(&s_sta);
    const struct sockaddr_in a = at(AP_IP, port);
    CHECK_INT(lwip_connect(fd, (const struct sockaddr *)&a, sizeof(a)), 0);
    return fd;
}

enum { PIECE = 1000 };
static size_t s_total;

static u8_t pattern(size_t i) { return (u8_t)(i * 31u + i / 251u); }

static void *sender(void *arg)
{
    const int l = *(int *)arg, fd = lwip_accept(l, NULL, NULL);
    u8_t b[PIECE];
    for (size_t sent = 0; sent < s_total;) {
        const size_t n = s_total - sent < PIECE ? s_total - sent : PIECE;
        for (size_t i = 0; i < n; i++) b[i] = pattern(sent + i);
        const int rc = lwip_send(fd, b, n, 0);
        if (rc <= 0) break;
        sent += (size_t)rc;
    }
    lwip_close(fd);
    return NULL;
}

/* With two segments in flight a loss is repaired by the retransmission timer, 1.5 s: few of them. */
static void test_a_transfer(size_t total, unsigned lose_every, uint16_t port)
{
    s_total = total;
    int l = listen_at(port);
    pthread_t t;
    pthread_create(&t, NULL, sender, &l);
    s_lost = 0;
    const int fd = connect_to(port);
    s_lose_every = lose_every;
    u8_t b[700];
    size_t got = 0;
    bool same = true;
    int rc;
    while ((rc = lwip_recv(fd, b, sizeof(b), 0)) > 0)
        for (int i = 0; i < rc; i++) same &= b[i] == pattern(got++);
    CHECK_INT(got, s_total);
    CHECK(same && rc == 0);
    CHECK(lose_every ? s_lost > 2 : s_lost == 0);
    s_lose_every = 0;
    pthread_join(t, NULL);
    lwip_close(fd);
    lwip_close(l);
}

static void *late_close(void *arg)
{
    osal_delay_ms(50);
    lwip_close(*(int *)arg);
    return NULL;
}

/* A socket closed by one task while another waits on it: the wait ends, with an error. */
static void test_a_close_from_another_task(void)
{
    int l = listen_at(7001);
    int fd = connect_to(7001);
    const int peer = lwip_accept(l, NULL, NULL);
    pthread_t t;
    pthread_create(&t, NULL, late_close, &fd);
    char c;
    CHECK(lwip_recv(fd, &c, 1, 0) <= 0);
    pthread_join(t, NULL);
    pthread_create(&t, NULL, late_close, &l);
    CHECK(lwip_accept(l, NULL, NULL) < 0);
    pthread_join(t, NULL);
    lwip_close(peer);
}

/* Three times more connections than there is room for: the closing ones make way, and nothing grows. */
static void test_the_number_of_connections_is_bounded(void)
{
    const int l = listen_at(7002);
    for (int i = 0; i < 3 * MEMP_NUM_TCP_PCB; i++) {
        const int fd = connect_to(7002), peer = lwip_accept(l, NULL, NULL);
        CHECK(peer >= 0);
        char c = 'x';
        CHECK(lwip_send(fd, &c, 1, 0) == 1 && lwip_recv(peer, &c, 1, 0) == 1);
        lwip_close(fd);
        lwip_close(peer);
        CHECK(core(PCBS) <= MEMP_NUM_TCP_PCB);
    }
    /* Peers that never close their half: FIN_WAIT_2 on this side, which gives way too. */
    int half[MEMP_NUM_NETCONN - 1];
    unsigned n = 0;
    for (; n < 4; n++) {
        const int fd = connect_to(7002);
        half[n] = lwip_accept(l, NULL, NULL);
        lwip_close(fd);
    }
    CHECK(core(PCBS) <= MEMP_NUM_TCP_PCB);
    while (n) lwip_close(half[--n]);
    lwip_close(l);
}

int main(void)
{
    CHECK_INT(hal_lwip_start(), 0);
    CHECK_INT(hal_lwip_start(), 0);
    core(UP);
    test_dhcp();
    test_an_idle_stack_sleeps();
    test_a_transfer(300 * 1024, 0, 7003);
    test_a_transfer(24 * 1024, 11, 7004);
    test_a_close_from_another_task();
    test_the_number_of_connections_is_bounded();
    return t_report("lwip_stack");
}
