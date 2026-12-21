# The launcher

The launcher is the on-screen menu for picking and starting apps on boards with
a display. It is itself an app that scans your storage, reads each app's
description, and presents everything as a **coverflow carousel**: the focused app
sits large and centred with its name below it, and its neighbours shrink away to
each side. Add an app to the device and it appears the next time the launcher
scans — no configuration.

![The launcher coverflow on the category screen on the CardPuter](../assets/screenshots/app-launcher.png)

![The launcher on the T-Embed, over its wallpaper](../assets/screenshots/app-launcher-tembed.png)

*Real captures: the CardPuter (240×135) and the T-Embed (320×170), shown at 2×.*

On a board with PSRAM (the T-Embed) the launcher keeps your wallpaper and the app
icons in memory once they have been drawn, so stepping through the apps no longer
reads the SD card and the display updates only the part that changed. On the
CardPuter, which has no PSRAM, it reads them from the card as before.

## Two screens: categories, then apps

The launcher has two levels, both shown as the same horizontal carousel:

1. **The category screen** — the launcher's home. Each item is one category of
   apps.
2. **An app screen** — opened by choosing a category; its items are the apps in
   that category.

You move along the carousel, select an item to go deeper (open a category, then
launch an app), and go back up a level. On the category screen, "back" does
nothing — home is home, so the launcher never quits out from under you.

## Categories

Apps are grouped into a fixed set of categories, which each app chooses through
a `category` field in its description:

| Category | For |
| --- | --- |
| `radio` | Sub-GHz and other radio tools |
| `nfc` | NFC / RFID tools |
| `wifi` | WiFi tools |
| `tools` | General-purpose utilities |
| `games` | Games |
| `utilities` | Smaller helpers and system utilities |
| `system` | System apps (shell, daemons, and the like) |

An app that does not name a category is filed under **Other**. Each category
carries its own icon on the category screen, so the groups are easy to tell
apart at a glance.

## Icons

Every app can carry an icon, shown large when it is the focused item in the
carousel. The launcher reads the icon straight from the app, so setting one is
part of building the app — there is nothing to configure on the device. An app
with no icon of its own gets the generic application icon, so the carousel
always looks complete.

The images live on the SD card (`/sd/share/icons`), which `dbt system deploy`
fills in, one set per colour theme, each also gathered in one file so the carousel
reads them faster; the device's flash keeps only a generic app icon. An icon that is missing (an app you added later) is drawn in the
background by the `iconcache` helper while the generic icon shows (not at all without
a card: it has nowhere to write). So without the
card the launcher still lists the apps stored in flash (such as Settings) and
shows the generic icon in place of their own.
Likewise the boot splash shows the logo from the card and draws the DuneOS mark
when there is none.

## Colour theme

The colours of the launcher and of every other app come from one system theme,
`dune` until you change it. Change it in **Settings**, under **Theme**: pick one of
the eleven palettes and confirm. The choice is kept across reboots. Apps that are
already running keep their colours until they are started again, and the launcher
restarts on the new theme when you leave Settings. The icons of a theme you have not
used yet may appear after a moment, as the `iconcache` helper draws them. If the
board has no `/data` storage, Settings says "Not saved: no /data" and the theme stays.

## Wallpaper

The launcher can show a picture behind the icons. Wallpapers live on the SD card, in
`/sd/share/wallpapers/`, as `.dr` images of your screen's size (240x135 on the
CardPuter, 320x170 on the T-Embed); `dbt system deploy` and `dbt release` put the
sample there. To make your own, convert a picture on the PC with
`python tools/dbt.py img convert picture.png wall.dr --resize 240x135` and copy it to
that folder. Choose it in **Settings**, under **Wallpaper** (shown only with a card
in): pick the file, or **None**, and confirm. The choice is kept across reboots and
the launcher shows it the next time it starts. A picture smaller than the screen is
centred, a larger one is cropped. If the file or the card is gone, the launcher shows
the plain theme background.

On a board with PSRAM (the T-Embed) the picture shows through the whole screen:

- the title bar and the status bar at the bottom are a translucent grey, tinted
  by the theme, so you see the wallpaper behind them;
- the labels and the text in the bars have no box behind them, only a one-pixel
  shadow so they stay readable on any picture;
- the icons are no longer rectangles: the corners of each icon are transparent.

Without a wallpaper the bars stay solid, as before. The CardPuter draws the
wallpaper a row at a time from the card, with nothing to blend against, so there the
bars, labels and icons keep their solid backgrounds.

The icon images on the card are drawn by `dbt system deploy` (and by the launcher's
`iconcache` helper for any that are missing). Icons written by an earlier version
have solid corners until you run `dbt system deploy` again, which draws them anew.

## Brightness

On a board that can dim its screen, **Settings** has a **Brightness** entry. Up and down change the
level in steps of 10 percent, from 10 to 100, and the screen follows at once. Confirm to keep the level
across reboots; going back without confirming restores the previous level. The splash screen at the next
boot already shows at the saved level. A board that cannot dim has no Brightness entry.

## Wheel direction and hold time

On a board with a wheel, **Settings** has an **Input** panel you can edit: press the
select control to open it, move to a choice and press again to save. **wheel** turns
the direction round (the choice "board" is how the board ships), and **hold** sets how
long a press must last to count as a hold, which opens the action menu (400 to 1500 ms;
"board" is the board's own time, shown in the row). The choices are kept across reboots,
and "board" puts the original behaviour back. Settings follows the change at once; apps
that are already running keep what they started with and pick it up the next time they
are started. A board without a wheel, such as the CardPuter, has nothing to change there
and the panel stays a read-only list. A short hold time makes a slow ordinary press
count as a hold; if that happens, pick "board" again.

## Screen off when idle

On boards that declare it, the screen turns off after a period with no input and
lights again, at the brightness you chose, on the next key, button or turn of the wheel. That first input only
wakes the screen; it does not select anything.

## Navigating

DuneOS describes navigation in terms of *intents* — "previous", "next",
"select", "back", "menu" — rather than specific keys, and each board maps its own
controls onto those intents. The same launcher therefore feels native on very
different hardware:

- **On a keyboard board (e.g. the CardPuter):** the arrow keys move along the
  carousel, Enter selects (opens a category, launches an app), and the Escape /
  back key goes up a level.
- **On a rotary board (e.g. the T-Embed CC1101):** turning the wheel moves along
  the carousel one item per detent, pressing it selects, and the side button
  goes back.
- **On a three-button board (the M5Stack Core):** the left button (A) moves to the
  previous item and the right one (C) to the next, the middle one (B) selects. Hold
  A or C for about half a second to go back, and hold B to open the menu.

Because it is driven by intents, a fast spin of the wheel or a held arrow moves
through several items at once without the display falling behind.

!!! note "Still being expanded"
    Finer points — per-board control hints, and choosing what runs at boot so a
    device can come up straight into the launcher or into a specific app — are
    documented in the [init / boot configuration](../dev/build-and-flash.md)
    material in the developer guide and will get a user-facing write-up here.

For how an app sets its category and icon, see
[Writing an app](../dev/writing-an-app.md).

## Icons rendering for the first time

After a new app, a new theme, or a missing icon file, the launcher shows the generic
icon and renders the missing pictures from the apps' own drawings, once per boot and
theme. Normally this happens in the background and the icons appear by themselves. On
a board with too little free memory to run both at once, the home screen disappears
for a few seconds while the pictures are rendered, then comes back on the same app.
