# What is DuneOS

DuneOS is a small operating system for Espressif microcontroller boards
(ESP32-S3, ESP32 and ESP32-P4) — pocket computers like the **M5Stack CardPuter** (a tiny keyboard and a colour screen)
and the **LilyGo T-Embed CC1101** (a rotary wheel, two buttons, and a sub-GHz
radio). It also runs on boards with no screen at all. It turns a board that
would normally run one fixed firmware into something closer to a little console:
a system that boots to a shell or, on a board with a display, an on-screen menu —
and runs *apps* you can add and remove yourself.

<p align="center">
  <img src="../../assets/screenshots/app-launcher.png" alt="The launcher on the CardPuter" width="330">
  <img src="../../assets/screenshots/app-radar.png" alt="The LD2450 radar app on the CardPuter" width="330">
</p>

*Real captures from a CardPuter (240×135, shown at 2×).*

## The one idea that matters

On most hobbyist boards, the program *is* the firmware. Want a different tool?
You rebuild the firmware and reflash the whole chip.

DuneOS splits those apart. The **operating system** lives in flash and rarely
changes. The **apps** are separate files — `.dap` files — that live on the
device's storage. When you pick an app, DuneOS loads it into memory and runs it;
when you quit, it unloads. Adding an app is copying a file, not reflashing a
chip. This is the same model the Flipper Zero uses for its apps, and it is what
makes DuneOS feel like a device you *use* rather than one you *program*.

## What you can do with it

Out of the box, a DuneOS device gives you:

- **A shell** — a text command line (over USB, or on-screen) with the
  commands you may know from Linux: list files, read files, check free memory, read the kernel
  log, poke GPIO pins, configure WiFi, `ping`, and more. See [The shell](shell.md).
- **A launcher** *(boards with a display)* — an on-screen, scrollable menu of
  your apps, grouped into categories, that you drive with the keyboard or the
  rotary wheel. See [The launcher](the-launcher.md).
- **Apps and demos** — a growing set, from games (snake, tetris) to graphics
  demos, a file browser, a WiFi tool, an I2C scanner, and small network clients.
- **Your own apps** — anything someone has built as a `.dap`. Because apps are
  just files, you [sideload them from an SD card or over USB](running-apps.md).

What a given board can actually *do* depends on its hardware — a radio app needs
a radio, a keyboard app needs a keyboard — but the apps themselves are written
to adapt to the board they land on.

## With or without a screen

The launcher is one way in, not the only one — it needs a display and some keys.
A **headless** board (no screen) is a first-class DuneOS target: it boots
straight to a **shell**, reached over the USB console, a telnet session, or a
UART, and you run apps by typing their names. The CardPuter and T-Embed happen to
have a screen and buttons, so this guide leans on the launcher, but nothing in
DuneOS requires one — which image a board boots is chosen by its profile (see
[Flashing a device](flashing.md)), from a graphical launcher home down to a
console-only shell.

## What it runs on

DuneOS targets the ESP32-S3 family. The two lead devices are:

| Device | What it has |
| --- | --- |
| **M5Stack CardPuter** | Full keyboard, colour TFT screen, native USB, 8 MB flash |
| **LilyGo T-Embed CC1101** | Rotary wheel + buttons, colour screen, CC1101 sub-GHz radio, battery gauge |

The ESP32-S3-DevKitC serves as a reference/bring-up board. The **Guition
JC4880P443C** (an ESP32-P4 with 16 MB flash and 32 MB PSRAM) is supported
headless only: you get a shell on its USB port, with the SD card shared with your PC over
the same cable, and the commands and apps that need no touch panel or speaker; the SD card and WiFi (through the board's ESP32-C6 companion chip, scan and join like on the other boards, no access-point mode and no raw frames) are supported. Those parts of
the board are not driven yet. More boards are in progress. If your board is supported,
You can [flash it from your browser](web-flash.md) with no toolchain;
[Flashing a device](flashing.md) covers the other routes.

## How it differs from stock firmware

- **vs. the firmware your board shipped with:** stock firmware does one thing.
  DuneOS is a platform — one install, many apps, added and removed as files.
- **vs. a Flipper Zero:** DuneOS shares the Flipper's "load apps at runtime"
  idea, but it runs on off-the-shelf ESP32-S3 boards and exposes a real POSIX
  programming layer, so apps are ordinary C programs. The aim is portable
  multitool apps that run across several different boards, not one fixed device.
- **vs. a Linux handheld:** DuneOS is far smaller and runs on a microcontroller
  with no memory-management unit. It does not isolate apps in hardware, so you
  should only run apps from sources you trust — see
  [Running apps](running-apps.md) for what the permission system does and does
  not guarantee.

## A short glossary

- **App** — a program you run on the device, delivered as a `.dap` file.
- **`.dap`** — the DuneOS application file (a relocatable ELF with an embedded
  description). The kernel loads it at runtime.
- **Kernel** — the operating system itself, living in flash. It loads apps,
  manages memory and devices, and exposes the shell.
- **Launcher** — the on-screen menu for picking and starting apps.
- **Shell** — the text command line.
- **Board** — the physical device (CardPuter, T-Embed, …). Each board is
  described to DuneOS so the same OS and apps run on different hardware.

If you want to understand how any of this works under the hood, the
[Developer guide](../dev/architecture.md) is the complete reference.
