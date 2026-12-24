# launcher

Shows your apps on the screen of the board and starts the one you pick.

![The launcher on the CardPuter](../../../docs/assets/screenshots/app-launcher.png)

## Example

It starts with the board. Pick a category, then an app. When you leave the app, you are back on the same icon.

[The launcher](../../../docs/user/the-launcher.md) is its guide: the keys of each board, the themes, the wallpaper.

## Which apps it shows

Every app with a screen that it finds in `/bin`, `/sd/bin` and `/sd/apps`, in the category its author chose. Programs
that only print text are left to the [shell](../../../docs/user/shell.md).

An app that needs something your board does not have, a keyboard for example, keeps its place. The launcher tells
you what is missing when you open it, and asks whether to start it anyway.

It leaves the memory while your app runs, so that the app has all the room, and starts again when the app ends.

To make a launcher of your own, see
[Writing a launcher front](../../../docs/dev/writing-a-launcher-front.md).
