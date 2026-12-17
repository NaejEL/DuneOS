#pragma once

#include "lwip/sockets.h"

/*
 * BSD socket calls over native fds (ADR 062, stage S1). lwIP hands out fds from
 * the esp_vfs table; those are passthrough handles and stay private. An app holds
 * the native fd that socket() and accept() return here, and every call below
 * translates it back before it reaches lwIP.
 *
 * Same contract as the lwip_* functions they stand in for: -1 and errno on
 * failure (EBADF for an fd that is not open or not a socket).
 */
int duneos_sock_socket(int domain, int type, int protocol);
int duneos_sock_accept(int s, struct sockaddr *addr, socklen_t *addrlen);
int duneos_sock_bind(int s, const struct sockaddr *name, socklen_t namelen);
int duneos_sock_listen(int s, int backlog);
int duneos_sock_connect(int s, const struct sockaddr *name, socklen_t namelen);
ssize_t duneos_sock_send(int s, const void *data, size_t size, int flags);
ssize_t duneos_sock_recv(int s, void *mem, size_t len, int flags);
ssize_t duneos_sock_sendto(int s, const void *data, size_t size, int flags,
                           const struct sockaddr *to, socklen_t tolen);
ssize_t duneos_sock_recvfrom(int s, void *mem, size_t len, int flags,
                             struct sockaddr *from, socklen_t *fromlen);
int duneos_sock_setsockopt(int s, int level, int optname, const void *optval,
                           socklen_t optlen);
int duneos_sock_getsockopt(int s, int level, int optname, void *optval,
                           socklen_t *optlen);
int duneos_sock_shutdown(int s, int how);
