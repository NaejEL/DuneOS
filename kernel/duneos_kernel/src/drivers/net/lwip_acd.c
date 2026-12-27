/*
 * Is the address a DHCP server offers free? lwIP's functions (lwip/acd.h) in place of its
 * core/ipv4/acd.c: two ARP probes half a second apart, one second in all, where RFC 5227's full
 * detection takes five to nine before the interface has an address. Once the address is in use
 * nothing defends it: a server that gives one address twice is not a case a client can repair.
 */

#include "lwip/acd.h"
#include "lwip/etharp.h"
#include "lwip/prot/etharp.h"
#include "lwip_port.h"

#include <string.h>

#define PROBES       2u
#define PROBE_TICKS  (500u / ACD_TMR_INTERVAL)

static void probe(struct netif *netif, struct acd *acd)
{
    (void)etharp_acd_probe(netif, &acd->ipaddr);
    acd->sent_num++;
    acd->ttw = PROBE_TICKS;
}

err_t acd_add(struct netif *netif, struct acd *acd, acd_conflict_callback_t conflict)
{
    acd->acd_conflict_callback = conflict;
    acd->state = ACD_STATE_OFF;
    acd->next  = NULL;
    netif->acd_list = acd;
    return ERR_OK;
}

void acd_remove(struct netif *netif, struct acd *acd)
{
    acd->state = ACD_STATE_OFF;
    if (netif->acd_list == acd) netif->acd_list = NULL;
}

err_t acd_start(struct netif *netif, struct acd *acd, ip4_addr_t ipaddr)
{
    acd->ipaddr   = ipaddr;
    acd->sent_num = 0;
    acd->state    = ACD_STATE_PROBING;
    probe(netif, acd);
    return ERR_OK;
}

err_t acd_stop(struct acd *acd)
{
    acd->state = ACD_STATE_OFF;
    return ERR_OK;
}

void acd_network_changed_link_down(struct netif *netif)
{
    if (netif->acd_list) netif->acd_list->state = ACD_STATE_OFF;
}

void acd_netif_ip_addr_changed(struct netif *netif, const ip_addr_t *old_addr, const ip_addr_t *new_addr)
{
    LWIP_UNUSED_ARG(old_addr);
    LWIP_UNUSED_ARG(new_addr);
    acd_network_changed_link_down(netif);
}

/* Any ARP packet that says "this address is mine", from a station that is not us. */
void acd_arp_reply(struct netif *netif, struct etharp_hdr *hdr)
{
    struct acd *acd = netif->acd_list;
    if (!acd || acd->state != ACD_STATE_PROBING) return;
    ip4_addr_t sender;
    IPADDR_WORDALIGNED_COPY_TO_IP4_ADDR_T(&sender, &hdr->sipaddr);
    if (!ip4_addr_eq(&sender, &acd->ipaddr) || memcmp(&hdr->shwaddr, netif->hwaddr, ETH_HWADDR_LEN) == 0) return;
    acd->state = ACD_STATE_OFF;
    acd->acd_conflict_callback(netif, ACD_DECLINE);
    acd->acd_conflict_callback(netif, ACD_RESTART_CLIENT);
}

void acd_tmr(void)
{
    struct netif *netif;
    NETIF_FOREACH(netif) {
        struct acd *acd = netif->acd_list;
        if (!acd || acd->state != ACD_STATE_PROBING || (acd->ttw > 0 && --acd->ttw > 0)) continue;
        if (acd->sent_num < PROBES) {
            probe(netif, acd);
        } else {
            acd->state = ACD_STATE_OFF;
            acd->acd_conflict_callback(netif, ACD_IP_OK);
        }
    }
}

bool lwip_acd_busy(void)
{
    const struct netif *netif;
    NETIF_FOREACH(netif)
        if (netif->acd_list && netif->acd_list->state == ACD_STATE_PROBING) return true;
    return false;
}
