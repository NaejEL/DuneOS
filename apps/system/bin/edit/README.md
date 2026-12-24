# edit

Edits a text file on the board: a small editor for configuration files, scripts
and notes. It opens one file, lets you change it and writes it back safely. It has
no search, no undo and no copy and paste: it is meant for fixing a line, not for
writing a program.

## Example

```text
$ edit /sd/notes.txt
$ edit config.yaml
```

The editor fills the screen. Change the text, then press Esc (or the back key) and
choose **Save and quit**. A relative name is looked up from the shell's current
directory. A file that does not exist yet opens as an empty, new file and is
created when you save. With no file name, `edit` prints `usage: edit FILE`.

You can also open a text file from the [file explorer](../../../user/files/README.md): open the
file in `files`, then press the select key (Enter on a keyboard, a press of the
knob on the T-Embed). When you leave the editor you are back in the explorer, in
the same folder with the file selected.

The full CardPuter and T-Embed images keep `edit` on the SD card, so the card must be in.
It does not show up in the launcher, because it always needs a file.

If you come from `nano`: there are no Ctrl shortcuts here. Esc opens the menu.

## On a board with a keyboard

| Key | What it does |
| --- | --- |
| Letters, digits, punctuation | Insert at the cursor |
| Enter | Insert a new line |
| Backspace | Delete the character before the cursor; at the start of a line it joins the line to the one above |
| Up / Down | Move one line, keeping the column where it can |
| Left / Right | Move one character, across line ends |
| Esc | Quit. If there are unsaved changes a menu asks what to do |

The question is **Save changes?** with **Save and quit**, **Quit without saving** and
**Cancel**, and a fourth entry, **Save**, that saves and keeps editing. Esc is the only command
key: the keyboard layer of these boards does not deliver Ctrl combinations to an app, so Save is
reached through this menu.

## On a board with a knob (T-Embed)

There is no keyboard, so you edit one line at a time with the on-screen keyboard.

| Control | What it does |
| --- | --- |
| Turn the knob | Move to the previous or next line |
| Press the knob | Edit the current line: the on-screen keyboard opens with the line's text already in it; pick **OK** to replace the line, or the back key to leave it as it was |
| Hold the knob | Open the menu: Edit line, Insert line below, Delete line, Save, Quit, Cancel. Quit asks the same question when there are unsaved changes |
| Back key | Quit. If there are unsaved changes a menu asks what to do |

A line longer than 127 characters cannot be edited this way, and `edit` says so.
Long lines are wrapped on the screen, so every part of them can be read.

The knob's double-click, which normally switches the wheel to a second axis, is
turned off in the editor so that two quick presses are two presses.

## Limits

- A file of up to **12 KB** (12288 bytes) opens. A bigger file is refused with
  `edit: <file>: too large (<n> bytes, limit 12288)`, so a long log is not the
  thing to edit here.
- You can add about **4 KB** to a file that size. When the buffer is full the
  editor shows `Buffer full` and takes no more text, without damaging what is
  there.
- A file with a zero byte in it is treated as binary and refused:
  `edit: <file>: binary file`. A folder is refused too.
- A refusal prints one line and the command ends with status 1, and so does a missing
  file name. From the file explorer the reason is shown on the screen instead.
- The bytes of the file are kept as they are: line endings (LF or CRLF), tabs and
  non-ASCII bytes are written back unchanged. A tab is drawn as spaces and other
  non-printable bytes as `?`. A new line you type uses the same line ending as
  the file's first line.

## How saving works

Saving never writes straight over your file. `edit` writes the whole text to
`<file>.tmp` beside it, checks that every write and the close succeeded, and only
then puts it in place of the file. If anything fails, the original file is left
as it was, the temporary file is removed and the screen shows the reason, with
your text still in the editor.

On the SD card (a FAT filesystem) a file cannot be renamed over an existing one,
so the old file is deleted just before the new one takes its name. If power is
lost in that short moment, the complete new text is in `<file>.tmp`: rename it to
get your file back. Apart from that case, no `.tmp` file is left behind.

Quitting or switching the board off with unsaved changes discards them; there is
no autosave.
