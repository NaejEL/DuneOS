# Your own WiFi network

Besides joining a network, a board can open one of its own, for a phone or another board
to join. The network is a small access point called `ap0`. It needs a board with its own
WiFi radio; boards whose WiFi is a companion chip have no access point.

## From Settings

Open **Settings**, then **Network**. The **AP** row says `off`, `on` with the network name,
its address, how many stations are connected and its security, an error, or
`hostapd not installed`. Press the select key for the actions:

- **AP: SSID** types the network name (1 to 32 characters).
- **AP: passphrase** types the passphrase (8 to 63 characters). It is shown as stars, and
  Settings never displays it again.
- **AP: turn on** / **turn off** starts or stops the network.

Saving writes `/data/hostapd/hostapd.conf` with WPA2 and the CCMP cipher; if the access point
is running, it restarts with the new name or passphrase. The on/off state is for this boot
only: after a restart the network is off until you turn it on again.

If no network name is saved yet (in `/data/hostapd/hostapd.conf` or `/etc/hostapd/hostapd.conf`),
**AP: turn on** asks for the name, then the passphrase, then starts the network. Leaving either
entry starts nothing and saves nothing. While the access point is not on, the row says why in
hostapd's own words, for example `hostapd: no configuration file`; if nothing reports it on
within ten seconds, Settings says that hostapd did not start it.

### One at a time on a board without PSRAM

Boards with no PSRAM (the CardPuter) cannot hold the access point and the WiFi station side by
side: they share one radio and the memory for both programs does not fit. Settings, the **WiFi**
app and the **WiFi scan** app therefore keep to one: turning the access point on says that it
stops the station, stops it and waits until it is gone (at most three seconds, otherwise nothing
is started and you are told), then starts hostapd. Opening **WiFi** or **WiFi scan** does the same
the other way round. **AP: turn off** stops hostapd, which gives its memory back. A board with PSRAM
keeps both running.

The shell does not enforce this: `hostapd &` beside the running station works if you start
both by hand, and on a board without PSRAM the apps may then fail to load for lack of room. That
is yours to manage.

## From the shell

Everything Settings does is a text file you can write yourself. For an open test network:

```text
mkdir /data/hostapd
echo interface=ap0 > /data/hostapd/hostapd.conf
echo ssid=my-board >> /data/hostapd/hostapd.conf
echo channel=1 >> /data/hostapd/hostapd.conf
echo hw_mode=g >> /data/hostapd/hostapd.conf
hostapd > /dev/null 2>&1 &
hostapd_cli status
```

For anything more, `edit /data/hostapd/hostapd.conf` opens it in the [editor](../../apps/system/bin/edit/README.md).
[`hostapd_cli reload`](../../apps/system/bin/hostapd_cli/README.md) applies a change, and a file with a mistake is refused by name while the
running network stays up. The accepted lines, WPA2, WPA3 and the other modes are listed in the
[page of hostapd](../../apps/system/hostapd/README.md#the-configuration-file). To give the network its own address
range and a DHCP server, see [networking](../../apps/system/networking/README.md) and
[dnsmasq](../../apps/system/dnsmasq/README.md).

A `hostapd.conf` copied from a Linux howto often carries lines this one does not accept
(`driver=nl80211`, `ctrl_interface=...`): the board names the first one it refuses; delete the
line and reload.

## Who can read the passphrase

The passphrase is stored in clear text in `/data/hostapd/hostapd.conf`, on the board's own
flash. Any app that is allowed to read files can read it, including `cat` and `edit`, and so
can anyone with a shell on the board. It is not visible over USB file transfer and is never
copied to the SD card. Do not reuse a passphrase you care about, and use a different one for
each board.
