/*
 * After each read lwIP tells its own thread how many bytes were taken, a message and two task
 * switches, to reopen the receive window. The thread announces nothing to the peer until a whole
 * segment is free again (tcp_update_rcv_ann_wnd() and tcp_recved(), core/tcp.c), so with small reads
 * most of the messages change nothing. Here the bytes are counted, and the message sent with the
 * read that makes the announcement.
 *
 * What goes on the wire is the same as without this: lwIP is told the count before it looks at a
 * segment that comes in (it refuses a FIN or a probe for which it sees no room), and before a close
 * or a shutdown (it resets a connection that has bytes it believes unread).
 *
 * The link sends the calls that lwIP's socket layer makes here (--wrap).
 */

#include "duneos/lwip_window.h"

#include "lwip/api.h"
#include "lwip/priv/sockets_priv.h"
#include "lwip/priv/tcpip_priv.h"
#include "lwip/sockets.h"
#include "lwip/sys.h"
#include "lwip/tcp.h"

/* What must be free before lwIP announces it, for a peer that sends full segments. */
#define ANNOUNCED   LWIP_MIN(TCP_WND / 2, TCP_MSS)
/* With a window above four segments lwIP waits longer than that before it sends the announcement by
 * itself, but puts it in whatever it sends meanwhile: every read counts then. */
#define FOLLOWED    (TCP_WND_UPDATE_THRESHOLD <= ANNOUNCED)

typedef struct {
    u16_t taken : 15;       /* since the last announcement */
    u16_t keep  : 1;        /* the peer sends full segments: a read may stay untold */
    u16_t untold;
} count_t;
_Static_assert(ANNOUNCED < 1 << 15 && TCP_WND <= 0xffff, "a count holds what a window can");

static count_t s_count[MEMP_NUM_NETCONN];

err_t __real_netconn_tcp_recvd(struct netconn *conn, size_t len);
err_t __wrap_netconn_tcp_recvd(struct netconn *conn, size_t len);
err_t __real_netconn_shutdown(struct netconn *conn, u8_t shut_rx, u8_t shut_tx);
err_t __wrap_netconn_shutdown(struct netconn *conn, u8_t shut_rx, u8_t shut_tx);
err_t __real_netconn_prepare_delete(struct netconn *conn);
err_t __wrap_netconn_prepare_delete(struct netconn *conn);

static count_t *count_of(const struct netconn *conn)
{
    const int i = conn->callback_arg.socket - LWIP_SOCKET_OFFSET;
    return i >= 0 && i < MEMP_NUM_NETCONN ? &s_count[i] : NULL;
}

void duneos_window_new(struct netconn *conn)
{
    count_t *c = count_of(conn);
    if (c) *c = (count_t){ 0 };
}

void duneos_window_data(struct netconn *conn)
{
    count_t *c = count_of(conn);
    if (!FOLLOWED || !c || c->keep || NETCONNTYPE_GROUP(netconn_type(conn)) != NETCONN_TCP) return;
    const struct tcp_pcb *pcb = conn->pcb.tcp;
    if (!pcb || pcb->state == LISTEN || tcp_mss(pcb) < ANNOUNCED) return;
    SYS_ARCH_DECL_PROTECT(level);
    SYS_ARCH_PROTECT(level);
    c->keep = 1;
    SYS_ARCH_UNPROTECT(level);
}

/* On lwIP's thread. */
static void tell(count_t *c, struct tcp_pcb *pcb)
{
    SYS_ARCH_DECL_PROTECT(level);
    SYS_ARCH_PROTECT(level);
    const u16_t n = c->untold;
    c->untold = 0;
    SYS_ARCH_UNPROTECT(level);
    if (n && pcb) tcp_recved(pcb, n);
}

void duneos_window_segment(struct tcp_pcb *pcb)
{
    for (int i = 0; i < MEMP_NUM_NETCONN; i++) {
        if (!s_count[i].untold) continue;
        const struct lwip_sock *s = lwip_socket_dbg_get_socket(LWIP_SOCKET_OFFSET + i);
        if (s && s->conn && s->conn == pcb->callback_arg) tell(&s_count[i], pcb);
    }
}

typedef struct {
    struct tcpip_api_call_data call;
    struct netconn            *conn;
    count_t                   *count;
} tell_t;

static err_t on_thread(struct tcpip_api_call_data *call)
{
    const tell_t *t = (const tell_t *)call;
    tell(t->count, t->conn->pcb.tcp);
    return ERR_OK;
}

static err_t tell_thread(struct netconn *conn, count_t *c)
{
    tell_t t = { .conn = conn, .count = c };
    return tcpip_api_call(on_thread, &t.call);
}

err_t __wrap_netconn_tcp_recvd(struct netconn *conn, size_t len)
{
    count_t *c = count_of(conn);
    if (!c) return __real_netconn_tcp_recvd(conn, len);

    SYS_ARCH_DECL_PROTECT(level);
    SYS_ARCH_PROTECT(level);
    const size_t taken = c->taken + len;
    const bool wait = c->keep && taken < ANNOUNCED;
    c->taken = taken < ANNOUNCED ? taken : 0;
    c->untold += (u16_t)len;
    SYS_ARCH_UNPROTECT(level);
    return wait ? ERR_OK : tell_thread(conn, c);
}

static void settle(struct netconn *conn)
{
    count_t *c = conn ? count_of(conn) : NULL;
    if (c && c->untold) (void)tell_thread(conn, c);
}

err_t __wrap_netconn_shutdown(struct netconn *conn, u8_t shut_rx, u8_t shut_tx)
{
    if (shut_rx) settle(conn);
    return __real_netconn_shutdown(conn, shut_rx, shut_tx);
}

err_t __wrap_netconn_prepare_delete(struct netconn *conn)
{
    settle(conn);
    return __real_netconn_prepare_delete(conn);
}
