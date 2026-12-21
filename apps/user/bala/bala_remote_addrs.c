#include "bala_remote_addrs.h"

#include "duneos/socket.h"

int bala_remote_addrs_collect(const struct ifaddrs *list, bala_net_addr_t *out, int max)
{
    int n = 0;
    for (const struct ifaddrs *ifa = list; ifa && n < max; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        uint32_t be = ((const struct sockaddr_in *)ifa->ifa_addr)->sin_addr.s_addr;
        out[n].addr = ntohl(be);
        n++;
    }
    return n;
}
