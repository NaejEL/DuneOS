# splash

Shows a logo on the screen while the board starts.

## Example

Put your own logo there:

1. Save it as `boards/<board>/etc/splash/logo.png` in the source of DuneOS.
2. Copy the card's content again with `python tools/dbt.py system deploy`. It converts the picture and fits it to the
   screen.

To see it without restarting the board, close the app that is open, then type `splash`.

## The configuration file

`/etc/splash/config.yaml`:

```yaml
logo: /sd/etc/splash/logo.dr
duration_ms: 2000
```

| Line | Meaning |
| --- | --- |
| `logo` | The picture. It is in the format of DuneOS, which `dbt img convert picture.png logo.dr` makes |
| `duration_ms` | How long it stays, in thousandths of a second |

You can change it on the board with `edit`, but an update of DuneOS puts the shipped one back. To keep your
change, make it in `boards/<board>/etc/splash/` and build the image again.

Without the card or without the picture, it draws the DuneOS mark. The board also uses this moment to set the
brightness you chose.
