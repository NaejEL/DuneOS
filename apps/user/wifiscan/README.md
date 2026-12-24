# wifiscan

Lists the WiFi access points around you with their signal strength, channel and security, and shows how busy each 2.4 GHz channel is, without ever joining a network. It needs a board with WiFi and a screen, and it is opened from the launcher. It never touches your connection: the WiFi service ([wpa_supplicant](../../system/wpa_supplicant/README.md)) does the scanning and the app only reads the result, starting the service itself if it is not running. On a board without PSRAM it first stops [your own WiFi network](../../../docs/user/access-point.md) if that is on, and says so.

## Example

Open **wifiscan**. The first scan runs at once and the list fills with up to 32 access points, one per row.

Each row shows the name (`<hidden>` when the network does not announce one), the last three bytes of the access point's address, the signal in dBm, the channel and the security (`open`, `WEP`, `WPA`, `WPA2`, `WPA/2`, `WPA3` or `WPA2/3`). The header counts the access points and says how the list is sorted, whether the scan is active or passive and whether it refreshes by itself. Select on a row shows that access point in full: name, address, signal, channel and security. Back goes back, and leaves the app from the list.

## The views and the menu

Open the menu (the menu key, or `m` on a keyboard) for:

| Entry | Key | What it does |
| --- | --- | --- |
| **Refresh now** | `r` | Scans again now. |
| **Channel view** / **AP list** | `c` | Switches between the list and the channel view. |
| **Sort by ...** | `s` | Cycles the sort between RSSI, SSID and channel. |
| **Auto-refresh on/off** | `a` | Scans again every 10 seconds (on at start). |
| **Passive / Active scan** | `p` | Listens for the access points' own announcements instead of probing for them. |

The keys are shortcuts for a board with a keyboard; every one of them is also in the menu, which is how a board with only a knob and a button reaches them.

The **channel view** draws one column for each of channels 1 to 13. A column's height is the strongest signal on that channel and the number above it is how many access points use it. Turn the knob or press the left and right keys to pick a channel; the line at the bottom reads for example `ch 6: 3 AP, best -52 dBm`. Pick the channel with the fewest and weakest neighbours for your own router.

## Good to know

- The list keeps the access point you selected under the cursor when it refreshes or changes sort.
- A scan that gets no answer within 15 seconds is sent again and the header says `No answer, retrying`.
- To join a network, use [wifi](../wifi/README.md), or [iw](../../system/bin/iw/README.md) from the shell.
