/* A chip header for the compile check of the Arm half only: two cores, the core number from a variable. */
#ifndef DUNEOS_DSCHED_CHIP_H
#define DUNEOS_DSCHED_CHIP_H

#define DSCHED_CHIP_CORES 2u

extern unsigned dsched_compile_core;
static inline unsigned dsched_port_core_id(void) { return dsched_compile_core; }
#define dsched_port_core_id dsched_port_core_id

#endif
