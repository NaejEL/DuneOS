# kb_iomatrix

Reads the keyboard of the CardPuter, and decides whether Fn, Shift, Ctrl and Alt stay on after a press.

The CardPuter starts it with the board, and you have nothing to do. Without it the keys do nothing.

## Example

As shipped, one press on Fn turns it on until the next press. To have to hold it instead:

```text
$ mkdir -p /data/kb_iomatrix
$ echo fn: momentary > /data/kb_iomatrix/config.yaml
$ service kb_iomatrix restart
```

To check what the keyboard sends, use [`evtest`](../bin/evtest/README.md).

## The configuration file

One line per key you want to change, `name: mode`. The names are `fn`, `shift`, `ctrl` and `alt`.

| Mode | What one press does |
| --- | --- |
| `momentary` | On only while you hold the key |
| `toggle` | On until you press it again |
| `oneshot` | On for the next key only |

The status bar shows the ones that are on. Holding a key always works, whatever the mode.

The CardPuter ships with `fn` and `shift` on `toggle`, `ctrl` and `alt` on `oneshot`. Those are in
`/etc/kb_iomatrix/config.yaml`; what you write in `/data/kb_iomatrix/config.yaml` changes only the keys it names,
and survives an update of DuneOS. The Opt key always works like `momentary`.

`#` starts a comment. A line it does not understand refuses the whole file, and the shipped settings are used. The
reason is in [`dmesg`](../bin/dmesg/README.md):
`line 1: cannot use 'fnn' (fn, shift, ctrl, alt: momentary, toggle, oneshot)`.

## Usage

```text
kb_iomatrix
```

It takes no argument. On a board without this kind of keyboard it ends at once.
