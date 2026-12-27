#pragma once

/*
 * The simulated TCP/IP thread behind lwip_fake.h. lwip_sim.c implements the
 * functions; this is what a test reads and steers.
 *
 * tcpip_callback() runs its function at once on the calling thread, or, with `defer`,
 * queues it until lwip_sim_run_queued(): that is how a test holds a request in the
 * TCP/IP thread while the caller's wait times out. Every pointer handed to a lwIP
 * entry is recorded in `seen`, so a test can prove none of them lies in memory the
 * caller owned, and tcpip_api_call() is counted, since it is the call that puts a
 * request on the caller's stack.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lwip_fake.h"

#define LWIP_SIM_SEEN  256
#define LWIP_SIM_QUEUE 8
#define LWIP_SIM_NIFS  8

typedef struct {
    bool defer;

    int adds, removes, default_calls, inputs, dhcp_starts, dhcp_stops, callbacks;
    int link_ups, link_downs;
    int dhcp_states;         /* made and not freed */
    int api_calls;
    struct netif *default_nif, *input_nif;

    struct netif *nifs[LWIP_SIM_NIFS];
    int           nnifs;

    /* Run once, after the tcpip request that added a netif has completed: the moment
     * another task's reap lands in a real system. */
    void (*after_add)(struct netif *n);

    /* lwIP's own loopback interface, found as "lo0" (NULL: the build has none). */
    struct netif *loopif;

    /* Called at the entry of tcpip_callback(), before the request is queued or run: a test
     * deletes its caller there, as the supervisor does between a claim and its post. */
    void (*on_callback)(void);

    /* Called as the stack adds / removes an interface, to order those steps against a test's own. */
    void (*on_add)(struct netif *n);
    void (*on_remove)(struct netif *n);
    void (*on_default)(struct netif *n);

    /* Called inside pbuf_alloc(), after the frame passed netdev_rx's readiness check and
     * before its hand-off: a test removes or re-adds the interface there. */
    void (*on_pbuf_alloc)(void);
    int  pbuf_allocs, pbuf_frees;

    const void *seen[LWIP_SIM_SEEN];
    int         nseen;

    struct { void (*fn)(void *); void *arg; } q[LWIP_SIM_QUEUE];
    int nq;
} lwip_sim_t;

extern lwip_sim_t lwip_sim;

void lwip_sim_reset(void);
int  lwip_sim_run_queued(void);

/* The interface got (or lost) an address, as a DHCP lease would give it. */
void lwip_sim_bind(struct netif *n, uint32_t ip, uint32_t mask, uint32_t gw);

/* Raise a netif event, as lwIP does after a state change a test makes by hand. */
void lwip_sim_fire(struct netif *n, netif_nsc_reason_t reason);

/* Record a pointer a seam fake received, as the lwIP entries do for theirs. */
void lwip_sim_note(const void *p);

/* True when any recorded pointer lies in [lo, lo + len). */
bool lwip_sim_saw_within(const void *lo, size_t len);

struct netif *lwip_sim_find(const char name[2]);
