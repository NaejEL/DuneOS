# Flash from your browser

Install a published DuneOS release straight from this page, with no toolchain:
pick your board, a version and a mode, plug the board in and press install. It
needs a Chromium-based desktop browser (Chrome, Edge, Brave, Opera).

<script type="module" src="https://unpkg.com/esp-web-tools@10.0.1/dist/web/install-button.js?module"></script>

<div id="flash-form" class="flash-form" data-index="../../flash/index.json">
<p id="flash-status" class="flash-status">Loading releases...</p>
<div id="flash-controls" class="flash-controls" hidden>
<label>Board <select id="flash-board"></select></label>
<p id="flash-board-note" class="flash-note"></p>
<label>Version <select id="flash-version"></select></label>
<label>Mode <select id="flash-mode">
<option value="full">Full install (erases the board)</option>
<option value="update">Update (keeps /data)</option>
</select></label>
<p id="flash-mode-note" class="flash-note"></p>
<esp-web-install-button id="flash-install">
<button slot="activate" class="md-button md-button--primary">Install</button>
<span slot="unsupported">This browser cannot talk to a serial port. Use Chrome, Edge, Brave or Opera on a desktop.</span>
</esp-web-install-button>
<p class="flash-note">The serial port is chosen in your browser's own dialog, which opens when you press Install.</p>
<p id="flash-links" class="flash-links"></p>
</div>
<noscript><p>This page needs JavaScript. Without it, download a release from the
<a href="https://github.com/NaejEL/DuneOS/releases">Releases page</a> and see
<a href="../flashing/">Flashing a device</a>.</p></noscript>
</div>

??? note "Help"

    **Browsers.** Web Serial only exists in Chromium-based desktop browsers. Firefox
    and Safari cannot talk to a serial port.

    **Full install.** Writes the whole image and erases the flash first, without
    asking: `/data` (settings and saved WiFi networks) is wiped. The SD card is never
    touched. Use it for a first install or a board that held something else.

    **Update.** Writes the same image but asks "Erase device", unticked. It leaves the
    `userdata` partition (`/data`) alone, but it resets the `nvs` and `phy_init`
    partitions ESP-IDF uses for WiFi calibration, so the first boot calibrates again.
    If a release changes the partition layout, its notes say "full install required".

    **SD card.** The flashed image carries only what the board needs to boot. Unzip
    `sd.zip` at the root of the SD card for the apps, the icons of the apps flashed on the board, and the splash logo. After an update, delete `/sd/apps` first:
    each release is built for one kernel ABI.

    **CardPuter download mode.** It runs DuneOS over native USB, which the browser
    cannot reset on its own. From a checkout, run `dbt reboot --download` on the PC (it works even
    when the shell is hung), or type `reboot download` in the DuneOS shell. In the
    worst case, hold **BOOT** (G0), tap **RESET**, then release **BOOT**.

    **The port does not appear.** Use a data cable, not a charge-only one. On the
    CardPuter, re-enter download mode and try again. On Linux, your user may need to
    be in the `dialout` group.

To flash from a checkout instead, see [Flashing a device](flashing.md).
