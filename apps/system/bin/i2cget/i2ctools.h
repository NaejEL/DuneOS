#pragma once

/*
 * The part of i2cget, i2cset and i2ctransfer that needs neither the kernel nor libdune: their
 * arguments, the messages they send and the text they print, so the host suite runs the shipped
 * code (tests/host/test_i2c_tools.c). Each command is one function; the three bins link this
 * file and the linker keeps only the one they call.
 *
 * The syntax and the texts are i2c-tools'. Named deviations: `-y` is required (a bin has no
 * terminal to ask on, as i2cdetect); `-f` is accepted and changes nothing (no kernel driver
 * claims an address here); numbers are read as strtol with base 0 (0x hex, leading 0 octal, else decimal); a bus is a number, never a name;
 * SMBus block mode, PEC, `-m`, `-r` and `-v` are refused by name.
 */

#include <stdint.h>

#include <duneos/i2c_ioctl.h>

#define I2CT_MAX_BYTES 32
#define I2CT_MAX_MSGS  8
#define I2CT_BUS_MAX   7

/* Everything the commands do outside their own memory. `xfer` is one transfer: the driver combines only a write then a read at one address (repeated START), any
 * other sequence gets a STOP between messages. 0, or -errno. */
typedef struct {
    int  (*open_bus)(void *ctx, int bus);
    int  (*xfer)(void *ctx, struct i2c_msg *msgs, unsigned n);
    void (*out)(void *ctx, const char *text);
    void (*err)(void *ctx, const char *text);
    void  *ctx;
} i2ct_io_t;

/* argv[0] is the command name. Return the exit status: 0, 1 for a refused line or a failed
 * write or transfer, 2 for a failed read (i2cget). Nothing is sent for a refused line. */
int i2cget_main(int argc, char **argv, const i2ct_io_t *io);
int i2cset_main(int argc, char **argv, const i2ct_io_t *io);
int i2ctransfer_main(int argc, char **argv, const i2ct_io_t *io);

/* "0x1F", decimal, or octal with a leading 0 as strtol does with base 0, the whole string, at most `max`. 0 on success, -EINVAL otherwise. */
int i2ct_parse_num(const char *s, uint32_t max, uint32_t *out);

/* A register put on the wire: one byte, or two high byte first when `reg16`. Returns the length. */
int i2ct_reg_bytes(uint16_t reg, int reg16, uint8_t out[2]);

#define I2CT_ADDR_MIN 0x08
#define I2CT_ADDR_MAX 0x77
