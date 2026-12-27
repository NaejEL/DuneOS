/*
 * lwip_window.c on lwIP itself, with a TCP peer played by the test: every conversation is held twice,
 * once with lwIP told of each read as it comes and once with the count kept, and what goes on the
 * wire must be the same, segment for segment. Built for several window sizes (Makefile).
 */
#define _POSIX_C_SOURCE 200809L
#include "duneos/hal_lwip.h"
#include "duneos/lwip_window.h"
#include "duneos/osal.h"

#include "lwip/api.h"
#include "lwip/inet_chksum.h"
#include "lwip/ip.h"
#include "lwip/priv/sockets_priv.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/priv/tcpip_priv.h"
#include "lwip/sockets.h"
#include "lwip/tcpip.h"

#include "tassert.h"

#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <time.h>

#define IP4N(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define OUR_IP   IP4N(192, 168, 7, 2)
#define PEER_IP  IP4N(192, 168, 7, 1)
#define PEER_ISS 5000u
#define PORT     80
enum { ETHERNET_MSS = 1460, SMALL_MSS = 536, PEER_WND = 8192 };

uint64_t duneos_hal_monotonic_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

void duneos_hal_random_fill(void *buf, size_t len) { memset(buf, 0x5a, len); }

/* The Makefile sends lwip_window.c's messages to lwIP's thread here. */
err_t counted_call(tcpip_api_call_fn fn, struct tcpip_api_call_data *call);
static atomic_uint s_told;
err_t counted_call(tcpip_api_call_fn fn, struct tcpip_api_call_data *call)
{
    s_told++;
    return tcpip_api_call(fn, call);
}

/* --- the peer --------------------------------------------------------------------------------- */

typedef struct { uint8_t flags; uint16_t len, wnd; uint32_t seq, ack; } seg_t;
enum { CAPTURE = 4096 };
static struct {
    seg_t    sent[CAPTURE];             /* by lwIP */
    unsigned n;
    uint32_t iss, seq, edge;            /* lwIP's first number; the peer's next; how far it may send */
    uint16_t port, mss;
    bool     syn;
} s_p;
static struct netif s_if;

static void peer_send(uint8_t flags, uint32_t seq, uint16_t len)
{
    const uint16_t options = flags & TCP_SYN ? 4 : 0, tcp = TCP_HLEN + options + len;
    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)(IP_HLEN + tcp), PBUF_RAM);
    memset(p->payload, 0, p->len);
    struct ip_hdr *ip = p->payload;
    struct tcp_hdr *t = (void *)((u8_t *)p->payload + IP_HLEN);
    IPH_VHL_SET(ip, 4, IP_HLEN / 4);
    IPH_LEN_SET(ip, lwip_htons((u16_t)(IP_HLEN + tcp)));
    IPH_TTL_SET(ip, 64);
    IPH_PROTO_SET(ip, IP_PROTO_TCP);
    const ip4_addr_t from = { PEER_IP }, to = { OUR_IP };
    ip4_addr_copy(ip->src, from);
    ip4_addr_copy(ip->dest, to);
    t->src = lwip_htons(PORT);
    t->dest = lwip_htons(s_p.port);
    t->seqno = lwip_htonl(seq);
    t->ackno = lwip_htonl(s_p.iss + 1);
    TCPH_HDRLEN_FLAGS_SET(t, (TCP_HLEN + options) / 4, flags | TCP_ACK);
    t->wnd = lwip_htons(PEER_WND);
    u8_t *data = (u8_t *)(t + 1);
    if (options) {
        *(u32_t *)(void *)data = lwip_htonl(0x02040000u | s_p.mss);
        data += options;
    }
    for (uint16_t i = 0; i < len; i++) data[i] = (u8_t)(seq + i);
    pbuf_remove_header(p, IP_HLEN);
    t->chksum = ip_chksum_pseudo(p, IP_PROTO_TCP, tcp, (const ip_addr_t *)&from, (const ip_addr_t *)&to);
    pbuf_add_header(p, IP_HLEN);
    CHECK(tcpip_inpkt(p, &s_if, ip4_input) == ERR_OK);
}

static err_t captured(struct netif *n, struct pbuf *p, const ip4_addr_t *to)
{
    (void)n; (void)to;
    u8_t b[IP_HLEN + TCP_HLEN];
    if (pbuf_copy_partial(p, b, sizeof(b), 0) != sizeof(b) || b[9] != IP_PROTO_TCP) return ERR_OK;
    const struct tcp_hdr *t = (const void *)(b + IP_HLEN);
    seg_t s = { .flags = TCPH_FLAGS(t), .len = (uint16_t)(p->tot_len - IP_HLEN - TCPH_HDRLEN_BYTES(t)),
                .wnd = lwip_ntohs(t->wnd), .seq = lwip_ntohl(t->seqno), .ack = lwip_ntohl(t->ackno) };
    if (s.flags & TCP_SYN) {
        if (s_p.syn) return ERR_OK;
        s_p.syn = true;
        s_p.iss = s.seq;
        s_p.port = lwip_ntohs(t->src);
        peer_send(TCP_SYN, PEER_ISS, 0);
        return ERR_OK;
    }
    if (lwip_ntohs(t->src) != s_p.port) return ERR_OK;
    s.seq -= s_p.iss;
    s.ack -= PEER_ISS;
    s_p.edge = s.ack + s.wnd;
    CHECK(s_p.n < CAPTURE);
    if (s_p.n < CAPTURE) s_p.sent[s_p.n++] = s;
    return ERR_OK;
}

static err_t link_init(struct netif *n)
{
    n->name[0] = 'p';
    n->name[1] = 'e';
    n->mtu = 1500;
    n->flags = NETIF_FLAG_LINK_UP;
    n->output = captured;
    return ERR_OK;
}

/* --- lwIP's thread ------------------------------------------------------------------------------ */

static err_t up(struct tcpip_api_call_data *d)
{
    (void)d;
    const ip4_addr_t ip = { OUR_IP }, mask = { IP4N(255, 255, 255, 0) };
    netif_add(&s_if, &ip, &mask, IP4_ADDR_ANY4, NULL, link_init, ip4_input);
    netif_set_up(&s_if);
    return ERR_OK;
}

/* What came before is done, and an acknowledgement that waits for a timer leaves now. */
static err_t settled(struct tcpip_api_call_data *d)
{
    (void)d;
    tcp_fasttmr();
    return ERR_OK;
}

static void core(tcpip_api_call_fn fn)
{
    struct tcpip_api_call_data d;
    CHECK(tcpip_api_call(fn, &d) == ERR_OK);
}

/* --- one conversation ---------------------------------------------------------------------------- */

static bool             s_keep;
static netconn_callback s_lwip_cb;

static void event(struct netconn *c, enum netconn_evt e, u16_t len)
{
    s_lwip_cb(c, e, len);
    if (e == NETCONN_EVT_RCVPLUS && s_keep) duneos_window_data(c);
}

static int peer_connect(bool keep, uint16_t mss)
{
    memset(&s_p, 0, sizeof(s_p));
    s_p.mss = mss;
    s_p.seq = 1;
    s_keep = keep;
    s_told = 0;
    const int fd = lwip_socket(AF_INET, SOCK_STREAM, 0);
    struct netconn *c = lwip_socket_dbg_get_socket(fd)->conn;
    duneos_window_new(c);
    s_lwip_cb = c->callback;
    c->callback = event;
    const struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = lwip_htons(PORT), .sin_addr.s_addr = PEER_IP };
    CHECK_INT(lwip_connect(fd, (const struct sockaddr *)&a, sizeof(a)), 0);
    core(settled);
    return fd;
}

/* As much as asked, as far as the window goes. */
static uint16_t peer_data(uint16_t len)
{
    const uint32_t room = s_p.edge - s_p.seq;
    if (len > room) len = (uint16_t)room;
    if (!len) return 0;
    peer_send(TCP_PSH, PEER_ISS + s_p.seq, len);
    s_p.seq += len;
    core(settled);
    return len;
}

static void peer_fin(void)
{
    peer_send(TCP_FIN, PEER_ISS + s_p.seq++, 0);
    core(settled);
}

/* Where lwIP stands: a reset from anywhere else is ignored. */
static void peer_reset(void)
{
    core(settled);
    peer_send(TCP_RST, PEER_ISS + (s_p.n ? s_p.sent[s_p.n - 1].ack : 1), 0);
    core(settled);
}

static uint32_t s_read;                 /* the peer's number of the next byte read */

static int take(int fd, size_t len, int flags)
{
    static u8_t b[2 * TCP_WND];
    const int n = lwip_recv(fd, b, len, flags | MSG_DONTWAIT);
    bool same = true;
    for (int i = 0; i < n; i++) same &= b[i] == (u8_t)(PEER_ISS + s_read + (uint32_t)i);
    CHECK(same);
    if (n > 0 && !(flags & MSG_PEEK)) s_read += (uint32_t)n;
    core(settled);
    return n;
}

static uint32_t rnd(uint32_t *x, uint32_t n)
{
    *x = *x * 1103515245u + 12345u;
    return (*x >> 16) % n;
}

enum { CLOSE, SHUT_BOTH, SHUT_READ, ENDS };

/* The peer sends and the app reads, in an order and in sizes the seed gives. */
static void converse(uint32_t seed, bool keep, uint16_t mss, uint16_t read_max)
{
    uint32_t x = seed;
    const int fd = peer_connect(keep, mss);
    s_read = 1;
    for (int i = 0; i < 60; i++) {
        if (rnd(&x, 2)) peer_data((uint16_t)(1 + rnd(&x, mss)));
        else take(fd, 1 + rnd(&x, read_max), rnd(&x, 8) ? 0 : MSG_PEEK);
        if (!rnd(&x, 16)) while (peer_data(mss)) { }                 /* until the window is full */
    }
    const uint32_t unread = rnd(&x, 3), end = rnd(&x, ENDS);
    if (rnd(&x, 2)) peer_fin();
    if (unread != 0) while (take(fd, 1 + rnd(&x, read_max), 0) > 0) { }
    if (end == SHUT_BOTH) lwip_shutdown(fd, SHUT_RDWR);
    if (end == SHUT_READ) lwip_shutdown(fd, SHUT_RD);
    lwip_close(fd);
    peer_reset();
}

static bool same_segment(const seg_t *a, const seg_t *b)
{
    return a->flags == b->flags && a->len == b->len && a->wnd == b->wnd && a->seq == b->seq && a->ack == b->ack;
}

static void test_the_wire_is_the_same(uint16_t mss, uint16_t read_max, unsigned *told, unsigned *kept)
{
    static seg_t first[CAPTURE];
    *told = *kept = 0;
    for (uint32_t seed = 1; seed <= 150; seed++) {
        converse(seed, false, mss, read_max);
        *told += s_told;
        const unsigned n = s_p.n;
        memcpy(first, s_p.sent, n * sizeof(first[0]));
        converse(seed, true, mss, read_max);
        *kept += s_told;
        CHECK_INT(s_p.n, n);
        for (unsigned i = 0; i < n && i < s_p.n; i++) {
            if (same_segment(&first[i], &s_p.sent[i])) continue;
            fprintf(stderr, "seed %u segment %u: ack %u window %u, was %u %u\n", (unsigned)seed, i,
                    (unsigned)s_p.sent[i].ack, s_p.sent[i].wnd, (unsigned)first[i].ack, first[i].wnd);
            CHECK(false);
            break;
        }
    }
}

/* The peer stops at a full window and asks with one byte whether it has reopened, as a peer may
 * before it is told. Nothing is lost, and the pause ends with the announcement. */
static void test_a_probe_of_a_closed_window(void)
{
    const int fd = peer_connect(true, ETHERNET_MSS);
    s_read = 1;
    while (peer_data(TCP_MSS)) { }
    CHECK_INT(s_p.edge, s_p.seq);
    CHECK_INT(take(fd, TCP_MSS - 1, 0), TCP_MSS - 1);
    peer_send(TCP_PSH, PEER_ISS + s_p.seq, 1);
    core(settled);
    const uint32_t taken = s_p.sent[s_p.n - 1].ack - s_p.seq;
    CHECK(taken <= 1);
    s_p.seq += taken;
    while (take(fd, 200, 0) > 0) { }
    CHECK(s_p.edge - s_p.seq >= TCP_MSS);
    CHECK(peer_data(TCP_MSS) == TCP_MSS && take(fd, TCP_MSS, 0) == TCP_MSS);
    lwip_close(fd);
    core(settled);
    CHECK(s_p.sent[s_p.n - 1].flags & TCP_FIN);
    peer_reset();
}

/* A reader late by a full mailbox of segments, and then the peer closes: all of it is read, and the
 * end comes. */
static void test_the_end_behind_a_full_mailbox(void)
{
    const int fd = peer_connect(true, ETHERNET_MSS);
    s_read = 1;
    for (int i = 0; i < DEFAULT_TCP_RECVMBOX_SIZE; i++) CHECK_INT(peer_data(10), 10);
    peer_fin();
    CHECK_INT(take(fd, sizeof(u8_t[100]), 0), DEFAULT_TCP_RECVMBOX_SIZE * 10);
    CHECK_INT(take(fd, 1, 0), 0);
    lwip_close(fd);
    core(settled);
    CHECK(s_p.sent[s_p.n - 1].flags & TCP_FIN);
    peer_reset();
}

/* lwIP takes one reader of a socket at a time. */
typedef struct { int fd; unsigned got; pthread_mutex_t one; } reader_t;

static void *reader(void *arg)
{
    reader_t *r = arg;
    u8_t b[100];
    int n;
    do {
        pthread_mutex_lock(&r->one);
        n = lwip_recv(r->fd, b, sizeof(b), 0);
        if (n > 0) r->got += (unsigned)n;
        pthread_mutex_unlock(&r->one);
        sched_yield();
    } while (n > 0);
    return NULL;
}

/* Two tasks that take turns on one socket: every byte counted once, so the window never stays shut, and the close
 * is not a reset. */
static void test_two_readers(void)
{
    const int fd = peer_connect(true, ETHERNET_MSS);
    reader_t r = { .fd = fd, .one = PTHREAD_MUTEX_INITIALIZER };
    pthread_t t[2];
    for (int i = 0; i < 2; i++) pthread_create(&t[i], NULL, reader, &r);
    const uint32_t sent = 100 * TCP_MSS;
    for (int wait = 0; s_p.seq <= sent && wait < 5000; wait++) {
        const uint32_t left = sent - (s_p.seq - 1);
        if (!peer_data((uint16_t)LWIP_MIN(left, TCP_MSS))) osal_delay_ms(1);
    }
    CHECK_INT(s_p.seq - 1, sent);
    peer_fin();
    for (int i = 0; i < 2; i++) pthread_join(t[i], NULL);
    CHECK_INT(r.got, sent);
    CHECK(s_told < sent / 100 / 4);
    lwip_close(fd);
    core(settled);
    CHECK(s_p.sent[s_p.n - 1].flags & TCP_FIN);
    peer_reset();
}

int main(void)
{
    const bool followed = TCP_WND_UPDATE_THRESHOLD <= LWIP_MIN(TCP_WND / 2, TCP_MSS);
    unsigned told, kept;
    CHECK_INT(hal_lwip_start(), 0);
    core(up);
    test_the_wire_is_the_same(ETHERNET_MSS, 300, &told, &kept);
    fprintf(stderr, "window %u: reads of 1 to 300 bytes, %u messages, now %u\n", (unsigned)TCP_WND, told, kept);
    CHECK(followed ? kept < told / 2 : kept == told);
    test_the_wire_is_the_same(ETHERNET_MSS, 2 * TCP_WND, &told, &kept);
    test_the_wire_is_the_same(SMALL_MSS, 300, &told, &kept);
    CHECK(kept == told);
    test_the_end_behind_a_full_mailbox();
    if (followed) {
        test_a_probe_of_a_closed_window();
        test_two_readers();
    }
    return t_report("lwip_window");
}
