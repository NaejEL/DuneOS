#include <ifaddrs.h>
#include <net/if.h>
#include <string.h>

#include "../harness/psx.h"

PSX_CASE(sock_ifaces, "getifaddrs,freeifaddrs,if_nametoindex,if_indextoname")
{
    psx_net_up();
    struct ifaddrs *list = NULL;
    PSX_CHECK(getifaddrs(&list) == 0 && list != NULL);
    for (struct ifaddrs *i = list; i; i = i->ifa_next) {
        PSX_CHECK(i->ifa_name != NULL && i->ifa_name[0] != '\0');
        unsigned idx = if_nametoindex(i->ifa_name);
        PSX_CHECK(idx != 0);
        char back[IF_NAMESIZE];
        PSX_CHECK(if_indextoname(idx, back) == back && strcmp(back, i->ifa_name) == 0);
    }
    freeifaddrs(list);
    PSX_CHECK(if_nametoindex("no-such-if0") == 0);
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_sock_ifaces,
};

PSX_MAIN("posixts_ifaces", s_cases)
