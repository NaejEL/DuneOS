/* dsched_posix.h — runs the scheduler core on the PC. Link with -pthread and DSCHED_POSIX_WRAPS (posix.mk). */
#ifndef DUNEOS_DSCHED_POSIX_H
#define DUNEOS_DSCHED_POSIX_H

#include "duneos/dsched.h"

/* Initialises the scheduler with `hooks`, calls setup(arg) (it makes the first tasks with
 * dsched_task_init(), nothing runs yet), starts the other cores on host threads and becomes core 0.
 * Never returns: a task ends the program with dsched_posix_exit(). */
void dsched_posix_run(const dsched_hooks_t *hooks, void (*setup)(void *arg), void *arg)
    __attribute__((noreturn));

/* Ends the whole process at once, from any task, flushing stdout first. */
void dsched_posix_exit(int code) __attribute__((noreturn));

/* Test only: moves the clock forward so that dsched_port_now_us() returns `now_us` at this call and goes on
 * at the real rate. Panics when it would go back. Call it with no timer armed on any core. */
void dsched_posix_set_clock(uint64_t now_us);

/* The host thread's own number for diagnostics: 0..DSCHED_NUM_CORES-1, or -1 outside a core. */
int dsched_posix_core(void);

#endif
