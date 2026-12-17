#include "duneos/vfs_socket.h"

#include <errno.h>

#include "duneos/vfs_posix.h"

int duneos_sock_socket(int domain, int type, int protocol)
{
    int h = lwip_socket(domain, type, protocol);
    if (h < 0) return -1;
    return duneos_vfs_esp_adopt(h);
}

int duneos_sock_accept(int s, struct sockaddr *addr, socklen_t *addrlen)
{
    int h = duneos_vfs_esp_handle(s);
    if (h < 0) return -1;
    int nh = lwip_accept(h, addr, addrlen);
    if (nh < 0) return -1;
    return duneos_vfs_esp_adopt(nh);
}

int duneos_sock_bind(int s, const struct sockaddr *name, socklen_t namelen)
{
    int h = duneos_vfs_esp_handle(s);
    return h < 0 ? -1 : lwip_bind(h, name, namelen);
}

int duneos_sock_listen(int s, int backlog)
{
    int h = duneos_vfs_esp_handle(s);
    return h < 0 ? -1 : lwip_listen(h, backlog);
}

int duneos_sock_connect(int s, const struct sockaddr *name, socklen_t namelen)
{
    int h = duneos_vfs_esp_handle(s);
    return h < 0 ? -1 : lwip_connect(h, name, namelen);
}

ssize_t duneos_sock_send(int s, const void *data, size_t size, int flags)
{
    int h = duneos_vfs_esp_handle(s);
    return h < 0 ? -1 : lwip_send(h, data, size, flags);
}

ssize_t duneos_sock_recv(int s, void *mem, size_t len, int flags)
{
    int h = duneos_vfs_esp_handle(s);
    return h < 0 ? -1 : lwip_recv(h, mem, len, flags);
}

ssize_t duneos_sock_sendto(int s, const void *data, size_t size, int flags,
                           const struct sockaddr *to, socklen_t tolen)
{
    int h = duneos_vfs_esp_handle(s);
    return h < 0 ? -1 : lwip_sendto(h, data, size, flags, to, tolen);
}

ssize_t duneos_sock_recvfrom(int s, void *mem, size_t len, int flags,
                             struct sockaddr *from, socklen_t *fromlen)
{
    int h = duneos_vfs_esp_handle(s);
    return h < 0 ? -1 : lwip_recvfrom(h, mem, len, flags, from, fromlen);
}

int duneos_sock_setsockopt(int s, int level, int optname, const void *optval,
                           socklen_t optlen)
{
    int h = duneos_vfs_esp_handle(s);
    return h < 0 ? -1 : lwip_setsockopt(h, level, optname, optval, optlen);
}

int duneos_sock_getsockopt(int s, int level, int optname, void *optval,
                           socklen_t *optlen)
{
    int h = duneos_vfs_esp_handle(s);
    return h < 0 ? -1 : lwip_getsockopt(h, level, optname, optval, optlen);
}

int duneos_sock_shutdown(int s, int how)
{
    int h = duneos_vfs_esp_handle(s);
    return h < 0 ? -1 : lwip_shutdown(h, how);
}
