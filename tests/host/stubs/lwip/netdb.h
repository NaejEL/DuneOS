#pragma once
/* The two lwIP resolver calls vfs_socket.c makes; test_vfs_socket.c defines them. */
#include <netdb.h>

int  lwip_getaddrinfo(const char *nodename, const char *servname,
                      const struct addrinfo *hints, struct addrinfo **res);
void lwip_freeaddrinfo(struct addrinfo *ai);
