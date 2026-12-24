# wifi

Scans for WiFi networks, joins one, and forgets the ones you no longer want. It needs a board with a screen and WiFi, and it is opened from the launcher; it starts the WiFi service ([wpa_supplicant](../../system/wpa_supplicant/README.md)) itself when it is not running. On a board without PSRAM it first stops [your own WiFi network](../../../docs/user/access-point.md) if that is on, and says so.

## Example

Open **wifi** from the launcher. It scans at once and shows up to 16 networks, one per row. The header says what the link is doing, and each row has the network name and bars for its signal.

A `>` marks the network you are connected to, the bars show the signal and a `*` marks a network that needs a password. Move to a row and press select (the key on a Cardputer, the knob button on a T-Embed): an open network is joined at once, a secured one asks for its password. Back leaves the app.

## Joining and forgetting

- **A network you have joined before** is joined again with the saved password. Select on the network you are connected to does nothing.
- **A wrong password:** while the header says `Connecting ...`, press select again on that network to type the password again.
- **Typing a password:** the characters show as `*`. On a board without a keyboard the app shows an on-screen keyboard. A WPA2 passphrase has up to 63 characters. Select confirms, Back cancels.
- **Forget** removes the saved password of the network under the cursor, and disconnects if you are connected to it.

On a board with a keyboard the letters work as shortcuts: `r` rescans, `d` disconnects, `f` forgets. On a board without letters (the T-Embed), the menu key opens an action list with **Rescan**, **Disconnect** and **Forget**; it only offers what would do something now.

## Where the passwords go

Networks and passwords are saved in `/data/wpa_supplicant/wpa_supplicant.conf`, the
[configuration file](../../system/wpa_supplicant/README.md#the-configuration-file) of the WiFi service. If `/data` is not available the join still goes ahead, but the bottom bar says `Not saved: ...` and the network will be forgotten after a restart.

If the scan finds nothing within 8 seconds the screen says `Scan failed`; press `r` or open the menu and pick **Rescan**. If the service cannot be found the screen says `wpa_supplicant not found`.

## From the shell

The same joins can be made without a screen with [wpa_cli](../../system/bin/wpa_cli/README.md), and [ifconfig](../../system/bin/ifconfig/README.md) shows the address. To look at the air around you without joining, use [wifiscan](../wifiscan/README.md).
