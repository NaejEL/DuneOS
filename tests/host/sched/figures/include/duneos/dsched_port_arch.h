/* The port constants of the size figures (figures.py): a header only, nothing links. The number of cores
 * comes from the build, -DFIG_CORES=1|2. The context size is a typical 32-bit register frame. */
#ifndef DUNEOS_DSCHED_PORT_ARCH_H
#define DUNEOS_DSCHED_PORT_ARCH_H

#define DSCHED_NUM_CORES       FIG_CORES
#define DSCHED_PORT_CTX_BYTES  128u
#define DSCHED_STACK_ALIGN     16u

#endif
