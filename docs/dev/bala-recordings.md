# Balancing app recordings and analysis

`bala` writes every run to the SD card as text, and `dbt bala` turns the files into numbers.

## The recording

`/sd/bala/<run>-<part>.csv`, `<run>` the next free four-digit number, `<part>` from 0. The
control thread pushes one fixed-size sample per period into a ring allocated once from the app's
pool (`rec_buf_ms` of samples, 150 at 100 Hz); the interface task drains it, formats the rows and
writes at most `rec_chunk` bytes per tick. The control thread never makes a file call, and a full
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

## `dbt bala pull`

Lists `/sd/bala` over the serial shell, fetches each file with `cat` and writes it under
`bala-runs/` (`--out`). A file is checked against its footer: a part with neither `# end` nor
`# cont`, or whose `rows` differs from the rows it holds, is reported as truncated and the
command exits 1. A file already fetched whole is not fetched again. `--from <dir>` reads a card
mounted on the PC instead.

Over a serial line a long run takes minutes (about 9 KB/s of rows against about 11 KB/s of line),
so for long runs pull the card with `--from`.

## `dbt bala analyse <file|dir>`

For each balancing segment and for the whole run it prints the oscillation frequency of the lean
and its growth per cycle (the ratio of successive swings one cycle apart), the lean the robot
balanced at (the mean lean where speed and command are small), the share of rows with the output
saturated, the loop time (median, 99th percentile, longest, and the periods longer than one and a
half) and the delay, the lag of the strongest correlation between the command and the lean
acceleration. `--png <file>` draws lean, command and gain against time with the segments marked.

## Thread placement

The control thread asks for priority 20 on core 1 through `attr->schedparam.sched_priority`;
the pthread wrapper turns the request into a task through the pure `duneos_thread_place()`, which
clamps the priority below the WiFi task and drops the core hint on a single-core chip.
