/*
 * apps/user/bala/bala_remote_addrs.c as shipped: the IPv4 addresses read out of a
 * getifaddrs list, which is what the remote turns into the URLs it shows.
 */
#include <string.h>

#include "duneos/socket.h"

#include "bala_remote_addrs.h"
#include "bala_remote.h"
#include "tassert.h"

static struct sockaddr_in v4(const char *dotted)
{
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    inet_pton(AF_INET, dotted, &a.sin_addr);
    return a;
}

static void test_ipv4_entries_in_list_order(void)
{
    struct sockaddr_in lo = v4("127.0.0.1"), wl = v4("192.168.1.23"), ap = v4("192.168.4.1");
    struct ifaddrs e[3];
    memset(e, 0, sizeof(e));
    e[0].ifa_addr = (struct sockaddr *)&lo;
    e[0].ifa_next = &e[1];
    e[1].ifa_addr = (struct sockaddr *)&wl;
    e[1].ifa_next = &e[2];
    e[2].ifa_addr = (struct sockaddr *)&ap;
    bala_net_addr_t out[4];
    CHECK_INT(bala_remote_addrs_collect(&e[0], out, 4), 3);
    CHECK(out[0].addr == 0x7F000001u);
    CHECK(out[1].addr == 0xC0A80117u);
    CHECK(out[2].addr == 0xC0A80401u);
}

static void test_skips_entries_without_an_ipv4_address(void)
{
    struct sockaddr_in wl = v4("10.0.0.7");
    struct sockaddr_in6 six;
    memset(&six, 0, sizeof(six));
    six.sin6_family = AF_INET6;
    struct ifaddrs e[3];
    memset(e, 0, sizeof(e));
    e[0].ifa_next = &e[1];
    e[1].ifa_addr = (struct sockaddr *)&six;
    e[1].ifa_next = &e[2];
    e[2].ifa_addr = (struct sockaddr *)&wl;
    bala_net_addr_t out[4];
    CHECK_INT(bala_remote_addrs_collect(&e[0], out, 4), 1);
    CHECK(out[0].addr == 0x0A000007u);
}

static void test_empty_list_and_the_cap(void)
{
    bala_net_addr_t out[2];
    CHECK_INT(bala_remote_addrs_collect(NULL, out, 2), 0);
    struct sockaddr_in a = v4("1.2.3.4"), b = v4("5.6.7.8"), c = v4("9.9.9.9");
    struct ifaddrs e[3];
    memset(e, 0, sizeof(e));
    e[0].ifa_addr = (struct sockaddr *)&a;
    e[0].ifa_next = &e[1];
    e[1].ifa_addr = (struct sockaddr *)&b;
    e[1].ifa_next = &e[2];
    e[2].ifa_addr = (struct sockaddr *)&c;
    CHECK_INT(bala_remote_addrs_collect(&e[0], out, 2), 2);
    CHECK(out[1].addr == 0x05060708u);
}

int main(void)
{
    test_ipv4_entries_in_list_order();
    test_skips_entries_without_an_ipv4_address();
    test_empty_list_and_the_cap();
    return t_report("test_bala_remote_addrs");
}
