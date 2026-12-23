# Running apps

Apps on DuneOS are files, not part of the firmware. The kernel loads them from
storage when you launch them and unloads them when they exit. There are two ways
to start one — the on-screen **launcher** and the **shell** — and two ways to
get new apps onto the device — the **SD card** and **USB**.

## Where apps live

When you ask for an app, the kernel looks in these places, in order:

1. `/bin` — apps that ship in the flash system image (the shell, the launcher,
   the built-in utilities).
2. `/sd/bin` — command-line tools you added to the SD card.
3. `/sd/apps` — the usual home for apps you sideload.

Because `/sd/bin` and `/sd/apps` are on the removable SD card, **adding an app is
just copying a `.dap` file there** — no reflashing, no rebuild.

## Launching from the launcher

On a board with a screen, the easiest way is the [launcher](the-launcher.md): an
on-screen menu that scans those directories, groups the apps it finds into
categories, and lets you scroll to one and start it with the keyboard or the
rotary wheel. New apps show up automatically the next time the launcher scans.

## Launching from the shell

If you have a shell — over USB, or on-screen — you run an app by typing its
name, the same way you would on a desktop:

```text
$ snake
$ files
$ ping 1.1.1.1
```

The shell has a few built-in commands: `cd`, `pwd`, `echo`, `run`, `exit`, `help`,
`test` (and `[`), `set`, `true`, `false`, `source` (and `.`), `break`, `continue`, `shift`, `local` and `return`. Everything else
is an app in `/bin`: `ls` lists files, `cat` reads one, `free` shows memory, `klog`
reads the kernel log (the last 7.5 KB or so; on the S3 boards it survives a reboot, with a `ring kept from previous boot` line, and starts empty after a power cycle), and about thirty more. The `sd` app in `/bin` ejects, remounts,
checks or formats the SD card ([The SD card](sd-card.md)). `i2cdetect -y <bus>` prints the grid of addresses that answer (0x03 to 0x77). The `i2c` app talks to an I2C bus during board bring-up: `i2c read <bus> <addr> <reg> [count]` writes the register pointer and prints `count` bytes in hex, and `i2c write <bus> <addr> <reg> <byte>...` writes the register and the bytes. A register is one byte by default; add `-w16` to `read`, `write` or `watch` for a 16-bit register (0 to 0xFFFF) sent as two bytes, high byte first, so `i2c read -w16 0 0x5A 0xd000 4` puts the bytes `D0 00` on the wire. `i2c watch <bus> <addr> [reg] [count] [interval_ms] [seconds]` polls the device every `interval_ms` (default 50) for `seconds` (default 30), reading `count` bytes (default 1) of `reg` or, with no register, only probing for an acknowledge, and prints a line only when something changes: `t=<ms> ACK <bytes>` when it answers or its bytes change, `t=<ms> NACK` when it stops answering, then a summary of polls and acknowledges; Ctrl-C ends it early. Numbers are decimal or `0x` hexadecimal. You start an app and a `/bin`
command the same way; the shell looks in `/bin`, `/sd/bin` and `/sd/apps` for any name
that is not a built-in. A script (`NAME.sh`) is found the same way ([Shell scripting](shell-scripting.md)). A word with a `/` (`./tool`, `/sd/apps/tool`) runs that app by path. `edit <file>` opens a text file in the
small text editor ([Editing text](editing-text.md)).

The built-in `run` does the same lookup: `run test_crash` (or `run test_crash.dap`)
searches `/bin`, then `/sd/bin`, then `/sd/apps`, and runs the first match. With a
slash in the name, `run /sd/apps/test_crash.dap` or `run sub/app`, the path is used
as given (relative paths from the current directory). Arguments after the name reach the app, and `$?`
holds its exit code.

`run` behaves exactly like typing a command from `/bin`: the shell starts the app as a foreground
child in its own task, shows what it prints, waits for it and sets `$?` to its exit code (126 when it
could not start, 127 when it was not found). A service such as `wpa_supplicant` never returns, so
start it in the background. A command that hangs stops with **Ctrl-C** on a serial console (USB, UART,
telnet; the prompt returns and `$?` is 130), or with `killall <name>` from another shell (`$?` is 143).
A program that catches `SIGINT` (or `SIGTERM`) runs its handler first, but a
stop that is not honoured within a second still ends it. `g_shell` has no Ctrl-C: use `kill` from another shell. Keys typed while a command runs are kept and
reach the next prompt.

### Background apps

`run -b <app> [args]` starts the app in its own task and returns to the prompt at once, printing
`[bg] <name>`; `$?` is 0 when it started and 1 when it did not (not found, cannot load, or an app with
that name is already running). It is **not** the same as a trailing `&`: `run -b` is for services and
apps that outlive the shell's attention, while `&` starts a job of the shell (below).

```text
$ run -b wpa_supplicant
[bg] wpa_supplicant
$ iw dev wlan0 scan
$ stop wpa_supplicant
```

`iw dev wlan0 connect <ssid>` joins an open network through the daemon without saving it: nothing is remembered, and the daemon does not retry it after a failure or a lost link. It refuses a network the last scan shows as secured. To save a network, give `wpa_cli` its name and password: `wpa_cli add_network` (it prints the new id, say `0`), `wpa_cli set_network 0 ssid '"MyNetwork"'`, `wpa_cli set_network 0 psk '"MyPassword"'`, `wpa_cli select_network 0`, then `wpa_cli save_config`. See [wpa_supplicant](../dev/reference/wpa-supplicant.md).

`ifconfig wlan0 down` (or `ap0 down`) takes the interface down by hand and `ifconfig wlan0 up` brings it back; while it is down, scans and joins fail and the daemon does not reconnect. When nothing needs the radio any more, WiFi gives back its memory.

`ps` lists a background app and `stop <name>` ends it. What a background app prints is **dropped**: it
never reaches the shell's line, and it is not sent to the kernel log either. Arguments are handed over
through `/tmp/.exec_args`, which is one shared file, so a background app must read them at startup; a
command typed immediately afterwards can overwrite them.

When the arguments cannot be written, the command does not run. The shell prints
`<cmd>: cannot pass arguments (/tmp full, <N> B free) — command not run` (status 126). The
arguments file is the one thing `/tmp` still accepts when it is full for data (the heap keeps 8 KiB),
so `kill`, `stop`, `start` and `ps` keep working; only a heap below that refuses them.

### Jobs: `&`, `jobs`, `wait`

A line with `&` anywhere but at the end of one plain command (a pipeline, a redirect, `a & b`, a
`wait` after it) is run by `/bin/sh`, the shell's interpreter, which starts the command or the
pipeline of up to four commands as a **job**, returns at once and prints `[1] <pid>`. `$!` holds the
pid of the last job. At most three jobs run at a time; a fourth prints `shell: too many jobs`. A lone
`<cmd> [args] &` is the detached launch of `run -b`, as before. A job lives as long as the line that
started it: `sh` waits for the jobs of a line before it ends, so `wait` is how a later part of the same
line waits for one.

```text
$ ls /sd/photos | wc -l > /tmp/count &
[1] 17
$ jobs
[1] 17 Running ls /sd/photos | wc -l > /tmp/count
$ wait %1
$ echo $?
0
```

- A job's output appears on the console while the line is waiting. Redirect it (`> file`) to keep
  it quiet. When a job ends, `[1] Done …` (or `[1] Exit N …`) is printed.
- `wait` waits for every job; `wait %1` or `wait <pid>` for one, and sets `$?` to its status
  (127 for an unknown job). Ctrl-C stops the whole line, jobs included, and `$?` is 130.
- Jobs are children of `sh`, so they stop with it. A job cannot be a shell builtin, a function,
  a script or a `( … )` group: those print `shell: only an external command or pipeline can run in
  the background` (status 1).

### Listing and stopping apps

| Command | What it does |
| --- | --- |
| `ps` | lists the apps that are running, one row each (`PID USER TIME COMMAND`) |
| `services` | lists the boot services, their restart policy and whether each is running or stopped |
| `kill <pid>...` | stops each process by its number |
| `killall <name>...` | stops each running app of that name |
| `stop <name>` | stops one app by name, the same as `killall` |
| `start <name>` | starts a stopped service again |

The PID column of `ps` is the number `kill` takes, and the COMMAND column the name `killall` and `stop` take.

`kill` is a request: the app leaves at its next wait (its input `select`, a sleep, a message
receive), normally within one tick (150 ms at most for the stock apps), and is deleted anyway after
1 second if it reaches none. `start` or `run` of the same name right after a `kill` may answer
"already running" for that moment.

`kill` on a service that restarts itself (`restart: always`) keeps it down: it does
not come back until you `start` it or reboot. If you killed an app the launcher
opened, you return to the launcher. `kill` takes the signals `INT`, `TERM` and `KILL`
(`-s TERM`, `-TERM`, `-15`) and `0` to test that a process exists; another signal is refused with
`unsupported signal`. All three stop the app the same way, and `kill -l` lists them.

A command you run in the foreground (`ls`, `ping`, ...) is a child in its own task.
`ps` in another shell lists it, and `kill <pid>` from another shell stops it (`$?` is 143).

### Pipes and redirection into `/tmp`

`ls` prints one entry per line (so `ls /bin | wc -l` counts entries and `ls /bin | grep ba`
filters them). The `/bin` commands read a pipe or a `<` file as their standard input, so `wc`,
`grep`, `head`, `sed` and `cat` print no file name for it:

```text
$ echo hello > /tmp/f
$ wc < /tmp/f
       1       1       6
$ wc /tmp/f
       1       1       6 /tmp/f
```

`wc` prints each count in an 8-character column, and the file name only when you give one.

A pipe of two to four commands of `/bin` (`klog | grep wifi`, `cat file | wc -c`) streams: the
commands run at the same time and each one's output feeds the next through a small buffer, so a
pipe has no size limit and uses no `/tmp`. Pipes that mix in a built-in (`echo hi | wc`), a
command named by a variable or a `$(...)`, a `<` or `>` in the middle, or more than four stages take
the older way: each stage runs to the end and passes its data through a scratch file in `/tmp`, which
lives in RAM. On a board without PSRAM, such as the CardPuter, the size of such a pipe is capped by
the free RAM, about 24 KB there. A pipe that does not fit prints
`shell: write to redirection target failed (/tmp full?)`, the later commands of the pipeline are
not started, and the scratch file is removed, so the shell keeps working. `source` does not nest
(a sourced script cannot `source`), and `$(...)` nests twice; functions, scripts and `$(...)`
together go three levels deep ([Shell scripting](shell-scripting.md)).

`cmd > /tmp/file` or `cmd >> /tmp/file` that runs out of memory is cleaned up the
same way: `>` removes the partial file (`shell: /tmp/file removed (out of memory)`),
`>>` cuts the file back to the size it had before. Redirections to the SD card or
`/data` behave like on a desktop: a partial file stays.

`cmd 2> /tmp/err` sends a command's error output to a file, and `cmd > /tmp/out 2>&1` sends both.
Without `2>`, the error output of a command reaches the console even when `>` or a pipe takes its
standard output, so a failing `ls /nonexistent | wc -l` still shows its message. A command's exit
status is 0 on success, 1 on failure; `grep` returns 1 for no match and 2 for an error
([Shell scripting](shell-scripting.md#exit-statuses)).

On a board with a screen there is also a graphical shell, `g_shell`, which gives
you the same prompt on the display with an on-screen keyboard — handy when no USB
console is attached.

## A few apps that ship with DuneOS

These are real captures from the boards, taken with `dbt screenshot`: a handful of the apps bundled in the
default image — two games, a file browser, the graphical shell, a settings screen and the tone generator.
The first table is from the CardPuter.

| | |
|---|---|
| ![The snake game on the CardPuter](../assets/screenshots/app-snake.png) | ![The tetris game on the CardPuter](../assets/screenshots/app-tetris.png) |
| *`snake`* | *`tetris`* |
| ![The file browser on the CardPuter](../assets/screenshots/app-files.png) | ![The graphical shell on the CardPuter](../assets/screenshots/app-g_shell.png) |
| *`files` — browse the SD card and flash* | *`g_shell` — the shell on the display* |
| ![The settings app on the CardPuter](../assets/screenshots/app-settings.png) | ![The tone generator on the CardPuter](../assets/screenshots/app-tone.png) |
| *`settings`* | *`tone` — a sine generator on the speaker* |

The same apps on the LilyGo T-Embed CC1101 (320×170):

| | |
|---|---|
| ![The snake game on the T-Embed](../assets/screenshots/app-snake-tembed.png) | ![The file browser on the T-Embed](../assets/screenshots/app-files-tembed.png) |
| *`snake`* | *`files`* |
| ![The settings app on the T-Embed](../assets/screenshots/app-settings-tembed.png) | ![The WiFi app on the T-Embed](../assets/screenshots/app-wifi-tembed.png) |
| *`settings`* | *`wifi`* |

To capture your own screen, run `shot arm`, draw what you want to keep, then `shot NAME`;
`dbt screenshot` does it from the PC ([how](../dev/screenshots.md)).

### Sub-GHz remotes (T-Embed CC1101)

`subghz` reads, records, decodes and sends the remotes and sensors around you, in
the manner of the Flipper Zero's Sub-GHz app, and reads and writes the same `.sub`
files (RAW captures and Key files, including files that carry their own radio
settings and files of several thousand samples). It is in the full T-Embed image;
on any other build, copy it to the SD card like any other app. Files live in
`/sd/subghz`.

The menu:

- **Read** listens on one frequency, or hops through a short list (315, 390,
  433.92, 868.35 and 915 MHz) while nothing is heard and stays on a frequency while
  a signal is there. A remote that uses Princeton, CAME, Nice FLO, Linear, GateTX
  or Holtek is decoded: protocol, number of bits, key and base time. *Save key*
  writes it as a Key file named `<Protocol>_000`, the next free number. A
  rolling-code remote (KeeLoq) is only labelled: no key is shown or saved, and its
  code cannot be sent.
- **Read RAW** records the signal as it is. Set the frequency (from the list, or
  free entry in steps of 1, 10 or 100 kHz or 1 MHz anywhere the chip reaches:
  300-348, 387-464 and 779-928 MHz), the preset (OOK270, OOK650, 2FSK238 or
  2FSK476) and the minimum signal strength (default 433.92 MHz, OOK650, -80 dBm).
  Press your remote near the antenna; only what is heard at or above the minimum
  is kept, so a quiet band records nothing. Press select to stop, then *Save*,
  which asks for a name (the proposed `RAW_000` can be edited with the dial or the
  keyboard: letters, digits, `_` and `-`, up to 40; a name already in use is
  refused). A capture keeps up to 16384 samples.
- **Saved** lists the files, sorted by name. Select one for *Send*, *Info*,
  *Rename* and *Delete* (which asks first). *Send* shows the frequency and asks
  before it transmits once (a RAW file) or five times over (a Key file). *Info*
  shows the frequency, preset, protocol, samples and duration, or bits, base time
  and key.
- **Frequency Analyzer** sweeps the frequency list and holds the strongest one for
  two seconds. Select offers *Use in Read* or *Use in Read RAW*, which opens that
  screen on the found frequency.
- **Spectrum** sweeps a span (the 433 ISM band, 300-348, 387-464, 863-870 or
  902-928 MHz) as bars; the dial moves a cursor that reads out its frequency and
  level.
- **Add Manually** builds a Key file without a remote: pick the protocol and its
  bit count, the frequency, then type the key digit by digit in hexadecimal.
- **Settings** sets the transmit power (the preset's own, -10 dBm or -30 dBm) and
  the default preset.

When a RAW capture looks like a rolling-code remote (KeeLoq), sending it needs a
second confirmation after one sentence: replaying it rarely works and can put the
original remote out of step with its receiver.

The timings of the six protocols are the nominal ones of their public descriptions;
a real remote drifts, so a decoded key is saved with the base time that was
measured and sent back with it.

You are responsible for following the radio rules where you are: which frequencies
and power levels you may transmit on, and what you may send. The app shows the
frequency before it sends and does not limit it beyond what the chip can tune.

## Sideloading apps

### Over USB (MTP)

Native-USB boards (such as the CardPuter) open their SD card on your PC as a media
device. Plug the board into your computer, open "DuneOS Storage", and drag `.dap`
files into the `apps` folder — the apps are simply there the next time you open
the launcher or the shell, and the board keeps using its card meanwhile. macOS
needs a client such as OpenMTP; see [Copying files over
USB](usb-file-transfer.md). This is the no-tools way to add apps.

### By moving the SD card

Alternatively, take the SD card out, put it in your PC, and copy `.dap` files
into `/apps` (for launcher apps) or `/bin` (for command-line tools) on the card.
Put it back in the board.

## What app permissions mean for you

Every app declares, up front, which kinds of hardware and resources it intends to
use — GPIO pins, I2C, SPI, networking, the filesystem, the display, and so on —
as a set of *permissions*. When the kernel loads an app, it only wires up the
system functions matching the permissions the app declared.

This is a useful honesty check (an app that never asked for networking cannot
accidentally reach the network through the normal path), but it is **not a
security sandbox**. The ESP32-S3 has no hardware memory protection, so a
determined or buggy app can misbehave regardless of what it declared. The
practical rule is simple: **only run `.dap` files from sources you trust**, just
as you would with any program on a computer.

## Where app data is stored

Apps read and write files through the normal filesystem:

- `/sd/...` — the SD card, the usual place for app data and larger files.
- `/data` — a small persistent area in the board's flash, for settings that
  should survive even without an SD card.
- `/tmp` — scratch space in RAM, cleared on every reboot.

For how apps are written and what they are allowed to do in more detail, see
[Writing an app](../dev/writing-an-app.md) in the developer guide.
