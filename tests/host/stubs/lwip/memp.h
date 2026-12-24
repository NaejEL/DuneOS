#pragma once
/* The NETDB pool vfs_socket.c builds a getaddrinfo result in; test_vfs_socket.c defines it. */
#include <netdb.h>
#include <sys/socket.h>
#include <stddef.h>
#define DNS_MAX_NAME_LENGTH 256
#define NETDB_ELEM_SIZE (sizeof(struct addrinfo) + sizeof(struct sockaddr_storage) + DNS_MAX_NAME_LENGTH + 1)
typedef enum { MEMP_NETDB } memp_t;
void *memp_malloc(memp_t type);
void  memp_free(memp_t type, void *mem);
