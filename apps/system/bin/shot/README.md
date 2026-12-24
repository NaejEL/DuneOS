# shot

Takes a screenshot of what the board's screen shows and saves it on the memory card.

## Example

```text
$ shot arm
shot: armed
$ shot snake
shot: wrote /sd/shots/snake-1.shot
```

The file is saved as `/sd/shots/NAME-N.shot`: `NAME` is the word you gave, and
`N` counts up (1, 2, 3...) so a new capture never replaces an old one. With no
name, it is `screen`. The file is a raw capture; turn it into a PNG on your
computer with `dbt screenshot --from FILE` (see
[Screenshots](../../../../docs/dev/screenshots.md)).

## Usage

| Command | What it does |
| --- | --- |
| `shot arm` | Start recording what is drawn |
| `shot [NAME]` | Save the capture as `/sd/shots/NAME-N.shot`; `NAME` defaults to `screen` |
| `shot off` | Stop recording |

`NAME` is up to 24 letters, digits, `_` or `-`. It prints one line,
`shot: wrote PATH` or `shot: error: REASON`, and returns 1 on an error.

## Arm first on the CardPuter

The CardPuter cannot read its screen back, so it can only capture what is drawn
after `shot arm`. Arm, then start the app (or make it redraw), then `shot NAME`.
Taking a capture ends the arming. While armed every drawing is also written to
the card, so apps run slowly: if you armed and then changed your mind, type
`shot off`. An arm nobody uses stops by itself after 90 seconds.

The T-Embed keeps the whole picture in memory, so it does not need `shot arm`.
`arm` is accepted and does nothing there.

If the card cannot be written, the error says so.

`shot` has no Linux counterpart: on Linux you read `/dev/fb0`, but the small boards keep no copy of the screen, so drawing must be recorded first (`shot arm`). See "Names with no Linux counterpart" in [ADR 083](../../../../docs/adr/083-linux-userland-names-and-formats.md).
