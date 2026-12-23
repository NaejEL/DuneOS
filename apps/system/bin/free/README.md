# free

Shows how much memory the board has left, and what has used the rest.

## Example

```text
$ free
boot stack  peak   2764  of   3584  (820 free)
INTERNAL  total 233000  used 147000  free  86000
          largest  40000  low-water  70000
EXEC      free  86000  largest  40000
DMA       free  80000  largest  38000
exec pool 41000 / 65536 used  (iram-only 0 / 0, dram 41000 / 65536)
--- consumed by ---
IDF/startup    52000
DuneOS kernel  30000  (incl 65536 exec pool in 8-bit RAM)
services       18000  (apps + WiFi)
arena     free  30000  largest  30000  (size 65536)
```

The numbers are bytes. Read `free` and `largest` first: `free` is what is left, and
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
