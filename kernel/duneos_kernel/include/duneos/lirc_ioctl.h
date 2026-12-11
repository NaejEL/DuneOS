#pragma once

/*
 * /dev/lircN — raw infrared receive, LIRC mode2 (ADR 019).
 *
 * read() returns whole uint32_t samples, one per pulse or space, as Linux
 * <linux/lirc.h> mode2 does: the type in the top byte, the duration in
 * microseconds in LIRC_VALUE_MASK. A frame ends with one LIRC_MODE2_TIMEOUT
 * sample once the line has idled for the receive timeout; a ring overrun ends
 * the frame with one LIRC_MODE2_OVERFLOW sample instead, and the rest of that
 * frame is dropped. read() blocks until a sample is queued, returns EAGAIN
 * with O_NONBLOCK, and the node is select()able.
 *
 *   int fd = open(DUNEOS_IR_DEV, O_RDONLY | O_NONBLOCK);
 *   uint32_t s[64];
 *   ssize_t n = read(fd, s, sizeof(s));   // n / 4 samples
 *
 * Deviations from Linux, named here as ADR 019 requires:
 *  - ioctl numbers keep Linux's type ('i') and number but drop the _IOR/_IOW
 *    direction and size bits. The devfs ioctl callback takes an `int cmd`, and
 *    the Linux encodings (0x80046900...) do not fit a positive int.
 *  - Only receive in mode2 exists: no transmit, no scancode mode, no carrier
 *    report (LIRC_MODE2_FREQUENCY), no LIRC_GET_MIN/MAX_TIMEOUT. The timeout
 *    range is the pair of constants below instead.
 *  - One opener at a time; a second open() fails with EBUSY.
 *  - The receive timeout returns to its default at every open().
 */

#include <stdint.h>

#define LIRC_MODE2_SPACE     0x00000000u
#define LIRC_MODE2_PULSE     0x01000000u
#define LIRC_MODE2_TIMEOUT   0x03000000u
#define LIRC_MODE2_OVERFLOW  0x04000000u

#define LIRC_VALUE_MASK      0x00FFFFFFu
#define LIRC_MODE2_MASK      0xFF000000u

#define LIRC_VALUE(val)      ((val) & LIRC_VALUE_MASK)
#define LIRC_MODE2(val)      ((val) & LIRC_MODE2_MASK)
#define LIRC_IS_PULSE(val)   (LIRC_MODE2(val) == LIRC_MODE2_PULSE)
#define LIRC_IS_SPACE(val)   (LIRC_MODE2(val) == LIRC_MODE2_SPACE)
#define LIRC_IS_TIMEOUT(val) (LIRC_MODE2(val) == LIRC_MODE2_TIMEOUT)
#define LIRC_IS_OVERFLOW(val) (LIRC_MODE2(val) == LIRC_MODE2_OVERFLOW)

#define LIRC_MODE_MODE2      0x00000004u
#define LIRC_CAN_REC_MODE2   (LIRC_MODE_MODE2 << 16)

/* arg: uint32_t * in every case. */
#define LIRC_GET_FEATURES    0x6900   /* out: LIRC_CAN_REC_MODE2            */
#define LIRC_GET_REC_MODE    0x6902   /* out: LIRC_MODE_MODE2               */
#define LIRC_SET_REC_TIMEOUT 0x6918   /* in: µs, EINVAL outside the range   */

/* The upper bound is the RMT idle-threshold field: 15 bits of 1 µs ticks.
 *
 * The RMT ends a capture on a run of EITHER level lasting the timeout, so the
 * default must exceed NEC's 9 ms leading mark (11.25 ms at +25 %), the longest
 * run inside any frame decoded here. 12 ms also stays below the 15 ms minimum
 * gap between SIRC15 repeats. SIRC20 repeats can be as close as 6.6 ms, which
 * no timeout above 9 ms separates: they share one capture, and the decoder
 * cuts it at the first space longer than any in-frame space (ir_decode.c). */
#define LIRC_DUNEOS_TIMEOUT_MIN_US     1000u
#define LIRC_DUNEOS_TIMEOUT_MAX_US     32767u
#define LIRC_DUNEOS_TIMEOUT_DEFAULT_US 12000u
