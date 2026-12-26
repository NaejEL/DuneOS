/*
 * The PC port's constants (lib/sched/port/posix). One host thread per core; the number comes from the
 * build: -DDSCHED_POSIX_CORES=1|2|4.
 *
 * DSCHED_PORT_CTX_BYTES is small on purpose: a task runs on a stack the port maps itself (see
 * dsched_port_posix.c), so the stack the caller gives holds the guard words and nothing else of the port.
 */
#ifndef DUNEOS_DSCHED_PORT_ARCH_H
#define DUNEOS_DSCHED_PORT_ARCH_H

#ifndef DSCHED_POSIX_CORES
#define DSCHED_POSIX_CORES 2
#endif

#define DSCHED_NUM_CORES       DSCHED_POSIX_CORES
#define DSCHED_PORT_CTX_BYTES  64u
#define DSCHED_STACK_ALIGN     16u

#endif
