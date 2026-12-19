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

#define I2C_CLI_USAGE \
    "usage: i2c scan [bus] | read <bus> <addr> <reg> [count] | write <bus> <addr> <reg> <byte>..."

typedef enum { I2C_CMD_SCAN, I2C_CMD_READ, I2C_CMD_WRITE } i2c_cmd_t;

typedef struct {
    i2c_cmd_t cmd;
    uint8_t   bus;
    uint8_t   addr;
    uint8_t   reg;
    uint8_t   count;                      /* read: bytes to read           */
    uint8_t   nbytes;                     /* write: bytes after the reg    */
    uint8_t   data[I2C_CLI_MAX_BYTES];
} i2c_args_t;

/* "0x1F" or decimal, whole string, at most `max`. 0 on success, -EINVAL otherwise. */
int i2c_cli_parse_num(const char *s, uint32_t max, uint32_t *out);

/* argv[0] is the command name. 0 on success, -EINVAL on any bad or missing argument. */
int i2c_cli_parse(int argc, char **argv, i2c_args_t *a);
