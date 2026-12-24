# Command reference

Every command of the DuneOS shell takes the name, the flags and the output of the Linux (BusyBox or
procps) command it stands for, so what you know from a PC works here and a script written for one runs on
the other. This page lists each command, what it accepts, and where it differs. A command with no Linux
counterpart says why.

A usage error prints `<command>: ...` and the usage line on the error output (fd 2) and ends with
status 1, as every command does except `grep` and `test`, which use 2.

## Processes and memory

| Command | Linux counterpart | Accepts | Differs |
| --- | --- | --- | --- |
| `ps` | BusyBox `ps` | `-o pid,ppid,user,time,comm,args` | `USER` is `root`, `TIME` is `0:00` and `PPID` is `1`: there are no users and the kernel does not account CPU time per process. No operands. Lists every running process, however many. |
| `kill` | `kill` | `kill [-s SIG \| -SIG \| -n NUM] PID...`, `kill -l [NUM]` | Signals `INT`, `TERM` and `KILL` (all stop the app the same way) and `0`. Any other signal is refused. |
| `killall` | `killall` | `killall [-SIG] NAME...` | Matches the name `ps` shows. Each process gets the signal once, and a service the signal makes restart is not signalled again by the same call. At most 32 names. |
| `sleep` | `sleep` | `sleep N[smhd]...` (operands add up; `N` may have a decimal part) | Ends when interrupted. |
| `jobs` | `jobs` | `jobs` | A built-in of the shell. Lists the background jobs, at most three. |
| `wait` | `wait` | `wait [%N \| PID]` | A built-in of the shell. Returns the job's status; an unknown job is 127. |
| `start-stop-daemon` | BusyBox `start-stop-daemon` | `-S -b -x PATH [-- ARGS...]` | Starts the program with no terminal (its output goes nowhere) and keeps it when the shell ends, where a `&` job ends with its shell. If it already runs it prints `PATH is already running` and its pid, status 1. Any other flag, `-K` and `-S` without `-b` included, is refused by name. Not on every image: copy it to `/sd/bin` otherwise. |
| `free` | procps `free` | `-b`, `-k`, `-m`, `-h` | The `Mem:` row is the internal memory, plus the external one on a board that has it. `Swap:` is zero. `shared` and `buff/cache` are zero. |
| `df` | BusyBox `df` | `-a`, `-h`, `-k`, `[PATH...]` | The first column is the file system type (`littlefs`, `vfat`, `tmpfs`): there is no block device to name. A mount with no block accounting (`/tmp`, `/proc`, `/sys`) is left out of the full listing, as Linux leaves out a zero-block file system, and `-a` lists it with zeros. |
| `du` | `du` | `-s`, `-h`, `-k`, `[PATH...]` | 1 KiB blocks, each file rounded up. |

A process number (`PID`) comes from one counter that every launch advances, so a board that has
run for a long time has pids of five digits and more: `ps`, `killall` and `/proc` take the whole
range of a 32-bit signed number (up to 2147483647). When the counter reaches that last number it
starts again at 2, skipping any pid a running process still holds, so two live processes never
share a pid; a process started after the wrap then has a smaller pid than older ones, and
`ps` lists them in pid order, so it appears before them. `/proc` lists the running processes in
ascending pid order, and a process started or ended while a listing is read is never listed twice.

The detail that `free` no longer prints is in `/proc`: `cat /proc/meminfo` has the heap, the executable
pool and the app arena, and `cat /proc/<pid>/status` has one process's memory (`VmData`, `VmStk`,
`VmHeap`, `StkUsed`, `HeapUsed`).

## Files

| Command | Linux counterpart | Accepts | Differs |
| --- | --- | --- | --- |
| `ls` | `ls` | `-1 -a -l -h -p -F` | `ls /` lists every mount point, `/proc` and `/sys` included. Names carry no suffix unless `-p` (`/`) or `-F` (`/` and `*`). `-l` prints `mode links owner group size date name`; owner and group are `root`, the link count is 1 and the mode comes from the entry's kind. |
| `tail` | `tail` | `-n N`, `-N`, `-f`, `[FILE]` | With no file or `-`, reads standard input; on a pipe, `N` above 32 is refused. `-f` follows until Ctrl-C and prints no banner. An empty file prints nothing and exits 0. |
| `edit` | none (`nano` is the closest) | `edit FILE` | `nano` is driven by Ctrl chords, which the key layer of these boards does not deliver, so `edit` has its own name: `Esc` is the command key. See [Editing text](editing-text.md). |
| `logread` | BusyBox `logread` | `-f` | Prints every log of `/sd/var/log` (the apps' `<app>.log` files and the files [`syslogd`](../dev/reference/syslogd.md) writes, rotated ones included) in name order, in the syslog line format. `-f` follows them and starts a file again from its beginning when it was truncated or rotated. Without an SD card there is no log directory: read the kernel ring with `klog`. |

## Hardware and network

| Command | Linux counterpart | Accepts | Differs |
| --- | --- | --- | --- |
| `i2cdetect` | `i2cdetect` | `-y`, `-l`, `BUS` | Without `-y` it refuses (`use -y`): a command has no terminal to ask on. |
| `evtest` | `evtest` | the input device | Event codes keep the Linux names, with the values this system uses. |
| `ifconfig` | `ifconfig` | `ifconfig [IF [up\|down]]` | `flags=<n><...>  mtu <n>` line as on Linux. An unknown interface prints `error fetching interface information: Device not found`. |
| `route` | `route` | `route [-n]` | Always numeric. Reads `/proc/net/route`. |
| `ping` | BusyBox `ping` | `-c COUNT`, `-W SECONDS`, `-q`, `HOST` | Without `-c` it runs until Ctrl-C. A lost request prints no line. `ping HOST 3` is refused: the count is `-c 3`. |
| `iw` | `iw` | `iw dev`, `iw dev wlan0 scan\|link\|disconnect\|connect SSID` | The radio gives no access point address: a scan shows `00:00:00:00:00:00`. `connect` joins an open network for the session. |
| `wpa_cli` | `wpa_cli` | `-i wlan0`, `scan`, `scan_results`, `status`, `list_networks`, `add_network`, `set_network ID ssid\|psk\|key_mgmt VALUE`, `get_network ID ssid\|key_mgmt`, `select_network ID`, `enable_network ID`, `disable_network ID`, `remove_network ID`, `save_config`, `disconnect`, `reconnect` | The saved networks are `wpa_supplicant.conf`; `set_network` changes the list in memory and `save_config` writes the file. A key is never printed: `get_network ID psk` answers `FAIL`. See [wpa_supplicant](../dev/reference/wpa-supplicant.md). |
| `ifup`, `ifdown` | Debian `ifup`, `ifdown` | `-a`, `-n`, `-v`, `-f`, `-i FILE`, `IF...` | Reads `/data/network/interfaces`, else `/etc/network/interfaces` ([accepted lines](../dev/reference/interfaces.md)). |
| `hostapd_cli` | `hostapd_cli` | `-i ap0`, `status`, `all_sta`, `enable`, `disable`, `reload` | Drives the `hostapd` service ([reference](../dev/reference/hostapd-cli.md)). |
| `wget` | BusyBox `wget` | `-q`, `-O FILE`, `-T SECONDS`, `URL` | `http://` only, no redirects ([reference](../dev/reference/wget.md)). |
| `companion` | none (`fwupdmgr` is the closest) | `list`, `check`, `update [ID] [--dry-run] [--yes] [--force --reason WHY]` | `fwupdmgr` needs the fwupd service and its online catalogue; `companion` updates only the board's second chip, from an image already on the device ([Companion firmware](companion-firmware.md)). |
| `reboot` | `reboot` | `-d SECONDS`, `-f`, `download` | `download` has no Linux counterpart: it restarts the board in the ROM download mode, so a native-USB board can be flashed with no button. |

## Names that went away

| Old | Now |
| --- | --- |
| `logs` | `logread` |
| `input` | `evtest` |
| `fwupd list`, `fwupd apply` | `companion list`, `companion update` |
| `iw scan`, `iw status`, `iw disconnect` | `iw dev wlan0 scan`, `iw dev wlan0 link`, `iw dev wlan0 disconnect` |
| `iw join --temp SSID` | `iw dev wlan0 connect SSID` |
| `iw join SSID PSK`, `iw reconnect` | `wpa_cli set_network` / `select_network`, `wpa_cli reconnect` |
| `kill NAME` | `killall NAME` (or `kill PID`) |
| `i2c scan` | `i2cdetect -y BUS` |
| `i2c read BUS ADDR REG [N]` | `i2cget -y BUS ADDR REG [i N]` |
| `i2c write BUS ADDR REG BYTE...` | `i2cset -y BUS ADDR REG BYTE...` |
| `i2c read -w16 ...` | `i2ctransfer -y BUS w2@ADDR HI LO rN` |
| `i2c watch` | `i2c_watch` |
| `gpio info`, `gpio get`, `gpio pull` | `gpioinfo -c gpiochip0`, `gpioget -c gpiochip0 PIN`, `gpioget -b pull-up -c gpiochip0 PIN` |
| `gpio set`, `gpio mode` | `gpioset -t0 -c gpiochip0 PIN=VALUE` |
| `battery` | `cat /sys/class/power_supply/battery/capacity` (also `status`, `voltage_now`) |
| `wifi_daemon` (service) | `wpa_supplicant`; the clock moved to `ntpd` |
| `logd` (service) | `syslogd` |
| `telnet_shell` (service) | `telnetd` |

There is no alias for an old command name: it answers `not found`. The old `iw` verbs answer with the command
that replaced them. The three services follow the same rule: an `init.yaml` entry or a profile that still names
`wifi_daemon`, `logd` or `telnet_shell` fails like any other unknown app, and `dbt system check` refuses it.
