# iconcache

Draws the app icons that are missing on the SD card, so that the launcher can show them.

The [launcher](../../user/launcher/README.md) starts it when it finds an icon missing: after you copied a new app to
the card, or picked another theme. On a board with little memory the launcher closes while it works, and comes back
after a few seconds.

## Example

Draw all the missing icons now, instead of waiting for the launcher:

```text
$ iconcache
```

It prints nothing. The status is 0 when every icon could be drawn.

## What it does

It looks at every app of `/bin`, `/sd/bin` and `/sd/apps`, and draws its icon in the colours of the current theme, in
each size the screen uses. The pictures are files on the card, one per icon:
`/sd/share/icons/THEME/SIZE/NAME.dr`. An icon that is already there is left alone.

To have an icon drawn again, delete its file. To start over, delete the folder of the theme:

```text
$ rm -r /sd/share/icons
$ iconcache
```

Without a card it ends at once, and every app shows the same plain icon. It stops at the first error of the card, or
when a PC holds the card, and says why in [`dmesg`](../bin/dmesg/README.md).

It takes no argument. `dbt system deploy` draws the same icons on the PC when it prepares a card.
