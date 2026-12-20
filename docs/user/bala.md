# Balancing robot (M5Bala)

`bala` makes an M5Stack Core on an M5Bala base balance on its two wheels. It drives
forward and back, turns, and does a few tricks, among them a 180 degree turn to the right.
It reads the Core's inertial sensor (MPU9250) and the base's wheel encoders over I2C and
drives the two motors at 100 Hz.

It runs on the M5Stack Core with the base plugged in. Without the base the app says so and
exits with the motors at zero.

## Starting it

Pick **bala** in the launcher, or run `bala` from the shell. The motors are **disabled** on
every launch. The first seconds are a calibration of the gyro: keep the robot still.

`bala probe` never drives: it prints whether the sensor and the base answer
(`imu: who=0x71 ok`, `base: ok`). `bala probe --watch <seconds>` prints one line every
100 ms (acceleration, rotation rate, tilt, wheel counts, heading), which is how you check
the signs by hand with the motors off. `bala probe --timing <n>` measures the control cycle.

The app's code is about 35 KB, more than the launcher leaves free in the code pool on the
Core. Run `stop launcher` first and `start launcher` when you are done, for `bala` and for
`bala probe` alike.

## Enabling the motors

Two steps, both on the device, by a person:

1. Open the menu (hold button B) and pick **Enable motors**.
2. Confirm on the second screen with button B.

Enabling is never remembered: the next launch starts disabled again, and no setting or
remote command can enable the motors. The status line always shows the state.

## Balancing

With the motors enabled, hold the robot upright and still. It arms after one second in
which it stays within 3 degrees of upright, turns slower than 10 degrees per second and its
wheels hardly move; any movement inside that second starts the wait again. The wheel output
then ramps up over a quarter of a second.

The robot stops (motors at zero) when it leans past 40 degrees, when the control loop
misses its timing, when the I2C bus fails three times in a row, or when the wheels run away
or the output stays saturated for half a second, which is what happens when it is lifted
off the ground while balancing. A fall can be armed again; a fault needs the app restarted.

## Buttons and menu

| Button | While balancing | In a menu |
| --- | --- | --- |
| A (previous) | trim -0.1 degree | move up |
| C (next) | trim +0.1 degree | move down |
| B (validate) | open the menu | choose |
| Hold B | open the menu | |
| Back (hold A or C) | disable the motors if they are on, else exit | close the menu |

The menu offers **Enable/Disable motors**, **Trim**, **Learn trim**, **Save settings**, the
tricks, **Wheel test** and **Exit**.

## Trim

The balance point of the robot is rarely exactly vertical. Trim moves it in steps of 0.1
degree. **Learn trim** lets the robot slowly shift it by itself while it stands still and
unloaded, by at most 0.2 degree per second and never beyond 10 degrees. The effective
balance point is your trim plus the learned one. **Save settings** writes
`/data/bala/bala.conf`; it is refused while the robot is arming or balancing, and the
motors setting is never read from the file.

## Tricks

Turn right or left by 90 or 180 degrees, spin 360 degrees to the right, and a step forward
or back. A trick starts only while balancing, within 5 degrees of upright and nearly
still, and one at a time; otherwise the screen says why it was refused. A turn follows a
smooth speed profile and ends on the measured heading. A fall, a fault, disabling the
motors or a manual turn aborts it.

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
| A wheel test running | breathing | the marker below |
| Calibrating | breathing, theme colour | the marker below |
| Arming | fills from the bottom as the arming time passes | the marker below |
| Driving | each bar fills with its wheel's share of the command; forward in the theme colour, backward in the opposite hue | the marker below |
| Balancing | tilt gauge, green at the bottom to red at the top, full at 10 degrees from the trim | the marker below |
| Idle, motors enabled | breathing slowly | the marker below |
| Idle, motors disabled | steady, dim | the marker below |

The top pixel of each bar is a marker when it applies: red blinking when the remote connection was lost, amber blinking when the battery is at 25 % or less and discharging, steady when a remote driver is connected. Without a marker it is part of the bar.

The test program `bala_leds` (in the `m5stack-core-led` image, so `bala` itself stays small) checks the lights without ever enabling the motors: `bala_leds demo [--hold <ms>]` walks the states with made-up values, and `bala_leds watch <s> [--off] [--gauge]` follows the live robot. In `bala.conf`, `leds = 0` turns the bars off (default 1) and `led_brightness = 1..100` sets their brightness in percent (default 40). If another app holds the strip, the screen shows `leds: busy` and `bala` retries every 2 seconds. The telemetry line ends with `led=<state>`. `bala_safe` darkens the bars at boot, since a reset leaves the last frame lit.

## Telemetry

While running, `/tmp/bala.txt` holds one line: mode, motors, tilt, trim, heading,
position, speed, both outputs, the longest control cycle, overruns, I2C errors and the
calibration. The file has to exist before `bala` starts, because the app holds a large
memory pool and `/tmp` refuses to create a new file when memory is that low: run
`echo ready > /tmp/bala.txt` first (the app tells you on screen when it cannot write it).
After a fall or a fault, the last two seconds are written to
`/sd/bala/fault-<n>.csv` when an SD card is mounted.
