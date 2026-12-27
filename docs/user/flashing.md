# Flashing a device

Putting DuneOS on a board has two parts: the **kernel** (the operating system
firmware) and the **system image** (the apps and boot configuration that go into
flash). There are three routes, from easiest to most hands-on:

1. [From your browser](#from-your-browser): no tools, a published release.
2. [From the release files](#from-the-release-files) with `esptool`: offline.
3. [From a checkout with `dbt`](#from-a-checkout-with-dbt): for developers.

## From your browser

Open [Flash from your browser](web-flash.md) in Chrome or Edge, plug the board in
and press a button. It supports the M5Stack CardPuter and the LilyGo T-Embed
CC1101, and writes the kernel and system image in one go.

- **Full install** erases the whole flash first, including `/data` (settings and
  saved WiFi networks). Use it for a first install.
- **Update** keeps `/data` as long as you leave "Erase device" unticked. Use it
  to move an installed board to a newer release.

Neither touches the SD card. Download the board's `sd.zip` from the same page and
unzip it **at the root of the SD card**: it carries the apps, the icons of the
apps flashed on the board, and the splash logo. The apps appear in the launcher on the next boot. After an update,
delete `/sd/apps` first and unzip the `sd.zip` of the same release. From a source checkout, `dbt system deploy` writes the card for you, over the board's USB cable or through a card reader: see [Putting apps on the SD card from your PC](deploying.md).

## From the release files

Each [release](https://github.com/NaejEL/DuneOS/releases) carries, per board, a
merged image `duneos-<board>-v<version>.bin` (bootloader, partition table, kernel
and system image), the `sd.zip` and a `SHA256SUMS` file. Check the download,
then write the image at offset 0:

```bash
sha256sum -c SHA256SUMS --ignore-missing
esptool --chip esp32s3 erase_flash        # first install, or a board that held something else
esptool --chip esp32s3 write_flash 0x0 duneos-<board>-v<version>.bin
```

Skip `erase_flash` to keep `/data`. A CardPuter must be in download mode first
(see [below](#flashing-a-native-usb-board-without-the-button-dance)). Details:
[Release process](../dev/release.md#flashing-the-merged-image).

## From a checkout with `dbt`

The rest of this page is for developers flashing a build of the repository with
ESP-IDF and `dbt`, the DuneOS build tool. The deeper reference is
[Build and flash](../dev/build-and-flash.md).

### 1. Tell DuneOS which board and which port

Two small files at the top of the repository select your target. They are
per-developer and never committed:

```bash
echo m5stack-cardputer > .duneos_board     # the board you are flashing
echo /dev/ttyACM0      > .duneos_port       # its serial port
```

Then generate that board's configuration:

```bash
python tools/duneos-bspgen.py boards/m5stack-cardputer/board.yaml
```

#### Finding your serial port

- **Linux:** usually `/dev/ttyACM0` (native-USB boards like the CardPuter) or
  `/dev/ttyUSB0` (boards behind a USB-UART bridge). Run `ls /dev/ttyACM* /dev/ttyUSB*`
  before and after plugging the board in to see which one appears.
  The M5Stack Core is a `/dev/ttyUSB0` board: its CP2104 USB-UART bridge carries
  both the flashing and the shell, and opening the port resets the board.
- **macOS:** `/dev/cu.usbmodem*` or `/dev/cu.usbserial-*` (check `ls /dev/cu.*`).
- **Windows:** a `COM` port (e.g. `COM13`) shown in Device Manager. On Windows,
  run `dbt` from PowerShell.

### 2. Flash the kernel

```bash
python tools/dbt.py flash kernel              # build, then flash over .duneos_port
```

Useful variants:

```bash
python tools/dbt.py flash kernel --build-only # build only, don't flash
python tools/dbt.py flash kernel --flash-only # flash an already-built image
python tools/dbt.py flash kernel --monitor    # flash, then open the serial monitor
```

!!! note "Switching boards needs no clean"
    `dbt` builds each board in its own `build-<board>/` directory, so changing
    `.duneos_board` needs no clean. Each directory takes roughly 200-400 MB. Only
    a raw `idf.py` in `build/` (or the VS Code ESP-IDF extension) still needs
    `idf.py fullclean` after a board change.

### 3. Flash the system image

The system image holds the apps that live in flash plus the boot configuration.
It is built from a **profile** (a recipe listing which apps and services go into
the image):

```bash
python tools/dbt.py system use cardputer-default   # pick a profile
python tools/dbt.py system check                   # sanity-check it against the board
python tools/dbt.py system flash                   # build the apps + flash the image
```

After both steps, the board reboots into DuneOS. You now have a shell and a
launcher; see [Running apps](running-apps.md).

## Flashing a native-USB board without the button dance

Boards like the CardPuter connect to your PC over native USB. Reflashing such a
board means putting it into the chip's ROM download mode. Normally you do not
need the buttons: `dbt flash kernel` and `dbt system flash` do it for you from
the PC, and `dbt reboot --download` does it on its own, even when the shell is
hung (see [the recovery touch](#if-the-board-seems-frozen)). In the worst case,
the physical gesture is the fallback (hold **BOOT** while you reset; see the
last step of that section). Two shell commands you run *on the device* are also
available:

- **`reboot download`** — restarts the board straight into ROM serial-download
  mode, so `esptool` (and therefore `dbt flash kernel`) can reflash it with no
  holding BOOT at reset. On boards that use USB-Serial-JTAG instead of native USB this is
  unnecessary — their auto-reset already works — so there `download` simply does
  a normal warm restart.
- **`usbmode jtag`** — makes the *next* boot come up as USB-Serial-JTAG
  (esptool-friendly, no MTP file transfer) instead of the default TinyUSB
  personality. `usbmode otg` switches back.

Both of these are **one-shot and self-healing**: the choice applies to the next
boot only, and a cold power-cycle (unplug and replug) always returns the board
to its normal USB mode. You cannot brick the board with them. They exist only on
native-USB boards; on others the command tells you it is not supported.

A native-USB board also switches to the USB-Serial-JTAG mode by itself, for one boot, when its USB
does not start, or when it crashed twice in a row within ten seconds of starting: `esptool` can then
reflash it. The reset button never counts as a crash, however often you press it.

So the quick reflash loop is: run `python tools/dbt.py flash kernel` on your PC —
no buttons. `dbt` sends `reboot download` to the board's shell itself (and, if the
shell does not answer, the [recovery touch](#if-the-board-seems-frozen)), then
flashes the download port that appears. You can also type `reboot download` in the
device shell yourself.

You do not need to update `.duneos_port` afterwards: the board shows up under a
different port after `reboot download`, and `dbt` finds it by itself and tells you
which one it used. A board that is running DuneOS is never flashed through its
serial port, and `dbt` never flashes another attached board in its place. With two
boards attached (including one running DuneOS and one in USB-Serial-JTAG or
download mode) it refuses and lists them — pass `--port <port>`.

## T-Embed USB file transfer

The T-Embed's SD card is opened from your PC over MTP, as on the CardPuter (see
[Copying files over USB](usb-file-transfer.md)), and the DuneOS shell (`usb_shell`)
runs on the USB CDC port. This path is new on the T-Embed: keep a backup of
whatever is on that card.

The T-Embed no longer uses USB-Serial-JTAG, so it has no JTAG auto-reset. To flash
it, run `python tools/dbt.py flash kernel` and `python tools/dbt.py system flash`
as usual: `dbt` enters download mode through the CDC port (see
[the recovery touch](#if-the-board-seems-frozen)). You can also run
`python tools/dbt.py reboot --download` yourself; it works even when `usb_shell` is
hung. As a last resort, hold the **knob** (BOOT) while you reset the board; its
reset button is under the battery, so prefer the PC-side commands.

The board keeps using its SD card while the cable is plugged in: only the board writes
to the card, the PC goes through it. A board that is built with `usb.msc` instead of
`usb.mtp` shows the card as a plain drive and cannot use `/sd` meanwhile; that is not
the default.

## Guition JC4880P443C: one cable for the shell, the card and flashing

The Guition's USB-C connector next to the SD slot (the one you flash it through) is used
three ways, one at a time. In the normal mode the board is "DuneOS Storage" (see [Copying
files over USB](usb-file-transfer.md)) with a serial shell on `usb_shell`. In the other
mode, the chip's own USB-Serial/JTAG, the same connector shows up as an Espressif
USB-Serial/JTAG device with a shell on `jtag_shell`. The second USB-C connector (the "high
speed" one) is not used.

- `dbt flash kernel` and `dbt system flash` reach the board from the normal mode: `dbt`
  restarts it into the USB-Serial/JTAG mode, from which `esptool` resets the chip into
  download mode itself, and the board comes back as "DuneOS Storage" by itself afterwards.
  `dbt reboot --download` does the same and works with `usb_shell` stopped (the 1200 baud
  touch).
- `usbmode jtag` makes the next boot come up as USB-Serial/JTAG with a working shell;
  `reboot` returns to the normal mode.
- The board falls back to the USB-Serial/JTAG mode on its own for one boot when two boots
  in a row restarted within ten seconds of USB starting (an app that crashes at every boot,
  for example). `dmesg` says so.
- Every restart the board asks for gives the connector back to the chip first. A restart
  nothing asked for (a crash, a watchdog) is repaired at the next boot, and the PC sees the
  board leave and return.
- If nothing answers: press **RESET** on the circuit board once; it is expected to bring
  back a normal start. The last resort is the button gesture: hold **BOOT**, press and
  release **RESET**, release **BOOT**. Both buttons are on the circuit board and may not
  be reachable through the case: prefer the PC-side commands above, which need no button.

## If a flash goes wrong

DuneOS has safety nets so a bad boot configuration does not brick the device:

- **Hold-key safe boot.** If your board declares a *recovery pin* (a button),
  holding it at power-on makes DuneOS boot a minimal "safe" configuration that
  starts only a shell, ignoring the normal startup list. Nothing is overwritten;
  the next normal boot behaves as before. This lets you get a shell back, fix the
  configuration, and reboot.
- **Automatic restart limiting.** If a boot service keeps crashing, the kernel
  stops retrying it after a few rapid failures (a "circuit breaker") and carries
  on with whatever else can run, so one broken service does not take down the
  device.
- **USB always comes up first.** On native-USB boards, the USB connection is
  brought up before any startup service runs, so as long as the kernel itself is
  intact you can always reach the device over USB to repair it.

If none of that helps, you can always reflash the kernel and a known-good system
image using the steps above.

## If the board seems frozen

DuneOS reboots a board that hangs: if code keeps a CPU busy for about 5 seconds
without yielding, the watchdog resets the board by itself. Try these in order:

1. **Wait 5 to 10 seconds.** The board reboots on its own and the shell comes
   back. After the reboot, `dmesg` shows a `previous reset: task watchdog` line, and
   the lines logged before the reboot are still there above it.
2. **Use `reboot download` from the shell** if you want to reflash. A TinyUSB
   board (the CardPuter) has no hardware reset into download mode, so every
   shipped image starts `usb_shell` and carries the `reboot` command for exactly
   this.
3. **Recover from the PC** when the shell is frozen but the board still shows up
   as a serial port (a blocked app, a stuck command):

    ```bash
    python tools/dbt.py reboot --download   # into download mode, ready to reflash
    python tools/dbt.py reboot              # a plain reboot back into DuneOS
    ```

    `dbt` first types `reboot download` (or `reboot`) at the shell; if nothing
    happens within 3 seconds it does the **touch**: open the CDC port at exactly
    **1200 baud** (download mode) or **2400 baud** (plain reboot) and drop DTR.
    The board resets at the drop, with no shell involved. A terminal at any other
    rate, such as 115200, never triggers it. USB-Serial-JTAG boards do not need
    this: esptool already resets them. It does not help when the whole USB stack
    is stuck; then use the button fallback.
4. **Use the button fallback** in the worst case, when no shell answers and the
   touch fails. CardPuter: hold **G0** while you press reset. T-Embed: hold the
   **knob** (BOOT) while you reset it. Prefer the PC-side commands above: the
   T-Embed's reset button is under the battery.

A board that is blocked rather than busy (an SD or USB transfer that never
completes) is caught as well: after a few seconds without progress the kernel
reboots it and `dmesg` shows `previous reset: liveness watchdog` with the name of
the stuck operation.

## Troubleshooting

- **The board does not appear as a serial port.** Try another USB cable (some are
  charge-only), and check the port list before/after plugging in. On a native-USB
  board that is stuck, run `dbt reboot --download` to force ROM download mode, or `dbt reboot` for a
  plain reboot (`dbt flash kernel` and `dbt system flash` do this automatically).
  As a last resort, hold BOOT while you reset: G0 on the CardPuter, the knob on
  the T-Embed.
- **`dbt system flash` says the board was in ROM download mode.** On a native-USB
  board in download mode, `dbt system flash` opens one connection to the chip, for the
  write: it does not read the installed kernel first, and says so. When the write
  fails, `dbt` tries one read-only call and stops. If the message asks for a reset,
  reset the board by hand or power-cycle it, then flash again: the system image may be
  incomplete. Do not retry with a default (DTR/RTS) reset on that port; the chip
  refuses it.
- **`dbt` refuses with a stale cached `sdkconfig`.** The message names the
  board's own `build-<board>/sdkconfig`; remove that file (or its directory),
  re-run `bspgen` for the board, and flash again. Other boards are unaffected.
