#pragma once

#include <stdint.h>

/*
 * The part of `i2c` that needs neither the kernel nor libdune, so the host suite
 * runs the shipped code (tests/host/test_i2c_cli.c): number and argument parsing.
 */

#define I2C_CLI_ADDR_MIN   0x08
#define I2C_CLI_ADDR_MAX   0x77
#define I2C_CLI_BUS_MAX    7
#define I2C_CLI_MAX_BYTES  32

#define I2C_CLI_WATCH_INTERVAL_DEFAULT_MS 50
#define I2C_CLI_WATCH_INTERVAL_MAX_MS     60000
#define I2C_CLI_WATCH_SECONDS_DEFAULT     30
#define I2C_CLI_WATCH_SECONDS_MAX         3600

#define I2C_CLI_USAGE \
    "usage: i2c scan [bus] | read [-w16] <bus> <addr> <reg> [count] |\r\n" \
    "       write [-w16] <bus> <addr> <reg> <byte>... |\r\n" \
    "       watch [-w16] <bus> <addr> [reg] [count] [interval_ms] [seconds]\r\n" \
    "       -w16: the register is 16 bits (0..0xFFFF), sent high byte first"

typedef enum { I2C_CMD_SCAN, I2C_CMD_READ, I2C_CMD_WRITE, I2C_CMD_WATCH } i2c_cmd_t;

typedef struct {
    i2c_cmd_t cmd;
    uint8_t   bus;
    uint8_t   addr;
    uint16_t  reg;
    uint8_t   reg16;                      /* 1: reg goes on the wire as two bytes, high first */
    uint8_t   has_reg;                    /* watch: 0 is a zero-length probe */
    uint16_t  interval_ms;                /* watch */
    uint16_t  seconds;                    /* watch */
    uint8_t   count;                      /* read: bytes to read           */
    uint8_t   nbytes;                     /* write: bytes after the reg    */
    uint8_t   data[I2C_CLI_MAX_BYTES];
} i2c_args_t;

/* "0x1F" or decimal, whole string, at most `max`. 0 on success, -EINVAL otherwise. */
int i2c_cli_parse_num(const char *s, uint32_t max, uint32_t *out);

/* Puts `reg` on the wire: one byte, or two high byte first when `reg16`. Returns the length. */
int i2c_cli_reg_bytes(uint16_t reg, int reg16, uint8_t out[2]);

/* argv[0] is the command name; "-w16" may stand anywhere after it. 0 on success, -EINVAL on any bad or missing argument. */
int i2c_cli_parse(int argc, char **argv, i2c_args_t *a);
