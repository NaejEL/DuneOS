# Balancing app recordings and analysis

`bala` writes every run to the SD card as text, and keeps the same rows in a small RAM file to follow live.

## The recording

`/sd/bala/<run>-<part>.csv`, `<run>` the next free four-digit number, `<part>` from 0. The
control thread pushes one fixed-size sample per period into a ring allocated once from the app's
pool (`rec_buf_ms` of samples, 150 at 100 Hz); the interface task drains it, formats the rows and
writes at most `rec_chunk` bytes in one write; a tick makes up to four such writes, only while more than a quarter of the ring is waiting. The control thread never makes a file call, and a full
ring drops the sample and counts it.

Each part starts with `#` header lines: the run and part, the whole `bala.conf` as
`bala_conf_write` makes it (each line behind `# `), the build id (the git short hash, `+dirty`
when the tree had uncommitted changes), the version, the ABI, the rate and the K vector. Then the
column line and one row per period:

    t_ms,mode,fault,lean_cdeg,rate_cdps,pos_mm,vel_mmps,u_l,u_r,c_l,c_r,gain_pct,
    trim_user_cdeg,trim_learned_cdeg,cmd_speed,cmd_turn,src,dt_us

Angles are in hundredths of a degree, positions in millimetres, `u` and `c` (the output before
and after the dead-zone lift) and the commands in thousandths. A part that has a successor ends
with `# cont`; the last ends with `# end rows=<n> drops=<n>`. The recording closes on every exit
path. Without a card nothing is written and `bala: rec skipped: no SD` is logged; each open,
close and failure has a `bala: rec ...` line in the klog.

## Reading a recording

Take the card to a PC, or read a file on the board with `cat /sd/bala/<run>-<part>.csv`. A part
with neither `# end` nor `# cont` as its last line was cut short, and `rows` in the footer is the
number of rows of that part.

## Live: `/tmp/bala.live`

The rows the SD writer takes are also appended (when there is no card, or the recording failed, the
same bytes, header included, still go to the live file: it never waits on the SD), in pieces of at most 512 bytes, to
`/tmp/bala.live` (`live_kb` KiB of RAM, 4 by default, 0 turns it off; the file is created as soon as the
config is read and unlinked when `bala` exits; `/tmp` gives a file a chunk only while the heap stays
above its reserve, so with no room the klog says `bala: live file: no room in /tmp`, the file
restarts on the next piece, and `echo ready > /tmp/bala.live` before the launch gives it its first chunk). When the next
piece would not fit, the file is truncated and starts again with the newest whole row: the
oldest rows are dropped. It is written from the same drain as the SD file, on the interface task,
so the control thread never waits on it. `tail -f /tmp/bala.live` follows it: `tail -f` reads
what is appended, starts again from the top when the file gets shorter than what it has shown,
and ends on Ctrl-C or SIGTERM. The footer's `drops` counts samples the ring lost, whatever the
SD or the live file did. Apps cannot call `fsync`, so the SD file is closed and reopened for appending after every second of data (`BALA_REC_SYNC_MS`): FAT updates the file's size on close, and a power cut loses about a second, plus whatever the ring (`rec_buf_ms`) still held. A run with no file still ends the live stream with `# end rows=<n> drops=<n>`,
and the klog gets `bala: rec - closed rows=<n> drops=<n>` (`-` in place of the file name). A write that fails in the middle of a run
closes the file and the live stream carries on with every later chunk, under the one header it already had.

## Memory on the M5 Core

`bala` asks for a 32 KB heap in its manifest. On the M5 Core the 64 KB app arena is shared by every app
the boot set starts, and once they are loaded its largest free block is about 15 KB, so that request
cannot be served from the arena: the heap falls back to the kernel's internal heap, which has the room.
The live file lives in `/tmp`, also taken from the internal heap, which is why it is created as early as
possible, before the app's heap has been carved.

## Replaying a recording and re-solving the gains

The simulator, `tests/host/test_bala_sim.c`, replays a recording:

    tests/host/test_bala_sim /path/to/run.csv        (or BALA_SIM_REPLAY=run.csv, with BALA_SIM_FIT_OUT=out)

The RUN rows drive the plant, with the commands after the dead-zone lift (`c_l`, `c_r`), in
windows of eight periods that start from the recorded tilt, tilt rate and wheel speed (the
pendulum is unstable: a long open-loop prediction only measures that). A search over the motor gain
(`t_stall`), the dead zone (`dz`), a first-order lag of the drive and the command delay minimises the
error of the tilt and of the wheel speed at the end of the window and prints the result with its fit
quality (R2 against the change to predict, for the fitted and the shipped model). A second fit
integrates only the wheel speed over half-second windows from the recorded tilt and rate, the cleanest
view of the drive. `tests/host/test_bala_sim gate <t_stall> <dz> <lag_ms> <delay_ms> [lean0_deg]` runs
the shipped gains on a plant with that drive and prints the times at which the lean first reached 27 deg
(where run 0003 was lost) and 40 deg (the controller's fall limit), and the frequency of the growing
phase only, before the swings saturate; `grid` runs it over the fitted drives, lags and dead times.
With `BALA_SIM_FIT_OUT=<dir>` it writes `bala_model_fit.h` (the four values) and `bala_gains.h` (the
gains solved by `bala_model_gains` for the fitted model, without the lag) into that directory and never
touches the tree. A fall, a saturated stretch or a robot held in the hand biases the fit: replay a run
that stood.

### Fitting the whole plant

    tests/host/test_bala_sim joint run-a.csv [run-b.csv] [starts [evals]]
    tests/host/test_bala_sim joint run-a.csv [run-b.csv] p <twelve values>
    tests/host/test_bala_sim joint run-a.csv [run-b.csv] [starts [evals]] region <tol> <iters>

`joint` fits one parameter set to every recording given: body mass, centre-of-mass height, radius of
gyration of the body, wheel inertia, the gearbox's reflected rotor inertia, motor stall torque, no-load speed (the back-EMF term), dead zone,
drive lag, dead time, a lean offset between the sensor's zero and the true vertical and a scale
between the encoder's wheel speed and the model's, each inside
physical bounds (a Nelder-Mead search from the shipped values and from seeded random starts). Four
signals are predicted per recording: the lean, the tilt rate and the wheel speed at the end of an
80 ms window started from the recorded state, and the wheel speed over half a second driven by the
recorded lean and rate. The cost of a signal is its squared error over the squared change it had
to predict. The output lists each parameter with its Gauss-Newton uncertainty (the windows overlap,
so it is optimistic), the value from each recording fitted alone, the distance from the shipped
model, the R2 and rms of each signal for the fitted and the shipped model, and then runs the
shipped controller on the fitted plant from three leans and three seeds and says how many runs
show the growing oscillation of the recording. Each recording also gets the R2 of a free linear regression of the tilt acceleration on the
recorded lean, wheel speed, command, rate and a constant, the share of that signal any model of
those inputs could explain. With `p` and twelve values (`m_body l_com k_gyr i_wheels t_stall
w_noload dz lag delay lean0 enc i_rotor`, the order of the `JOINT fitted:` line) it skips the search and only evaluates and runs that plant. A closed-loop recording
carries the feedback law inside it, so the plant is only separated from the controller by the
sensor noise, the dead zone and a change of gain between segments: read the uncertainties.

To adopt a fit, copy `t_stall` and `dz` into `bala_model_default()` (`apps/user/bala/bala_model.c`)
and the new `BALA_K_100HZ` into `apps/user/bala/bala_gains.h` in the same change:
`bala_ctrl_cfg_solve` returns the shipped gains only while the model it is given equals the default
model, and `test_gains_match_the_model` fails when the two drift apart by more than 1 %. A delay the
fit finds is not in the model: it says how late the drive acts.

### Falls with the motors off

    tests/host/test_bala_sim falls run-a.csv [run-b.csv ...] <m_l> <mass>

With the motors off the body obeys one equation that does not depend on the drive (derived in
[the plant model](bala-model.md)), and a recording of the robot released from a lean and left to fall
gives its inertia about the axle from it. `<m_l>` is the static moment `m l` in kg m (the body's
mass times the height of its centre of mass over the axle, measured, not assumed), `<mass>` the mass in kg that moment belongs to.

Only the rows that can be trusted are used: motors off (every command zero, mode not `RUN`), from
three rows after the motors went off (the drive's last torque is dying out), before the body meets
the floor (the rate stops growing) and with the rate column inside the sensor's range
(a raw value of 32767 or more is clipped and dropped, with the two rows either side). The equation is
integrated over windows of six rows, so nothing is differentiated. A fall that starts fast, as one
that ends a closed-loop run at the 40 degree limit does, has too few rows left to use; a release by
hand from 10 to 20 degrees gives 20 to 40 windows. The output lists the falls found and the windows
each gave, then the inertia for several values of the rotor term (the rotor and the body are nearly
indistinguishable in a fall, so the inertia is given for each), and the fit with the rotor term free,
whose uncertainty is too small. Gear friction biases the result upward: a Coulomb friction of 0.010 N m
raised the inertia by 15 % on synthetic falls, the gyro noise by under 1 %, the release by 3 %.

## Bus recovery

A slave that holds SDA low blocks the bus. `i2c_recover()` (`kernel/duneos_kernel/src/drivers/i2c_recover.c`)
clocks SCL up to nine times until SDA is released, then sends a STOP, in at most 105 microseconds
at 100 kHz; it returns `-EIO` when SDA stays low. The HAL runs it once after a transfer that timed
out when SDA is still low (the bus is closed, clocked free and opened again; device handles are
added again on their next use), and `I2C_RESET` runs it once between closing and opening the
controller. `i2c_bus.c` serialises transfers and a reinit, so a reinit never frees a handle a
transfer is using.

## Keeping the base awake

See [the motor library](sdk/motor.md): the control thread keeps the base awake every
`keepalive_ms` in every mode, by a write to the base and by the power chip's boost keep-on
(`keep_mode`).

## Thread placement

The control thread asks for priority 20 on core 1 through `attr->schedparam.sched_priority`;
the pthread wrapper turns the request into a task through the pure `duneos_thread_place()`, which
clamps the priority below the WiFi task and drops the core hint on a single-core chip.
