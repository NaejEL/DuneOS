#pragma once
/* The resolver calls vfs_socket.c makes; test_vfs_socket.c defines them. */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <string.h>
#include "lwip_fake.h"

#define LWIP_IPV4 1
#define LWIP_IPV6 1

#ifndef ERR_INPROGRESS
#define ERR_INPROGRESS (-5)
#endif
#ifndef ERR_VAL
#define ERR_VAL (-6)
#endif

#define LWIP_DNS_ADDRTYPE_IPV4         0
#define LWIP_DNS_ADDRTYPE_IPV6         1
#define LWIP_DNS_ADDRTYPE_IPV4_IPV6    2
#define LWIP_DNS_ADDRTYPE_IPV6_IPV4    3
#define LWIP_DNS_ADDRTYPE_DEFAULT      LWIP_DNS_ADDRTYPE_IPV4

typedef uint8_t    u8_t;
typedef uint16_t   u16_t;

/* A model of lwIP's address union, with the helpers vfs_socket.c builds a result from. */
#ifndef DNS_MAX_HOST_IP
#define DNS_MAX_HOST_IP 3
#endif
#define IPADDR_TYPE_V4 0
#define IPADDR_TYPE_V6 6
typedef struct { uint32_t addr[4]; uint8_t zone; } ip6_addr_t;
typedef struct { union { ip6_addr_t ip6; ip4_addr_t ip4; } u_addr; uint8_t type; } ip_addr_t;
#define IP_IS_V6_VAL(x)         ((x).type == IPADDR_TYPE_V6)
#define IP_SET_TYPE_VAL(x, t)   ((x).type = (t))
#define ip_2_ip4(p)             (&((p)->u_addr.ip4))
#define ip_2_ip6(p)             (&((p)->u_addr.ip6))
#define ip6_addr_zone(p)        ((p)->zone)
#define ip_addr_cmp(a, b)       (memcmp((a), (b), sizeof(ip_addr_t)) == 0)
#define PP_HTONS(x)             htons(x)
#define inet_addr_from_ip4addr(dst, src)  ((dst)->s_addr = (src)->addr)
#define inet6_addr_from_ip6addr(dst, src) memcpy((dst)->s6_addr, (src)->addr, 16)
static inline void ip4_2_ipv4_mapped_ipv6(ip6_addr_t *ip6, const ip4_addr_t *ip4)
{
    ip6->addr[3] = ip4->addr;      /* first: the two share storage, as in lwIP's union */
    ip6->addr[2] = htonl(0x0000FFFF);
    ip6->addr[1] = 0;
    ip6->addr[0] = 0;
}
#define GAI_SET_LEN(sa, n)      ((void)(n))

typedef void (*dns_found_callback)(const char *name, const ip_addr_t *ipaddr, void *callback_arg);

err_t dns_gethostbyname_addrtype(const char *hostname, ip_addr_t *addr,
                                 dns_found_callback found, void *callback_arg,
                                 u8_t dns_addrtype);
char *ipaddr_ntoa_r(const ip_addr_t *addr, char *buf, int buflen);
