/*
 * contract_pc.c — the port-contract suite on the PC port (lib/sched/port/posix): one host thread per core,
 * DSCHED_POSIX_CORES picks 1 or 2.
 */
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#include "contract.h"
#include "dsched_posix.h"

const int contract_lock_handoff_required = 0;
const unsigned contract_lock_handoff_misses_allowed = 0u;
const unsigned contract_lock_iters = 1000000u;
const int contract_timer_unmask_sync = 1;
const uint64_t contract_hang_us = 30u * 1000u * 1000u;

void contract_beat(void)
{
}

void contract_test_started(const char *name)
{
    (void)name;
}

void contract_puts(const char *s)
{
    fputs(s, stdout);
    fflush(stdout);
}

void contract_hang_dump(void)
{
    char cmd[256];
    char line[512];
    snprintf(cmd, sizeof cmd,
             "for t in /proc/%d/task/*; do grep -E '^(Name|State|SigPnd|ShdPnd|SigBlk)' $t/status | tr '\\n' ' '; cat $t/wchan; echo -n ' '; cat $t/syscall; done",
             (int)getpid());
    FILE *d = popen(cmd, "r");
    if (d == NULL) {
        return;
    }
    while (fgets(line, sizeof line, d) != NULL) {
        contract_puts(line);
    }
    pclose(d);
}

uint64_t contract_wall_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

void contract_exit(int rc)
{
    dsched_posix_exit(rc);
}

void contract_clock_set(uint64_t now_us)
{
    dsched_posix_set_clock(now_us);
}

int main(void)
{
    alarm(200);
    dsched_posix_run(NULL, NULL, NULL);
}
