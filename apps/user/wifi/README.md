# wifi

Scans for WiFi networks, joins one, and forgets the ones you no longer want. It needs a board with a screen and WiFi, and it is opened from the launcher; it starts the WiFi service (`wifi_daemon`) itself when it is not running.

## Example

Open **wifi**. It scans at once and shows up to 16 networks, one per row (the layout below is an example):

```text
Connected HomeNet  192.168.1.23  -52 dBm
>HomeNet  ||||  *
 Cafe      ||
 Guest     |||
```

The header says what the link is doing. A `>` marks the network you are connected to, the bars show the signal and a `*` marks a network that needs a password. Move to a row and press select (the key on a Cardputer, the knob button on a T-Embed): an open network is joined at once, a secured one asks for its password. Back leaves the app.

## Joining and forgetting

- **A network you have joined before** is joined again with the saved password. Select on the network you are connected to does nothing.
- **A wrong password:** while the header says `Connecting ...`, press select again on that network to type the password again.
- **Typing a password:** the characters show as `*`. On a board without a keyboard the app shows an on-screen keyboard. A WPA2 passphrase has up to 63 characters. Select confirms, Back cancels.
- **Forget** removes the saved password of the network under the cursor, and disconnects if you are connected to it.

On a board with a keyboard the letters work as shortcuts: `r` rescans, `d` disconnects, `f` forgets. On a board without letters (the T-Embed), the menu key opens an action list with **Rescan**, **Disconnect** and **Forget**; it only offers what would do something now.

## Where the passwords go

Passwords are saved in `/data/wifi/known.yaml`, one entry per network. If `/data` is not available the join still goes ahead, but the bottom bar says `Not saved: ...` and the network will be forgotten after a restart.

If the scan finds nothing within 8 seconds the screen says `Scan failed`; press `r` or open the menu and pick **Rescan**. If the service cannot be found the screen says `wifi_daemon not found`.

## From the shell

The same joins can be made without a screen with [iw](../../system/bin/iw/README.md), and [ifconfig](../../system/bin/ifconfig/README.md) shows the address. To look at the air around you without joining, use [wifiscan](../wifiscan/README.md).
