# Balancing robot (M5Bala)

Makes an M5Stack Core on an M5Bala base balance on its two wheels, drive, turn and do a few tricks. It
needs no settings file.

## Example

Check that the sensor and the base answer, with the motors off:

```text
$ service launcher stop
$ bala probe
imu: who=0x71 ok
base: ok
$ service launcher start
```

## How to play

1. Unplug the USB cable and put the robot on the floor. Pick **bala** in the launcher and keep the robot
   still until the screen says **STAND UP**.
2. Hold it upright, steady. After a second of calm the wheels engage: let go.
3. When it falls, the wheels stop. Stand it up again and hold it calm: it starts again by itself.

It only starts from a robot held upright and still, so nothing moves while you carry it. `bala --motors-off`
starts with the motors off.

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

A base or a sensor that does not answer never ends the app: it is tried again every second, with the motors off.
**No SD: not recording** shows when no card was found, **SD recording failed: see dmesg** when the card refused
the file.

## The base button

The base falls asleep after a while without traffic; `bala` keeps it awake. If you switch it off, the screen
shows **BASE ASLEEP**: press the button on the base and the robot goes back to **STAND UP**.

## The balance point

If the robot always drifts to one side, capture where it balances: with the motors **off**, hold
the robot at the angle it balances at and press **C** (next) on the main screen. For
`capture_time` (2 seconds) it averages the lean; if it did not move and the lean is within
`trim_max`, the average becomes the `trim` in `bala.conf` and the learned trim restarts from 0.
The status line says what happened, for instance **capture refused: moving**.

`bala probe` never drives: it prints whether the sensor and the base answer. `bala probe --timing <n>` measures
the control cycle. From a shell, run `stop launcher` first (both do not fit in memory) and `start launcher` after.

## Enabling the motors

If they are off (`--motors-off`, or disabled from the menu), enable them in two steps, both on the device, by a person:

1. Open the menu (hold button B) and pick **Enable motors**.
2. Confirm on the second screen with button B.

Disabling is never remembered as a setting: no `bala.conf` key and no remote command can
enable the motors. The status line always shows the state.

## When it stops by itself

The motors go to zero when the robot leans past 40 degrees, when the sensor or the base has not answered for ten
periods in a row, half a second after the wheels run free because it was lifted, or after two seconds at full force.
A shorter silence only lets the wheels go until the next reading.

Push it gently, or carry it along the floor: it stays where you let it go.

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
`wpa_supplicant &` and `wpa_cli select_network <id>`, or let the board host its own).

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
- The remote shares the robot's memory with the network stack. Without enough free memory the
  row says why (for example `remote: ENOMEM`) and the robot is unaffected.

## Stopping

`service bala stop`, `killall bala` and Ctrl-C all zero the motors before the app ends, and so does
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

`bala_leds demo` walks the lights with the motors off, `bala_leds watch <s>` follows the running robot (both in the `m5stack-core-led` image). `leds = 0` in `bala.conf` turns the bars off, `led_brightness` sets how bright they are.

## Recordings

When a card is in, every run is written to `/sd/bala/<run>-<part>.csv`: the settings, then one row per control
period. `python3 tools/bala_try.py FILE.csv` sums one up on a PC. While the robot runs, the last rows are in
`/tmp/bala.live`: `tail -f /tmp/bala.live`. The format is in [the developer page](DEVELOPING.md).

## Settings: bala.conf

`/data/bala/bala.conf` is optional: `key = value` lines, `#` starts a comment, read once at launch. The menu's
**Save settings** and the balance-point capture write it. If a value is out of range, or the file is over 1536 bytes or
does not end with a newline, the motors stay off at launch and the screen names the bad key; the menu can still enable them.

| Key | Meaning and range |
| --- | --- |
| `rate` | control rate in Hz, 50..200 |
| `fwd up` | board axes of the frame, one of +x -x +y -y +z -z |
| `gyro_sign yaw_sign motor_sign` | +1 or -1 |
| `swap` | 0 or 1 |
| `est` | kalman or comp |
| `learn_trim` | 0 or 1 |
| `trim` | user trim in degrees, within +-trim_max (default 0) |
| `v_cmd_max` | m/s at a full speed command, 0.05..1 (default 0.12) |
| `w_cmd_max` | rad/s at a full turn command, 0.2..4 |
| `dz_factor` | dead-zone compensation factor, 0..3 (default 1.2); 0 adds no lift at all |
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
| `gain` | percent of the balance gains, fixed for the run, 30..200 (default 100) |
| `arm_speed` | m/s of wheel speed it arms below, 0.01..1 (default 0.1) |
| `ramp` | seconds the output takes to come up after arming, 0.05..2 (default 0.25) |
| `hot_time` | seconds with the wheels at full speed and the lean still before the robot counts as lifted, 0.1..5 (default 0.5); saturated in any other way it gets four times as long |
| `runaway` | percent of the top speed that counts as too fast, 50..100 (default 90) |
| `dt_max` | control periods a late step may last before it is a fall, 1.5..10 (default 10) |
| `i2c_fail` | periods in a row without a reading before it is a fall, 1..20 (default 10) |
| `trim_step` | degrees of one trim press, 0.01..1 (default 0.1) |
| `trim_max` | degrees the trim, the learned trim and the capture are bounded by, 1..30 (default 10) |
| `trim_rate` | deg/s the learned trim moves at most, 0.02..2 (default 0.2) |
| `trim_freeze` | degrees of lean from the balance point past which the trim stops learning, unless the robot has stood still for arm_time, 0.5..30 (default 5) |
| `rec_buf_ms` | ms of samples the recording buffer holds, 200..5000 (default 1500) |
| `rec_chunk` | bytes in one write of the recording, 256..2048 (default 1024) |
| `rec_split_kb` | KiB after which a recording continues in a new file, 64..4096 (default 512) |
| `live_kb` | KiB of RAM the live file `/tmp/bala.live` may hold, 0 is off, 0..16 (default 4) |
| `keepalive_ms` | ms between the keep-awake actions, 0 turns both off, 0..10000 (default 500) |
| `keep_mode` | which keep-awake actions run: 1 a zero write to the base, 2 the power chip's boost keep-on (put back at exit), 3 both, 0..3 (default 3) |
| `retry_ms` | ms between tries to reach a silent base or IMU, 200..10000 (default 1000) |
| `capture_time` | ms the robot is held still to capture the balance point, 500..10000 (default 2000) |
| `k_pos` `k_vel` `k_lean` `k_rate` `k_prev` | percent of the solved gain of one term (position, speed, lean, lean rate, previous output), 0..300 (default 60, 75, 32, 28, 52) |
| `rearm` | 0 or 1: with 0 a robot that fell stays off until `bala` is started again (default 1) |
| `max_run_s` | seconds of balancing in all, after which `bala` stops the motors, closes the recording and exits, 0..600; 0 is no limit (default 0) |

## Telemetry

While it runs, `/tmp/bala.txt` holds one line with the state. Create it before (`echo ready > /tmp/bala.txt`): the
app takes its memory first, and `/tmp` may then have no room for a new file.
