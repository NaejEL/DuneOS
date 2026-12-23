# audio_player

Plays WAV files and RTTTL ringtones on the board's speaker.

## Example

Copy `beep.wav` to the top folder of the SD card, then open **audio_player** from the launcher. It lists the sound files it finds:

```text
audio_player
  beep.wav
  nokia.rtttl
Enter=play  Esc=quit
```

Choose a file and press Enter. The screen shows `playing`. Press Esc to stop and go back to the list, and Esc again in the list to quit.

## Which files it plays

| Extension | What it is |
| --- | --- |
| `.wav` | Uncompressed (PCM) sound, mono or stereo, 8 or 16 bits. |
| `.rtttl` | A ringtone written as text, the format of old Nokia phones. |
| `.txt` | Read as an RTTTL ringtone. |

Compressed WAV files (such as ADPCM) and other formats like MP3 are refused with `not a supported file` or `decode error`.

## Where to put the files

On the **top level of the SD card** (`/sd`), not in a folder. The app does not look inside sub-folders and lists at most 64 files. A file in `/sd/music/` is not shown. If there is nothing to play, the screen says `No audio on /sd`.

## Keys

The controls are the same on every board:

* Up and Down (or the wheel) move in the list. Enter (or a press on the wheel) plays the file.
* Esc (or the side button) stops the sound, then leaves the app from the list.

## Messages

| Message | Meaning |
| --- | --- |
| `not a supported file` | The file is not really a WAV or an RTTTL text. |
| `decode error` | The file could not be read as sound. |
| `audio busy` | The speaker is in use by another app, or does not take this sample rate. |
| `open failed` | The file could not be opened. |

## Notes

* It only runs on a board that has a speaker. On a board without one it is not built.
* The app is not part of the standard images. Copy it to the SD card with [`dbt deploy`](../../../docs/user/deploying.md) like any other app.
* The file is read while it plays, so a long WAV does not need to fit in memory.
