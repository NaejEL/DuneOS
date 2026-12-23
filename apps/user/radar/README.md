# radar

Shows what an HLK-LD2450 mmWave radar sensor sees as a radar screen: up to three moving targets on a 120 degree wedge, with their distance, angle and speed. It is made for the CardPuter with the sensor on its Grove port, and it is opened from the launcher. Without the sensor it still starts, in a demo mode that draws made-up targets.

## Example

Plug the LD2450 into the CardPuter's Grove port (the board's transmit pin G2 goes to the sensor's RX, the board's receive pin G1 comes from the sensor's TX) and open **radar**. The scope fills the left of the screen with range arcs, bearing lines and a sweeping line, and the panel on the right reads, for example:

```text
LIVE R4m
T1  1.7m
  -24 deg
 +0.6 km/h
```

The first line says where the data comes from and the range of the scope. Each target `T1` to `T3` has a row with its distance in metres, its angle from straight ahead (negative to the left) and its speed in kilometres per hour, with a sign. A target that disappears shows `---`. A short trail follows each target.

## Controls

| To do this | On a keyboard | On a knob and button |
| --- | --- | --- |
| Change the range (2, 4 or 6 metres; it starts at 4) | `z`, or the up and down keys | Turn the knob |
| Switch demo mode on or off | `d`, or select | Press the knob |
| Quit | `q`, or Back | Back |

Demo mode feeds the screen test frames, so you can check the display without a sensor. On a board with no sensor port the app starts in demo mode and stays in it.

## What the first line means

| Word | Meaning |
| --- | --- |
| **LIVE** | The sensor is sending. |
| **NO RX** | The port is open but nothing has arrived for one and a half seconds: check the wiring and the sensor's power. |
| **BUSY** | Another program holds the port. The app tries again every second. |
| **DEMO** | You switched demo mode on, or the board has no sensor port. |

When the port is missing the app says `radar: /dev/uart1 unavailable`, and starts in demo mode. The port runs at 256000 baud, the sensor's factory setting. The screen also prints `selftest FAIL` if the built-in check of the sensor's data format fails.
