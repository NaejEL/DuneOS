# nfc

Reads the NFC cards you own with a PN532 reader, shows what is on them, saves them as files on the SD card, clones a saved MIFARE Classic dump onto a magic card and plays a saved NDEF tag to a phone. It needs a board with a PN532, which today is the LilyGo T-Embed. It is not part of any image: copy it to the card with `dbt deploy` like any other side-loaded app, then open it from the launcher.

The saved files use the `.nfc` format of the Flipper Zero (Version 4), so a card read here opens in the Flipper's own NFC app, and a Flipper dump opens here.

## Example

Check that the reader answers, without looking at the screen. With `nfc` in `/bin` or `/sd/bin`, and a card on the reader:

```text
$ nfc probe
PN532 IC 0x32 firmware 1.6 support 0x07
card: NTAG215 uid_len 7
```

The first line is the chip's firmware. The second appears only when a card sits on the reader within two seconds. If the chip does not reply, the app prints `PN532 no answer (-errno)` instead, and the card line is never printed. The UID itself is never printed. See [Checking the reader](#checking-the-reader-from-a-shell) below.

## Read a card

Pick **Read** and hold a card on the reader. The app polls for ISO14443 type A cards first, then for FeliCa and ISO14443 type B.

| Card | What is read |
| --- | --- |
| NTAG213, NTAG215, NTAG216, Ultralight, Ultralight EV1 | Every page, the signature and the counters. A protected tag is retried once with the factory password `FFFFFFFF`. |
| MIFARE Classic Mini, 1K, 4K | Sector by sector, with key A and then key B. The keys come from a dictionary, below. |
| Type 4A smart cards (DESFire) | The ATS. For a DESFire, its version, free memory and application ids are read for display only. |
| FeliCa, ISO14443-3B | Shown (IDm and PMm, or PUPI), not saved. |

Reading never writes to a card. Only the **Write to magic card** screen does.

### MIFARE Classic keys

A Classic sector needs a key. The app tries, in order, the keys it already found on earlier sectors, a short built-in list of the public default keys, the file `/sd/nfc/assets/mf_classic_dict_user.nfc`, and then `/sd/nfc/assets/mf_classic_dict.nfc`.

A dictionary file holds one key per line, 12 hexadecimal digits, upper or lower case. A line starting with `#` is a comment, and blank lines are skipped:

```text
# my own card
A0A1A2A3A4A5
d3f7d3f7d3f7
```

No large dictionary is shipped with DuneOS. Copy one to `/sd/nfc/assets/mf_classic_dict.nfc` yourself if you have one you are allowed to use. A sector none of the keys open is left unknown in the saved file (`??`), and the result screen says how much of the card is partial.

Every wrong key costs a few milliseconds on the I2C bus the PN532 shares with the battery gauge, so a big dictionary against a card that opens with none of the keys can take minutes. **Back** stops the run within a fraction of a second and returns to the menu.

### Save

When the read ends, the result screen shows the type, the UID, ATQA and SAK, how much of the card was read, and the first NDEF record if there is one. Press the select key to save. The suggested name is the type and the UID, for example `NTAG215_04A1B2C3D4E5F6`; you can edit it with the keyboard, or with the on-screen keyboard on a board that has none. Only letters, digits, `_` and `-` are kept, up to 32 characters. If the name exists, a number is added.

The file goes to `/sd/nfc/<name>.nfc`.

## Saved cards

**Saved** lists `/sd/nfc`. Open a card to see its fields. The select key opens the actions:

- **NDEF** shows the NDEF records of a tag that holds some: URLs, text and Wi-Fi credentials. A Wi-Fi record shows its network key on the screen and nowhere else; the app logs nothing.
- **Rename** edits the name. A name that is already taken is refused.
- **Delete** asks for a confirmation first.

## Write to a magic card

**Write to magic card** copies a saved MIFARE Classic dump, block 0 and the sector keys included, onto a blank card whose UID can be changed. Pick the dump, then the kind of card:

- **Gen1a**: a card that answers a special wake-up sequence and then takes any block without a key. The app tries that sequence; if the card does not answer it, nothing is written.
- **Gen2 / CUID**: a card that takes an ordinary write of block 0 once a sector is open. A Gen2 card cannot be told from a plain card without trying, so you choose it. The app opens each sector with the dump's own key, then with the factory key `FFFFFFFFFFFF`.

Hold the blank card on the reader. A confirmation screen shows the UID of the dump and the UID of the card you are about to overwrite; press the select key to go on, **Back** to cancel.

The app refuses to start, and writes nothing, when the dump could ruin the card:

- a byte of the dump is unknown (`??`), as after a read that no key opened;
- block 0 does not match its UID, so its check byte (BCC) is wrong;
- the access bits of a sector are not valid. A sector with bad access bits can never be opened again.

**Back** stops the write between two blocks. A card stopped half way carries a mix of its old and new data: write it again, or read it to see what it holds. A plain MIFARE card (not magic) refuses block 0 and ends the write there.

## Emulate NDEF

**Emulate NDEF** turns the PN532 into an NFC Forum Type 4 tag that holds the NDEF message of a saved file, a URL for example. Hold a phone on the T-Embed and it opens the same URL it would open from the original tag. **Back** stops it. The tag is read-only: a phone cannot write to it.

This plays the message, not the card. The phone sees a different UID, `08 xx xx xx`, so it works for URLs, text and Wi-Fi tags but not for a card that a door or a reader recognises by its UID. A saved MIFARE Classic file shows "emulation not supported by the PN532".

## Checking the reader from a shell

`nfc probe` draws nothing. It prints the PN532 firmware line, or `PN532 no answer (-errno)` when the chip does not reply, and, when a card sits on the reader within two seconds, one line with its type and the length of its UID. The UID itself is never printed. It is handy over a serial or USB shell when you cannot see the screen.

## What a PN532 cannot do

Some Flipper Zero features are out of reach of this reader, and the app does not pretend otherwise:

- ISO15693 (vicinity) cards, such as SLIX, and 125 kHz cards, such as EM4100 and HID, cannot be read. The PN532 works at 13.56 MHz and has no ISO15693 mode.
- MIFARE Classic and NTAG cannot be emulated: the PN532 has no Crypto1 in target mode, and its target mode is built around the ISO 14443 level 4 protocol. The NDEF message of a file can be played as a Type 4 tag, as described above.
- A UID cannot be emulated either: the chip forces the first byte to `08` and only makes 4-byte UIDs of the form `08 xx xx xx`.
- No key-recovery attack runs on the device. A known-key session from a PC goes through the [NFC USB relay](../nfc_bridge/README.md) and libnfc.

The app is meant for cards you own.
