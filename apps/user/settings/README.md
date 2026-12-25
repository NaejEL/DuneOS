# settings

Shows what the board reports about itself and changes the screen, theme, input and SD card settings.

## Example

Open **Settings** from the launcher. It lists panels. Open **Brightness**, press Down to dim the screen one step, then Enter to keep it.

The status bar shows `Saved`. If you go back without confirming, the previous level comes back.

## Moving around

Up and Down (or the wheel) move through the list and Enter opens a panel. Back goes up one level, and leaves the app from the list. A panel taller than the screen scrolls with Up and Down. The status bar always names the control of your board for each action.

A panel only appears if the board has the hardware for it. A board without a dimmable screen has no Brightness, and a board with no SD card has no Wallpaper.

## Panels that only show information

* **About** shows the board name, kernel version, ABI version, the version of Settings and the uptime.
* **Memory** shows the free internal memory, the largest free block, the low-water mark, and whether the board has PSRAM.
* **Display** shows the display driver, its size, its rotation and whether the backlight can be dimmed.
* **Storage** shows the space used and free on each storage area.
* **Battery** shows the level, the voltage and whether it is charging. It says `service off` if the battery service is not running.
* **Time** shows the date and time in UTC, or `not set`.

## Panels you can change

| Panel | What it does |
| --- | --- |
| **Theme** | Pick a colour palette and press Enter. The launcher and the apps use it the next time they start. Settings itself changes at once. |
| **Wallpaper** | Pick a `.dr` picture from `/sd/share/wallpapers/`, or `None`. It lists at most 10 rows, `None` included. |
| **Brightness** | Up and Down change the level in steps of 10 percent, from 10 to 100. Enter keeps it across reboots. |
| **Input** | See below. Only the choices the board can use are shown. |
| **SD card** | Shows the card state, name, size, free space, type, label, open files and whether USB is using it. Enter opens a menu: **Eject** and **Format...** when the card is mounted, **Remount** when it is not (**Format...** also when the card cannot be mounted). Formatting asks for a second confirmation and **erases everything**. |
| **Network** | Shows the WiFi state, the network name and the signal, and the board's own network (**AP**). Enter offers **Open Wi-Fi** when the WiFi app is installed, and the name, the passphrase and the on/off switch of the AP when [hostapd](../../system/hostapd/README.md) is. Turning the AP on with no name saved asks for one first; on a board without PSRAM it asks before it stops the WiFi connection, because only one of the two fits. See [Your own WiFi network](../../../docs/user/access-point.md). |
| **LED ring** | On a board with a LED ring: light on or off, mode, palette, level and, in ambient mode, the effect. Enter steps a row to its next value. |
| **Restart** | Asks for confirmation, then restarts the board. |

Settings that are kept (theme, wallpaper, brightness, input) are saved in the board's `/data` area. If the board has none, the status bar says `Not saved: no /data` and the change lasts until the next reboot.

## Input panel

On a board with a wheel, press Enter on the Input panel to edit it, move to a choice and press Enter to save it.

* **wheel** is either `board` (the way the board ships) or `inverted`, which turns the direction round.
* **hold** is how long a press must last to count as a hold, which opens the action menu of an app. The choices are `board` (the board's own time, shown in milliseconds in the row) and 400, 600, 800, 1000 or 1500 ms.

Choosing `board` again puts the original behaviour back. Settings follows the change at once. Apps that are already running keep what they started with, and pick the new value up the next time they start. A very short hold time makes a slow ordinary press count as a hold; if that happens, choose `board` again.

A board with no wheel, such as the CardPuter, shows the panel as a read-only list: whether there is a keyboard, how many buttons and wheels there are, and the control for each action.

## See also

* [The launcher](../../../docs/user/the-launcher.md), which opens Settings and shows the theme and wallpaper.
* [The SD card](../../../docs/user/sd-card.md), for what Eject, Remount and Format do.
