# tetris

Falling-block puzzle game: fit the pieces together to fill whole rows, which then disappear.

## Example

Open **tetris** from the launcher. Pieces fall into a well 10 cells wide and 20 high, and the top of the screen shows `tetris  0`. Each cleared row adds 10 points. Every 10 rows the pieces fall faster. When a new piece has no room, a `Game Over` box shows your score.

## Controls

The same game reads *what you mean* rather than a particular key, so it works on boards with very different controls.

| | Keyboard board | Wheel board |
| --- | --- | --- |
| Move left or right | Left and Right arrows | Turn the wheel, one notch per cell |
| Rotate | Up arrow, or Enter | Press the wheel |
| Soft drop (one row down) | Down arrow | Not available |
| Hard drop (fall at once) | Not available | Hold the wheel |
| Pause | Not available | Side button |
| Quit | Esc | From the pause screen, with the side button |

On the pause screen, a press resumes the game and the back control quits. On the game-over screen a keyboard board restarts on any key and quits with Esc. A wheel board restarts with a press and quits with the back control.

See [input and intents](../../../sdk/input/README.md) for how a board maps its controls.
