/* What lwIP asks of DuneOS: random numbers, and the hooks of duneos/lwip_hooks.h. */

#include "duneos/lwip_hooks.h"

#include "duneos/hal_random.h"
#include "duneos/hal_time.h"
#include "duneos/sha256.h"

#include "lwip/prot/dhcp.h"
#include "lwip/prot/iana.h"

#include <stdbool.h>
#include <string.h>

#define SECRET_LEN    16u
#define ISN_TICK_US   4u        /* RFC 6528, 3: a clock of 4 us added to the keyed hash */

u32_t duneos_lwip_random(void)
{
    u32_t r;
    duneos_hal_random_fill(&r, sizeof(r));
    return r;
}

void duneos_lwip_dhcp_options(const struct netif *netif, u8_t state, struct dhcp_msg *msg, u16_t *len)
{
    const size_t id = 1u + netif->hwaddr_len;
    if (state == DHCP_STATE_INFORMING || *len + 2u + id > DHCP_OPTIONS_LEN) return;
    u8_t *o = msg->options + *len;
    *o++ = DHCP_OPTION_CLIENT_ID;
    *o++ = (u8_t)id;
    *o++ = LWIP_IANA_HWTYPE_ETHERNET;
    memcpy(o, netif->hwaddr, netif->hwaddr_len);
    *len = (u16_t)(*len + 2u + id);
}

u32_t duneos_lwip_tcp_isn(const ip_addr_t *local_ip, u16_t local_port, const ip_addr_t *remote_ip, u16_t remote_port)
{
    static uint8_t s_secret[SECRET_LEN];
    static bool    s_seeded;
    if (!s_seeded) {
        duneos_hal_random_fill(s_secret, sizeof(s_secret));
        s_seeded = true;
    }
    sha256_ctx_t c;
    uint8_t digest[SHA256_DIGEST_LEN];
    sha256_init(&c);
    sha256_update(&c, s_secret, sizeof(s_secret));
    sha256_update(&c, local_ip, sizeof(*local_ip));
    sha256_update(&c, &local_port, sizeof(local_port));
    sha256_update(&c, remote_ip, sizeof(*remote_ip));
    sha256_update(&c, &remote_port, sizeof(remote_port));
    sha256_final(&c, digest);
    u32_t hash;
    memcpy(&hash, digest, sizeof(hash));
    return hash + (u32_t)(duneos_hal_monotonic_us() / ISN_TICK_US);
}
