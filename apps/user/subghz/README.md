# subghz

Listens to garage remotes, weather sensors and other small radio devices on the Sub-GHz bands, records what it hears, and sends it again with a CC1101 radio. It needs a board with a CC1101 (the LilyGo T-Embed CC1101) and reads and writes the same `.sub` files as the Flipper Zero.

> **Warning:** You are responsible for what you send. Frequencies and power limits depend on your country. The app shows the frequency and asks you to confirm before it sends, but it does not block anything the chip can do.

## Example

Copy a garage remote. Open **subghz** from the launcher, then:

1. Open **Read** and press the button of your remote near the antenna.
2. When the app recognises the remote, pick **Save key**. It proposes a name such as `Princeton_000`.
3. Open **Saved**, pick the file, then **Send** and confirm the frequency.

If nothing is recognised, record the raw signal. Open **Read RAW**, set the frequency of the remote, press the button, press select to stop and pick **Save**. Do not know the frequency? Open **Frequency Analyzer** and press the remote: it shows the strongest frequency it hears.

## The screens

| Screen | What it is for |
| --- | --- |
| **Read** | Recognise a remote and save its key |
| **Read RAW** | Record any signal as it is |
| **Saved** | Send, look at, rename or delete your files |
| **Frequency Analyzer** | Find the frequency of a remote |
| **Spectrum** | See the activity across a band |
| **Add Manually** | Type in a key yourself |
| **Settings** | Transmit power and default radio preset |

**Read** and **Read RAW** open a short list before they start: frequency, preset, minimum signal strength (RSSI min) and, in **Read** only, hopping. **Read RAW** starts at 433.92 MHz, preset OOK650 and -80 dBm. Back leaves a screen. While recording, select stops it and offers **Save** or **Discard**; Back throws the recording away.

### Choosing a frequency

The list holds the usual channels (300, 303.875, 304.25, 307.8, 315, 318, 390, 418, 433.075, 433.42, 433.92, 434.42, 434.775, 438.9, 868.35, 868.95, 915 and 925 MHz). The last row, **Enter manually**, lets you tune freely: turn to change the frequency, press select to switch the step between 1 kHz, 10 kHz, 100 kHz and 1 MHz (it starts at 10 kHz), Back when done. The chip reaches 300-348, 387-464 and 779-928 MHz, and the tuner skips the gaps between them.

**Hop** in **Read** listens on 315, 390, 433.92, 868.35 and 915 MHz in turn, 250 ms on each. It stays on a frequency for 1.5 s after it last heard something above the minimum strength. The strength levels are -90, -80, -70, -60 and -50 dBm.

### Frequency Analyzer and Spectrum

The **Frequency Analyzer** sweeps the channel list above and draws one bar per channel. The line at the top names the peak: the strongest reading is held for 2 seconds before a weaker one replaces it, and the line says "signal" above -90 dBm and "quiet" below. Select offers **Use in Read** or **Use in Read RAW** with the peak frequency.

**Spectrum** first asks for a span, then sweeps it and shows the level in dBm for the frequency under the cursor (turn to move it) and for the strongest point:

| Span | Range |
| --- | --- |
| 433 ISM band | 433.05-434.79 MHz |
| 300-348 MHz | 300-348 MHz |
| 387-464 MHz | 387-464 MHz |
| 863-870 MHz | 863-870 MHz |
| 902-928 MHz | 902-928 MHz |

### Saved files

**Saved** lists the `.sub` files of `/sd/subghz`, up to 128. Pick one for **Send**, **Info**, **Rename** or **Delete** (it asks first). **Info** shows the frequency, preset and protocol; for a key, its length in bits, its basic pulse length (TE) in microseconds and the key in hexadecimal; for a raw recording, the number of samples and its length in milliseconds. A key file is sent five times, a raw recording once.

File names are letters, digits, `_` and `-`, up to 40 characters. A name already in use is refused and nothing is overwritten. The default is the lowest free number after the protocol: `Princeton_000`, `Princeton_001`, `RAW_000`. The files go in `/sd/subghz`, and you can copy them to and from a Flipper Zero.

## Remotes it recognises

Princeton, CAME, Nice FLO, Linear, GateTX and Holtek.

**Rolling-code remotes (KeeLoq)** change their code at every press. The app tells you when it sees one, but cannot copy it: no key is shown or saved. You can still replay a raw recording, after a second confirmation: it rarely works, and it can put your own remote out of step with its receiver.

## Tips

- **Nothing is recorded:** hold the remote closer to the antenna, or lower the minimum signal strength.
- **The app is not in the launcher:** it comes with the full T-Embed image. On another image, [copy it to the SD card](../../../docs/user/running-apps.md).
- **Add Manually** asks for a protocol, the number of bits when the protocol has several, a frequency and the key one hexadecimal digit at a time, then saves it as a key file.

## Settings

| | |
| --- | --- |
| Radio presets | OOK270, OOK650, 2FSK238, 2FSK476 |
| Transmit power | the preset's own level, **Low** -10 dBm or **Lowest** -30 dBm |
| Longest recording | 16384 samples |

## Checks without the screen

`subghz selftest`, `subghz noisetest` and `subghz txtest` run the radio tests that print to the console, when `subghz` is in `/bin` or `/sd/bin`. They need the board's radio.
