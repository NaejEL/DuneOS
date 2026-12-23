# gfx_demo

Draws a short test sequence of shapes, text and colours on the display, to check that the screen works.

## Example

Open **gfx_demo** from the launcher. It runs by itself for about six seconds, then clears the screen to `Done.` and ends:

```text
1. Seven colour bars and the text "DuneOS libgfx"   (2 s)
2. A checkerboard with three lines of text           (2 s)
3. A red, green and blue gradient                    (2 s)
4. "Done."
```

Nothing to press. It takes no arguments and does not read any input.

## When to use it

* After flashing a new board, to see that the display shows colours and text the right way round.
* To check that the screen size and orientation are what you expect: the bars and the gradient fill the whole screen.

If it cannot open the display it ends with an exit code of 10 or more. The code says at which step it failed.
