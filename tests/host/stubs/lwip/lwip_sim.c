/* The simulated TCP/IP thread — see lwip_sim.h. */

#include "lwip_sim.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/hal_lwip.h"

lwip_sim_t lwip_sim;
struct netif *netif_default;

/* Weak: a suite that needs its own pbuf chains or input path defines it. */
#define WEAK __attribute__((weak))

WEAK const ip4_addr_t lwip_fake_any = { 0 };

#define MAX_EXT 4
static netif_ext_callback_t *s_ext[MAX_EXT];
static int                   s_next;

static void seen(const void *p)
{
    if (!p) return;
    if (lwip_sim.nseen < LWIP_SIM_SEEN) lwip_sim.seen[lwip_sim.nseen++] = p;
}

static void fire(struct netif *n, netif_nsc_reason_t reason)
{
    for (int i = 0; i < s_next; i++)
        if (s_ext[i] && s_ext[i]->fn) s_ext[i]->fn(n, reason, NULL);
}

void lwip_sim_note(const void *p)
{
    seen(p);
}

void lwip_sim_reset(void)
{
    memset(&lwip_sim, 0, sizeof(lwip_sim));
    netif_default = NULL;
    memset(s_ext, 0, sizeof(s_ext));
    s_next = 0;
}

bool lwip_sim_saw_within(const void *lo, size_t len)
{
    const char *a = lo;
    for (int i = 0; i < lwip_sim.nseen; i++) {
        const char *p = lwip_sim.seen[i];
        if (p >= a && p < a + len) return true;
    }
    return false;
}

struct netif *lwip_sim_find(const char name[2])
{
    for (int i = 0; i < lwip_sim.nnifs; i++) {
        struct netif *n = lwip_sim.nifs[i];
        if (n->name[0] == name[0] && n->name[1] == name[1]) return n;
    }
    return NULL;
}

static bool s_added_in_request;

static void run_one(void (*fn)(void *), void *arg)
{
    s_added_in_request = false;
    fn(arg);
    if (s_added_in_request && lwip_sim.after_add) {
        s_added_in_request = false;
        lwip_sim.after_add(lwip_sim.nnifs ? lwip_sim.nifs[lwip_sim.nnifs - 1] : NULL);
    }
}

int lwip_sim_run_queued(void)
{
    int ran = 0;
    while (lwip_sim.nq > 0) {
        void (*fn)(void *) = lwip_sim.q[0].fn;
        void *arg          = lwip_sim.q[0].arg;
        memmove(&lwip_sim.q[0], &lwip_sim.q[1], (size_t)(lwip_sim.nq - 1) * sizeof(lwip_sim.q[0]));
        lwip_sim.nq--;
        run_one(fn, arg);
        ran++;
    }
    return ran;
}

struct netif *netif_find(const char *name)
{
    if (lwip_sim.loopif && strcmp(name, "lo0") == 0) return lwip_sim.loopif;
    return NULL;
}

err_t tcpip_callback(tcpip_callback_fn fn, void *ctx)
{
    if (lwip_sim.on_callback) lwip_sim.on_callback();
    seen(ctx);
    lwip_sim.callbacks++;
    if (lwip_sim.defer) {
        if (lwip_sim.nq >= LWIP_SIM_QUEUE) return ERR_MEM;
        lwip_sim.q[lwip_sim.nq].fn  = fn;
        lwip_sim.q[lwip_sim.nq].arg = ctx;
        lwip_sim.nq++;
        return ERR_OK;
    }
    run_one(fn, ctx);
    return ERR_OK;
}

err_t tcpip_api_call(tcpip_api_call_fn fn, struct tcpip_api_call_data *call)
{
    seen(call);
    lwip_sim.api_calls++;
    call->err = fn(call);
    return call->err;
}

WEAK char *ip4addr_ntoa_r(const ip4_addr_t *a, char *buf, int buflen)
{
    snprintf(buf, (size_t)buflen, "%u.%u.%u.%u", a->addr & 0xff, (a->addr >> 8) & 0xff,
             (a->addr >> 16) & 0xff, (a->addr >> 24) & 0xff);
    return buf;
}

WEAK struct pbuf *pbuf_alloc(int layer, u16_t length, int type)
{
    (void)layer; (void)type;
    lwip_sim.pbuf_allocs++;
    if (lwip_sim.on_pbuf_alloc) lwip_sim.on_pbuf_alloc();
    struct pbuf *p = calloc(1, sizeof *p);
    p->payload = calloc(1, length ? length : 1);
    p->len = p->tot_len = length;
    return p;
}

WEAK struct pbuf *pbuf_clone(int layer, int type, struct pbuf *p)
{
    struct pbuf *c = pbuf_alloc(layer, p->tot_len, type);
    size_t off = 0;
    for (struct pbuf *q = p; q; q = q->next) {
        memcpy((uint8_t *)c->payload + off, q->payload, q->len);
        off += q->len;
    }
    return c;
}

WEAK err_t pbuf_take(struct pbuf *p, const void *data, u16_t len)
{
    memcpy(p->payload, data, len);
    return ERR_OK;
}

WEAK err_t pbuf_take_at(struct pbuf *p, const void *data, u16_t len, u16_t offset)
{
    memcpy((uint8_t *)p->payload + offset, data, len);
    return ERR_OK;
}

WEAK void pbuf_free(struct pbuf *p)
{
    lwip_sim.pbuf_frees++;
    free(p->payload);
    free(p);
}

WEAK err_t etharp_output(struct netif *n, struct pbuf *p, const ip4_addr_t *ip)
{
    (void)n; (void)p; (void)ip;
    return ERR_OK;
}

WEAK err_t tcpip_input(struct pbuf *p, struct netif *inp)
{
    lwip_sim.input_nif = inp;
    lwip_sim.inputs++;
    pbuf_free(p);
    return ERR_OK;
}

void netif_add_ext_callback(netif_ext_callback_t *cb, netif_ext_callback_fn fn)
{
    cb->fn = fn;
    if (s_next < MAX_EXT) s_ext[s_next++] = cb;
}

void netif_remove_ext_callback(netif_ext_callback_t *cb)
{
    cb->fn = NULL;
    for (int i = 0; i < s_next; i++)
        if (s_ext[i] == cb) s_ext[i] = NULL;
}

struct netif *netif_add(struct netif *n, const ip4_addr_t *ip, const ip4_addr_t *mask,
                        const ip4_addr_t *gw, void *state, netif_init_fn init,
                        netif_input_fn input)
{
    seen(n);
    seen(state);
    n->state = state;
    n->input = input;
    if (init(n) != ERR_OK) return NULL;
    n->ip_addr.addr = ip->addr;
    n->netmask.addr = mask->addr;
    n->gw.addr      = gw->addr;
    lwip_sim.adds++;
    if (lwip_sim.nnifs < LWIP_SIM_NIFS) lwip_sim.nifs[lwip_sim.nnifs++] = n;
    s_added_in_request = true;
    if (lwip_sim.on_add) lwip_sim.on_add(n);
    fire(n, LWIP_NSC_NETIF_ADDED);
    return n;
}

void netif_remove(struct netif *n)
{
    seen(n);
    n->up = 0;
    lwip_sim.removes++;
    if (lwip_sim.on_remove) lwip_sim.on_remove(n);
    for (int i = 0; i < lwip_sim.nnifs; i++) {
        if (lwip_sim.nifs[i] != n) continue;
        memmove(&lwip_sim.nifs[i], &lwip_sim.nifs[i + 1],
                (size_t)(lwip_sim.nnifs - i - 1) * sizeof(lwip_sim.nifs[0]));
        lwip_sim.nnifs--;
        break;
    }
    if (lwip_sim.default_nif == n) lwip_sim.default_nif = NULL;
    if (netif_default == n) netif_default = NULL;
}

void netif_set_default(struct netif *n)
{
    seen(n);
    lwip_sim.default_nif = n;
    netif_default        = n;
    lwip_sim.default_calls++;
    if (lwip_sim.on_default) lwip_sim.on_default(n);
}

void netif_set_up(struct netif *n)
{
    seen(n);
    n->up = 1;
    fire(n, LWIP_NSC_STATUS_CHANGED);
}

void netif_set_link_up(struct netif *n)
{
    seen(n);
    n->link_up = 1;
    lwip_sim.link_ups++;
    fire(n, LWIP_NSC_LINK_CHANGED);
}

void netif_set_link_down(struct netif *n)
{
    seen(n);
    n->link_up = 0;
    lwip_sim.link_downs++;
    fire(n, LWIP_NSC_LINK_CHANGED);
}

void netif_set_addr(struct netif *n, const ip4_addr_t *ip, const ip4_addr_t *mask,
                    const ip4_addr_t *gw)
{
    seen(n);
    n->ip_addr.addr = ip->addr;
    n->netmask.addr = mask->addr;
    n->gw.addr      = gw->addr;
    fire(n, LWIP_NSC_IPV4_SETTINGS_CHANGED | LWIP_NSC_IPV4_ADDRESS_CHANGED);
}

void netif_set_gw(struct netif *n, const ip4_addr_t *gw)
{
    seen(n);
    n->gw.addr = gw->addr;
    fire(n, LWIP_NSC_IPV4_SETTINGS_CHANGED);
}

err_t dhcp_start(struct netif *n)
{
    seen(n);
    lwip_sim.dhcp_starts++;
    if (!n->dhcp) lwip_sim.dhcp_states++;
    n->dhcp = true;
    return ERR_OK;
}

void dhcp_cleanup(struct netif *n)
{
    seen(n);
    if (n->dhcp) lwip_sim.dhcp_states--;
    n->dhcp = false;
}

void dhcp_release_and_stop(struct netif *n)
{
    seen(n);
    lwip_sim.dhcp_stops++;
    if (n->ip_addr.addr) {
        n->ip_addr.addr = n->gw.addr = n->netmask.addr = 0;
        fire(n, LWIP_NSC_IPV4_SETTINGS_CHANGED | LWIP_NSC_IPV4_ADDRESS_CHANGED);
    }
}

void lwip_sim_bind(struct netif *n, uint32_t ip, uint32_t mask, uint32_t gw)
{
    n->ip_addr.addr = ip;
    n->netmask.addr = mask;
    n->gw.addr      = gw;
    fire(n, LWIP_NSC_IPV4_SETTINGS_CHANGED | LWIP_NSC_IPV4_ADDRESS_CHANGED);
}

void lwip_sim_fire(struct netif *n, netif_nsc_reason_t reason)
{
    fire(n, reason);
}

/* Weak seam defaults: a suite that watches the DHCP server defines its own. */
WEAK int hal_lwip_start(void) { return 0; }

WEAK int hal_lwip_dhcps_start(void *netif, uint32_t ip, uint32_t netmask, uint32_t first_ip,
                              uint32_t last_ip, unsigned flags)
{
    (void)netif; (void)ip; (void)netmask; (void)first_ip; (void)last_ip; (void)flags;
    return 0;
}

WEAK int hal_lwip_task_reap(const void *task)
{
    (void)task;
    return 0;
}

WEAK int hal_lwip_dhcps_stop(void *netif)
{
    (void)netif;
    return 0;
}

WEAK int hal_lwip_dhcps_lease(void *netif, const uint8_t mac[6], uint32_t *ip)
{
    (void)netif; (void)mac; (void)ip;
    return -2;
}
