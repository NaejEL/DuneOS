#pragma once

#include "lwip/sockets.h"

#include "duneos/vfs_backend.h"

/*
 * BSD socket calls over native fds (ADR 062, stage S3). socket() and accept()
 * return fds of the native table; the backend handle behind one is the lwIP
 * socket, which never reaches an app and is not registered with esp_vfs. Every
 * call below translates the fd back before it reaches lwIP, and every other fd
 * call (read, write, close, fcntl, ioctl, fstat, select, poll) reaches the same
 * handle through `duneos_vfs_socket_backend`.
 *
 * This file and vfs_socket.c are the only code under kernel/ that calls lwip_*
 * for a socket (NET-LWIP-01 P2).
 *
 * Same contract as the lwip_* functions they stand in for: -1 and errno on
 * failure (EBADF for an fd that is not open or not a socket, EMFILE when the
 * table of 64 fds is full).
 */
extern const duneos_vfs_backend_t duneos_vfs_socket_backend;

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
