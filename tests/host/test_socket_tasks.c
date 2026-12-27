/*
 * vfs_socket.c as shipped, on lwIP itself: several tasks on one socket. lwIP takes one reader at a
 * time and keeps what a read left beside the socket; the bridge gives the turn.
 */
#include "duneos/hal_lwip.h"
#include "duneos/netdev.h"
#include "duneos/net_stack.h"
#include "duneos/netmem.h"
#include "duneos/osal.h"
#include "duneos/supervisor.h"
#include "duneos/vfs_posix.h"
#include "duneos/vfs_socket.h"

#include "lwip/inet_chksum.h"
#include "lwip/ip.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/priv/tcpip_priv.h"
#include "lwip/tcpip.h"

#include "tassert.h"

#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

#include "lwip_peer.h"

/* --- what the rest of the kernel gives the bridge -------------------------------------------- */

static duneos_vfs_t g_v;
duneos_vfs_t *duneos_vfs_get(void)                { return &g_v; }
void duneos_supervisor_io_enter(void)             { }
void duneos_supervisor_io_leave(void)             { }
bool duneos_supervisor_signal_point(void)         { return false; }
bool duneos_supervisor_stop_pending(void)         { return false; }
bool duneos_supervisor_stop_overdue(void)         { return false; }
bool duneos_supervisor_check_app_writable_ptr(const void *p, size_t n) { (void)n; return p != NULL; }
bool duneos_supervisor_check_user_ptr(const void *p, size_t n)         { (void)n; return p != NULL; }
bool duneos_net_stack_up(void)                    { return true; }
bool netdev_ioctl_claims(int cmd)                 { (void)cmd; return false; }
int  netdev_ioctl(int cmd, void *arg)             { (void)cmd; (void)arg; return -1; }
int  netdev_task_reap(const void *task)           { (void)task; return 0; }
void netmem_socket_event(int delta)               { (void)delta; }

/* --- readers -------------------------------------------------------------------------------------- */

enum { READERS = 3, SENT = 100 * TCP_MSS, WRITERS = 2, BLOCK = 333, BLOCKS = 60, PATIENCE_MS = 20000 };

static atomic_uint s_got, s_out_of_order;

static int bridge_connect(void)
{
    peer_new(ETHERNET_MSS);
    const int fd = duneos_sock_socket(AF_INET, SOCK_STREAM, 0);
    const struct sockaddr_in a = peer_address();
    CHECK_INT(duneos_sock_connect(fd, (const struct sockaddr *)&a, sizeof(a)), 0);
    core(settled);
    return fd;
}

/* recv, read and recvfrom, with a look at what is queued between them. */
static void *reader(void *arg)
{
    const int fd = *(const int *)arg;
    u8_t b[100];
    for (unsigned k = 0;; k++) {
        struct sockaddr_in from;
        socklen_t len = sizeof(from);
        int n, queued;
        if (k % 4 == 0)      n = (int)duneos_sock_recv(fd, b, sizeof(b), 0);
        else if (k % 4 == 1) n = (int)duneos_vfs_read(&g_v, fd, b, sizeof(b));
        else if (k % 4 == 2) n = (int)duneos_sock_recvfrom(fd, b, sizeof(b), 0, (struct sockaddr *)&from, &len);
        else {
            duneos_vfs_ioctl(&g_v, fd, (int)FIONREAD, &queued);
            duneos_sock_recv(fd, b, 4, MSG_PEEK | MSG_DONTWAIT);
            continue;
        }
        if (n <= 0) return NULL;
        for (int i = 1; i < n; i++) s_out_of_order += b[i] != (u8_t)(b[0] + i);
        s_got += (unsigned)n;
    }
}

static void test_every_byte_goes_to_one_reader(void)
{
    s_got = s_out_of_order = 0;
    const int fd = bridge_connect();
    pthread_t t[READERS];
    for (int i = 0; i < READERS; i++) pthread_create(&t[i], NULL, reader, (void *)&fd);
    for (int wait = 0; s_p.seq <= SENT && wait < PATIENCE_MS; wait++) {
        const uint32_t left = SENT - (s_p.seq - 1);
        if (!peer_data((uint16_t)LWIP_MIN(left, TCP_MSS))) osal_delay_ms(1);
    }
    CHECK_INT(s_p.seq - 1, SENT);
    peer_fin();
    for (int i = 0; i < READERS; i++) pthread_join(t[i], NULL);
    CHECK_INT(s_got, SENT);
    CHECK_INT(s_out_of_order, 0);
    CHECK_INT(duneos_vfs_close(&g_v, fd), 0);
    peer_reset();
}

/* --- writers --------------------------------------------------------------------------------------- */

static void *writer(void *arg)
{
    static const u8_t b[BLOCK];
    for (int i = 0; i < BLOCKS; i++) CHECK_INT(duneos_sock_send(*(const int *)arg, b, BLOCK, 0), BLOCK);
    return NULL;
}

/* lwIP's thread takes each write whole: two tasks need no turn there. */
static void test_two_writers_lose_nothing(void)
{
    const int fd = bridge_connect();
    pthread_t t[WRITERS];
    for (int i = 0; i < WRITERS; i++) pthread_create(&t[i], NULL, writer, (void *)&fd);
    unsigned seen = 0;
    for (int wait = 0; s_p.taken <= WRITERS * BLOCKS * BLOCK && wait < PATIENCE_MS; wait++) {
        core(settled);
        const uint32_t before = s_p.taken;
        for (; seen < s_p.n; seen++)
            if (s_p.sent[seen].len && s_p.sent[seen].seq == s_p.taken) s_p.taken += s_p.sent[seen].len;
        if (s_p.taken != before) peer_send(0, PEER_ISS + s_p.seq, 0);
        else osal_delay_ms(1);
    }
    CHECK_INT(s_p.taken, 1 + WRITERS * BLOCKS * BLOCK);
    for (int i = 0; i < WRITERS; i++) pthread_join(t[i], NULL);
    CHECK_INT(duneos_vfs_close(&g_v, fd), 0);
}

int main(void)
{
    duneos_vfs_core_init(&g_v);
    CHECK_INT(duneos_vfs_waits_init(&g_v), 0);
    CHECK_INT(hal_lwip_start(), 0);
    core(up);
    for (int i = 0; i < 3; i++) test_every_byte_goes_to_one_reader();
    test_two_writers_lose_nothing();
    return t_report("socket_tasks");
}
