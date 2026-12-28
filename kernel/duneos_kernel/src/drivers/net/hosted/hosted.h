#pragma once
/*
 * hosted.h — a WiFi companion in service: one task owns the link (hosted_link.h) and everybody else asks
 * it. Requests go one at a time, as the firmware answers them; Ethernet frames go through a small queue.
 *
 * Every call is bounded. A link that is lost, or a companion that restarted, ends the calls under way with
 * an error, is told once through `down`, and stays down until the next hosted_up(), which resets the
 * companion. Nothing brings it up behind the caller's back: the caller has a radio to set up again.
 */
#include "hosted_link.h"
#include "hosted_rpc.h"

/* The hardware under the link. */
typedef struct {
    hosted_bus_t bus;
    /* Pulses the companion's reset and makes its SDIO card ready, within HOSTED_RESET_MS. From the task. */
    int  (*reset)(void *ctx);
    /* Asks for one hosted_wake() when the companion's interrupt line is up, now or later. */
    void (*arm)(void *ctx);
} hosted_port_t;
#define HOSTED_RESET_MS 2200u
#define HOSTED_UP_MS    4000u       /* the longest hosted_up() */
#define HOSTED_START_WAIT_MS 50u    /* what a start lasts at most: allocations and a task */

/* Called from the task: they must not wait, nor call back into this file but for hosted_tx(). */
typedef struct {
    void (*data)(uint8_t ifc, const uint8_t *frame, size_t len);
    void (*event)(const hosted_msg_t *m);
    void (*down)(void);
} hosted_client_t;

/* Once; both are kept. 0 once it is started, by this caller or by another that it waits for;
 * -EAGAIN when another caller is still starting it after HOSTED_START_WAIT_MS; or what failed. */
int  hosted_start(const hosted_port_t *port, const hosted_client_t *client);

/* 0 once the companion runs and has said hello, through a reset unless it is up already. A companion that
 * has answered no request since its last reset is not reset again before a while, longer each time, whoever
 * asks: -EAGAIN until then. */
typedef enum {
    HOSTED_IF_DOWN,
    HOSTED_AGAIN,           /* a reset in any case */
    HOSTED_NOW,             /* the same, on a person's word: without the while */
} hosted_how_t;
int  hosted_up(hosted_how_t how);
#ifndef HOSTED_BACKOFF_MS
#define HOSTED_BACKOFF_MS     5000u
#define HOSTED_BACKOFF_MAX_MS 60000u
#endif
bool hosted_is_up(void);
/* What it said of itself. */
void hosted_hello(hosted_hello_t *out);

/* Sends a request and waits for its reply, which `take` (may be NULL) reads when the companion did what it
 * was asked. 0; what the companion says, as -errno; -ETIMEDOUT; -ENODEV when the link is down or falls. */
typedef void (*hosted_take_t)(void *ctx, const hosted_msg_t *reply);
int  hosted_call(const hosted_request_t *rq, hosted_take_t take, void *ctx, uint32_t timeout_ms);

/* The companion's own firmware is only written between the two: without the first, a request of an update
 * is refused here (-EPERM) and never reaches the link. While it lasts nobody may reset the companion
 * (hosted_up() answers -EBUSY). A lost link ends it. */
int  hosted_update(bool on);

/* Queues an Ethernet frame. -ENOBUFS when the queue stays full: the frame is dropped. */
int  hosted_tx(uint8_t ifc, const void *frame, size_t len);

/* From an interrupt or a task. */
void hosted_wake(void);
