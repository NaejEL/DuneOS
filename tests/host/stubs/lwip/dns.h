#pragma once
/* The resolver calls vfs_socket.c makes; test_vfs_socket.c defines them. */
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

typedef ip4_addr_t ip_addr_t;
typedef uint8_t    u8_t;

typedef void (*dns_found_callback)(const char *name, const ip_addr_t *ipaddr, void *callback_arg);

err_t dns_gethostbyname_addrtype(const char *hostname, ip_addr_t *addr,
                                 dns_found_callback found, void *callback_arg,
                                 u8_t dns_addrtype);
char *ipaddr_ntoa_r(const ip_addr_t *addr, char *buf, int buflen);
