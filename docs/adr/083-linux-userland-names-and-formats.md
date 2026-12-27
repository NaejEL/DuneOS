# ADR 083 — Userland follows Linux: command, daemon and configuration names and formats

Status: Proposed 2026-12-22, applied since 2026-12-23 (the addenda below). Extends [ADR 019](019-linux-device-interface-semantics.md) from `/dev` to the rest of userland; consistent with [ADR 079](079-network-interfaces-netdev-layer.md) (policy in userspace daemons).

## Context

[ADR 019](019-linux-device-interface-semantics.md) made the app-facing device interfaces mirror Linux, so that what people already know transfers. It says nothing about the commands, the daemons and their configuration files. Without a rule, each new spec named and formatted them afresh: the first draft of the network-services spec proposed `netd`, `ap_daemon`, an `ap` command and YAML configuration, where Linux users expect `hostapd`, `dnsmasq` and their own file formats. Nobody had to justify the invention, because nothing asked for it.

## Decision

1. **A command takes the Linux (BusyBox where it differs) name, flags and output shape** when one exists: `ls`, `ps`, `kill`, `ifconfig`, `iw`, `ping`, `wget`, `dmesg`, ... A subset of the flags is fine; a flag that exists on Linux keeps its meaning, and an unsupported one is refused with a message, never reinterpreted.
2. **A daemon takes the name of the Linux daemon that does the same job** (`hostapd`, `dnsmasq`, `syslogd`, `wpa_supplicant`, `crond`, ...), and **reads that daemon's own configuration format and path** (`/etc/hostapd/hostapd.conf`, `/etc/dnsmasq.conf`, ...), a documented subset. A key outside the subset is refused by name. Per-device state that must survive an image update overrides the `/etc` file from `/data/<daemon>/` (as [ADR 080](080-per-app-data-directories.md) places data).
3. **Configuration is done on the device too.** A configuration that a person needs to change (a network, an access point, a service on/off) can be written on the board itself, by the shell, `edit` or an app, never only from a PC.
4. **A name or format with no Linux equivalent is allowed only with a written reason** in the spec that introduces it (the Linux tool it was compared against and why it does not fit). A reviewer or verifier refuses an invented name or format that carries no such reason.

## Consequences

- Specs list, for every command, daemon and configuration file they add, the Linux counterpart they follow or the reason there is none.
- Existing names that predate this ADR and differ from Linux are a debt to review, not renamed by this ADR: `wifi_daemon` with `known.yaml` (Linux: `wpa_supplicant` with `wpa_supplicant.conf`), `logd` (`syslogd`), `klog` (`dmesg`), `services`/`start`/`stop`/`restart` (no single Linux equivalent; closest is a service manager), `sd`, `usbmode`, `battery`, `gpio`, `i2c` (closest: `i2cdetect`/`i2cget`/`i2cset`, `gpioget`/`gpioset`). Each rename is its own decision, with a compatibility path for scripts and profiles.
- YAML stays for DuneOS's own declarative files that have no Linux counterpart: `board.yaml`, `init.yaml`, app manifests, image profiles.

## Alternatives

- **DuneOS-specific names with a uniform YAML configuration.** One format to parse, but every user relearns every tool, and documentation written for Linux does not apply. Rejected.
- **Exact upstream binaries.** Out of reach on a microcontroller with no MMU and tens of KiB of RAM; this ADR asks for the interface, not the implementation.

## Addendum 2026-12-23: the debts of the first review are closed

The review this ADR asked for was done for the commands, and each rename landed with the command that took it, **with no alias and no compatibility-name file**: a script or a profile that names an old command gets `not found`, and `tools/dbt/tests/test_linux02_names.py` fails a profile, an init file or a board script that still does. [Each command's page](../../apps/system/bin/) lists its flags and its named deviations.

| Was | Now (Linux counterpart) |
| --- | --- |
| `logs` | `logread` |
| `input` | `evtest` |
| `fwupd` (`list`, `apply`) | `companion` (`list`, `check`, `update`), a name of its own: see below |
| `kill NAME` | `killall NAME`; `kill` takes a pid, as `ps` prints it |
| `i2c scan` | `i2cdetect -y BUS` |
| `iw scan\|status\|disconnect\|join --temp` | `iw dev wlan0 scan\|link\|disconnect\|connect` |
| `iw join SSID PSK`, `iw reconnect` | `wpa_cli set_network`, `select_network`, `reconnect` |

A command gains the output shape of its counterpart where a script reads it: `ps` (`PID USER TIME COMMAND`), `free` (the procps table), `df` and `du` (1K blocks), `ls -l`, `tail` on standard input, `ping` (BusyBox lines), `ifconfig` (`flags=<n><...>  mtu <n>`) and `route -n` (`Kernel IP routing table`). The memory detail that `free` used to print (the executable pool, the arena, the boot baselines, the process memory) moved to `/proc/meminfo` and `/proc/<pid>/status`, where Linux keeps it; `free`, `df` and `route` read `/proc/meminfo`, `/proc/mounts` and `/proc/net/route`. `sleep` is new. No `meminfo` or `pmap` command exists.

Named deviations, each with its reason: `ps` prints `root`, `0:00` and PPID 1 because there are no users and no per-process CPU accounting; `ls -l` prints `root root` and a link count of 1 for the same reason; `evtest` keeps the Linux names for event codes with the values of this system's input layer; `route` is always numeric; `iw` reports an all-zero access point address because the radio driver exposes none; `ping HOST 3` is refused (`-c 3` is the count); `reboot download` has no counterpart and stays because a native-USB board cannot enter the ROM download mode otherwise.

### What a Linux name promises

A command takes a Linux name only when someone who knows the Linux tool succeeds with its ordinary use. The flags it does not have are refused by name (decision 1), but a missing core of the tool is not a flag: every key a `nano` user knows is a Ctrl chord, and the keyboard layer of these boards does not deliver Ctrl chords, so a command called `nano` would fail the first thing its users try. A command that cannot keep that contract takes its own name, with the reason written in the table below, and the Linux tool it was compared against. `wpa_supplicant` and `wpa_cli` keep their names: the same configuration file and the same commands, and the missing control socket is documented.

| Name | Closest Linux tool | Why it is not that name |
| --- | --- | --- |
| `edit` | `nano` | `nano` is driven by Ctrl chords (Ctrl-X, Ctrl-O), which the keyboard layer does not deliver: `Esc` opens a menu instead. |
| `companion` | `fwupdmgr` | `fwupdmgr` talks to the fwupd service and its online catalogue for every device of the PC. `companion` updates only the board's second chip, from a file already on the device, and is named after `/dev/companion<N>`. |
| `power` | `systemctl suspend`, `rtcwake`, `systemd-inhibit` | `systemctl` and `systemd-inhibit` belong to systemd, which is not here. `rtcwake` always takes a wake time and comes back to the running system, where a sleep here is ended by a key and by a restart. `power` is named after `/dev/power` ([ADR 067](067-wake-locks-and-deep-sleep.md)). |

`klog` is now `dmesg`, with no alias. It prints util-linux's lines (`[   12.340000] duneos/vfs: SD ejected`) and takes `-l`, `-r`, `-t`, `-w` and `-x`. `-c`, `-C`, `-n` and `-T` are refused: the ring cannot be cleared, there is no console level, and no line has a calendar date. It shows this boot only; the previous one's lines are in `/sys/fs/pstore/console-ramoops-0`, which cannot be deleted.

`sd` is gone, with no alias: `lsblk` (`-b`, `-f`, `-n`, `-o`) lists the flash partitions and the card from `/sys/block`, and `/proc/mounts`, `df` and `mount` name their devices (`/dev/mtdblock3`, `/dev/mmcblk0p1`). These are names only, no app opens a disk ([055](055-sd-card-administration.md)).

`services`, `start`, `stop` and `restart` are now `service NAME start|stop|restart|status` and `service --status-all`, the front end of sysvinit, not `systemctl` (there is no systemd here), with no alias. `start` also starts a service of `init.yaml` that has not run or has ended; the statuses are the LSB's (`status` gives 3 for a stopped service). A service is any running app, not only those of `init.yaml`.

## Addendum 2026-12-23: the daemons

The services take the name, flags and configuration format of the Linux daemon that does their job, as subsets that refuse an unknown key by name, each with a `/data/<daemon>/` override ([ADR 080](080-per-app-data-directories.md)):

| Was | Now | Configuration |
| --- | --- | --- |
| `logd` | `syslogd` | `/etc/syslog.conf` ([ADR 038](038-userspace-logging.md)) |
| `telnet_shell` | `telnetd` | none; `-p PORT` |
| `wifi_daemon` (WiFi) | `wpa_supplicant` | `/etc/wpa_supplicant/wpa_supplicant.conf`, replacing `known.yaml` ([ADR 044](044-daemon-control-plane.md)) |
| `wifi_daemon` (SNTP) | `ntpd` | `/etc/ntp.conf` ([ADR 053](053-wall-clock-sntp-in-userspace.md)) |

Compatibility: none for names. An `init.yaml` entry that names an old service (`wifi_daemon`, `logd`, `telnet_shell`) fails like any unknown app, with one log line, and `dbt system check` refuses a profile that names it. Commands keep no alias, as above. `known.yaml` is imported once into the new file (`wpa_migrate`) and left in place; that import is removed one tagged release after this change.

Named deviations, each with its reason. No control socket: `wpa_supplicant`'s requests go through the app mailbox and `/run/wpa_req`, answers through `/run/wpa_reply`, because DuneOS has no `AF_UNIX` socket. `DUNEOS_SURVEY_PASSIVE` is an extension verb with the §4 reason: `wpa_ctrl` has no request that listens without probing, and Linux does it with `iw dev wlan0 scan passive`, which is wired to it. No `/dev/log` for the same `AF_UNIX` reason. `telnetd -l` accepts only `/bin/sh`, the built-in shell, because another program cannot own a socket as its console.

`kb_iomatrix` stays YAML (`/data/kb_iomatrix/config.yaml`, then `/etc/kb_iomatrix/config.yaml`), by §4's exception: no Linux tool configures the latch mode of each modifier of a GPIO key matrix, since Linux keeps keymaps and sticky keys in the keyboard layout (kbd, XKB). It is now editable on the device (`restart kb_iomatrix` applies an edit), as §3 asks.

`/run` replaces `/tmp/state` ([ADR 027](027-ambient-system-state.md)), and `apps/system/btn_gpio`, a stub that nothing started, is removed.

## Addendum - `run` is gone, an app starts by its name (SHELL-RUN-01)

`run` has no Linux counterpart and is removed: `NAME` runs an app in the foreground, `NAME &` makes it a job of the shell that read the line (`jobs`, `wait [%N|PID]`, `kill`), and `start-stop-daemon -S -b -x PATH [-- ARGS...]` is the detached launch. `$PATH` defaults to `/bin:/sd/bin:/sd/apps`; a word containing `/` is a path in every shell, with `.dap` added when missing, and an unknown name answers `NAME: not found` (127).

Named deviations from BusyBox ash, listed in `docs/user/shell-scripting.md`: `&` is refused on `a && b`, on built-ins, functions, scripts and groups; a background pipeline is refused on boards without PSRAM; at most 3 jobs (`shell: too many jobs`); the job end report appears at the next prompt, not asynchronously; `dbt shell` reads the status of `cmd &` through its end mark only.

## Addendum 2026-12-24: `login`, `passwd`, `/etc/shadow` (TELNET-LOGIN-01)

`telnetd` starts `/bin/login` on each connection, as BusyBox's does (`-l`, default `/bin/login`; `-b ADDR` as BusyBox). The two new commands take the Linux names, and the formats are Linux's: `/etc/passwd` and `/etc/shadow` lines, hashes `$6$` (sha512crypt, 5000 rounds), readable by `openssl passwd -6`, libxcrypt, musl and BusyBox. The per-device override of ADR 080 applies: `/data/etc/shadow` is read before `/etc/shadow` and is the file `passwd` writes (a flash replaces `/etc`); no image ships a hash.

Named deviations, each with its reason: `passwd -d` is refused (on Linux it empties the password so the account opens with none, which is the state this feature removes); `-l /bin/sh` is refused for the same reason; `login -f -h -p` are refused; only `root` exists. `passwd` reads the terminal its shell lent it through `/tmp/.tty.<shell pid>`, because a child's file descriptor 0 is the ESP-IDF console and not the shell's input (a Linux child inherits its terminal; here the fd table is global and the shell lends the numbers). The telnet shell marks its file remote, and then `passwd` asks the current password first.

## Addendum 2026-12-24: the GPIO, I2C and battery commands, and the names that stay

`gpio` becomes `gpioinfo`, `gpioget` and `gpioset` (libgpiod 2.2.4, the sources of `tools/gpioget.c`, `gpioset.c`, `gpioinfo.c` and `tools-common.c` read), `i2c read` and `i2c write` become `i2cget`, `i2cset` and `i2ctransfer` (i2c-tools 4.4, `tools/i2cget.c`, `i2cset.c`, `i2ctransfer.c` and `i2cbusses.c` read; each command's README names its deviations), and `battery` goes: `cat /sys/class/power_supply/battery/capacity` answers. No alias; the old names answer `not found`. `i2ctransfer` sends the messages of a line one by one except one pair: a write followed by a read at the same address is a combined transfer (repeated start), the only one the I2C driver builds; any other sequence has a stop between messages, where i2c-tools uses a repeated start throughout. A number with a leading `0` is octal, as with i2c-tools. Each command has a `README.md` beside its code, with its named deviations. A Linux name is taken only when the tool keeps its contract: these keep the options, texts and exit statuses of the upstream tools, and refuse any other option by name.

`exit` with no number ends with the status of the last command. A shell started by `init.yaml` has no parent to read it and ends with 0, so a typed `false; exit` never counts as a crash of the console service.

Every image carries `/etc/os-release` (`NAME`, `ID=duneos`, `VERSION_ID`, `PRETTY_NAME`, `VARIANT_ID` = the profile). The file is under 256 bytes, so LittleFS keeps it inline in its directory entry and it costs no block of its own. A board that already stages `/etc` (the CardPuter and the T-Embed, the two release images) packs in no more blocks. A board with no `/etc` tree (the M5Stack Core, the Guition, the others) gains the directory itself: LittleFS gives every directory one metadata pair, which is 2 blocks (measured: the Guition image goes from 415 to 417 blocks of 768). The path is fixed by os-release(5), so the cost is accepted (owner, 2026-12-24) and not avoided.

### Names with no Linux counterpart

| Name | Why it stays |
| --- | --- |
| `.dap` | FAT has no execute bit: the suffix is what says "program" on a card and on a PC. It is never typed. |
| `i2c_watch` | Polls one address every few milliseconds and prints only the changes, with their time, to find a loose wire. The closest on Linux is `watch -n 0.1 i2cget ...`, which starts a program at each poll and keeps no history. |
| `battery_daemon` | On Linux the kernel reads the gauge; `upower` only publishes what the kernel already knows, the opposite job. |
| `/board.info` | Describes the hardware (pins, screen), which Linux keeps in the device tree, not in `os-release`. |
| `/dev/shot0`, `shot` | On Linux you read `/dev/fb0`; here the small boards keep no copy of the screen, so drawing must be recorded (ADR 061). |
| `/dev/logic0` | Linux has no standard node for a logic analyser; the closest is a debug file of one driver. |
| `/dev/raw80211` | Linux uses a monitor interface and an `AF_PACKET` socket, which the IP stack here does not have. |
| `/dev/companion<N>` | Programs a second chip on the board; Linux has one private driver for each such chip (ADR 076). |
| `iconcache` | Draws the SVG icons of every app into picture files, in the theme's colours and each size the screen uses. `gtk-update-icon-cache` draws nothing: it writes one index of the pictures a theme already has. `rsvg-convert` draws one file it is given. |
| `execbench` | Times this system's two places for app code, internal RAM and PSRAM. A measuring tool of the full images, with no counterpart. |
| `usbmode` | Chooses what the USB plug is at the next start; Linux has no command for it. |
| `reboot download` | The only software way into the flashing mode on a native-USB board. |
| `KEY_*` values | A key event carries the character itself (`KEY_ENTER` is 13); Linux sends a key number and needs a keyboard layout. Moving to key numbers changes every keyboard app and driver. |

## Addendum - `wpa_supplicant -B` is refused, a second copy refuses to run (FIT-01)

`-B` was accepted and ignored, which breaks rule 1: a Linux flag that means something else here, or nothing, must not be accepted. DuneOS has no `fork` and no way for a running program to leave its parent, so a daemon cannot detach. `wpa_supplicant -B` now answers `wpa_supplicant: -B is not supported, use 'wpa_supplicant &'` with status 1 before it touches a file or the radio, and the usage line no longer names it. `wpa_supplicant &` is a job of the shell that read the line; `start-stop-daemon -S -b -x wpa_supplicant` is the launch that outlives it (a telnet session's jobs end with the session). A real detach is a kernel call like `daemon(3)` that would also serve `hostapd -B`; it changes the ABI and the supervisor, and it is a roadmap row, not part of this change.

A second `wpa_supplicant` refuses to run: when another live program of that name exists it prints `wpa_supplicant: already running` on fd 2 and to the kernel ring and exits 1 before writing any state file. A stopped service record does not count. The shell does not refuse two instances of a program; the daemon refuses, because the control mailbox and the radio have one owner. The other daemons and the process id in the message follow with MULTI-RUN-01.

## Addendum 2026-12-25: Ctrl-C and the terminal

`cat`, `wc`, `head`, `sleep`, `ping`, `tail` and `logread` follow Linux on Ctrl-C: the terminal's `VINTR` stops the foreground and the program sees `SIGINT`, not a `0x03` byte on fd 0 ([ADR 087](087-terminal-line-discipline.md)). `TIOCSCTTY` takes its Linux number without process groups; the deviation block of `termios.h` lists what differs.
