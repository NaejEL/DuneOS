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
 *   v_cmd_max     m/s at a full speed command, 0.05..1 (default 0.12, 43 % of the top speed the drive reaches; held below half of it whatever is saved)
 *   w_cmd_max     rad/s at a full turn command, 0.2..4
 *   dz_factor     dead-zone compensation factor, 0..3 (0 = no lift)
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
 *   gain          percent of the balance gains, fixed for the run, 30..200 (default 100)
 *   arm_speed     m/s of wheel speed it arms below, 0.01..1 (default 0.1)
 *   ramp          seconds the output takes to come up after arming, 0.05..2 (default 0.25)
 *   hot_time      seconds at the speed ceiling with the lean still before the robot counts as lifted, 0.1..5 (default 0.5); 4 times that for any other saturation
 *   runaway       percent of the top speed that counts as too fast, 50..100 (default 90)
 *   dt_max        control periods a late step may last before it is a fall, 1.5..10 (default 10)
 *   i2c_fail      failed bus reads in a row before it is a fall, 1..20 (default 10)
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
 *   k_pos k_vel k_lean k_rate k_prev   percent of the solved gain of one term (position, speed, lean, lean rate, previous output),
 *                 0..300 (default 60, 75, 32, 28, 52, found on the robot); on top of `gain`, fixed for the run
 *   rearm         0 or 1: with 0 the first fall disables the motors for the rest of the run, and only a new start by the person arms again (default 1)
 *   max_run_s     seconds of balancing, all armings together, after which the run is closed (motors stopped, no arming again, recording ended), 0..600, 0 is no limit (default 0)
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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
    int             gain_pct;
    int             arm_speed_mmps;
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
    int             k_milli[5];        /* percent of the solved gain of each term, in thousandths */
    int             max_run_s;
    int             rearm;             /* 0: the first fall takes the motors off for good, only a new start arms again */
} bala_conf_t;

/* A config with every value at its longest form is shorter than this. */
#define BALA_CONF_TEXT_MAX 1536

#define BALA_REMOTE_PORT_DEFAULT 80

bala_conf_t bala_conf_default(void);

/* Applies `text` over *c. Returns the number of lines rejected (bad syntax, bad value). */
int bala_conf_parse(bala_conf_t *c, const char *text);

/* The same, with the key of every rejected line (a line with no `=` is "line") written to `names`, comma separated and
 * cut when it does not fit. */
int bala_conf_parse_named(bala_conf_t *c, const char *text, char *names, size_t n);

/* What the app does with the file it reads at launch, `len` bytes of NUL-terminated `text`. A file over
 * BALA_CONF_TEXT_MAX bytes, or whose last line has no newline (a write that was cut), is refused as a whole: *c is
 * left as it was, the result is -E2BIG or -EILSEQ. Otherwise the lines are applied and the result is how many were
 * rejected. `note` (n bytes) says in words what was refused or rejected, and is empty when all was applied. */
int bala_conf_load(bala_conf_t *c, const char *text, size_t len, char *note, size_t n);

/* The file's text, NUL-terminated. Bytes written (without the NUL), or -ENOSPC. */
int bala_conf_write(const bala_conf_t *c, char *buf, size_t n);

/* Saving is refused while arming or balancing. */
bool bala_conf_save_allowed(bool arming_or_running);

/* True once the motors have been on for max_run_s seconds in total (on_ms, in milliseconds); never when max_run_s is 0. */
/* What a load that said something means for the launch: true when the motors must stay off until the person enables them
 * by hand. `rc` is the bala_conf_load result (or a negative errno when the file existed and could not be read), `note` the
 * text it wrote. `say` gets the screen line in plain words. */
bool bala_conf_blocks_launch(int rc, const char *note, char *say, size_t n);
bool bala_conf_limit_reached(const bala_conf_t *c, uint32_t on_ms);
