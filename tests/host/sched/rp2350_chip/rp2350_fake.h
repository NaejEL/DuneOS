/* The SIO register accessor of the host test: every access goes through the model of test_dsched_rp2350.c. */
#ifndef DUNEOS_RP2350_FAKE_H
#define DUNEOS_RP2350_FAKE_H

#include <stdint.h>

volatile uint32_t *fake_sio_reg(unsigned off);
#define RP2350_SIO(off) (*fake_sio_reg(off))


extern unsigned fake_fences;
#define RP2350_SIO_FENCE() (fake_fences++)

#endif
