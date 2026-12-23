#pragma once

/*
 * ifconfig's pure half: one interface as the text ifconfig prints. No libc beyond snprintf and the string functions (strcmp, strncmp) and no kernel call, so the host suite compiles
 * this file as shipped (tests/host/test_netdev_ifconfig.c).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *name;
    unsigned    flags;          /* IFF_* */
    unsigned    mtu;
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

/*
 * The report for a board whose wired link is not in the interface registry (it has /dev/eth0 and
 * no `eth0` in getifaddrs): what ifconfig printed before the registry carried it. Kept for
 * that case only.
 */
typedef struct {
    bool        up;
    bool        has_info;       /* the old getter answered: the strings below are valid */
    const char *ip, *netmask, *gw, *mac;
} ifc_legacy_eth_t;

size_t ifc_format_legacy_eth(char *out, size_t cap, const ifc_legacy_eth_t *l);

/*
 * The whole run, over what the platform provides. A missing network layer (no socket, no
 * interface) lists nothing and returns 0; naming an interface that is not there returns 1.
 */
typedef struct {
    void *ctx;
    /* A datagram socket for the ioctls, or -1 (the kernel has no network layer, or
     * it is not started). */
    int  (*sock_open)(void *ctx);
    void (*sock_close)(void *ctx, int fd);
    /* The idx-th interface (0-based) into *v: 1, or 0 past the last. `sock` may be -1. */
    int  (*iface)(void *ctx, int idx, int sock, ifc_view_t *v);
    /* Called when a run over every interface listed no eth*: a wired link that is not in the
     * registry reports itself here; optional. */
    void (*no_eth)(void *ctx);
    void (*out)(void *ctx, const char *text);
    /* Diagnostics ("no such interface", a refused change): stderr. Optional: `out` when NULL. */
    void (*err)(void *ctx, const char *text);
    /* SIOCSIFFLAGS with or without IFF_UP: 0, or -errno. */
    int  (*set_up)(void *ctx, int sock, const char *name, bool up);
} ifc_env_t;

#define IFC_EXIT_FAIL  1
#define IFC_EXIT_USAGE 1   /* ADR 033: a usage error is 1 for every command but grep and test */

/* `only`: one interface by name, or NULL for all. Returns the exit status: 0, or
 * IFC_EXIT_FAIL when the named interface does not exist. */
int ifc_run(const ifc_env_t *env, const char *only);

typedef enum { IFC_LIST, IFC_SET_UP, IFC_SET_DOWN } ifc_act_t;

typedef struct {
    ifc_act_t   act;
    const char *name;   /* NULL to list every interface */
} ifc_cmd_t;

/* argv[0] is "ifconfig": no argument lists everything, `<if>` one interface,
 * `<if> up` and `<if> down` change it. 0, or IFC_EXIT_USAGE for anything else (the
 * caller prints IFC_USAGE). */
int ifc_parse(int argc, char *const argv[], ifc_cmd_t *out);

#define IFC_USAGE "usage: ifconfig [<if> [up|down]]\r\n"

/* The interface must exist ("ifconfig: <if>: no such interface", status 1); a refused
 * change prints the errno's name and returns 1. 0 on success. */
int ifc_run_set(const ifc_env_t *env, const char *name, bool up);
