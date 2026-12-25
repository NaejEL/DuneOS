# RP2350 board: loading an image and getting back

This page is for the Waveshare RP2350 touch display board with the 2.8 inch screen (board name `waveshare-rp2350-touch-lcd-28`). Its
chip starts from a mask ROM that can present a USB drive named `RP2350`; nothing a DuneOS image
does can remove that ROM, and DuneOS images never write the chip's one-time-programmable memory.

## Getting to the drive

1. Hold the **BOOT** key.
2. Press and release **RESET**.
3. Release **BOOT**.

A drive named `RP2350` appears. Copying a `.uf2` file onto it loads that file. Pressing **RESET**
alone, with nothing copied, starts whatever is in flash again: the maker's demo on a board that
has not been flashed with anything else.

A running DuneOS bare image also reaches the drive without any key: type `bootsel` on its USB
serial console (or on UART0, 115200 baud).

## Building and loading

```bash
echo waveshare-rp2350-touch-lcd-28 > .duneos_board
python3 tools/dbt.py flash kernel --build-only     # bare.elf, bare_ram.uf2, bare_flash.uf2
python3 tools/dbt.py flash kernel --ram            # copy the RAM-only image to the drive
python3 tools/dbt.py flash kernel                  # copy the flash image to the drive
```

* `bare_ram.uf2` is loaded into SRAM by the boot ROM and runs from there. **Nothing is written
  to flash**: RESET brings the previous program back.
* `bare_flash.uf2` writes flash. It holds a small stage that copies the SRAM image out of flash and
  enters it, so the flash image and the RAM image are the same program.
* `--ram` is refused with a message on a board whose chip cannot run from SRAM.

The build uses only the pinned neutral tools (`python3 tools/dbt.py setup` fetches them): an Arm
GCC, the pico-sdk 2.3.1 sources for a few clock and register files, and TinyUSB. No compiler found on
`PATH` is used.

## The console

The image's USB serial port (CDC) and UART0 carry the same text. Commands, one per line:

| Command | What it does |
|---|---|
| `log` | Prints the whole log kept in RAM again |
| `bootsel` | Reboots to the `RP2350` drive |
| `fault` / `fault illegal` / `fault hang` | Provokes a bad-address read, an undefined instruction, or an endless loop with interrupts off, to see the report |
| `help` | Lists these |

After a fault or a hang the image reboots by itself within three seconds and prints, before its
banner, which core stopped, the exception, the registers, the name of the task that was running,
and for a hang the heartbeat of each core.

## If the maker's demo is gone

Copy the maker's `factory.uf2` (in the vendor package under `C/firmware/lvgl/`) onto the drive.

## Pins left alone

GPIO2, GPIO3 and GPIO4 are the audio bus (bit clock, word select, data). The amplifier is always
on, so the image never drives them; the HAL refuses to. It reads them back at start so a log can
show their reset values.
