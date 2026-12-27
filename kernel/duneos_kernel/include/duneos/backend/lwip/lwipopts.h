#pragma once

/*
 * lwIP's configuration on every chip: what differs from the defaults of lwip/opt.h, and the one copy
 * of these values. The CONFIG_ ones a board may change are in the kernel's Kconfig.
 */

#include "sdkconfig.h"

/* --- threads: kernel/.../lwip_sys_arch.c ------------------------------------------------- */

#define SYS_LIGHTWEIGHT_PROT            1
#define LWIP_TCPIP_CORE_LOCKING         0
#define LWIP_MARK_TCPIP_THREAD()        sys_thread_tcpip(LWIP_CORE_MARK_TCPIP_TASK)
/* One semaphore per task, and a socket used by two tasks at once: a read here, a close there. */
#define LWIP_NETCONN_SEM_PER_THREAD     1
#define LWIP_NETCONN_THREAD_SEM_GET()   sys_thread_sem_get()
#define LWIP_NETCONN_THREAD_SEM_ALLOC() sys_thread_sem_init()
#define LWIP_NETCONN_THREAD_SEM_FREE()  sys_thread_sem_deinit()
#define LWIP_NETCONN_FULLDUPLEX         1

#define TCPIP_THREAD_NAME               "tcpip"
#define TCPIP_THREAD_STACKSIZE          CONFIG_DUNEOS_TCPIP_STACK
#define TCPIP_THREAD_PRIO               18      /* under the drivers, above every service and app */
#define TCPIP_MBOX_SIZE                 16      /* messages to the thread: frames and calls */

/* Timers that run only while they have work: lwip_timers.c. */
#define LWIP_TIMERS_CUSTOM              1

/* --- memory: the heap, nothing reserved -------------------------------------------------- */

#define MEM_ALIGNMENT                   4
#define MEM_LIBC_MALLOC                 1
#define MEMP_MEM_MALLOC                 1
/* Connections, the closing ones included: lwip_memp.c holds them to this. */
#define MEMP_NUM_TCP_PCB                16

/* --- links ------------------------------------------------------------------------------- */

#define ARP_QUEUEING                    1
#define LWIP_NETIF_HOSTNAME             1
#define LWIP_NETIF_TX_SINGLE_PBUF       1       /* a driver takes one contiguous frame */
#define LWIP_NETIF_LOOPBACK             1
#define LWIP_LOOPBACK_MAX_PBUFS         8
#define LWIP_HAVE_LOOPIF                0       /* `lo` is the netdev registry's */

/* --- IPv4 -------------------------------------------------------------------------------- */

#define LWIP_IPV6                       0
#define IP_DEFAULT_TTL                  64
#define IP_REASSEMBLY                   0
#define LWIP_IGMP                       1
#define LWIP_BROADCAST_PING             0
#define LWIP_MULTICAST_PING             0
#define LWIP_RAW                        1       /* ping */

/* The link checks the sums of what it receives: a frame with a wrong one does not get here. */
#define CHECKSUM_CHECK_IP               0
#define CHECKSUM_CHECK_UDP              0

/* --- DHCP -------------------------------------------------------------------------------- */

#define LWIP_DHCP                       1
#define LWIP_DHCP_DOES_ACD_CHECK        1       /* two ARP probes, one second: lwip_acd.c */
#define DHCP_OPTIONS_LEN                69
#define DHCP_COARSE_TIMER_SECS          1
#define DHCP_DEFINE_CUSTOM_TIMEOUTS     1
/* Milliseconds before the next try: a lost first packet is common on a radio that has just joined. */
#define DHCP_REQUEST_BACKOFF_SEQUENCE(tries) ((u16_t)(((tries) < 5 ? 1 << (tries) : 16) * 250))
#define DHCP_NEXT_TIMEOUT_THRESHOLD     3
/* Leases counted in seconds overflow 16 bits. */
#define DHCP_TIMEOUT_SIZE_T             u32_t
#define DHCP_SECONDS_OR(given, otherwise) ((given) ? (given) : (otherwise))
#define DHCP_SET_TIMEOUT_FROM_OFFERED_T0_LEASE(res, dhcp) \
    ((res) = DHCP_SECONDS_OR((dhcp)->offered_t0_lease, 120))
#define DHCP_SET_TIMEOUT_FROM_OFFERED_T1_RENEW(res, dhcp) \
    ((res) = DHCP_SECONDS_OR((dhcp)->offered_t1_renew, (dhcp)->t0_timeout / 2))
#define DHCP_SET_TIMEOUT_FROM_OFFERED_T2_REBIND(res, dhcp) \
    ((res) = DHCP_SECONDS_OR((dhcp)->offered_t2_rebind, (dhcp)->t0_timeout / 8 * 7))

/* --- DNS --------------------------------------------------------------------------------- */

#define LWIP_DNS                        1
#define DNS_MAX_SERVERS                 3
#define LWIP_DNS_SUPPORT_MDNS_QUERIES   1

/* --- TCP --------------------------------------------------------------------------------- */

#define TCP_MSS                         1440
#define TCP_WND                         (CONFIG_DUNEOS_TCP_SEGMENTS * TCP_MSS)
#define TCP_SND_BUF                     (CONFIG_DUNEOS_TCP_SEND_SEGMENTS * TCP_MSS)
/* Writable as soon as a byte is free: with lwIP's default a sender of small blocks waits for the
 * peer's delayed acknowledgement at every round. */
#define TCP_SNDLOWAT                    0
#define TCP_LISTEN_BACKLOG              1
#define TCP_OOSEQ_MAX_PBUFS             4
#define TCP_SYNMAXRTX                   12
#define LWIP_TCP_RTO_TIME               1500

/* --- sockets: vfs/vfs_socket.c is the one caller ------------------------------------------ */

#define MEMP_NUM_NETCONN                CONFIG_DUNEOS_SOCKETS
/* lwIP's own numbers, above every file descriptor of the kernel. */
#define LWIP_SOCKET_OFFSET              (FD_SETSIZE - MEMP_NUM_NETCONN)
#define LWIP_COMPAT_SOCKETS             0
#define LWIP_POSIX_SOCKETS_IO_NAMES     0
#define LWIP_SOCKET_POLL                0       /* poll() and select() are the kernel's; it reads the */
#define LWIP_SOCKET_SELECT              1       /* readiness lwIP keeps in a socket for its own select */
#define LWIP_SO_SNDTIMEO                1
#define LWIP_SO_RCVTIMEO                1
#define LWIP_SO_RCVBUF                  1       /* FIONREAD on a TCP socket */
#define LWIP_TCP_KEEPALIVE              1
#define SO_REUSE                        1
#define SO_REUSE_RXTOALL                1
#define LWIP_TIMEVAL_PRIVATE            0
#define LWIP_ERRNO_STDINCLUDE           1
#define DEFAULT_TCP_RECVMBOX_SIZE       6
#define DEFAULT_UDP_RECVMBOX_SIZE       6
#define DEFAULT_RAW_RECVMBOX_SIZE       6
#define DEFAULT_ACCEPTMBOX_SIZE         6

/* --- what DuneOS adds through lwIP's hooks: lwip_hooks.c ----------------------------------- */

#define LWIP_HOOK_FILENAME              "duneos/lwip_hooks.h"

/* --- counters: the calibration build only -------------------------------------------------- */

#ifdef CONFIG_DUNEOS_NET_STATS
#define LWIP_STATS                      1
#define LWIP_STATS_DISPLAY              1
#define MEM_STATS                       1
#define MEMP_STATS                      1
#else
#define LWIP_STATS                      0
#endif
