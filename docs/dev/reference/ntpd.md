# ntpd and ntp.conf

`ntpd` sets the wall clock over SNTP. It follows BusyBox `ntpd`'s name and flags and the `ntp.conf` `server` line, as a documented subset. It works on any link that has a default route, WiFi or Ethernet. (Ethernet is covered by host tests only; no board has been run with it.)

```text
ntpd [-n] [-q] [-p SERVER]...
```

| Flag | Meaning |
| --- | --- |
| `-p SERVER` | Ask this server. May repeat, at most 4. Replaces the servers of `ntp.conf`. |
| `-q` | Set the clock once and exit. Status 0 when a server answered, 1 when none did within a minute. |
| `-n` | Accepted and ignored: DuneOS daemons always run in the foreground. |

Any other flag, a flag without its value, or a server name that is empty, 48 characters or longer, or the fifth, is refused with `usage: ntpd [-n] [-q] [-p SERVER]...` and exit status 1.

## What it does

- It waits for an interface with a default route, asks the servers in order until one answers, and sets the clock. The first sync happens as soon as the link is up.
- Resident, it syncs again every hour, and retries every 30 seconds after a failure. Each query waits up to 3 seconds for an answer, and an answer that dates before 14 November 2023 is refused as not a real time. A failure is logged a bounded number of times (three) until the next success.
- With `-q` it syncs once and ends.
- With no `-p` and no `ntp.conf` server, it uses `pool.ntp.org`.
- The clock is UTC. There is no time zone.

The clock is set with `settimeofday`, which needs the time permission; `ntpd` carries it, and no other app should.

### On boards with no PSRAM

`ntpd` is not resident there, because a resident daemon costs RAM that the board does not have. `wpa_supplicant` runs `ntpd -q` after each link-up, again every hour while the station is connected, and retries every 30 seconds after a failure. On boards with PSRAM, `ntpd` may stay resident and `wpa_supplicant` leaves it alone while it runs. On the CardPuter the `ntpd -q` needs the exec pool free for it: while the launcher is loaded beside the WiFi stack the pool can be too full to load `ntpd`, and the clock then stays unset until the next try. An interactive `ntpd` always prints its error on the terminal.

A failure streak is kept in `/run/ntpd_streak`, two bytes (sync failures, configuration refusals) that are overwritten in place, so a run started by the daemon logs a repeated failure a bounded number of times and a refused `ntp.conf` is counted apart from a server that did not answer. A configuration that parses again puts its byte back to zero. The file is gone after a reboot. `ntpd` writes its warnings and errors to the kernel ring, where `syslogd` collects them; its info lines are dropped. You can also run `ntpd -q` by hand at any time, and `ntpd -q -p pool.ntp.org` to check a server.

## Where the configuration is

`/data/ntpd/ntp.conf` if it is a regular file, else `/etc/ntp.conf`. The whole file wins: the two are never merged. `-p` wins over both.

```text
mkdir /data/ntpd
echo server pool.ntp.org iburst > /data/ntpd/ntp.conf
restart ntpd
```

## ntp.conf

Lines are `server HOST [iburst]`. `#` starts a comment, blank lines are skipped. Up to 4 servers, 95 characters a line, 256 bytes in the file. `iburst` is accepted and changes nothing: the daemon asks each server once per attempt.

### Refused constructs

A refused file ends `ntpd` with status 2 and an error line naming the line and the word.

| Construct | Message |
| --- | --- |
| any other keyword (`driftfile`, `pool`, `restrict`, `peer`, `fudge`) | `ntp.conf: line N: unsupported keyword 'driftfile'` |
| `server` with no host | `ntp.conf: line N: server needs a host` |
| any server option but `iburst`, or any word after it | `ntp.conf: line N: unsupported server option 'prefer'` |
| more than 4 servers, or a host of 48 characters or more | `ntp.conf: line N: too many servers or host too long` |
| a line over the length limit | `ntp.conf: line N: line too long` |

## Deviations from Linux

| What | Linux ntpd | DuneOS |
| --- | --- | --- |
| Protocol | full NTP: clock discipline, peers, drift | SNTP: one query, the clock is stepped to the answer |
| Keywords | all of `ntp.conf` | `server HOST [iburst]` only |
| Slewing | adjusts the rate | none: the clock steps |
| Resident | a daemon | a daemon where RAM allows it; `ntpd -q` run by `wpa_supplicant` on boards with no PSRAM |
| Time zone | `TZ`, `/etc/localtime` | UTC only |
