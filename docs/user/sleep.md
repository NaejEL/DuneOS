# Sleeping the board

Deep sleep turns the board almost completely off and keeps what it was doing on
the SD card safe. Waking it is a restart: the board boots again, reaches the
launcher, and the apps that were running are gone.

## Putting the board to sleep

- **From the screen:** open **Settings**, choose **Sleep**, then **Sleep now**.
- **From a shell:** run `power sleep`.

The screen goes dark and the board stops answering on USB. The SD card is
unmounted first, so a file you wrote just before sleeping is intact.

`power sleep -t 120` also wakes the board by itself after 120 seconds (any time
up to 24 hours). Use it the first time you try sleep on a new board: if the wake
button does not work, the board still comes back on its own.

## Waking it

| Board | Wake button |
| --- | --- |
| M5Stack CardPuter | **G0** (the BOOT button) |
| LilyGO T-Embed CC1101 | the **side key** |

Press the button once. The keyboard of the CardPuter and the knob of the T-Embed
cannot wake the board. Holding the wake button while you choose Sleep is fine:
the board waits until you let go.

Do not hold G0 while you press the CardPuter's reset button: that starts the ROM
flasher instead.

On the T-Embed the side key is also the safe-mode key. After a wake by that key
the board boots normally even if you are still holding it. To reach safe mode,
hold the key while the board resets or powers on.

!!! warning "T-Embed on battery"
    The T-Embed's reset button is under the battery. Try sleep with a timer
    first (`power sleep -t 30`), and wake it by the side key before you rely on
    sleeping without a timer.

## When the board refuses to sleep

- **Busy: audio or a USB transfer.** Something is playing or a computer holds a
  file-transfer session. Settings offers **Sleep anyway**; in a shell,
  `power sleep -f` does the same. A transfer in progress is left incomplete on
  the computer.
- **Busy: wake key held.** Let go of the wake button.
- **Busy: SD card in use.** Close what is using the card, or sleep anyway.
- **No wake key on this board.** The board does not declare a wake button, so it
  cannot deep-sleep.

`power status` shows what is holding the board awake, the wake button, and
whether this boot followed a deep sleep.

## Keeping the screen on

`power hold display` keeps the screen from turning off for as long as the
command runs. Press Ctrl-C to let it go; the screen turns off one idle timeout
later. With `power hold display &` you keep the prompt, and `killall power` lets
it go. `power hold cpu` blocks sleep in the same way.
