# Screenshots

`dbt screenshot` captures what a board's screen shows and writes a PNG. The
kernel side is [ADR 061](../adr/061-screen-capture.md).

## From the PC

```bash
python tools/dbt.py screenshot --app snake --out snake.png
python tools/dbt.py screenshot                 # whatever is drawn after the arm
python tools/dbt.py screenshot --from snake-1.shot --scale 2 --crop 0,0,120,68
```

| Option | Meaning |
| --- | --- |
| `--app NAME` | Start `NAME` as a background job (`NAME &`), wait `--delay` seconds (default 3), then capture. |
| `--out PNG` | Output file. Default `./<stem>-<n>.png`. |
| `--scale 1\|2` | Nearest-neighbour enlargement. |
| `--crop X,Y,W,H` | Keep a region of the rotated image. |
| `--port P` | Serial port of the board's shell. |
| `--to DIR`, `--mtp [SEL]` | Where to read the SD card: a mounted directory, or the board over MTP. |
| `--from FILE` | Convert a local `.shot` file; no board needed. |

The command types `shot arm`, `NAME > /dev/null 2>&1 &` and `shot NAME` at the board's shell
(`shot` is shipped on the SD card of `cardputer-default` and `t-embed-default`,
and in flash in `t-embed-release`; `cardputer-release` leaves it out, its flash
image has no room for it, so copy `shot.dap` to `/sd/bin`),
waits for the `shot: wrote <path>` line, then reads `<path>` from the SD card.

## On the board

```text
shot arm        start recording what is drawn (arming again blanks the mirror)
shot [STEM]     write /sd/shots/STEM-N.shot (STEM defaults to "screen"); ends the arm
shot off        stop recording, remove the mirror (a capture already did)
```

It prints one line: `shot: wrote <path>` or `shot: error: <reason>`.

### CardPuter: arm first, then draw

The CardPuter keeps no copy of the frame and its display bus cannot be read back.
While armed, `libdisp` sends every area it writes to the panel to `/dev/shot0`
too, and the kernel writes those rows into `/sd/shots/.mirror`. Only what is drawn
**after** `shot arm` is captured: start the app after arming, or make it redraw.

The shell, `g_shell`, also draws. To capture another app cleanly, stop it first:
`stop g_shell`, then `dbt screenshot --app NAME`.

Arm is for **one capture**: a successful `shot` disarms and removes the mirror,
and an arm nobody takes within 90 s disarms by itself at the next drawn area. While
armed every area an app draws is an SD write, so a board left armed redraws
slowly in every app. `dbt screenshot` sends `shot off` itself when a capture fails
or is interrupted; after a manual `shot arm` you did not follow up, type
`shot off`.

`dbt screenshot --app NAME` stops with an error when the shell's answer to
`NAME > /dev/null 2>&1 &` is not a job line `[N] PID` (`NAME: not found`, too many jobs): it never
captures a blank screen. `g_shell` needs a keyboard (`requires: keyboard`), so on
the T-Embed it draws nothing; use another app there.

### T-Embed

`/dev/fb0` keeps the whole frame in PSRAM. `shot` copies it, so arming is not
needed (it is accepted and does nothing).

## Capture file format

Little-endian, a 16-byte header, then `width*height*2` pixel bytes, rows top to
bottom. The file is exactly `16 + width*height*2` bytes.

| Offset | Type | Field |
| --- | --- | --- |
| 0 | 4 bytes | magic `DSHT` |
| 4 | u8 | version = 1 |
| 5 | u8 | pixel format: 1 = RGB565 |
| 6 | u8 | byte order: 0 little-endian, 1 big-endian (panel order) |
| 7 | u8 | rotation: quarter turns clockwise to apply when converting (0 to 3) |
| 8 | u16 | width |
| 10 | u16 | height |
| 12 | u16 | flags: bit 0 = mirror capture (pixels not drawn since `shot arm` are 0) |
| 14 | u16 | reserved = 0 |

The board writes byte order 0 and rotation 0. The constants live in
`kernel/duneos_kernel/include/duneos/shot_format.h`; `tools/dbt/screenshot.py`
reads them, and a test keeps the two in step.

## Costs and limits

- While armed, each drawn area costs an SD write on the drawing app's task.
  Frames are slower until `shot off`.
- On an armed CardPuter, `shot NAME` first waits until no area has been mirrored
  for 400 ms (20 s at most; a full launcher frame costs several seconds of SD writes), because the SD writes keep an app drawing long after
  `dbt screenshot --delay`; an animating app is captured after the 20 s.
- `kill`/`stop` of an armed app is completed at the next row boundary of a mirror
  write (the write returns early); a stop never deletes a task inside an SD
  read, write, open or close, it waits for the call to end, 4 s at most
  ([ADR 060](../adr/060-stop-is-a-request.md) addendum).
- In `usb.msc` mode SD writes fail: `shot` prints the error and does not hang.
- A stale `.mirror` after a reboot is overwritten at the next arm.
- The capture runs on the stack of the app that calls `ioctl`; an armed app drawing deep in its own stack needs headroom for the FatFS write path.
