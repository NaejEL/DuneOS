# Flash from your browser

Install a published DuneOS release on a CardPuter or a T-Embed straight from this
page, with no toolchain: plug the board in, press a button, wait. It uses
[ESP Web Tools](https://esphome.github.io/esp-web-tools/) and the Web Serial API,
so it only works in a **Chromium**-based browser (Chrome, Edge, Brave, Opera) on a
desktop. Firefox and Safari cannot talk to a serial port.

<script type="module" src="https://unpkg.com/esp-web-tools@10.0.1/dist/web/install-button.js?module"></script>

!!! note "Pre-release"
    DuneOS is at 0.x, published as a GitHub pre-release: anything may change
    between versions. The files behind these buttons are on the
    [Releases page](https://github.com/NaejEL/DuneOS/releases).

## Full install or update

| | Full install | Update |
| --- | --- | --- |
| Writes | the whole image: bootloader, partition table, kernel and system image | the same image |
| Erase | **erases the whole flash first, without asking** | asks "Erase device", unticked by default |
| `/data` | wiped: settings and saved WiFi networks are gone | kept, as long as you leave "Erase device" unticked |
| Use it for | a first install, or a board that held something else | moving an installed board to a newer release |

!!! warning "A full install erases the device"
    It erases everything on the board, including `/data` (settings and saved WiFi
    networks). The SD card is never touched.

An update rewrites everything from the start of flash up to the end of the system
image. It leaves the `userdata` partition (`/data`) alone, but it does reset the
`nvs` and `phy_init` partitions that ESP-IDF uses for WiFi calibration; the first
boot afterwards calibrates again. If a release changes the partition layout, its
notes say "full install required".

## M5Stack CardPuter

The CardPuter runs DuneOS over native USB, which the browser cannot reset into
download mode on its own. Put it in ROM download mode first, by either:

- holding **BOOT** (the G0 button), tapping **RESET**, then releasing **BOOT**; or
- typing `reboot download` in the DuneOS shell.

Then press a button and pick the serial port that appears.

<esp-web-install-button manifest="../../flash/m5stack-cardputer/manifest.json">
  <button slot="activate">CardPuter: full install (erases)</button>
</esp-web-install-button>

<esp-web-install-button manifest="../../flash/m5stack-cardputer/manifest-update.json">
  <button slot="activate">CardPuter: update (keeps /data)</button>
</esp-web-install-button>

Apps: <a href="../../flash/m5stack-cardputer/apps.zip">CardPuter app catalogue (apps.zip)</a>.

## LilyGo T-Embed CC1101

The T-Embed uses USB-Serial-JTAG, which the browser resets by itself: no button
sequence is needed.

<esp-web-install-button manifest="../../flash/lilygo-t-embed-cc1101/manifest.json">
  <button slot="activate">T-Embed: full install (erases)</button>
</esp-web-install-button>

<esp-web-install-button manifest="../../flash/lilygo-t-embed-cc1101/manifest-update.json">
  <button slot="activate">T-Embed: update (keeps /data)</button>
</esp-web-install-button>

Apps: <a href="../../flash/lilygo-t-embed-cc1101/apps.zip">T-Embed app catalogue (apps.zip)</a>.

## The app catalogue

The flashed image carries only what the board needs to boot. The other apps are
`.dap` files in `apps.zip`. Unzip it **at the root of the SD card**, so the files
land in `/sd/apps`, and they appear in the launcher on the next boot.

!!! warning "After an update, replace the SD apps"
    Each release is built for one kernel ABI. An older `.dap` on the SD card may
    still load, but it was compiled against an older ABI and may misbehave. After
    every update, delete `/sd/apps` and unzip the `apps.zip` of the same release.

## If it does not connect

- Use a data cable, not a charge-only one.
- On the CardPuter, re-enter download mode (see above) and try again.
- Use a Chromium browser on a desktop; Firefox and Safari have no Web Serial.
- Close anything else holding the port (a serial monitor, `dbt`, another tab).
- On Linux, your user may need to be in the `dialout` group to open the port.

To flash from the release files or from a checkout instead, see
[Flashing a device](flashing.md).
