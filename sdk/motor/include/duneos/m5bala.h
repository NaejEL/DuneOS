#pragma once

/*
 * libm5bala — the M5Stack Balance base (two motors with encoders) over I2C 0x56.
 *
 * Protocol, measured on the board:
 *   motors   write  00 m0lo m0hi m1lo m1hi        int16 little endian, PWM +-255
 *   counts   write  04, then read 4 bytes          int16 LE e0, e1, cleared on read
 * The counts are encoder ticks since the last read, not a speed. The channels
 * are mirrored: the same PWM sign on both gives e0 < 0 and e1 > 0. The base ignores
 * the register pointer otherwise (every read returns the same 4 bytes, then 0xFF)
 * and keeps its last motor command when nobody talks to it, across an ESP32 reset.
 *
 * Every function takes an open /dev/i2c-N fd and returns 0 or -errno.
 */

#include <stdbool.h>
#include <stdint.h>

#define M5BALA_ADDR       0x56
#define M5BALA_PWM_MAX    255
#define M5BALA_STOP_TRIES 3

/* One read's counts above this are not a robot: 0.3 s at the no-load wheel speed
 * (20 rad/s, 2000 counts per turn: about 1900 counts), plus margin. */
#define M5BALA_COUNT_BOUND  3000

/* Clamp to +-M5BALA_PWM_MAX and write both motors. */
int m5bala_set_motors(int fd, int m0, int m1);

/* Counts since the last read. -EIO for an implausible reply, with *e0 and *e1
 * untouched. */
int m5bala_read_counts(int fd, int *e0, int *e1);

/* 0 when the base answers a read, whatever it says (the counts are cleared); -errno when
 * nothing at 0x56 acknowledges. */
int m5bala_probe(int fd);

/* A reply of four 0xFF bytes, or a count past M5BALA_COUNT_BOUND, is not counts. */
bool m5bala_reply_plausible(const uint8_t raw[4]);

/* Zero both motors, trying up to M5BALA_STOP_TRIES times: 0 at the first success,
 * else the last -errno. */
int m5bala_stop(int fd);

/* The Core's power chip (IP5306) keeps its boost output on, or stops doing so: a read-modify-write
 * of that one bit, verified by a read-back. Returns the bit as it was (0 or 1), or -errno
 * (-EIO when the read-back differs). The caller puts back what it found when it is done. The
 * register constants are from memory and not confirmed: see libm5bala.c. */
int m5bala_boost_keep_on(int fd, bool on);
