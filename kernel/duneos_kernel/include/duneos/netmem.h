#pragma once

/*
 * Network memory ledger, runtime tier: what each named bring-up and tear-down
 * step of the network held, and how many sockets are open.
 *
 * The kernel brackets a step with netmem_begin() / netmem_end(). The result goes
 * into a fixed table and is published in place at AMBIENT_NETMEM_PATH, which the
 * `free` tool reads. The record does not depend on klog: a silent kernel keeps it.
 *
 * Kernel-internal: no export, no ABI. The published file is the interface.
 */

#include <stddef.h>
#include <stdint.h>

#include "duneos/ambient.h"

typedef enum {
    NETMEM_STEP_DRIVER_INIT,     /* radio driver brought up                      */
    NETMEM_STEP_LWIP_START,      /* lwIP's TCP/IP thread started                 */
    NETMEM_STEP_STA_ATTACH,      /* wlan0 registered with the netdev registry    */
    NETMEM_STEP_STA_ASSOCIATED,  /* wlan0 associated and holding a lease         */
    NETMEM_STEP_AP_LINK_UP,      /* soft-AP radio side up                        */
    NETMEM_STEP_AP_ADDRESSED,    /* ap0 addressed, its DHCP server running       */
    NETMEM_STEP_AP_DOWN,         /* ap0 and the soft-AP torn down                */
    NETMEM_STEP_STA_DISCONNECTED,/* wlan0 disconnected                           */
    NETMEM_STEP_DRIVER_DEINIT,   /* radio driver given back                      */
    NETMEM_STEP_STA_DETACH,      /* wlan0's lwIP interface taken off the stack   */
    NETMEM_STEP_COUNT
} netmem_step_t;

#define NETMEM_ENTRIES     16u   /* newest replaces oldest once full */
#define NETMEM_IFNAME_MAX  7u    /* characters; the field is NUL-terminated */
#define NETMEM_MAGIC       0x4d454d4eu   /* "NMEM" little-endian */

typedef struct {
    uint8_t  step;                              /* netmem_step_t              */
    char     ifname[NETMEM_IFNAME_MAX];         /* "" when the step has none  */
    uint32_t free_before;                       /* INTERNAL free, bytes       */
    uint32_t free_after;
    uint32_t largest_after;                     /* INTERNAL largest block     */
} netmem_entry_t;

/* The published record: fixed size, whatever has been recorded. Entry 0 is the
 * oldest of `count`. */
typedef struct {
    uint32_t       magic;                       /* NETMEM_MAGIC               */
    uint32_t       total;                      /* steps recorded since boot  */
    uint16_t       count;                      /* valid entries              */
    uint16_t       sockets_open;
    uint16_t       sockets_peak;
    uint16_t       reserved;
    netmem_entry_t entries[NETMEM_ENTRIES];
} netmem_record_t;

typedef struct {
    uint32_t free;
#ifdef NETMEM_BRINGUP_PROBE
    uint32_t largest;   /* the largest free block at the start of the step */
#endif
} netmem_mark_t;

netmem_mark_t netmem_begin(void);
void          netmem_end(netmem_step_t step, const char *ifname, netmem_mark_t mark);

/* +1 when a socket fd is made, -1 when it is closed. */
void netmem_socket_event(int delta);

/* Creates AMBIENT_NETMEM_PATH at full size. Done at boot, before any network step:
 * with WiFi up, tmpfs cannot grow a file. */
int  netmem_create(void);

const netmem_record_t *netmem_record(void);
