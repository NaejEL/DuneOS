/*
 * What `socket` does on a build with no network layer (NET-FIX-01 AC11): the shipped
 * netdev_nosocket.c, the function symbols.c's non-WiFi branch calls.
 */
#include <errno.h>

#include "tassert.h"

int duneos_socket_absent(int domain, int type, int protocol);

static void test_socket_without_the_network_layer(void)
{
    errno = 0;
    CHECK_INT(duneos_socket_absent(2, 2, 0), -1);
    CHECK_INT(errno, EAFNOSUPPORT);

    errno = 0;
    CHECK_INT(duneos_socket_absent(2, 3, 1), -1);
    CHECK_INT(errno, EAFNOSUPPORT);
}

int main(void)
{
    test_socket_without_the_network_layer();
    return t_report("test_netdev_nosocket");
}
