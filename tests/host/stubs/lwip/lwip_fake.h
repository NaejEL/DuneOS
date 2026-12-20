#pragma once

/*
 * Host stand-in for the slice of lwIP wifi_netif.c uses. The behaviour behind
 * these declarations lives in test_wifi_netif.c, which is what drives the
 * interface the way the TCP/IP thread would.
 */

#include <stdint.h>
#include <stddef.h>

typedef uint16_t u16_t;
typedef int8_t   err_t;

#define ERR_OK   0
#define ERR_MEM  (-1)
#define ERR_IF   (-12)

#define LWIP_NETIF_HOSTNAME 1

typedef struct { uint32_t addr; } ip4_addr_t;
#define ip4_addr_isany_val(a) ((a).addr == 0)
#define IP4_ADDR_ANY4 ((const ip4_addr_t *)&lwip_fake_any)
extern const ip4_addr_t lwip_fake_any;
char *ip4addr_ntoa_r(const ip4_addr_t *addr, char *buf, int buflen);

enum { PBUF_RAW = 0 };
enum { PBUF_RAM = 0, PBUF_POOL = 1 };

struct pbuf {
    struct pbuf *next;
    void        *payload;
    u16_t        tot_len;
    u16_t        len;
};

struct pbuf *pbuf_alloc(int layer, u16_t length, int type);
struct pbuf *pbuf_clone(int layer, int type, struct pbuf *p);
err_t        pbuf_take(struct pbuf *p, const void *data, u16_t len);
void         pbuf_free(struct pbuf *p);

#define NETIF_FLAG_BROADCAST 0x02U
#define NETIF_FLAG_ETHARP    0x20U
#define NETIF_FLAG_ETHERNET  0x40U
#define NETIF_FLAG_IGMP      0x80U

struct netif {
    ip4_addr_t ip_addr, netmask, gw;
    err_t (*input)(struct pbuf *p, struct netif *inp);
    err_t (*output)(struct netif *, struct pbuf *, const ip4_addr_t *);
    err_t (*linkoutput)(struct netif *, struct pbuf *);
    const char *hostname;
    u16_t mtu;
    uint8_t hwaddr[6];
    uint8_t hwaddr_len;
    uint8_t flags;
    char name[2];
    int up, link_up;
};

#define netif_is_up(n)         ((n)->up)
#define netif_is_link_up(n)    ((n)->link_up)
#define netif_ip4_addr(n)      (&(n)->ip_addr)
#define netif_ip4_gw(n)        (&(n)->gw)
#define netif_ip4_netmask(n)   (&(n)->netmask)

typedef uint32_t netif_nsc_reason_t;
#define LWIP_NSC_LINK_CHANGED           0x0004
#define LWIP_NSC_STATUS_CHANGED         0x0008
#define LWIP_NSC_IPV4_ADDRESS_CHANGED   0x0010
#define LWIP_NSC_IPV4_SETTINGS_CHANGED  0x0080
#define LWIP_NSC_NETIF_ADDED            0x0001

typedef struct { int unused; } netif_ext_callback_args_t;
typedef void (*netif_ext_callback_fn)(struct netif *, netif_nsc_reason_t,
                                      const netif_ext_callback_args_t *);
typedef struct { netif_ext_callback_fn fn; } netif_ext_callback_t;
#define NETIF_DECLARE_EXT_CALLBACK(name) static netif_ext_callback_t name;

void netif_add_ext_callback(netif_ext_callback_t *cb, netif_ext_callback_fn fn);
void netif_remove_ext_callback(netif_ext_callback_t *cb);

typedef err_t (*netif_init_fn)(struct netif *);
typedef err_t (*netif_input_fn)(struct pbuf *, struct netif *);

err_t etharp_output(struct netif *, struct pbuf *, const ip4_addr_t *);
err_t tcpip_input(struct pbuf *p, struct netif *inp);

err_t netifapi_netif_add(struct netif *n, const ip4_addr_t *ip,
                         const ip4_addr_t *mask, const ip4_addr_t *gw,
                         void *state, netif_init_fn init, netif_input_fn input);
err_t netifapi_netif_set_default(struct netif *n);
err_t netifapi_netif_set_up(struct netif *n);
err_t netifapi_netif_set_link_up(struct netif *n);
err_t netifapi_netif_set_link_down(struct netif *n);
err_t netifapi_netif_remove(struct netif *n);
err_t netifapi_dhcp_start(struct netif *n);
err_t netifapi_dhcp_release_and_stop(struct netif *n);
