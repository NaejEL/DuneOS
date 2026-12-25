/* What the three images of a board session (bringup, contract, conformance) share. */
#ifndef DUNEOS_BOARD_COMMON_H
#define DUNEOS_BOARD_COMMON_H

/* The first lines of an image: its name and build, and for this core the registers the port's rules depend on, read
 * back from the hardware. Any core; core 0 also prints the lock's address. */
void board_describe(unsigned core);

#endif
