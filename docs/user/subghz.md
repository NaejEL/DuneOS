# Sub-GHz remotes

*For the LilyGo T-Embed CC1101.*

The `subghz` app listens to garage remotes, weather sensors and other small radio
devices. It can record a signal and send it again. It uses the same `.sub` files as
the Flipper Zero.

!!! warning "You are responsible for what you send"
    Frequencies and power limits depend on your country. The app shows the frequency
    before it sends, but does not block anything the chip can do.

## Copy a remote

1. Open **Read** and press the button of your remote near the antenna.
2. When the app recognises the remote, choose **Save key**.
3. Open **Saved**, pick the file, then **Send**.

If nothing is recognised, record the raw signal:

1. Open **Read RAW** and set the frequency of the remote.
2. Press the remote's button near the antenna.
3. Press select to stop, then **Save**.

Do not know the frequency? Open **Frequency Analyzer** and press the remote: the app
shows the strongest frequency it hears.

## What each screen does

| Screen | What it is for |
| --- | --- |
| **Read** | Recognise a remote and save its key |
| **Read RAW** | Record any signal as it is |
| **Saved** | Send, rename, delete or look at your files |
| **Frequency Analyzer** | Find the frequency of a remote |
| **Spectrum** | See the activity on a whole band |
| **Add Manually** | Type in a key yourself |
| **Settings** | Transmit power and default radio settings |

## Remotes it recognises

Princeton, CAME, Nice FLO, Linear, GateTX and Holtek.

**Rolling-code remotes (KeeLoq)** change their code at every press. The app tells you
when it sees one, but cannot copy it. You can still replay a raw recording, after a
second confirmation: it rarely works, and it can put your own remote out of step with
its receiver.

## Tips

- **Nothing is recorded:** hold the remote closer to the antenna, or lower the minimum
  signal strength in **Read RAW**.
- **The app is not there:** it comes with the full T-Embed image. On another image,
  [copy it to the SD card](running-apps.md#add-an-app).
- **Your files** are in `/sd/subghz`. You can copy them to and from a Flipper Zero.

## Technical details

| | |
| --- | --- |
| Frequencies | 300-348, 387-464 and 779-928 MHz |
| Frequencies **Read** goes through | 315, 390, 433.92, 868.35 and 915 MHz |
| Radio presets | OOK270, OOK650, 2FSK238, 2FSK476 |
| **Read RAW** starts with | 433.92 MHz, OOK650, -80 dBm |
| Longest recording | 16384 samples |
| Transmit power | the preset's own, -10 dBm or -30 dBm |
| **Send** | once for a raw recording, five times for a key |
