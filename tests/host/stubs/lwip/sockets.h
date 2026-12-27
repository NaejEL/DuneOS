#pragma once
/* The slice of lwIP's socket API that vfs_socket.c calls; test_vfs_socket.c
 * defines the functions. */
#include <poll.h>
#include <stdint.h>
#include <sys/socket.h>

#ifndef FIONREAD
#define FIONREAD 0x4004667fUL
#endif
#include <sys/types.h>

int     lwip_socket(int domain, int type, int protocol);
int     lwip_accept(int s, struct sockaddr *addr, socklen_t *addrlen);
int     lwip_bind(int s, const struct sockaddr *name, socklen_t namelen);
int     lwip_listen(int s, int backlog);
int     lwip_connect(int s, const struct sockaddr *name, socklen_t namelen);
ssize_t lwip_send(int s, const void *data, size_t size, int flags);
ssize_t lwip_recv(int s, void *mem, size_t len, int flags);
ssize_t lwip_sendto(int s, const void *data, size_t size, int flags,
                    const struct sockaddr *to, socklen_t tolen);
ssize_t lwip_recvfrom(int s, void *mem, size_t len, int flags,
                      struct sockaddr *from, socklen_t *fromlen);
int     lwip_setsockopt(int s, int level, int optname, const void *optval, socklen_t optlen);
int     lwip_getsockopt(int s, int level, int optname, void *optval, socklen_t *optlen);
int     lwip_shutdown(int s, int how);
int     lwip_close(int s);
ssize_t lwip_read(int s, void *mem, size_t len);
ssize_t lwip_write(int s, const void *data, size_t size);
int     lwip_fcntl(int s, int cmd, int val);
int     lwip_ioctl(int s, long cmd, void *argp);
int     lwip_poll(struct pollfd *fds, nfds_t nfds, int timeout);
int     lwip_getsockname(int s, struct sockaddr *name, socklen_t *namelen);
int     lwip_getpeername(int s, struct sockaddr *name, socklen_t *namelen);
ssize_t lwip_recvmsg(int s, struct msghdr *message, int flags);
ssize_t lwip_sendmsg(int s, const struct msghdr *message, int flags);
