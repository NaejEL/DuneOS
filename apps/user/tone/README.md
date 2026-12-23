# tone

Plays a steady tone on the board's speaker, so you can test the speaker or hear a pitch. It needs a board with an I2S speaker (the CardPuter, the T-Embed and the Guition JC4880P443C declare one) and is opened from the launcher. It is not part of any image: copy it to the card with `dbt deploy`.

> **Warning:** The tone starts playing as soon as the app opens. Turn the volume down or keep the board away from your ear.

## Example

Open **tone**. The screen reads:

```text
tone

440 Hz
playing
```

The tone is a 440 Hz note. Step the pitch up or down and the number follows it; press select to stop the sound (`stopped`) and again to start it.

## Controls

| To do this | On a keyboard | On a knob and button |
| --- | --- | --- |
| Raise the pitch one step | up or right | turn the knob one way |
| Lower the pitch one step | down or left | turn the knob the other way |
| Start or stop the sound | select | press the knob |
| Quit | Back | Back |

The pitch moves through 12 fixed steps: 100, 200, 300, 440, 600, 800, 1000, 1500, 2000, 2500, 3000 and 4000 Hz. The hint at the bottom of the screen names the keys of your board.

## Details

- The tone is a sine wave at a quarter of full volume, so a small speaker is not driven hard. It is played as 16 kHz mono sound.
- If the speaker cannot be opened the screen says `open /dev/...: -errno` and waits for Back. If a write fails midway it says `write: -errno` and stops the sound.
