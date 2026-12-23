#pragma once
/*
 * DuneOS BSD socket API — type definitions, constants, and function declarations.
 *
 * Apps compiled outside ESP-IDF do not have sys/socket.h or lwIP headers.
 * Include this header in place of any system socket headers.
 *
 * Layout matches ESP-IDF v6.0.1 lwIP (Xtensa little-endian, LWIP_SOCKET_HAVE_SA_LEN=1):
 *   sa_family_t is u8_t and every sockaddr begins with a u8_t length byte
 *   (sin_len / sa_len / s2_len).  This puts sa_family at BYTE OFFSET 1.  Getting
 *   this wrong makes bind()/connect() fail lwIP's IS_SOCK_ADDR_TYPE_VALID check
 *   and return ERR_ARG → errno 5 (EIO), because lwIP reads the family one byte
 *   past where a length-less struct would put it.
 *
 * Requires CONFIG_DUNEOS_NET=y (a WiFi or an Ethernet driver is compiled in) —
 * the kernel exports socket symbols only then.  App manifest must include
 * DUNEOS_PERM_NET (1u << 4).
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>    /* memset — needed by FD_ZERO */
#include <sys/time.h>  /* struct timeval — needed by select() */
#include <sys/types.h> /* ssize_t */

/* ------------------------------------------------------------------ */
/* Address families                                                    */
/* ------------------------------------------------------------------ */
#define AF_UNSPEC   0
#define AF_INET     2
#define AF_INET6    10

/* ------------------------------------------------------------------ */
/* Socket types                                                        */
/* ------------------------------------------------------------------ */
#define SOCK_STREAM   1
#define SOCK_DGRAM    2
#define SOCK_RAW      3

/* ------------------------------------------------------------------ */
/* Protocol numbers                                                    */
/* ------------------------------------------------------------------ */
#define IPPROTO_IP    0
#define IPPROTO_ICMP  1
#define IPPROTO_TCP   6
#define IPPROTO_UDP   17
#define IPPROTO_RAW   255

/* ------------------------------------------------------------------ */
/* Option levels                                                       */
/* ------------------------------------------------------------------ */
#define SOL_SOCKET    0xfff

/* ------------------------------------------------------------------ */
/* SOL_SOCKET options                                                  */
/* ------------------------------------------------------------------ */
#define SO_REUSEADDR  0x0004
#define SO_KEEPALIVE  0x0008
#define SO_BROADCAST  0x0020
#define SO_SNDBUF     0x1001
#define SO_RCVBUF     0x1002
#define SO_SNDTIMEO   0x1005
#define SO_RCVTIMEO   0x1006
#define SO_ERROR      0x1007
#define SO_TYPE       0x1008
#define SO_NO_CHECK   0x100a

/* ------------------------------------------------------------------ */
/* IPPROTO_TCP options                                                 */
/* ------------------------------------------------------------------ */
#define TCP_NODELAY    0x01
#define TCP_KEEPIDLE   0x03
#define TCP_KEEPINTVL  0x04
#define TCP_KEEPCNT    0x05

/* ------------------------------------------------------------------ */
/* IPPROTO_IP options                                                  */
/* ------------------------------------------------------------------ */
#define IP_TOS              1
#define IP_TTL              2
#define IP_ADD_MEMBERSHIP   3
#define IP_DROP_MEMBERSHIP  4
#define IP_MULTICAST_TTL    5
#define IP_MULTICAST_IF     6
#define IP_MULTICAST_LOOP   7

/* ------------------------------------------------------------------ */
/* MSG flags                                                           */
/* ------------------------------------------------------------------ */
#define MSG_PEEK      0x01
#define MSG_WAITALL   0x02
#define MSG_OOB       0x04
#define MSG_DONTWAIT  0x08
/* msghdr.msg_flags results, lwIP's values (they share bits with MSG_OOB and
 * MSG_PEEK, which only a send or a receive flag argument uses). */
#define MSG_TRUNC     0x04
#define MSG_CTRUNC    0x08

/* ------------------------------------------------------------------ */
/* shutdown() how                                                      */
/* ------------------------------------------------------------------ */
#define SHUT_RD    0
#define SHUT_WR    1
#define SHUT_RDWR  2

/* ------------------------------------------------------------------ */
/* Special IPv4 addresses                                              */
/* ------------------------------------------------------------------ */
#define INADDR_ANY        ((uint32_t)0x00000000UL)
#define INADDR_LOOPBACK   ((uint32_t)0x7f000001UL)
#define INADDR_BROADCAST  ((uint32_t)0xffffffffUL)
#define INADDR_NONE       ((uint32_t)0xffffffffUL)

#define INET_ADDRSTRLEN   16   /* "255.255.255.255\0" */
#define INET6_ADDRSTRLEN  46

/* ------------------------------------------------------------------ */
/* Types                                                               */
/* ------------------------------------------------------------------ */
typedef uint32_t  in_addr_t;
typedef uint16_t  in_port_t;
typedef uint8_t   sa_family_t;  /* u8_t — LWIP_SOCKET_HAVE_SA_LEN=1 */
typedef uint32_t  socklen_t;

struct in_addr {
    in_addr_t s_addr;
};

struct sockaddr {
    uint8_t     sa_len;
    sa_family_t sa_family;
    char        sa_data[14];
};

/* Binary layout: len(1) + family(1) + port(2) + addr(4) + zero(8) = 16 bytes.
 * sa_len need not be set by the caller (lwIP validates via the addrlen arg),
 * but the field MUST exist so sin_family lands at byte offset 1. */
struct sockaddr_in {
    uint8_t        sin_len;
    sa_family_t    sin_family;
    in_port_t      sin_port;
    struct in_addr sin_addr;
    char           sin_zero[8];
};

/* Large enough for any supported address family */
struct sockaddr_storage {
    uint8_t     s2_len;
    sa_family_t ss_family;
    char        ss_pad[26];
};

struct ip_mreq {
    struct in_addr imr_multiaddr;
    struct in_addr imr_interface;
};

/* ------------------------------------------------------------------ */
/* getaddrinfo / freeaddrinfo                                          */
/* ------------------------------------------------------------------ */
struct addrinfo {
    int              ai_flags;
    int              ai_family;
    int              ai_socktype;
    int              ai_protocol;
    socklen_t        ai_addrlen;
    struct sockaddr *ai_addr;
    char            *ai_canonname;
    struct addrinfo *ai_next;
};

#define AI_PASSIVE      0x01
#define AI_CANONNAME    0x02
#define AI_NUMERICHOST  0x04
#define AI_NUMERICSERV  0x08

/* getaddrinfo() errors, lwIP's values; gai_strerror() names them. */
#define EAI_NONAME   200
#define EAI_SERVICE  201
#define EAI_FAIL     202
#define EAI_MEMORY   203
#define EAI_FAMILY   204

/* ------------------------------------------------------------------ */
/* ioctl() requests a socket answers                                   */
/* ------------------------------------------------------------------ */
#define FIONREAD  0x4004667fUL
#define FIONBIO   0x8004667eUL

/* ------------------------------------------------------------------ */
/* sendmsg / recvmsg                                                   */
/* ------------------------------------------------------------------ */
struct iovec {
    void  *iov_base;
    size_t iov_len;
};

struct msghdr {
    void         *msg_name;
    socklen_t     msg_namelen;
    struct iovec *msg_iov;
    int           msg_iovlen;
    void         *msg_control;
    socklen_t     msg_controllen;
    int           msg_flags;
};

/* ------------------------------------------------------------------ */
/* select() — fd_set                                                   */
/* lwIP FD_SETSIZE = 64; fd_mask = unsigned long (4 bytes on Xtensa)  */
/*                                                                     */
/* PicoLibc (ESP-IDF v6 toolchain) defines fd_set and declares        */
/* select() in sys/_select.h, pulled in unconditionally by            */
/* sys/time.h above.  Guard against that to avoid redefinition.       */
/* ------------------------------------------------------------------ */
#ifndef FD_SET
#define FD_SETSIZE  64

typedef unsigned long fd_mask;
#define NFDBITS  (8 * (int)sizeof(fd_mask))

typedef struct {
    fd_mask fds_bits[(FD_SETSIZE + NFDBITS - 1) / NFDBITS];
} fd_set;

#define FD_SET(n, p)   ((p)->fds_bits[(unsigned)(n) / NFDBITS] |=  (1UL << ((unsigned)(n) % NFDBITS)))
#define FD_CLR(n, p)   ((p)->fds_bits[(unsigned)(n) / NFDBITS] &= ~(1UL << ((unsigned)(n) % NFDBITS)))
#define FD_ISSET(n, p) ((int)(((p)->fds_bits[(unsigned)(n) / NFDBITS] >> ((unsigned)(n) % NFDBITS)) & 1))
#define FD_ZERO(p)     (memset((p), 0, sizeof(*(p))))
/* Sentinel: we defined fd_set, so select() is not yet declared. */
#define _DUNEOS_SOCKET_NEED_SELECT
#endif /* FD_SET */

/* struct pollfd, POLL* and poll() live in <duneos/poll.h>. */
#include <duneos/poll.h>

/* ------------------------------------------------------------------ */
/* Byte order — Xtensa ESP32-S3 is little-endian                      */
/* ------------------------------------------------------------------ */
#define htons(x)  __builtin_bswap16((uint16_t)(x))
#define ntohs(x)  __builtin_bswap16((uint16_t)(x))
#define htonl(x)  __builtin_bswap32((uint32_t)(x))
#define ntohl(x)  __builtin_bswap32((uint32_t)(x))

/* ------------------------------------------------------------------ */
/* Function declarations                                               */
/* close() / read() / write() / fcntl() on socket fds work via VFS   */
/* and are already exported — no need to redeclare them here.         */
/* ------------------------------------------------------------------ */
int     socket(int domain, int type, int protocol);
int     bind(int sockfd, const struct sockaddr *addr, socklen_t addrlen);
int     listen(int sockfd, int backlog);
int     accept(int sockfd, struct sockaddr *addr, socklen_t *addrlen);
int     connect(int sockfd, const struct sockaddr *addr, socklen_t addrlen);
ssize_t send(int sockfd, const void *buf, size_t len, int flags);
ssize_t recv(int sockfd, void *buf, size_t len, int flags);
ssize_t sendto(int sockfd, const void *buf, size_t len, int flags,
               const struct sockaddr *dest_addr, socklen_t addrlen);
ssize_t recvfrom(int sockfd, void *buf, size_t len, int flags,
                 struct sockaddr *src_addr, socklen_t *addrlen);
int     setsockopt(int sockfd, int level, int optname,
                   const void *optval, socklen_t optlen);
int     getsockopt(int sockfd, int level, int optname,
                   void *optval, socklen_t *optlen);
int     shutdown(int sockfd, int how);
int     getsockname(int sockfd, struct sockaddr *addr, socklen_t *addrlen);
int     getpeername(int sockfd, struct sockaddr *addr, socklen_t *addrlen);
ssize_t sendmsg(int sockfd, const struct msghdr *msg, int flags);
ssize_t recvmsg(int sockfd, struct msghdr *msg, int flags);
#ifdef _DUNEOS_SOCKET_NEED_SELECT
int     select(int maxfdp1, fd_set *readset, fd_set *writeset,
               fd_set *exceptset, struct timeval *timeout);
#undef _DUNEOS_SOCKET_NEED_SELECT
#endif
int     getaddrinfo(const char *nodename, const char *servname,
                    const struct addrinfo *hints, struct addrinfo **res);
void    freeaddrinfo(struct addrinfo *ai);
const char *gai_strerror(int errcode);

in_addr_t   inet_addr(const char *cp);
char       *inet_ntoa_r(struct in_addr in, char *buf, int buflen);
char       *inet_ntoa(struct in_addr in);
const char *inet_ntop(int af, const void *src, char *dst, socklen_t size);
int         inet_pton(int af, const char *src, void *dst);
