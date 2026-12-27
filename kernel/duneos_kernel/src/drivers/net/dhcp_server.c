#include "dhcp_server.h"

#include "lwip/def.h"
#include "lwip/ip_addr.h"
#include "lwip/mem.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/prot/dhcp.h"
#include "lwip/prot/iana.h"
#include "lwip/sys.h"
#include "lwip/udp.h"

#include <string.h>

#define LEASES       CONFIG_DUNEOS_AP_STATIONS
#define MAC_LEN      6u
#define LEASE_SECONDS      7200u
#define OFFER_MS     30000u     /* an offer nobody took is free again */
#define DECLINED_MS  600000u    /* a station found the address in use */

typedef enum { FREE, OFFERED, LEASED, DECLINED } lease_state_t;

typedef struct {
    lease_state_t state;
    uint8_t       mac[MAC_LEN];
    uint32_t      ip;
    uint32_t      until;        /* sys_now() */
} lease_t;

struct dhcp_server {
    struct netif   *nif;
    struct udp_pcb *pcb;
    uint32_t        ip, netmask, first, last;
    bool            router;
    lease_t         lease[LEASES];
};

/* What a request says, read where it is. */
typedef struct {
    struct dhcp_msg *msg;       /* its fixed part only */
    uint8_t          type;
    uint32_t         wanted;    /* option 50 */
    uint32_t         server;    /* option 54 */
} request_t;

/* --- leases ------------------------------------------------------------------------------- */

static bool in_pool(const dhcp_server_t *s, uint32_t ip)
{
    const uint32_t h = lwip_ntohl(ip);
    return h >= lwip_ntohl(s->first) && h <= lwip_ntohl(s->last) && ip != s->ip;
}

static void expire(dhcp_server_t *s)
{
    const uint32_t now = sys_now();
    for (unsigned i = 0; i < LEASES; i++)
        if (s->lease[i].state != FREE && (int32_t)(now - s->lease[i].until) >= 0) s->lease[i].state = FREE;
}

static lease_t *by_ip(dhcp_server_t *s, uint32_t ip)
{
    for (unsigned i = 0; i < LEASES; i++)
        if (s->lease[i].state != FREE && s->lease[i].ip == ip) return &s->lease[i];
    return NULL;
}

static lease_t *by_mac(dhcp_server_t *s, const uint8_t *mac)
{
    for (unsigned i = 0; i < LEASES; i++)
        if ((s->lease[i].state == OFFERED || s->lease[i].state == LEASED) &&
            memcmp(s->lease[i].mac, mac, MAC_LEN) == 0) return &s->lease[i];
    return NULL;
}

/* The station's lease, or a new one: at the address it had last or asks for when that one is free. */
static lease_t *lease_for(dhcp_server_t *s, const uint8_t *mac, uint32_t wanted)
{
    lease_t *l = by_mac(s, mac);
    if (l) return l;
    for (unsigned i = 0; i < LEASES && !l; i++)
        if (s->lease[i].state == FREE) l = &s->lease[i];
    if (!l) return NULL;

    uint32_t ip = l->ip && memcmp(l->mac, mac, MAC_LEN) == 0 ? l->ip : wanted;
    if (!in_pool(s, ip) || by_ip(s, ip)) {
        ip = 0;
        for (uint32_t h = lwip_ntohl(s->first); h <= lwip_ntohl(s->last) && !ip; h++) {
            const uint32_t n = lwip_htonl(h);
            if (n != s->ip && !by_ip(s, n)) ip = n;
        }
        if (!ip) return NULL;
    }
    memcpy(l->mac, mac, MAC_LEN);
    l->ip = ip;
    return l;
}

static void hold(lease_t *l, lease_state_t state, uint32_t ms)
{
    l->state = state;
    l->until = sys_now() + ms;
}

/* --- messages ------------------------------------------------------------------------------- */

static bool request_read(struct pbuf *p, request_t *r)
{
    /* The fixed part is read in place: a station's request comes in one buffer of the link. */
    if (p->len < DHCP_OPTIONS_OFS) return false;
    *r = (request_t){ .msg = p->payload };
    if (r->msg->op != DHCP_BOOTREQUEST || r->msg->htype != LWIP_IANA_HWTYPE_ETHERNET || r->msg->hlen != MAC_LEN ||
        r->msg->cookie != PP_HTONL(DHCP_MAGIC_COOKIE)) return false;

    for (u16_t at = DHCP_OPTIONS_OFS; at < p->tot_len;) {
        const uint8_t code = pbuf_get_at(p, at++);
        if (code == DHCP_OPTION_END) break;
        if (code == DHCP_OPTION_PAD) continue;
        if (at >= p->tot_len) return false;
        const uint8_t len = pbuf_get_at(p, at++);
        if (at + len > p->tot_len) return false;
        if (code == DHCP_OPTION_MESSAGE_TYPE && len == sizeof(r->type))
            r->type = pbuf_get_at(p, at);
        else if (code == DHCP_OPTION_REQUESTED_IP && len == sizeof(r->wanted))
            (void)pbuf_copy_partial(p, &r->wanted, len, at);
        else if (code == DHCP_OPTION_SERVER_ID && len == sizeof(r->server))
            (void)pbuf_copy_partial(p, &r->server, len, at);
        at = (u16_t)(at + len);
    }
    return r->type != 0;
}

static uint8_t *option(uint8_t *o, uint8_t code, const void *value, uint8_t len)
{
    *o++ = code;
    *o++ = len;
    memcpy(o, value, len);
    return o + len;
}

/* ip: the address given, 0 for a refusal and for a station that has its own. */
static void answer(dhcp_server_t *s, const request_t *r, uint8_t type, uint32_t ip)
{
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, sizeof(struct dhcp_msg), PBUF_RAM);
    if (!p) return;
    struct dhcp_msg *m = p->payload;
    memset(m, 0, sizeof(*m));
    m->op     = DHCP_BOOTREPLY;
    m->htype  = r->msg->htype;
    m->hlen   = r->msg->hlen;
    m->xid    = r->msg->xid;
    m->flags  = r->msg->flags;
    m->ciaddr = r->msg->ciaddr;
    m->yiaddr.addr = ip;
    m->cookie = PP_HTONL(DHCP_MAGIC_COOKIE);
    memcpy(m->chaddr, r->msg->chaddr, sizeof(m->chaddr));

    uint8_t *o = option(m->options, DHCP_OPTION_MESSAGE_TYPE, &type, sizeof(type));
    o = option(o, DHCP_OPTION_SERVER_ID, &s->ip, sizeof(s->ip));
    if (type != DHCP_NAK) {
        const uint32_t seconds = PP_HTONL(LEASE_SECONDS), broadcast = (s->ip & s->netmask) | ~s->netmask;
        if (ip) o = option(o, DHCP_OPTION_LEASE_TIME, &seconds, sizeof(seconds));
        o = option(o, DHCP_OPTION_SUBNET_MASK, &s->netmask, sizeof(s->netmask));
        o = option(o, DHCP_OPTION_BROADCAST, &broadcast, sizeof(broadcast));
        if (s->router) o = option(o, DHCP_OPTION_ROUTER, &s->ip, sizeof(s->ip));
    }
    *o = DHCP_OPTION_END;

    /* A station without an address cannot be reached by one: it hears the broadcast. */
    ip_addr_t to = IPADDR4_INIT(IPADDR_BROADCAST);
    if (type != DHCP_NAK && m->ciaddr.addr) ip_addr_set_ip4_u32(&to, m->ciaddr.addr);
    (void)udp_sendto_if(s->pcb, p, &to, LWIP_IANA_PORT_DHCP_CLIENT, s->nif);
    pbuf_free(p);
}

static void on_request(dhcp_server_t *s, const request_t *r)
{
    const uint8_t *mac = r->msg->chaddr;
    lease_t *l = by_mac(s, mac);

    if (r->server && r->server != s->ip) {              /* it took another server's offer */
        if (l && l->state == OFFERED) l->state = FREE;
        return;
    }
    const uint32_t ip = r->wanted ? r->wanted : r->msg->ciaddr.addr;
    /* A station that comes back with an address this server has no record of, after a restart. */
    if (!l && in_pool(s, ip) && !by_ip(s, ip)) l = lease_for(s, mac, ip);
    if (!l || l->ip != ip) {
        answer(s, r, DHCP_NAK, 0);
        return;
    }
    hold(l, LEASED, LEASE_SECONDS * 1000u);
    answer(s, r, DHCP_ACK, l->ip);
}

static void on_message(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *from, u16_t port)
{
    (void)pcb;
    (void)from;
    (void)port;
    dhcp_server_t *s = arg;
    request_t r;
    if (request_read(p, &r) && ip_current_input_netif() == s->nif) {
        expire(s);
        lease_t *l;
        switch (r.type) {
        case DHCP_DISCOVER:
            l = lease_for(s, r.msg->chaddr, r.wanted);
            if (!l) break;
            if (l->state != LEASED) hold(l, OFFERED, OFFER_MS);
            answer(s, &r, DHCP_OFFER, l->ip);
            break;
        case DHCP_REQUEST:
            on_request(s, &r);
            break;
        case DHCP_DECLINE:
            l = by_mac(s, r.msg->chaddr);
            if (l && l->ip == r.wanted) hold(l, DECLINED, DECLINED_MS);
            break;
        case DHCP_RELEASE:
            l = by_mac(s, r.msg->chaddr);
            if (l) l->state = FREE;
            break;
        case DHCP_INFORM:
            answer(s, &r, DHCP_ACK, 0);
            break;
        }
    }
    pbuf_free(p);
}

/* --- the server ------------------------------------------------------------------------------- */

dhcp_server_t *dhcp_server_start(struct netif *nif, uint32_t ip, uint32_t netmask, uint32_t first, uint32_t last,
                                 bool router)
{
    dhcp_server_t *s = mem_calloc(1, sizeof(*s));
    struct udp_pcb *pcb = s ? udp_new() : NULL;
    if (!pcb) {
        mem_free(s);
        return NULL;
    }
    *s = (dhcp_server_t){ .nif = nif, .pcb = pcb, .ip = ip, .netmask = netmask, .first = first, .last = last,
                          .router = router };
    ip_set_option(pcb, SOF_BROADCAST);
    ip_set_option(pcb, SOF_REUSEADDR);              /* one server per interface, one port for all */
    udp_bind_netif(pcb, nif);
    if (udp_bind(pcb, IP_ANY_TYPE, LWIP_IANA_PORT_DHCP_SERVER) != ERR_OK) {
        dhcp_server_stop(s);
        return NULL;
    }
    udp_recv(pcb, on_message, s);
    return s;
}

void dhcp_server_stop(dhcp_server_t *s)
{
    if (!s) return;
    udp_remove(s->pcb);
    mem_free(s);
}

bool dhcp_server_lease(const dhcp_server_t *s, const uint8_t mac[6], uint32_t *ip)
{
    for (unsigned i = 0; i < LEASES; i++) {
        const lease_t *l = &s->lease[i];
        if (l->state != LEASED || (int32_t)(sys_now() - l->until) >= 0 || memcmp(l->mac, mac, MAC_LEN) != 0) continue;
        *ip = l->ip;
        return true;
    }
    return false;
}
