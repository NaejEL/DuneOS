# recover

Tells you which app could not start, when the board has nothing else to show.

Normally you never see it. When you leave an app, the board opens the previous one again, or else the
[launcher](../launcher/README.md). If neither can start, usually because the memory is full, it opens this small text
screen instead of staying dark.

## Example

The screen names the app and the reason:

```text
Could not start
settings
not enough memory

Any key: stop Wi-Fi,
then go home
```

Press any key, or the wheel. It stops the network services that were started since the boot
([wpa_supplicant](../../system/wpa_supplicant/README.md), [hostapd](../../system/hostapd/README.md) and
[dnsmasq](../../system/dnsmasq/README.md)), which frees most of the memory, and the launcher comes back. A service
the board starts at boot is left running.

## The reasons

| Text | What to do |
| --- | --- |
| `not enough memory` | Press a key. If it comes back, restart the board |
| `file not found` | The app is no longer there. Was the SD card taken out? |
| `read error` | Check the SD card |
| `permission denied`, `not a valid app`, `not supported` | Copy the app again, in a version made for this DuneOS |
| `error N` | Any other error, by its number |

If this screen cannot start either, the board restarts by itself after 10 seconds.

## For an image of your own

The board opens it by its path, `/bin/recover.dap`, so it only works from the flash of the board: put `recover` in the
`apps_flash` list of an image that has the launcher. You have no reason to start it yourself.
