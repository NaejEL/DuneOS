# Running apps

An app is a single `.dap` file. DuneOS loads it when you start it and removes it
from memory when it ends. Adding an app is copying a file: nothing to rebuild,
nothing to flash.

## Start an app

**From the launcher.** On a board with a screen, pick a category, then an app.
See [The launcher](the-launcher.md).

**From the shell.** Type its name, wherever it is installed:

```text
$ snake
$ ping 1.1.1.1
```

End the line with `&` to start it in the background and get the prompt back.
See [The shell](shell.md) for everything else you can type there, and
[Apps and commands](../apps/index.md) for what each one does.

## Add an app

Copy its `.dap` file into the `apps` folder of the SD card. A command-line tool
goes in the `bin` folder of the card instead. Three ways to do it:

- **Over USB:** plug the board into your PC and drag the file in. See
  [Copying files over USB](usb-file-transfer.md).
- **With a card reader:** take the card out, copy the file, put the card back.
- **With `dbt`,** if you build apps yourself. See
  [Deploying apps from your PC](deploying.md).

The app is there the next time you open the launcher.

## Where apps are kept

| Folder | What is in it |
| --- | --- |
| `/bin` | The apps and commands that come with DuneOS |
| `/sd/bin` | Commands you added |
| `/sd/apps` | Apps you added |

When the same name is in several folders, the first one in this list wins. To
start one app of your own by its place instead, type its path:
`/sd/apps/snake.dap` or `./snake.dap`.

## Where apps keep their files

| Folder | What it is for |
| --- | --- |
| `/sd` | Your files: captures, pictures, notes |
| `/data` | Settings. They stay in the board, even without a card |
| `/tmp` | Temporary files. Lost when the board restarts |

## Only run apps you trust

Each app declares what it needs: the radio, the screen, your files. DuneOS refuses
the rest.

This catches mistakes, not attacks. The chip cannot wall one app off from another,
so a malicious app could get around it. Treat a `.dap` file like any program you
would install on your computer.

## What it looks like

On the CardPuter:

| | |
|---|---|
| ![The snake game on the CardPuter](../assets/screenshots/app-snake.png) | ![The tetris game on the CardPuter](../assets/screenshots/app-tetris.png) |
| *`snake`* | *`tetris`* |
| ![The file browser on the CardPuter](../assets/screenshots/app-files.png) | ![The graphical shell on the CardPuter](../assets/screenshots/app-g_shell.png) |
| *`files`, the file browser* | *`g_shell`, the shell on the screen* |
| ![The settings app on the CardPuter](../assets/screenshots/app-settings.png) | ![The tone generator on the CardPuter](../assets/screenshots/app-tone.png) |
| *`settings`* | *`tone`, a tone generator* |

On the T-Embed:

| | |
|---|---|
| ![The snake game on the T-Embed](../assets/screenshots/app-snake-tembed.png) | ![The file browser on the T-Embed](../assets/screenshots/app-files-tembed.png) |
| *`snake`* | *`files`* |
| ![The settings app on the T-Embed](../assets/screenshots/app-settings-tembed.png) | ![The WiFi app on the T-Embed](../assets/screenshots/app-wifi-tembed.png) |
| *`settings`* | *`wifi`* |

Want to write your own? Start with [Writing an app](../dev/writing-an-app.md).
