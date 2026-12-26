#pragma once

/*
 * The part of `i2c_watch` that needs neither the kernel nor libdune, so the host suite runs the
 * shipped code (tests/host/test_i2c_cli.c): its arguments.
 */

#include <stdint.h>

#include "../i2cget/i2ctools.h"

#define I2CW_WATCH_INTERVAL_DEFAULT_MS 50
#define I2CW_WATCH_INTERVAL_MAX_MS     60000
#define I2CW_WATCH_SECONDS_DEFAULT     30
#define I2CW_WATCH_SECONDS_MAX         3600

#define I2CW_USAGE \
    "usage: i2c_watch [-w16] <bus> <addr> [reg] [count] [interval_ms] [seconds]\r\n" \
    "       -w16: the register is 16 bits (0..0xFFFF), sent high byte first\r\n" \
    "       DuneOS tool, not part of i2c-tools"

typedef struct {
    uint8_t   bus;
    uint8_t   addr;
    uint16_t  reg;
    uint8_t   reg16;                      /* 1: reg goes on the wire as two bytes, high first */
    uint8_t   has_reg;                    /* 0 is a zero-length probe */
    uint16_t  interval_ms;
    uint16_t  seconds;
    uint8_t   count;                      /* bytes to read */
} i2cw_args_t;

/* argv[0] is the command name; "-w16" may stand anywhere after it. 0 on success, -EINVAL on any bad or missing argument. */
int i2cw_parse(int argc, char **argv, i2cw_args_t *a);
