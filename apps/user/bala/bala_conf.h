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
 *   trim          user trim in degrees, within +-trim_max (default 0)
 *   v_cmd_max     m/s at a full speed command, 0.05..1
 *   w_cmd_max     rad/s at a full turn command, 0.2..4
 *   dz_factor     dead-zone compensation factor, 0.5..3
 *   cmd_timeout   ms a command source may stay silent, 100..2000
 *   remote        0 or 1, serve the web remote from launch (default 0)
 *   remote_port   TCP port of the web remote, 1..65535 (default 80)
 *   leds          0 or 1: light the LED bars (default 1)
 *   led_brightness  percent of full output, 1..100 (default 40)
 *   arm_lean      degrees from upright the robot arms within, 1..30 (default 10)
 *   arm_rate      deg/s of tilt rate it arms below, 1..60 (default 10)
 *   arm_time      ms it must stay calm to arm, 200..5000 (default 1000)
 *   fall_lean     degrees past which it has fallen, 15..80 (default 40)
 *   calib_still   rad/s of gyro swing a still robot shows, 0.005..1 (default 0.03)
 *   calib_hand    rad/s accepted after 3 tries, held by hand, 0.03..3 (default 0.5)
 *   osc_min       degrees below which a swing is not an oscillation, 0.3..10 (default 1.5)
 *   osc_step      percent the gain keeps on each growing oscillation, 50..100, 100 is off (default 70)
 *   gain          percent of the balance gains, learned and saved, 30..200 (default 100)
 *   arm_speed     m/s of wheel speed it arms below, 0.01..1 (default 0.1)
 *   osc_growth    ratio of a swing to the last one that counts as growing, 1.01..2 (default 1.3)
 *   osc_swings    growing swings in a row that lower the gain, 1..10 (default 2)
 *   osc_half      seconds a half-swing may last and still count, a push or a speed step is slower, 0.1..2 (default 0.5)
 *   gain_min      percent the gain never goes below, 10..100 (default 30)
 *   ramp          seconds the output takes to come up after arming, 0.05..2 (default 0.25)
 *   hot_time      seconds saturated or too fast before it counts as a runaway, 0.1..5 (default 0.5)
 *   runaway       percent of the top speed that counts as too fast, 50..100 (default 90)
 *   dt_max        control periods a late step may last before it is a fall, 1.5..10 (default 2.5)
 *   i2c_fail      failed bus reads in a row before it is a fall, 1..20 (default 3)
 *   trim_step     degrees of one trim press, 0.01..1 (default 0.1)
 *   trim_max      degrees the trim, the learned trim and the capture are bounded by, 1..30 (default 10)
 *   trim_rate     deg/s the learned trim moves at most, 0.02..2 (default 0.2)
 *   trim_freeze   degrees of lean from the balance point past which the trim stops learning, unless the robot has stood still for arm_time, 0.5..30 (default 5)
 *   rec_buf_ms    ms of samples the recording buffer holds, 200..5000 (default 1500)
 *   rec_chunk     bytes in one write of the recording, 256..2048 (default 1024); one write is at most that; a tick makes up to four writes, only while more than a quarter of the ring is waiting
 *   rec_split_kb  KiB after which a recording continues in a new file, 64..4096 (default 512)
 *   live_kb       KiB of RAM the live file /tmp/bala.live may hold, 0 is off, 0..16 (default 4)
 *   keepalive_ms  ms between the keep-awake actions, 0 turns both off, 0..10000 (default 500)
 *   keep_mode     which keep-awake actions run: 1 a zero write to the base, 2 the power chip's boost
 *                 keep-on (put back at exit), 3 both, 0..3 (default 3)
 *   retry_ms      ms between tries to reach a silent base or IMU, 200..10000 (default 1000)
 *   capture_time  ms the robot is held still to capture the balance point, 500..10000 (default 2000)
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
    int             arm_lean_mdeg;
    int             arm_rate_mdps;
    int             arm_time_ms;
    int             fall_lean_mdeg;
    int             calib_still_mrads;
    int             calib_hand_mrads;
    int             osc_min_mdeg;
    int             osc_step_pct;
    int             gain_pct;
    int             arm_speed_mmps;
    int             osc_growth_milli;
    int             osc_swings;
    int             osc_half_ms;
    int             gain_min_pct;
    int             ramp_ms;
    int             hot_ms;
    int             runaway_pct;
    int             dt_max_milli;      /* control periods, in thousandths */
    int             i2c_fail_max;
    int             trim_step_mdeg;
    int             trim_max_mdeg;
    int             trim_rate_mdps;
    int             trim_freeze_mdeg;
    int             rec_buf_ms;
    int             rec_chunk;
    int             rec_split_kb;
    int             live_kb;
    int             keepalive_ms;
    int             keep_mode;
    int             retry_ms;
    int             capture_time_ms;
} bala_conf_t;

/* A config with every value at its longest form is shorter than this. */
#define BALA_CONF_TEXT_MAX 1536

#define BALA_REMOTE_PORT_DEFAULT 80

bala_conf_t bala_conf_default(void);

/* Applies `text` over *c. Returns the number of lines rejected (bad syntax, bad value). */
int bala_conf_parse(bala_conf_t *c, const char *text);

/* The file's text, NUL-terminated. Bytes written (without the NUL), or -ENOSPC. */
int bala_conf_write(const bala_conf_t *c, char *buf, size_t n);

/* Saving is refused while arming or balancing. */
bool bala_conf_save_allowed(bool arming_or_running);
