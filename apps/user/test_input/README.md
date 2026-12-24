# test_input

Presses keys for you, so that a test script can drive an app that has a screen.

No image carries it: build it and copy it to the SD card with `python tools/dbt.py deploy`.

## Example

Open Settings, go down two rows and open that panel:

```text
$ settings > /dev/null 2>&1 &
$ test_input next next validate
```

## Usage

```text
test_input prev|next|validate|back|menu ...
```

It presses the words in the order you give them, about five a second. They are what a key means to an app, not the key
itself, so the same line works on a board with a keyboard and on one with a wheel:

| Word | Keyboard | Wheel |
| --- | --- | --- |
| `prev`, `next` | Up, Down | One step |
| `validate` | Enter | Press |
| `back` | Escape | The board's back button |
| `menu` | None | The board's menu button, if it has one |

The status is 0 when every key was pressed, 1 with no word, 2 when the board has no input device, and 3 at the first
word it does not know or that the board has no key for. The words after that one are not pressed.
