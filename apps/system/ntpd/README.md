# ntpd

Sets the clock of the board from the internet.

## Example

```text
$ ntpd -q
```

It sets the clock once and ends, with status 0 when it worked. It gives up after a minute.

You rarely have to type it: on a board with WiFi, [wpa_supplicant](../wpa_supplicant/README.md) does it by
itself after it joins a network, then every hour. The date is shown by the **Time** panel of
[Settings](../../user/settings/README.md).

The clock is always UTC: there is no time zone.

## Usage

```text
ntpd [-n] [-q] [-p SERVER]...
```

| Option | What it does |
| --- | --- |
| `-q` | Set the clock once, then end |
| `-p SERVER` | Ask this server. You can give up to 4 |
| `-n` | Accepted, changes nothing: it always stays in the foreground |

Without `-q` it keeps running: it sets the clock as soon as the board has a route to the internet, then every
hour, and tries again every 30 seconds after a failure.

Without `-p` it uses the servers of its configuration file, else `pool.ntp.org`.

## The configuration file

`/data/ntpd/ntp.conf` when it exists, else `/etc/ntp.conf`:

```text
server pool.ntp.org iburst
```

One `server` line per server, up to 4. `iburst` is accepted and changes nothing, and `#` starts a comment.
Any other word is refused, for example `ntp.conf: line 2: unsupported keyword 'driftfile'`, and `ntpd` ends
with status 2.

## When the clock stays wrong

- Check the network with [`ping`](../bin/ping/README.md), then type `ntpd -q`: the reason is in
  [`klog`](../bin/klog/README.md).
- On a board with little memory, such as the CardPuter, `ntpd` may find no room while the launcher is open.
  It is tried again later.

## Differences from Linux

It asks for the time and sets the clock at once. It does not measure the drift of the clock nor correct it
slowly, and it does not answer other machines.
