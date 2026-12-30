#pragma once
/* The simulated companion (c6_sim_wifi.h) as the board's hosted_port. */
#include "c6_sim_wifi.h"
#include "duneos/liveness_guard.h"
#include "hal_wifi_hosted.h"

#include <stdatomic.h>

int  duneos_liveness_guard_enter(const char *name, uint32_t ms) { (void)name; (void)ms; return 1; }
void duneos_liveness_guard_leave(int token) { (void)token; }

static atomic_bool s_arm, s_gone;
static pthread_t   s_line;

static void *line(void *arg)
{
    (void)arg;
    for (;;) {
        if (c6_wait(NULL, 2) && atomic_exchange(&s_arm, false)) hosted_wake();
        nanosleep(&(struct timespec){ .tv_nsec = 50000 }, NULL);
    }
    return NULL;
}

static int port_reset(void *ctx)
{
    (void)ctx;
    if (atomic_load(&s_gone)) return -ETIMEDOUT;
    fw_reset();
    return 0;
}

static void port_arm(void *ctx) { (void)ctx; atomic_store(&s_arm, true); }

static void port_starts(void) { pthread_create(&s_line, NULL, line, NULL); }

const hosted_port_t hosted_port = {
    .bus = { .reg_read = c6_reg_read, .reg_write = c6_reg_write, .data_read = c6_data_read, .data_write = c6_data_write },
    .reset = port_reset, .arm = port_arm,
};
