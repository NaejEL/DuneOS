#pragma once

/*
 * A TCP peer played by a test, on an interface of its own of the real lwIP (third_party/lwip): it
 * answers the connection, sends what it is asked to as far as the window goes, and keeps every
 * segment lwIP sends.
 */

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

/* --- the peer --------------------------------------------------------------------------------- */

typedef struct { uint8_t flags; uint16_t len, wnd; uint32_t seq, ack; } seg_t;
enum { CAPTURE = 4096 };
static struct {
    seg_t    sent[CAPTURE];             /* by lwIP */
    unsigned n;
    uint32_t iss, seq, edge;            /* lwIP's first number; the peer's next; how far it may send */
    uint32_t taken;                     /* lwIP's bytes the peer acknowledges */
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
    t->ackno = lwip_htonl(s_p.iss + s_p.taken);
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

/* --- the peer's side of a conversation --------------------------------------------------------- */

static void peer_new(uint16_t mss)
{
    memset(&s_p, 0, sizeof(s_p));
    s_p.mss = mss;
    s_p.seq = 1;
    s_p.taken = 1;
}

static struct sockaddr_in peer_address(void)
{
    return (struct sockaddr_in){ .sin_family = AF_INET, .sin_port = lwip_htons(PORT), .sin_addr.s_addr = PEER_IP };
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
