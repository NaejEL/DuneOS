# The launcher

The launcher is the home screen on boards with a display. Pick a category, then an
app.

![The launcher on the CardPuter](../assets/screenshots/app-launcher.png)

![The launcher on the T-Embed, over its wallpaper](../assets/screenshots/app-launcher-tembed.png)

## Move around

| | Keyboard (CardPuter) | Wheel (T-Embed) | Three buttons (M5Stack Core) | Touch screen (T-Watch, RP2350 2.8 inch) | One button (RP2350 1.47 inch) |
| --- | --- | --- | --- | --- | --- |
| Previous / next | Arrow keys | Turn the wheel | Left / right button | Slide the row | Press BOOT: next, and the first again after the last |
| Open | Enter | Press the wheel | Middle button | Tap | Hold BOOT half a second |
| Back | Esc | Side button | Hold the left or right button | Slide right from the left edge, or the side button of the T-Watch | Press BOOT twice |
| Menu | | Hold the wheel | Hold the middle button | Keep the finger still, then lift it | |

New apps appear by themselves the next time the launcher opens. An app that does not
name a category is in **Other**.

## Make it yours

Everything is in the **Settings** app, and kept when the board restarts.

**Theme.** Eleven colour palettes, used by the launcher and by every app. An app that
is already open changes the next time you start it.

**Wallpaper.** Pick a picture from the SD card, or **None**. See below to add your own.

**Brightness.** From 10 to 100 %, on boards that can dim their screen. The
[`settings`](../../apps/user/settings/README.md) page has the details of each panel.

**Input** *(boards with a wheel)*. Reverse the direction of the wheel, or change how
long you press before it counts as a hold. **board** puts the original setting back.

## Add your own wallpaper

1. On your PC, convert the picture to the size of your screen: `240x135` for the
   CardPuter, `320x170` for the T-Embed.

    ```bash
    python tools/dbt.py img convert picture.png wall.dr --resize 240x135
    ```

2. Copy `wall.dr` to `/sd/share/wallpapers/` on the card.
3. Choose it in **Settings**, under **Wallpaper**.

A picture smaller than the screen is centred, a larger one is cropped. If the file
or the card is gone, the launcher shows the plain background of the theme.

## Questions

**Why do some apps show the same plain icon?**
Icons are on the SD card. Without the card, every app shows the plain one. After you add
an app or change the theme, the missing icons are drawn once and then appear by
themselves.

**The home screen disappeared for a few seconds. Is that normal?**
Yes. The board is drawing missing icons and needs the memory for it. The launcher comes
back on the same app.

**The screen turned itself off.**
Some boards do this after a while without input. The first key press only wakes the
screen.

**The boot logo.**
The splash screen shows the logo from the SD card, and draws the DuneOS mark when
the card has none.

**Settings says "Not saved: no /data".**
This board image has no storage for settings, so your choice cannot be kept.
