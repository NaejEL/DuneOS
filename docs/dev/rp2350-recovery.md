# RP2350 board: loading an image and getting back

This page is for two Waveshare RP2350 boards: the one with the 2.8 inch touch screen (board name
`waveshare-rp2350-touch-lcd-28`) and the one with the 1.47 inch screen (board name `waveshare-rp2350-lcd-147`). Each has a BOOT key
and a RESET key, and the same ROM. Its chip starts from a mask ROM that can present a USB drive named `RP2350`; nothing a DuneOS image
does can remove that ROM, and DuneOS images never write the chip's one-time-programmable memory.

## Getting to the drive

1. Hold the **BOOT** key.
2. Press and release **RESET**.
3. Release **BOOT**.

A drive named `RP2350` appears. Copying a `.uf2` file onto it loads that file. Pressing **RESET**
alone, with nothing copied, starts whatever is in flash again: the maker's demo on a board that
has not been flashed with anything else.

A board that runs DuneOS goes there without any key: type `reboot download` in its shell, or let `dbt` ask for it (below).
It also goes by itself after four starts in a row that end in a fault, a panic or a hang within 30 seconds. A power
cycle, RESET or a `reboot` ends that count. A running bare image goes with `bootsel` on its console.

## Building and loading DuneOS

```bash
python3 tools/dbt.py system use waveshare-rp2350-touch-lcd-28-default    # or waveshare-rp2350-lcd-147-default
python3 tools/dbt.py flash kernel       # the kernel, at the start of the flash
python3 tools/dbt.py system build
python3 tools/dbt.py system flash       # the system image: the shell and its commands
```

Each command writes one UF2 file to the drive, waits for the board to come back, and fails if it does not. When no drive is mounted and a board of that model
runs DuneOS, `dbt` sends it to the drive first, so only the very first load needs the keys. With two of the same model, name one
with `--port` or `--usb`. The drive must be mounted by the desktop. `/data` is never written.
The shell is on the USB serial port (`dbt shell run "ps"`).

## What the flash costs a running board

The kernel runs from flash, and the flash cannot be read while something else uses its lines:

- a write or an erase stops both cores, interrupts included: about 0.5 ms for a 256-byte page, 45 ms for a 4 KB sector;
- where the BOOT key is an input (`pin: boot` in `board.yaml`), it is looked at every 15 ms, which stops both cores for
  some 30 microseconds. `dmesg` gives the time measured at the start.

An interrupt that comes in the meantime waits. DMA between memory and a peripheral goes on.

## The bare images

```bash
python3 tools/dbt.py flash kernel --ram                # a test image that runs from SRAM
python3 tools/dbt.py flash kernel --ram --arch riscv   # the same image for the chip's RISC-V cores
```

* The boot ROM loads them into SRAM. **Nothing is written to flash**: RESET starts what is in flash again.
* The boot ROM switches the chip to its RISC-V cores for `--arch riscv`; loading an Arm image, or a power cycle, switches back.
* `--ram` is refused with a message on a board whose chip cannot run from SRAM.

The build uses only the pinned neutral tools (`python3 tools/dbt.py setup` fetches them; the RISC-V GCC comes with the first
RISC-V build): an Arm GCC, the pico-sdk 2.3.1 sources for a few clock and register files, and TinyUSB. No compiler found on
`PATH` is used.

## The console of a bare image

The image's USB serial port (CDC) and UART0 carry the same text. Commands, one per line:

| Command | What it does |
|---|---|
| `log` | Prints the whole log kept in RAM again |
| `bootsel` | Reboots to the `RP2350` drive |
| `fault` / `fault illegal` / `fault hang` | Provokes a bad-address read, an undefined instruction, or an endless loop with interrupts off, to see the report |
| `fault irqstack` | An interrupt that overflows its own stack: the board resets by itself and the next start prints which report it got. An image that sets no limit on its interrupt stack (the bare one) says so and does nothing |
| `help` | Lists these |

After a fault or a hang the image reboots by itself within three seconds and prints, before its
banner, which core stopped, the exception, the registers, the name of the task that was running,
and for a hang the heartbeat of each core.

Every start prints the name of the board the image was built for (`board waveshare-rp2350-lcd-147`), and after a report the
image stays in its reporter for ten seconds, or until any command arrives, before it starts again: a PC that was not
connected when the board reset, or an image that crashes before its USB is up, can still be read.

## If the maker's demo is gone

Put the board on its drive (the BOOT and RESET keys, above) and copy the maker's file onto it:

* on the 2.8 inch board, `factory.uf2` from the vendor package, under `C/firmware/lvgl/`;
* on the 1.47 inch board, `01-LCD.uf2` from its package, under `C/uf2/` (the screen demo; `03-RGB.uf2` in the same folder
  is the light's).

The bare images never write flash; `dbt flash kernel` and `dbt system flash` do.

## The status light

What a person in front of the board sees, outside the test runs themselves. On the 1.47 inch board the small RGB light
next to the screen (one WS2812B on GPIO22) shows it at low brightness: blue while an image runs, green when it
passed, red when it failed; the bare image blinks it once a second. The 2.8 inch board has no such light and uses the
screen's backlight: steady while running, one blink a second when passed, five when failed.

## A test session with the board in front of you

`python3 tests/board/rp2350/session.py --board <name>` takes about five minutes and asks for one action at a time. It finds the
board's serial port by its USB identity (`2e8a:0009`, "DuneOS bare image"), never by a name such as `ttyACM0`, and stops when
there is none or when two are plugged in.
`.duneos_board` must hold the same name, and `--arch riscv` runs the session on the RISC-V cores. It needs the BOOT and RESET keys once, for the first load; every next image
is reached with the `bootsel` command of the one that runs. The images, each built by
`python3 tools/dbt.py flash kernel --ram --conformance=<image>` (the flag is refused without `--ram`):

| Image | What it shows |
|---|---|
| bare (no flag) | The clocks measured against the crystal, the audio pins the board declares, the faults above |
| `bringup` | One line for each thing an emulator cannot show: both cores alive, the timer, the doorbells, exclusives, the wait for interrupt, the stack limit |
| `contract` | The scheduler port's contract suite on both cores |
| `clauses` | The 61 clauses of the OSAL conformance suite over the scheduler, then a task overflowing its stack on each core |

Each prints its name, build date, the address of the scheduler lock and the registers the port relies on, for each
core. A reset in the middle of a run is explained at the next start (the test it was in; the totals of a run that
finished), so a PC that connects late loses nothing.

## Pins left alone

Each board names, in `boards/<board>/gpio_policy.h`, the pins no image may drive. On the 2.8 inch board these are GPIO2,
GPIO3 and GPIO4, the audio bus (bit clock, word select, data): the amplifier is always on, and the HAL refuses them. The images read them back at start so a log can
show their reset values. The 1.47 inch board has no audio, so its list is empty and its pins are all free, GPIO16 being the screen's data/command
line and GPIO21 its backlight.
