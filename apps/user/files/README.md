# files

Browses the files on the board in two panes, and opens text, binary and image files in a full-screen viewer.

## Example

Open **files** from the launcher. The left pane lists the current folder and the right pane previews the selected entry:

```text
/sd/notes                        
 docs/        | hello world
 todo.txt     | buy milk
 photo.dr     | call Sam
```

Move to `todo.txt` and press Enter to read it full-screen. Press Enter again to edit it, or the back control to return to the list.

## The two panes

* The **left pane** lists the folder you are in. Folders end with `/`. It starts at the root `/`, where the storage areas such as `sd`, `tmp`, `dev` and `data` appear as folders. A folder shows at most 64 entries.
* The **right pane** previews the selected entry: for a folder, the number of items; for a text file, its first lines; for a `.dr` image, its size; for any other file, `binary` and its size in bytes.

## Controls

| | Keyboard board | Board without a keyboard |
| --- | --- | --- |
| Move in the list | Up and Down | Turn the wheel |
| Open a folder, or view a file | Enter, or Right for a folder | Enter (press) |
| Go to the parent folder | Left | Back |
| Quit | Esc | Back, from the root folder |

## Viewers

A file opens in the viewer that fits it. The app looks at the first 4096 bytes of the file to decide.

* **Text:** a scrolling page. A file that is at least 90 percent printable characters counts as text. Enter hands the file to the [`edit`](../../system/bin/edit/README.md) editor. When you leave the editor you come back to the file. If `edit` is not installed, the status bar says `edit is not installed`.
* **Hex:** a hexdump, for any other file.
* **Image:** a `.dr` raster picture, drawn in the middle of the screen.

Only the first 4096 bytes of a text or binary file are shown. Use the editor for the rest.

## See also

* [`drview`](../drview/README.md) shows `.dr` pictures as a gallery.
* [The launcher](../../../docs/user/the-launcher.md) starts apps.
