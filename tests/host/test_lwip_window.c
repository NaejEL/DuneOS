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

#include "lwip_peer.h"

/* The Makefile sends lwip_window.c's messages to lwIP's thread here. */
err_t counted_call(tcpip_api_call_fn fn, struct tcpip_api_call_data *call);
static atomic_uint s_told;
err_t counted_call(tcpip_api_call_fn fn, struct tcpip_api_call_data *call)
{
    s_told++;
    return tcpip_api_call(fn, call);
}

/* --- one conversation ---------------------------------------------------------------------------- */

static bool s_keep;

static int peer_connect(bool keep, uint16_t mss)
{
    peer_new(mss);
    s_keep = keep;
    s_told = 0;
    const int fd = lwip_socket(AF_INET, SOCK_STREAM, 0);
    struct netconn *c = lwip_socket_dbg_get_socket(fd)->conn;
    duneos_window_new(c);
    const struct sockaddr_in a = peer_address();
    CHECK_INT(lwip_connect(fd, (const struct sockaddr *)&a, sizeof(a)), 0);
    core(settled);
    return fd;
}

static uint32_t s_read;                 /* the peer's number of the next byte read */

static int take(int fd, size_t len, int flags)
{
    static u8_t b[2 * TCP_WND];
    if (!s_keep) duneos_window_new(lwip_socket_dbg_get_socket(fd)->conn);      /* told of every read */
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
    CHECK(s_told < sent / 100 / 2);
    lwip_close(fd);
    core(settled);
    CHECK(s_p.sent[s_p.n - 1].flags & TCP_FIN);
    peer_reset();
}

int main(void)
{
    /* The peer's segment size, and how many of ten messages may be left with small reads. */
    static const struct { uint16_t mss; unsigned left; } peers[] = {
        { ETHERNET_MSS, 4 }, { TCP_MSS, 4 }, { 1400, 4 }, { 1000, 6 }, { SMALL_MSS, 8 },
    };
    unsigned told, kept;
    CHECK_INT(hal_lwip_start(), 0);
    core(up);
    for (size_t i = 0; i < sizeof(peers) / sizeof(peers[0]); i++) {
        test_the_wire_is_the_same(peers[i].mss, 300, &told, &kept);
        fprintf(stderr, "window %u, segments of %u: %u messages, now %u\n", (unsigned)TCP_WND, peers[i].mss, told, kept);
        CHECK(kept * 10 < told * peers[i].left);
    }
    test_the_wire_is_the_same(ETHERNET_MSS, 2 * TCP_WND, &told, &kept);
    test_the_end_behind_a_full_mailbox();
    test_a_probe_of_a_closed_window();
    /* This peer does not send again what lwIP drops behind a full mailbox. */
    if (TCP_WND / TCP_MSS < DEFAULT_TCP_RECVMBOX_SIZE) test_two_readers();
    return t_report("lwip_window");
}
