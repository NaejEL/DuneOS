#pragma once

#include <stdbool.h>

#include "lwip/netdb.h"
#include "lwip/sockets.h"

#include "duneos/vfs_backend.h"
#include "duneos/net_stack.h"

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
/* accept() that calls `adopted(fd)` for the new fd inside the same kernel section as the
 * accept itself, so a stop cannot fall between them. The wait for a connection is outside
 * every section. */
int duneos_sock_accept_adopt(int s, struct sockaddr *addr, socklen_t *addrlen,
                             void (*adopted)(int fd));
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

/* POSIX-06. getsockname, getpeername, sendmsg and recvmsg tell a closed fd
 * (EBADF) from an open fd that is not a socket (ENOTSOCK). */
int     duneos_sock_getsockname(int s, struct sockaddr *addr, socklen_t *addrlen);
int     duneos_sock_getpeername(int s, struct sockaddr *addr, socklen_t *addrlen);
ssize_t duneos_sock_sendmsg(int s, const struct msghdr *msg, int flags);
ssize_t duneos_sock_recvmsg(int s, struct msghdr *msg, int flags);

/* getaddrinfo and freeaddrinfo, with the lists remembered per task. A lookup
 * before the stack is up returns EAI_FAIL, a full table EAI_MEMORY. A pointer
 * freeaddrinfo does not know is ignored. */
int  duneos_sock_getaddrinfo(const char *node, const char *service,
                             const struct addrinfo *hints, struct addrinfo **res);
void duneos_sock_freeaddrinfo(struct addrinfo *ai);

/*
 * Blocking calls (recv, recvfrom, recvmsg, send, sendto, sendmsg, accept, connect,
 * and read/write on a socket) are stop and signal safe points: they wait in slices
 * of DUNEOS_STOP_SLICE_MS and never inside lwIP, see vfs_socket.c.
 */
