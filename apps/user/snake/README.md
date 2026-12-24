# snake

The classic snake game: eat the food, grow longer, and do not hit a wall or yourself.

## Example

Open **snake** from the launcher. The snake starts in the middle of the screen heading right, and the top of the screen shows `snake  0`. Each piece of food you eat adds one point and one cell to the snake, and the snake gets faster. When you crash, a `Game Over` box shows your score. Press any key to play again, or the back control to quit.

## Controls

The same game reads *what you mean* rather than a particular key, so it works on boards with very different controls.

| | Keyboard board | Wheel board |
| --- | --- | --- |
| Steer | Arrow keys: up, down, left, right | Turn the wheel: each notch turns the snake left or right of where it is heading |
| Pause | Enter | Press the wheel, or the side button |
| Quit | Esc | From the pause screen, with the side button |

On a keyboard board a turn straight back on yourself is ignored. On the pause screen, Enter or a press resumes and the back control quits. On the game-over screen a wheel board restarts with a press and quits with the back control.

See [input and intents](../../../sdk/input/README.md) for how a board maps its controls.
