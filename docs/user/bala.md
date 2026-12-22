# Balancing robot (M5Bala)

`bala` makes an M5Stack Core on an M5Bala base balance on its two wheels. It drives
forward and back, turns, and does a few tricks, among them a 180 degree turn to the right.
It reads the Core's inertial sensor (MPU9250) and the base's wheel encoders over I2C and
drives the two motors at 100 Hz.

It runs on the M5Stack Core with the base plugged in. Without the base, or with it asleep, the
screen says **BASE ASLEEP** and the app keeps trying (see below); the motors stay at zero.

## Starting it

Pick **bala** in the launcher. The motors are **enabled** at launch; `bala --motors-off`
starts with them off (for the bench and for scripts). The first
seconds are a calibration of the gyro: keep the robot still.

## How to play

1. Launch **bala** and keep the robot still until the screen says **STAND UP**.
2. Hold it upright, steady, and let go. After a second of calm it arms and balances.
3. When it falls, the wheels stop. Stand it up again and hold it calm: it arms again by itself,
   with no relaunch, whatever stopped it.

The robot only arms from a robot that is held upright and still, so nothing moves while you
carry it to the floor.

## What the screen says

| Headline | What to do |
| --- | --- |
| HOLD STILL | Keep the robot still while the gyro is calibrated |
| STAND UP | Hold it upright and let go |
| ARMING | Keep it upright |
| RUN | Balancing; BACK stops |
| FALLEN | Stand it up to try again |
| MOTORS OFF | OK opens the menu: Enable motors |
| BASE ASLEEP | Press the button on the base |
| SENSOR PROBLEM | The sensor is not answering; it is retried |

A base or a sensor that does not answer never ends the app: it is retried every `retry_ms`
(1 second) and the motors stay off until it answers. A second line, **No SD: not recording**,
shows when no card was found, and **SD recording failed: see klog** when the card is there but
the recording could not start or stopped on an error (a card that takes the directory but does not
keep it, a full card). The live file `/tmp/bala.live` keeps being fed in both cases.

## The base button

The M5Bala base falls asleep after a while without traffic. While `bala` runs it does two
things every `keepalive_ms` (500 ms, 0 turns both off), in every mode and also with the motors
off, so it stays awake: it writes to the base, and it asks the Core's power chip to keep its
boost output on (put back when `bala` exits). `keep_mode` chooses: 1 the write, 2 the power
chip, 3 both (default), 0 neither. If the base is switched off with its button, the screen shows **BASE ASLEEP**:
press the button on the base again and the robot reaches **STAND UP** without a relaunch.

## The balance point

If the robot always drifts to one side, capture where it balances: with the motors **off**, hold
the robot at the angle it balances at and press **C** (next) on the main screen. For
`capture_time` (2 seconds) it averages the lean; if it did not move and the lean is within
`trim_max`, the average becomes the `trim` in `bala.conf` and the learned trim restarts from 0.
The status line says what happened, for instance **capture refused: moving**.

`bala probe` never drives: it prints whether the sensor and the base answer
(`imu: who=0x71 ok`, `base: ok`). `bala probe --timing <n>` measures the control cycle.

The app's code is about 47 KB, more than the launcher leaves free in the code pool on the
Core, so bala is started from the launcher: the launcher exits and gives its code back before
`bala` starts, and comes back when `bala` exits. A script or a shell session that runs `bala`
or `bala probe` runs `stop launcher` first and `start launcher` when it is done.

## Enabling the motors

If they are off (`--motors-off`, or disabled from the menu), enable them in two steps, both on the device, by a person:

1. Open the menu (hold button B) and pick **Enable motors**.
2. Confirm on the second screen with button B.

Disabling is never remembered as a setting: no `bala.conf` key and no remote command can
enable the motors. The status line always shows the state.

## Balancing

With the motors enabled, hold the robot upright and still. It arms after one second in
which it stays within 3 degrees of upright, turns slower than 10 degrees per second and its
wheels hardly move; any movement inside that second starts the wait again. The wheel output
then ramps up over a quarter of a second.

The robot stops (motors at zero) when it leans past 40 degrees, when the control loop
misses its timing, when the I2C bus fails three times in a row, or when the wheels run away
or the output stays saturated for half a second, which is what happens when it is lifted
off the ground while balancing. Whatever stopped it, standing the robot up and holding it calm again arms it again: nothing needs a relaunch.

## Buttons and menu

| Button | While balancing | In a menu |
| --- | --- | --- |
| A (previous) | trim -0.1 degree | move up |
| C (next) | trim +0.1 degree | move down |
| B (validate) | open the menu | choose |
| Hold B | open the menu | |
| Back (hold A or C) | disable the motors if they are on, else exit | close the menu |

The menu offers **Enable/Disable motors**, **Trim**, **Learn trim**, **Save settings**, **Remote**
and **Exit**.

## Trim

The balance point of the robot is rarely exactly vertical. Trim moves it in steps of 0.1
degree. **Learn trim** lets the robot slowly shift it by itself while it stands still and
unloaded, by at most 0.2 degree per second and never beyond 10 degrees. The effective
balance point is your trim plus the learned one. **Save settings** writes
`/data/bala/bala.conf`; it is refused while the robot is arming or balancing, and the
motors setting is never read from the file.

## Tricks

The phone remote (below) offers turns by 90 or 180 degrees, a 360 degree spin and a step
forward or back; the menu on the robot does not. A trick starts only while balancing, within 5 degrees of upright and nearly
still, and one at a time; otherwise the screen says why it was refused. A turn follows a
smooth speed profile and ends on the measured heading. A fall, a fault, disabling the
motors or a manual turn aborts it.

## Drive from a phone or a PC

`bala --remote` (or the **Remote: off** entry of the menu) serves a control page on the robot's own
network address, whatever network the board is on. It never joins or creates a network:
put the phone or PC on the network the board is already on (start WiFi first, for example
`run -b wifi_daemon` and `iw join <ssid>`, or let the board host its own).

1. Start the remote. The screen shows a line like `http://192.168.1.23/?k=7QXM2P4Z`, and the
   same line is printed once on the console. `--port <n>` serves on another port; the URL
   then carries `:<n>`.
2. Open that URL on the phone or PC. The page has a drive pad, a stop button, the tricks
   (turn right or left 90 or 180 degrees, spin, a step forward or back) and the robot's tilt,
   mode and battery.
3. Hold the pad to drive; release it and the robot stops. **Stop** stops at once.

What happens when the link goes away: the robot stands still and keeps balancing. Every
request the page sends is also a heartbeat, so closing the tab, locking the phone or
leaving the network stops the command within 0.3 s.

- **The motors are enabled on the robot only.** The page has no button for it and no
  remote command can do it; the remote only sends speed, turn and tricks.
- The token in the URL is new each time the remote starts. Anyone who has the URL can drive
  while the remote is on, so keep it to yourself and turn the remote off when you are done.
- One person drives at a time. A second browser is told "another client is driving" until
  the first has been silent for 2 s.
- Five wrong tokens in 10 s lock every client out for 10 s, the right token included.
- The remote works beside WiFi on the M5Stack Core: the app's code sits in the part of the Core's memory that data cannot use, so it fits next to the station connection. Join the Core to your network with `iw join` first, then start `bala --remote`.
- The remote shares the robot's memory with the network stack. Without enough free memory the
  row says why (for example `remote: ENOMEM`) and the robot is unaffected.

The remote can also be tried without a browser: `test_bala_remote --host <addr> --token <t>
--pattern status|drive|badtoken|second` on another DuneOS board prints the answers and latency it saw.

## Stopping

`stop bala`, `kill bala` and Ctrl-C all zero the motors before the app ends, and so does
Back. A one-shot service, `bala_safe`, runs at every boot and zeroes the base if one
answers, so a reset does not leave the wheels running.

What the app cannot cover: after a crash or a forced stop the base keeps its last command.
The wheels stop when the robot is lifted and the app is started again and Back is pressed,
or when the board is reset.

## What the lights mean

On a base with LED bars, `bala` lights them from the robot's state. The bottom of each bar is the end nearest the wheels.

| State | Both bars | Top pixel |
| --- | --- | --- |
| Fault, failed start or unusable gains | red, blinking fast | none |
| Fallen | amber, blinking slowly | none |
| Calibrating | breathing, theme colour | the marker below |
| Arming | fills from the bottom as the arming time passes | the marker below |
| Driving | each bar fills with its wheel's share of the command; forward in the theme colour, backward in the opposite hue | the marker below |
| Balancing | tilt gauge, green at the bottom to red at the top, full at 10 degrees from the trim | the marker below |
| Idle, motors enabled | breathing slowly | the marker below |
| Idle, motors disabled | steady, dim | the marker below |

The top pixel of each bar is a marker when it applies: red blinking when the remote connection was lost, amber blinking when the battery is at 25 % or less and discharging, steady when a remote driver is connected. Without a marker it is part of the bar.

The test program `bala_leds` (in the `m5stack-core-led` image, so `bala` itself stays small) checks the lights without ever enabling the motors: `bala_leds demo [--hold <ms>]` walks the states with made-up values, and `bala_leds watch <s> [--off] [--gauge]` follows the live robot. In `bala.conf`, `leds = 0` turns the bars off (default 1) and `led_brightness = 1..100` sets their brightness in percent (default 40). If another app holds the strip, the screen shows `leds: busy` and `bala` retries every 2 seconds. The telemetry line ends with `led=<state>`. `bala_safe` darkens the bars at boot, since a reset leaves the last frame lit.

## Recordings on the SD card

When a card is in, every run is written to `/sd/bala/<run>-<part>.csv` from launch to exit: one
row per control period (lean, rate, position, speed, the commands, the gain, the trim, the loop
time), a header with the whole `bala.conf`, the build and the gains, and a last line
`# end rows=<n> drops=<n>` (`drops` counts rows the card was too slow to take). A long run
continues in the next part (`-1`, `-2`...) at `rec_split_kb`. Without a card, `bala` runs and
writes nothing; the recording never touches the flash.

Read the files from the card on a PC, or on the board with `cat /sd/bala/<run>-<part>.csv`. A
file without its `# end` or `# cont` last line was cut short.

### Live data

The same rows are also kept in a small file in RAM, `/tmp/bala.live`, so they can be followed
while the robot runs. `bala` creates it when it starts and removes it when it exits. Start `bala`, then in a second shell:

    tail -f /tmp/bala.live

When the file reaches `live_kb` it starts over with the newest rows, and `tail -f` carries on.
`live_kb = 0` turns it off. `/tmp` grows a file only while the free memory stays above its
reserve, and `bala` has taken its memory pool by then: if the file gets no room, the klog says
`bala: live file: no room in /tmp` and the recording on the card is not affected. Creating the
file first (`echo ready > /tmp/bala.live`, before the launch) gives it its first chunk.

## Settings: bala.conf

`/data/bala/bala.conf` holds `key = value` lines; `#` starts a comment, an unknown key is
ignored, a value out of its range is rejected and the previous one kept. The menu's **Save
settings** and the balance-point capture write it, never while arming or balancing.

| Key | Meaning and range |
| --- | --- |
| `rate` | control rate in Hz, 50..200 |
| `fwd up` | board axes of the frame, one of +x -x +y -y +z -z |
| `gyro_sign yaw_sign motor_sign` | +1 or -1 |
| `swap` | 0 or 1 |
| `est` | kalman or comp |
| `learn_trim` | 0 or 1 |
| `trim` | user trim in degrees, within +-trim_max (default 0) |
| `v_cmd_max` | m/s at a full speed command, 0.05..1 |
| `w_cmd_max` | rad/s at a full turn command, 0.2..4 |
| `dz_factor` | dead-zone compensation factor, 0.5..3 |
| `cmd_timeout` | ms a command source may stay silent, 100..2000 |
| `remote` | 0 or 1, serve the web remote from launch (default 0) |
| `remote_port` | TCP port of the web remote, 1..65535 (default 80) |
| `leds` | 0 or 1: light the LED bars (default 1) |
| `led_brightness` | percent of full output, 1..100 (default 40) |
| `arm_lean` | degrees from upright the robot arms within, 1..30 (default 10) |
| `arm_rate` | deg/s of tilt rate it arms below, 1..60 (default 10) |
| `arm_time` | ms it must stay calm to arm, 200..5000 (default 1000) |
| `fall_lean` | degrees past which it has fallen, 15..80 (default 40) |
| `calib_still` | rad/s of gyro swing a still robot shows, 0.005..1 (default 0.03) |
| `calib_hand` | rad/s accepted after 3 tries, held by hand, 0.03..3 (default 0.5) |
| `osc_min` | degrees below which a swing is not an oscillation, 0.3..10 (default 1.5) |
| `osc_step` | percent the gain keeps on each growing oscillation, 50..100, 100 is off (default 70) |
| `gain` | percent of the balance gains, learned and saved, 30..200 (default 100) |
| `arm_speed` | m/s of wheel speed it arms below, 0.01..1 (default 0.1) |
| `osc_growth` | ratio of a swing to the last one that counts as growing, 1.01..2 (default 1.3) |
| `osc_swings` | growing swings in a row that lower the gain, 1..10 (default 2) |
| `osc_half` | seconds a half-swing may last and still count as growing, 0.1..2 (default 0.5); a push or a speed step is slower, so it never counts |
| `gain_min` | percent the gain never goes below, 10..100 (default 30) |
| `ramp` | seconds the output takes to come up after arming, 0.05..2 (default 0.25) |
| `hot_time` | seconds saturated or too fast before it counts as a runaway, 0.1..5 (default 0.5) |
| `runaway` | percent of the top speed that counts as too fast, 50..100 (default 90) |
| `dt_max` | control periods a late step may last before it is a fall, 1.5..10 (default 2.5) |
| `i2c_fail` | failed bus reads in a row before it is a fall, 1..20 (default 3) |
| `trim_step` | degrees of one trim press, 0.01..1 (default 0.1) |
| `trim_max` | degrees the trim, the learned trim and the capture are bounded by, 1..30 (default 10) |
| `trim_rate` | deg/s the learned trim moves at most, 0.02..2 (default 0.2) |
| `trim_freeze` | degrees of lean from the balance point past which the trim stops learning, unless the robot has stood still for arm_time, 0.5..30 (default 5) |
| `rec_buf_ms` | ms of samples the recording buffer holds, 200..5000 (default 1500) |
| `rec_chunk` | bytes in one write of the recording, 256..2048 (default 1024); one write is at most that; a tick makes up to four writes, only while more than a quarter of the ring is waiting |
| `rec_split_kb` | KiB after which a recording continues in a new file, 64..4096 (default 512) |
| `live_kb` | KiB of RAM the live file `/tmp/bala.live` may hold, 0 is off, 0..16 (default 4) |
| `keepalive_ms` | ms between the keep-awake actions, 0 turns both off, 0..10000 (default 500) |
| `keep_mode` | which keep-awake actions run: 1 a zero write to the base, 2 the power chip's boost keep-on (put back at exit), 3 both, 0..3 (default 3) |
| `retry_ms` | ms between tries to reach a silent base or IMU, 200..10000 (default 1000) |
| `capture_time` | ms the robot is held still to capture the balance point, 500..10000 (default 2000) |

## Telemetry

While running, `/tmp/bala.txt` holds one line: mode, motors, tilt, trim, heading,
position, speed, both outputs, the longest control cycle, overruns, I2C errors and the
calibration. The file has to exist before `bala` starts, because the app holds a large
memory pool and `/tmp` refuses to create a new file when memory is that low: run
`echo ready > /tmp/bala.txt` first (the app tells you on screen when it cannot write it).
