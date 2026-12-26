# The balancing robot

How [`bala`](https://github.com/NaejEL/DuneOS/blob/main/apps/user/bala/README.md) records its runs, and where its gains come from.

## The recording

`bala` writes each run to `/sd/bala/<run>-<part>.csv`. Each part starts with `#` lines: the run, the whole
`bala.conf`, the build, the rate and the gains in use (`# K`), and `# conf_note` when a setting was refused. Then one row
per control period:

```text
t_ms,mode,fault,lean_cdeg,rate_cdps,pos_mm,vel_mmps,u_l,u_r,c_l,c_r,gain_pct,
trim_user_cdeg,trim_learned_cdeg,cmd_speed,cmd_turn,src,dt_us
```

Angles are in hundredths of a degree, commands in thousandths: `u` before the dead-zone lift, `c` after it. `dt_us` is the
time since the previous row and stops at 65535. The last line is `# cont` when another part follows, else
`# end rows=<n> drops=<n>`; a file with neither was cut short.

The control thread never touches a file: it fills a ring that the interface empties, and a full ring drops the row and
counts it. The file is closed and opened again every second of data, so a power cut loses about a second.

`/tmp/bala.live` holds the same rows in RAM while the app runs, at most `live_kb` KiB; it starts over when it is full and
`tail -f` follows it.

### Reading one

```bash
python3 tools/bala_try.py FILE.csv                    # a file on the PC
python3 tools/bala_try.py --port <port>               # the newest run on the board's card
```

It prints the settings, the time upright, the swing, the vibration, the share of saturated commands, the drift and the
loop's lateness. Opening the serial port resets the board: read between two runs.

## Trying settings

`tests/host/test_bala_sim.c` runs the shipped controller on twelve models fitted to recordings of the robot:

```bash
make -C tests/host test_bala_sim
tests/host/test_bala_sim rank - my.conf               # "-" is the defaults
```

It says which settings are worth a try. Only the robot says which are good.

## The model

The gains start from a model: a body on a wheel axle, two geared motors, one command for both wheels.
`apps/user/bala/bala_model.c` holds it.

`x` is the axle's position, `theta` the lean, `m` and `l` the body's mass and the height of its centre of mass above
the axle, `r` the wheel radius, `I_r` the motors' rotors seen at the wheel, `tau` the torque between the body and the
wheels. A rotor turns with the wheel relative to the body, so its energy is `(1/2) I_r (x'/r - theta')^2`:

```text
a = m + m_wheels + I_wheels / r^2      b = m l      c = m l^2 + I_body

[ a + I_r / r^2            b cos(theta) - I_r / r ] [ x''     ]   [ tau / r + b sin(theta) theta'^2 ]
[ b cos(theta) - I_r / r   c + I_r                ] [ theta'' ] = [ -tau + b g sin(theta)           ]

tau = t_stall (u - (x'/r - theta') / w_noload)
```

`bala_model_linear()` is this around upright. Only ratios of masses, inertias and torques matter: the absolute
scale changes neither the motion nor the gains.

## From the model to the gains

`bala_model_gains()` solves the state feedback on position, speed, lean, lean rate and previous command, offline; the
result is `BALA_K_100HZ` in `bala_gains.h`. The robot does not stand well with it: the real drive is stronger and later than
the model. The app runs with a percentage of each term (`k_pos` 60, `k_vel` 75, `k_lean` 32, `k_rate` 28, `k_prev` 52),
found on the robot.

## The vibration

With `k_rate` at 45 a push starts a vibration at 17 to 18 Hz: there the drive answers 14 ms late, with 218 rad/s2 per unit of
command, and the loop's gain is just above one. Near rest the dead zone hides part of the drive, so it does not start by itself.

## The place it holds

With no speed asked the robot holds a place, and `k_pos` pulls it back there. The place follows the robot on a leash of 80 mm, so a
hand can move it, and the pull stays under 0.8 of the command. The length comes from recorded falls replayed on the twelve
models: at 80 to 100 mm the robot stays up most often, at 50 mm less, and without a leash least. A hard shove is still a fall: it
takes the wheels to their top speed, about 0.25 m/s, where no command holds the body any more.
