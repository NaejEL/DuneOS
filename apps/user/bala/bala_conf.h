#pragma once

/*
 * /data/bala/bala.conf: `key = value` lines, `#` comments. Pure parser and writer.
 *
 * Values are kept as integers in thousandths (milli) so that writing then parsing
 * returns exactly what was written. Unknown keys are ignored; a value out of range
 * is rejected and the previous value kept. No key enables the motors: `motors = 1`
 * is an unknown key like any other, and enabling stays a person at the device.
 *
 *   rate          control rate in Hz, 50..200
 *   fwd up        board axes of the frame, one of +x -x +y -y +z -z
 *   gyro_sign yaw_sign motor_sign   +1 or -1
 *   swap          0 or 1
 *   est           kalman or comp
 *   learn_trim    0 or 1
 *   trim          user trim in degrees, +-10
 *   v_cmd_max     m/s at a full speed command, 0.05..1
 *   w_cmd_max     rad/s at a full turn command, 0.2..4
 *   dz_factor     dead-zone compensation factor, 0.5..3
 *   cmd_timeout   ms a command source may stay silent, 100..2000
 *   remote        0 or 1, serve the web remote from launch (default 0)
 *   remote_port   TCP port of the web remote, 1..65535 (default 80)
 *   leds          0 or 1: light the LED bars (default 1)
 *   led_brightness  percent of full output, 1..100 (default 40)
 */

#include <stdbool.h>
#include <stddef.h>

#include "bala_est.h"
#include "bala_frame.h"

typedef struct {
    int             rate_hz;
    bala_frame_t    frame;
    bala_est_kind_t est;
    bool            learn_trim;
    int             trim_mdeg;
    int             v_cmd_mmps;
    int             w_cmd_mrads;
    int             dz_factor_milli;
    int             cmd_timeout_ms;
    bool            remote;
    int             remote_port;
    bool            leds;
    int             led_brightness;   /* percent of the strip's full output */
} bala_conf_t;

#define BALA_REMOTE_PORT_DEFAULT 80

bala_conf_t bala_conf_default(void);

/* Applies `text` over *c. Returns the number of lines rejected (bad syntax, bad value). */
int bala_conf_parse(bala_conf_t *c, const char *text);

/* The file's text, NUL-terminated. Bytes written (without the NUL), or -ENOSPC. */
int bala_conf_write(const bala_conf_t *c, char *buf, size_t n);

/* Saving is refused while arming or balancing. */
bool bala_conf_save_allowed(bool arming_or_running);
