/*
 * POSIX-06: gai_strerror() and inet_ntoa(), compiled from the SHIPPED
 * libdune/src/libdune_net.c. The Makefile renames them (dune_*) so the host
 * libc's own copies are not what runs; inet_ntop is the exported one, faked here.
 */

#include <duneos/socket.h>

#include "tassert.h"

static const char *g_ntop_src_family;
static int         ntop_calls;

const char *fake_inet_ntop(int af, const void *src, char *dst, socklen_t size)
{
    ntop_calls++;
    g_ntop_src_family = af == AF_INET ? "inet" : "other";
    if (af != AF_INET || size < INET_ADDRSTRLEN) return NULL;
    const uint8_t *b = src;
    snprintf(dst, size, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    return dst;
}

static void test_gai_strerror_names_every_code_lwip_returns(void)
{
    const int codes[] = { EAI_NONAME, EAI_SERVICE, EAI_FAIL, EAI_MEMORY, EAI_FAMILY };
    const char *seen[sizeof(codes) / sizeof(codes[0])];
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
        seen[i] = gai_strerror(codes[i]);
        CHECK(seen[i] != NULL && seen[i][0] != '\0');
        for (size_t j = 0; j < i; j++) CHECK(strcmp(seen[i], seen[j]) != 0);
        CHECK(strstr(seen[i], "Unknown") == NULL);
    }
    CHECK_STR(gai_strerror(0), "Success");

    const char *generic = gai_strerror(12345);
    CHECK(generic != NULL && generic[0] != '\0');
    CHECK_STR(gai_strerror(-1), generic);
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++)
        CHECK(strcmp(generic, seen[i]) != 0);
}

static void test_inet_ntoa_formats_a_network_order_address(void)
{
    struct in_addr in = { .s_addr = 0x0100007f };   /* 127.0.0.1 in network order */
    CHECK_STR(inet_ntoa(in), "127.0.0.1");
    CHECK_STR(g_ntop_src_family, "inet");

    struct in_addr other = { .s_addr = 0x0801a8c0 }; /* 192.168.1.8 */
    char *first = inet_ntoa(in);
    char *second = inet_ntoa(other);
    CHECK_STR(second, "192.168.1.8");
    CHECK(first == second);                          /* one buffer, as POSIX allows */
    CHECK_INT(ntop_calls, 3);
}

int main(void)
{
    test_gai_strerror_names_every_code_lwip_returns();
    test_inet_ntoa_formats_a_network_order_address();
    return t_report("test_libdune_net");
}
