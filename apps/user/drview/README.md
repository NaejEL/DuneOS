# drview

Shows `.dr` raster images as a gallery and draws the one you pick full-screen.

## Example

Open **drview** from the launcher. It shows the images it found as a row of pictures, with the position in the status bar:

```text
drview
        [ image ]
          logo.dr
3/12  Enter=view  Esc=quit
```

Move along the row, press Enter to see an image full-screen, and press the back control to return to the row. With no images it says `No .dr images`.

## Where it looks

* The icons of the current theme (the SD card's icon cache first, then the flash).
* The files ending in `.dr` in the top folder of the SD card (`/sd`). It does not look inside folders.

It lists at most 48 images. An icon shows as its own thumbnail. Any other image shows a placeholder in the row, and the picture itself when you open it.

## Controls

| | Keyboard board | Board without a keyboard |
| --- | --- | --- |
| Move along the row | Left and Right, or Up and Down | Turn the wheel |
| View the image | Enter | Press |
| Back from the image | Esc or Left | Back |
| Quit | Esc | Back |

## Making `.dr` files

A `.dr` file is the picture format DuneOS draws fastest. Convert a picture on your PC with `python tools/dbt.py img convert picture.png wall.dr --resize 240x135`, then copy it to the SD card. The same files serve as launcher wallpapers: see [the launcher](../../../docs/user/the-launcher.md).
