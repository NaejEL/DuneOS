/*
 * The simulator's port constants (tests/host/sched/sim). One host thread plays N virtual cores;
 * the number comes from the build: -DDSCHED_SIM_CORES=1|2|4.
 */
#ifndef DUNEOS_DSCHED_PORT_ARCH_H
#define DUNEOS_DSCHED_PORT_ARCH_H

#ifndef DSCHED_SIM_CORES
#define DSCHED_SIM_CORES 2
#endif

#define DSCHED_NUM_CORES       DSCHED_SIM_CORES
#define DSCHED_PORT_CTX_BYTES  1536u   /* the simulator keeps a ucontext_t at the top of each stack */
#define DSCHED_STACK_ALIGN     16u

#endif
