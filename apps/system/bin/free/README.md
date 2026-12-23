# free

Shows how much memory the board has left, and what has used the rest.

## Example

```text
$ free
boot stack  peak   4456  of   5632  (1176 free)
INTERNAL  total 371752  used 250192  free 121560
          largest  60416  low-water 111956
EXEC      free  73560  largest  60416
DMA       free 113772  largest  60416
exec pool 33440 / 65536 used  (iram-only 0 / 0, dram 33440 / 65536)
--- consumed by ---
IDF/startup    19784
DuneOS kernel 166528  (incl 65536 exec pool in 8-bit RAM)
services       63880  (apps + WiFi)
arena     free  10296  largest   9728  (size 65536)
--- network ---
  -      driver init   free 170644 -> 138708  (-31936)  largest  81920
  -      lwip start    free 138708 -> 134692  (-4016)  largest  77824
  wlan0  attach        free 134692 -> 134160  (-532)  largest  77824
  wlan0  associated    free 132460 -> 130712  (-1748)  largest  73728
sockets open 0 peak 1
```

This is the output of a CardPuter with WiFi on. The numbers are bytes. Read `free` and `largest` first: `free` is what is left, and
`largest` is the biggest single block, so it is the limit for one app that needs
one big buffer. `low-water` is the least `free` has been since boot.

## Usage

```text
free
```

`free` takes no argument. A wrong one prints the usage line and returns 1.

## What each line means

| Line | Meaning |
| --- | --- |
| `boot stack` | How deep the start-up code went, and how much of its stack was never used. Left out when the board does not report it. |
| `INTERNAL` | The board's own RAM: total, used, free, the largest free block, and the lowest free value since boot. |
| `EXEC` | Free memory that can hold program code. |
| `DMA` | Free memory that the hardware can read directly. |
| `PSRAM` | External RAM. Only on boards that have it. |
| `exec pool` | The space reserved for the code of running apps, used out of total. |
| `consumed by` | Where the RAM went: ESP-IDF at start-up, the DuneOS kernel, then running apps and WiFi. Left out when the board did not record the figures at boot. |
| `arena` | The pool apps allocate from, when the board has one. |
| `--- network ---` | What the network cost, step by step (WiFi start, joining, and so on), then the sockets in use and their peak. Only on boards with a network driver. |

If the board cannot give the detailed figures, `free` prints one line,
`free heap: N bytes`.

See also [`ps`](../ps/README.md), which lists what is running.
