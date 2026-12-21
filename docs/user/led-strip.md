# LED strip demo

The **leds** app plays effects on the addressable LEDs of your board: the single
RGB LED of the Cardputer, or the row of eight on the T-Embed. It shows a preview
of the strip on screen as it goes. Boards with no addressable LEDs do not list it.

## Choosing what to show

The screen lists five settings. Move to a row, then change its value.

| Setting | What it changes |
|---|---|
| **Effect** | Solid, breathe, blink, rainbow, rainbow cycle, wipe, theater chase, scanner, comet, twinkle, sparkle, fire, meteor, gradient, palette flow, level, status, and a test pattern. |
| **Palette** | The colours the effect draws from: rainbow, party, ocean, forest, cloud, lava, heat, dune or aurora. |
| **Speed** | How fast the effect runs. |
| **Intensity** | The effect's main knob: trail length, how many pixels light up, how deep a swing goes. |
| **Brightness** | The overall light level. |

- Up and down (or turning the knob) move between rows.
- Left and right change the value of the row you are on.
- On a board with only a knob and a button, press the button to start editing the
  row, turn the knob to change it, and press again or go back to stop.
- **Back** stops editing, and then leaves the app.

When you leave, the LEDs go dark.

## The test pattern

Pick **test pattern** to check that your strip is wired the way the board says.
Pixels 0, 1, 2 and 3 show red, green, blue and white, and the rest stay off. On a
single LED the app steps through red, green, blue and white, one second each, and
names the colour on screen. If the colours come out in another order, the strip's
`order` in `board.yaml` is wrong.

## The M5Stack Core

On the M5Stack Core with the M5Bala base, the base's two LED bars are the strip (10 pixels, 5 per side). The `leds` demo drives them like any strip; the balancing app uses them to show what the robot is doing, see [the M5Bala](bala.md). Only one app holds the bars at a time.

## Limits the board enforces

Every board has a brightness ceiling and a current budget, set in its
`board.yaml`. A frame that would draw more current than the budget is dimmed, not
refused, whatever the app asks for, so full white on a long strip stays within what
the board's supply can give. Only one app can hold the strip at a time: while the
demo is open, another app that opens the strip is told it is busy.

## The ring around the knob

On a board whose LEDs form a ring around the knob (the T-Embed), the ring answers
the knob on its own, even when no app is running. **Settings** has a **LED ring**
page: switch it on or off, pick a mode (comet, wheel, gauge, rainbow or ambient),
a palette (the board's own, your theme's colours, or custom colours), and the
brightness. Pressing the knob adds a ripple. When the screen is off the ring goes
dark too, whatever the mode. An app that opens the strip takes it over until
it closes. From power-on the ring already glows in the colours of the default
theme, and the launcher sets it to your own theme and settings as soon as it starts.

For writing your own effects, see [LED strips and colour maths](../dev/sdk/led.md).
