#pragma once

/*
 * /dev/lircN — raw infrared receive, LIRC mode2 (ADR 019). /dev/lirc0 is the
 * infrared node; /dev/lirc1, on a board whose CC1101 wires GDO2, is the same
 * format for the chip's demodulated output (ADR 071). LIRC_GET_FEATURES reports
 * LIRC_CAN_REC_MODE2, plus LIRC_CAN_SEND_PULSE where the board wires GDO0; the
 * receive timeout defaults to LIRC_DUNEOS_TIMEOUT_MAX_US so a silence longer
 * than that bound arrives as one space of that length; it wakes a reader once
 * 128 words are queued even when the line never idles, and a ring overrun
 * queues one LIRC_MODE2_OVERFLOW word and capture resumes as the reader drains.
 * Opened for writing it claims a carrier-less transmitter on GDO0: one write()
 * of mode2 words is one transmission of any length (a run of 32768 us or more
 * is split, never clamped), blocking until it is on the wire; there is no
 * carrier or duty ioctl. It opens at the same time as /dev/lirc0.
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
 * Transmit (IR-02) is the mirror on the same node, on a board whose ir:
 * declares tx_pin: open() with write access claims the RMT transmitter, write()
 * emits one frame of mode2 words modulated at the carrier LIRC_SET_SEND_CARRIER
 * / LIRC_SET_SEND_DUTY_CYCLE set (default 38 kHz, 33 %), and LIRC_GET_FEATURES
 * adds LIRC_CAN_SEND_PULSE. On a board with no tx_pin, LIRC_GET_FEATURES reports
 * LIRC_CAN_REC_MODE2 only and write() returns ENODEV.
 *
 *   int fd = open(DUNEOS_IR_DEV, O_WRONLY);
 *   uint32_t f[] = { LIRC_MODE2_PULSE | 9000, LIRC_MODE2_SPACE | 4500, ... };
 *   write(fd, f, sizeof(f));              // one frame, blocks until sent
 *
 * Deviations from Linux, named here as ADR 019 requires:
 *  - ioctl numbers keep Linux's type ('i') and number but drop the _IOR/_IOW
 *    direction and size bits. The devfs ioctl callback takes an `int cmd`, and
 *    the Linux encodings (0x80046900...) do not fit a positive int.
 *  - write() takes the same LIRC_MODE2-tagged uint32_t words read() returns and
 *    the SDK encoder emits, not Linux's bare `unsigned int` µs durations (an
 *    untagged alternating pulse/space buffer). The tag is symmetric with the RX
 *    path; a TIMEOUT / OVERFLOW tag on write() is ignored.
 *  - mode2 only: no scancode mode, no carrier report on receive
 *    (LIRC_MODE2_FREQUENCY), no LIRC_GET_MIN/MAX_TIMEOUT. The timeout range is
 *    the pair of constants below instead; the send carrier/duty range likewise.
 *  - One opener at a time; a second open() fails with EBUSY.
 *  - The receive timeout, send carrier and duty return to their defaults at
 *    every open().
 */

#include <stdint.h>

extern int ioctl(int fd, unsigned long request, ...);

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

#define LIRC_MODE_PULSE      0x00000002u
#define LIRC_MODE_MODE2      0x00000004u
#define LIRC_CAN_REC_MODE2   (LIRC_MODE_MODE2 << 16)
/* Linux keeps the send flags in the low bits (LIRC_MODE2SEND is the identity),
 * so they never collide with the receive flags above. */
#define LIRC_CAN_SEND_PULSE  (LIRC_MODE_PULSE)

/* arg: uint32_t * in every case. */
#define LIRC_GET_FEATURES         0x6900 /* out: REC_MODE2 [| CAN_SEND_PULSE] */
#define LIRC_GET_REC_MODE         0x6902 /* out: LIRC_MODE_MODE2              */
#define LIRC_SET_SEND_CARRIER     0x6913 /* in: Hz, EINVAL outside the range  */
#define LIRC_SET_SEND_DUTY_CYCLE  0x6915 /* in: percent, EINVAL outside 1..99 */
#define LIRC_SET_REC_TIMEOUT      0x6918 /* in: µs, EINVAL outside the range  */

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

/* Send carrier: consumer IR runs 30..60 kHz (NEC/SIRC 38..40, RC5 36); the
 * range is kept a touch wider so a Flipper `raw` record's frequency is not
 * rejected. Duty is a percentage, Flipper's own default being 33 %. */
#define LIRC_DUNEOS_CARRIER_MIN_HZ      20000u
#define LIRC_DUNEOS_CARRIER_MAX_HZ      60000u
#define LIRC_DUNEOS_CARRIER_DEFAULT_HZ  38000u
#define LIRC_DUNEOS_DUTY_MIN_PCT        1u
#define LIRC_DUNEOS_DUTY_MAX_PCT        99u
#define LIRC_DUNEOS_DUTY_DEFAULT_PCT    33u
