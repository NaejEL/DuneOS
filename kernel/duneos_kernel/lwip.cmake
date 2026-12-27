# lwIP's sources and include directories, for any SDK's build: third_party/lwip without the files that
# DuneOS replaces (src/drivers/net/lwip_*.c): core/memp.c and core/ipv4/acd.c.
get_filename_component(_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(_lwip "${_root}/third_party/lwip/src")

set(DUNEOS_LWIP_SRCS
    ${_lwip}/api/api_lib.c ${_lwip}/api/api_msg.c ${_lwip}/api/err.c ${_lwip}/api/if_api.c
    ${_lwip}/api/netbuf.c ${_lwip}/api/netdb.c ${_lwip}/api/netifapi.c ${_lwip}/api/sockets.c
    ${_lwip}/api/tcpip.c
    ${_lwip}/core/altcp.c ${_lwip}/core/def.c ${_lwip}/core/dns.c ${_lwip}/core/inet_chksum.c
    ${_lwip}/core/init.c ${_lwip}/core/ip.c ${_lwip}/core/mem.c ${_lwip}/core/netif.c
    ${_lwip}/core/pbuf.c ${_lwip}/core/raw.c ${_lwip}/core/stats.c ${_lwip}/core/sys.c
    ${_lwip}/core/tcp.c ${_lwip}/core/tcp_in.c ${_lwip}/core/tcp_out.c ${_lwip}/core/timeouts.c
    ${_lwip}/core/udp.c
    ${_lwip}/core/ipv4/dhcp.c ${_lwip}/core/ipv4/etharp.c ${_lwip}/core/ipv4/icmp.c
    ${_lwip}/core/ipv4/igmp.c ${_lwip}/core/ipv4/ip4.c ${_lwip}/core/ipv4/ip4_addr.c
    ${_lwip}/core/ipv4/ip4_frag.c
    ${_lwip}/netif/ethernet.c)

set(DUNEOS_LWIP_INCLUDE_DIRS
    ${_root}/kernel/duneos_kernel/include/duneos/backend/lwip     # lwipopts.h, arch/
    ${_root}/third_party/lwip/src/include)
unset(_lwip)
unset(_root)
