# kb_iomatrix configuration

`kb_iomatrix` reads the CardPuter's key matrix through a GPIO matrix and turns it into input events. Its one setting is how each sticky modifier behaves.

## Where the file is

The board's `/etc/kb_iomatrix/config.yaml` is read first, then `/data/kb_iomatrix/config.yaml` over it: a modifier the `/data` file lists takes its mode, the others keep the board's. With neither file every modifier toggles. A file that is refused is reported and ignored whole, and the other one still applies.

Edit it on the device and restart the daemon:

```text
mkdir /data/kb_iomatrix
nano /data/kb_iomatrix/config.yaml
restart kb_iomatrix
```

`/data` is kept across a re-flash.

## Format

One line per modifier, `name: mode`. `#` starts a comment and blank lines are skipped. A modifier no file lists toggles. The two files are merged, the `/data` one winning line by line.

```text
fn: momentary
shift: oneshot
ctrl: toggle
alt: toggle
```

| Name | Modifier |
| --- | --- |
| `fn`, `shift`, `ctrl`, `alt` | the four sticky modifiers |

| Mode | Meaning |
| --- | --- |
| `momentary` | active only while the key is held |
| `toggle` | one press latches it, the next press releases it |
| `oneshot` (or `one-shot`) | active for the next key press only |

Any name outside the four modifiers, and any line without a colon, refuses the file with `line N: cannot use '<name>' (fn, shift, ctrl, alt: momentary, toggle, oneshot)`; a mode that is not one of the three refuses it with the same message, naming the modifier, never the mode text.

## Why this is YAML

DuneOS daemons that do a job a Linux daemon does take that daemon's configuration format. `kb_iomatrix` has no Linux counterpart that reads a GPIO key matrix: Linux describes keymaps and sticky keys in the keyboard layout (kbd, XKB), and no tool sets the latch mode of one modifier on a matrix. A `name: mode` file is therefore its own, small format, with the usual `/data/<daemon>/` override.
