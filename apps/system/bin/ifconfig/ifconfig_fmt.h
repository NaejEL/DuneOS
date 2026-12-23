#pragma once

/*
 * ifconfig's pure half: one interface, or the default route, as the text ifconfig
 * prints. No libc beyond snprintf and the string functions (strcmp, strncmp) and no kernel call, so the host suite compiles
 * this file as shipped (tests/host/test_netdev_ifconfig.c).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *name;
    unsigned    flags;          /* IFF_* */
    bool        has_addr;
    uint32_t    ip, mask;       /* as the kernel stores them: first octet in the low byte */
    bool        has_mac;
    uint8_t     mac[6];
    uint32_t    rx_packets, rx_bytes, rx_errors, rx_dropped;
    uint32_t    tx_packets, tx_bytes, tx_errors, tx_dropped;
} ifc_view_t;

/* The interface's block, every line ended by CR LF. Returns the length written,
 * truncated to fit cap (a terminating NUL is always written when cap > 0). */
size_t ifc_format_iface(char *out, size_t cap, const ifc_view_t *v);

/* The default route out of the text of the kernel's route table file (Linux's
 * net/route layout): the lowest-metric row with destination 0, mask 0 and the up and
 * gateway flags, its interface into `dev` and its gateway (lwIP's byte order, as the
 * file prints it) into *gw. 0, or -1 when there is none. */
int ifc_parse_default_route(const char *text, char *dev, size_t devsz, uint32_t *gw);

/* "default via <gw> dev <dev>", or "no default route" when dev is NULL. */
size_t ifc_format_default(char *out, size_t cap, const char *dev, uint32_t gw);

/*
 * The report for a board whose wired link is not in the interface registry (it has /dev/eth0 and
 * no `eth0` in getifaddrs): what ifconfig printed before the registry carried it. Kept for
 * that case only.
 */
typedef struct {
    bool        up;
    uint32_t    speed_mbps;
    bool        full_duplex;
    bool        has_info;       /* the old getter answered: the strings below are valid */
    const char *ip, *netmask, *gw, *mac;
} ifc_legacy_eth_t;

size_t ifc_format_legacy_eth(char *out, size_t cap, const ifc_legacy_eth_t *l);

/*
 * The whole run, over what the platform provides. Every step that can fail for want
 * of a network layer (no socket, no interface, no route) degrades to "nothing to
 * list": the run still ends with the default-route line and returns 0.
 */
typedef struct {
    void *ctx;
    /* A datagram socket for the ioctls, or -1 (the kernel has no network layer, or
     * it is not started). */
    int  (*sock_open)(void *ctx);
    void (*sock_close)(void *ctx, int fd);
    /* The idx-th interface (0-based) into *v: 1, or 0 past the last. `sock` may be -1. */
    int  (*iface)(void *ctx, int idx, int sock, ifc_view_t *v);
    /* Called after an interface's block (the radio's or the wire's extra lines); optional. */
    void (*iface_extra)(void *ctx, const ifc_view_t *v);
    /* Called when a run over every interface listed no eth*: a wired link that is not in the
     * registry reports itself here; optional. */
    void (*no_eth)(void *ctx);
    /* 0 with the device name and gateway, or -1 for no default route. */
    int  (*default_route)(void *ctx, int sock, char *dev, size_t devsz, uint32_t *gw);
    void (*out)(void *ctx, const char *text);
    /* Diagnostics ("no such interface", a refused change): stderr. Optional: `out` when NULL. */
    void (*err)(void *ctx, const char *text);
    /* SIOCSIFFLAGS with or without IFF_UP: 0, or -errno. */
    int  (*set_up)(void *ctx, int sock, const char *name, bool up);
} ifc_env_t;

/* `only`: one interface by name, or NULL for all. Returns the exit status, 0. */
int ifc_run(const ifc_env_t *env, const char *only);

typedef enum { IFC_LIST, IFC_SET_UP, IFC_SET_DOWN } ifc_act_t;

typedef struct {
    ifc_act_t   act;
    const char *name;   /* NULL to list every interface */
} ifc_cmd_t;

/* argv[0] is "ifconfig": no argument lists everything, `<if>` one interface,
 * `<if> up` and `<if> down` change it. 0, or 2 for anything else (the caller prints
 * IFC_USAGE). */
int ifc_parse(int argc, char *const argv[], ifc_cmd_t *out);

#define IFC_USAGE "usage: ifconfig [<if> [up|down]]\r\n"

/* The interface must exist ("ifconfig: <if>: no such interface", status 1); a refused
 * change prints the errno's name and returns 1. 0 on success. */
int ifc_run_set(const ifc_env_t *env, const char *name, bool up);
