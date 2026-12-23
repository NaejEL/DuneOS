# waves

Shows a captured signal as a timing diagram (a chronogram), so you can see when each line goes high or low, and decodes I2C traffic on top of it when the capture has an SCL and an SDA line. It opens `.vcd` files (Value Change Dump) from the SD card, such as the captures [i2cscope](../i2cscope/README.md) saves, and it is opened from the launcher.

## Example

Capture a bus with **Sniff bus** in i2cscope and save it: the file is `/sd/i2csniff-000.vcd`. Open **waves**. It lists the `.vcd` files in the top folder of the SD card:

```text
waves
i2csniff-000.vcd
i2csniff-001.vcd
```

Pick one with select. The screen draws each line of the capture as a wave with its name, and under it a row of I2C marks: `S` for a start, `P` for a stop, an address such as `6Br` or `6Bw` (read or write), and the data bytes in hexadecimal. A byte the device did not acknowledge is drawn in red. Back returns to the list, and Back from the list leaves the app.

## Moving around

The status line at the bottom reminds you of the keys.

| To do this | On a keyboard | On a knob and button |
| --- | --- | --- |
| Zoom in or out | up and down | turn the knob |
| Move along the time axis | left and right | the board's second axis, if it has one |

A board with only a knob and a button can zoom but may not be able to pan.

## What it reads

- Files that end in `.vcd` (any letter case), in `/sd` itself, not in its folders. It lists up to 32 and shows names up to 40 characters.
- Up to 8 one-bit lines named in the file, and up to 1024 changes of level. Times are read as microseconds, as i2cscope writes them; a longer capture is cut at that point.
- The I2C marks appear when the lines are named `SCL` and `SDA`, and up to 256 marks are kept. Any other digital capture still draws as waves with no marks.

If the card has no `.vcd` file the screen says `No .vcd on /sd`.
