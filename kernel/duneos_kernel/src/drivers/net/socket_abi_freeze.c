/*
 * The app-facing socket ABI, frozen against the lwIP that is compiled (NET-LWIP-01
 * P4). duneos/socket.h is a hand-written copy of lwIP's layout and values, which an
 * app is built against and the kernel then hands to lwIP unchanged; nothing else
 * ties the two. Every assertion below is the value socket.h declares, checked
 * against the lwIP headers this kernel sees, so a different lwIP version or option
 * fails the build here instead of an app's bind() failing on a board.
 * tools/dbt/tests/test_socket_abi_freeze.py ties the literals to socket.h and checks
 * that every constant, typedef and struct field of socket.h is named. Nothing here
 * is code: the file compiles to nothing.
 */

#include <stddef.h>

#include "lwip/inet.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"

/* ---- address families, socket types, protocols ---------------------------- */
_Static_assert(AF_UNSPEC == 0, "AF_UNSPEC");
_Static_assert(AF_INET == 2, "AF_INET");
/* lwIP has no AF_INET6 family with IPv6 off (it then equals AF_UNSPEC); socket.h
 * keeps the value an IPv6 build gives it, which an IPv6-off lwIP refuses. */
#if LWIP_IPV6
_Static_assert(AF_INET6 == 10, "AF_INET6");
#else
_Static_assert(AF_INET6 == AF_UNSPEC, "AF_INET6 (IPv6 off in sdkconfig.defaults)");
#endif
_Static_assert(SOCK_STREAM == 1, "SOCK_STREAM");
_Static_assert(SOCK_DGRAM == 2, "SOCK_DGRAM");
_Static_assert(SOCK_RAW == 3, "SOCK_RAW");
_Static_assert(IPPROTO_IP == 0, "IPPROTO_IP");
_Static_assert(IPPROTO_ICMP == 1, "IPPROTO_ICMP");
_Static_assert(IPPROTO_TCP == 6, "IPPROTO_TCP");
_Static_assert(IPPROTO_UDP == 17, "IPPROTO_UDP");
_Static_assert(IPPROTO_RAW == 255, "IPPROTO_RAW");

/* ---- option levels and options -------------------------------------------- */
_Static_assert(SOL_SOCKET == 0xfff, "SOL_SOCKET");
_Static_assert(SO_REUSEADDR == 0x0004, "SO_REUSEADDR");
_Static_assert(SO_KEEPALIVE == 0x0008, "SO_KEEPALIVE");
_Static_assert(SO_BROADCAST == 0x0020, "SO_BROADCAST");
_Static_assert(SO_SNDBUF == 0x1001, "SO_SNDBUF");
_Static_assert(SO_RCVBUF == 0x1002, "SO_RCVBUF");
_Static_assert(SO_SNDTIMEO == 0x1005, "SO_SNDTIMEO");
_Static_assert(SO_RCVTIMEO == 0x1006, "SO_RCVTIMEO");
_Static_assert(SO_ERROR == 0x1007, "SO_ERROR");
_Static_assert(SO_TYPE == 0x1008, "SO_TYPE");
_Static_assert(SO_NO_CHECK == 0x100a, "SO_NO_CHECK");
_Static_assert(TCP_NODELAY == 0x01, "TCP_NODELAY");
_Static_assert(TCP_KEEPIDLE == 0x03, "TCP_KEEPIDLE");
_Static_assert(TCP_KEEPINTVL == 0x04, "TCP_KEEPINTVL");
_Static_assert(TCP_KEEPCNT == 0x05, "TCP_KEEPCNT");
_Static_assert(IP_TOS == 1, "IP_TOS");
_Static_assert(IP_TTL == 2, "IP_TTL");
_Static_assert(IP_ADD_MEMBERSHIP == 3, "IP_ADD_MEMBERSHIP");
_Static_assert(IP_DROP_MEMBERSHIP == 4, "IP_DROP_MEMBERSHIP");
_Static_assert(IP_MULTICAST_TTL == 5, "IP_MULTICAST_TTL");
_Static_assert(IP_MULTICAST_IF == 6, "IP_MULTICAST_IF");
_Static_assert(IP_MULTICAST_LOOP == 7, "IP_MULTICAST_LOOP");

/*
 * MSG_* flags. socket.h gives MSG_OOB 0x01, MSG_PEEK 0x02, MSG_WAITALL 0x08 and
 * MSG_DONTWAIT 0x40 (the Linux values); lwIP interprets MSG_PEEK 0x01, MSG_WAITALL
 * 0x02, MSG_OOB 0x04 and MSG_DONTWAIT 0x08. An app that passes its header's MSG_PEEK
 * therefore asks lwIP for MSG_WAITALL, and MSG_DONTWAIT is not a flag lwIP knows. No
 * app in the tree passes a MSG_* flag. The lines below pin lwIP's values so that
 * the divergence is recorded, not silent; correcting socket.h is a decision of its
 * own (an ABI-visible constant), and the test that ties this file to socket.h stops
 * the day it is taken so that these four move to the list above.
 */
_Static_assert(MSG_OOB == 0x04, "MSG_OOB (socket.h: 0x01, diverges)");
_Static_assert(MSG_PEEK == 0x01, "MSG_PEEK (socket.h: 0x02, diverges)");
_Static_assert(MSG_WAITALL == 0x02, "MSG_WAITALL (socket.h: 0x08, diverges)");
_Static_assert(MSG_DONTWAIT == 0x08, "MSG_DONTWAIT (socket.h: 0x40, diverges)");

_Static_assert(SHUT_RD == 0, "SHUT_RD");
_Static_assert(SHUT_WR == 1, "SHUT_WR");
_Static_assert(SHUT_RDWR == 2, "SHUT_RDWR");

/* ---- addresses ------------------------------------------------------------- */
_Static_assert(INADDR_ANY == 0x00000000UL, "INADDR_ANY");
_Static_assert(INADDR_LOOPBACK == 0x7f000001UL, "INADDR_LOOPBACK");
_Static_assert(INADDR_BROADCAST == 0xffffffffUL, "INADDR_BROADCAST");
_Static_assert(INADDR_NONE == 0xffffffffUL, "INADDR_NONE");
_Static_assert(INET_ADDRSTRLEN == 16, "INET_ADDRSTRLEN");
#ifdef INET6_ADDRSTRLEN
_Static_assert(INET6_ADDRSTRLEN == 46, "INET6_ADDRSTRLEN");
#endif /* IPv6 is off in sdkconfig.defaults: lwIP then defines no INET6_ADDRSTRLEN */

_Static_assert(AI_PASSIVE == 0x01, "AI_PASSIVE");
_Static_assert(AI_CANONNAME == 0x02, "AI_CANONNAME");
_Static_assert(AI_NUMERICHOST == 0x04, "AI_NUMERICHOST");
_Static_assert(AI_NUMERICSERV == 0x08, "AI_NUMERICSERV");

/* ---- types ------------------------------------------------------------------ */
_Static_assert(sizeof(in_addr_t) == 4, "in_addr_t");
_Static_assert(sizeof(in_port_t) == 2, "in_port_t");
_Static_assert(sizeof(sa_family_t) == 1, "sa_family_t");
_Static_assert(sizeof(socklen_t) == 4, "socklen_t");

/* sa_family sits at byte offset 1: lwIP's sockaddr begins with a length byte
 * (LWIP_SOCKET_HAVE_SA_LEN), which socket.h's header comment explains. */
_Static_assert(sizeof(struct in_addr) == 4, "struct in_addr");
_Static_assert(offsetof(struct in_addr, s_addr) == 0, "s_addr");

_Static_assert(sizeof(struct sockaddr) == 16, "struct sockaddr");
_Static_assert(offsetof(struct sockaddr, sa_len) == 0, "sa_len");
_Static_assert(offsetof(struct sockaddr, sa_family) == 1, "sa_family");
_Static_assert(offsetof(struct sockaddr, sa_data) == 2, "sa_data");

_Static_assert(sizeof(struct sockaddr_in) == 16, "struct sockaddr_in");
_Static_assert(offsetof(struct sockaddr_in, sin_len) == 0, "sin_len");
_Static_assert(offsetof(struct sockaddr_in, sin_family) == 1, "sin_family");
_Static_assert(offsetof(struct sockaddr_in, sin_port) == 2, "sin_port");
_Static_assert(offsetof(struct sockaddr_in, sin_addr) == 4, "sin_addr");
_Static_assert(offsetof(struct sockaddr_in, sin_zero) == 8, "sin_zero");

/* socket.h sizes sockaddr_storage for IPv6 (28 bytes, ss_pad[26] after the two
 * header bytes); lwIP's, with IPv6 off, is 16. An app's buffer is never smaller
 * than lwIP writes. */
_Static_assert(sizeof(struct sockaddr_storage) <= 28, "struct sockaddr_storage, ss_pad");
_Static_assert(offsetof(struct sockaddr_storage, s2_len) == 0, "s2_len");
_Static_assert(offsetof(struct sockaddr_storage, ss_family) == 1, "ss_family");

_Static_assert(sizeof(struct ip_mreq) == 8, "struct ip_mreq");
_Static_assert(offsetof(struct ip_mreq, imr_multiaddr) == 0, "imr_multiaddr");
_Static_assert(offsetof(struct ip_mreq, imr_interface) == 4, "imr_interface");

_Static_assert(sizeof(struct addrinfo) == 32, "struct addrinfo");
_Static_assert(offsetof(struct addrinfo, ai_flags) == 0, "ai_flags");
_Static_assert(offsetof(struct addrinfo, ai_family) == 4, "ai_family");
_Static_assert(offsetof(struct addrinfo, ai_socktype) == 8, "ai_socktype");
_Static_assert(offsetof(struct addrinfo, ai_protocol) == 12, "ai_protocol");
_Static_assert(offsetof(struct addrinfo, ai_addrlen) == 16, "ai_addrlen");
_Static_assert(offsetof(struct addrinfo, ai_addr) == 20, "ai_addr");
_Static_assert(offsetof(struct addrinfo, ai_canonname) == 24, "ai_canonname");
_Static_assert(offsetof(struct addrinfo, ai_next) == 28, "ai_next");

/* ---- select() ---------------------------------------------------------------- */
_Static_assert(FD_SETSIZE == 64, "FD_SETSIZE");
_Static_assert(sizeof(fd_set) == 8, "fd_set (fds_bits)");
_Static_assert(sizeof(unsigned long) == 4, "fd_mask is unsigned long");
#ifdef NFDBITS
_Static_assert(NFDBITS == 32, "NFDBITS (fd_mask is unsigned long, 4 bytes)");
#endif /* picolibc defines it; lwIP's own fd_set has no such constant */
