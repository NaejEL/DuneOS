# Reading and saving NFC cards

The `nfc` app reads the NFC cards you own with a PN532 reader, shows what is on
them and saves them as files on the SD card. It runs on the LilyGo T-Embed, the
board that carries a PN532. It is not part of any image: copy it to the card
with `dbt deploy` like any other side-loaded app, then start it from a shell
with `run nfc`.

The saved files use the `.nfc` format of the Flipper Zero (Version 4), so a card
read here opens in the Flipper's own NFC app, and a Flipper dump opens here.

## Read a card

Pick **Read** and hold a card on the reader. The app polls for ISO14443 type A
cards first, then for FeliCa and ISO14443 type B.

| Card | What is read |
| --- | --- |
| NTAG213, NTAG215, NTAG216, Ultralight, Ultralight EV1 | Every page, the signature and the counters. A protected tag is retried once with the factory password `FFFFFFFF`. |
| MIFARE Classic Mini, 1K, 4K | Sector by sector, with key A and then key B. The keys come from a dictionary, below. |
| ISO14443-4A (smart cards, DESFire) | The ATS. For a DESFire, its version, free memory and application ids are read for display only. |
| FeliCa, ISO14443-3B | Shown (IDm and PMm, or PUPI), not saved. |

The reader never writes to a card.

### MIFARE Classic keys

A Classic sector needs a key. The app tries, in order, the keys it already found
on earlier sectors, a short built-in list of the public default keys, the file
`/sd/nfc/assets/mf_classic_dict_user.nfc`, and then `/sd/nfc/assets/mf_classic_dict.nfc`.

A dictionary file holds one key per line, 12 hexadecimal digits, upper or lower
case. A line starting with `#` is a comment, and blank lines are skipped:

```text
# my own card
A0A1A2A3A4A5
d3f7d3f7d3f7
```

No large dictionary is shipped with DuneOS. Copy one to
`/sd/nfc/assets/mf_classic_dict.nfc` yourself if you have one you are allowed to
use. A sector none of the keys open is left unknown in the saved file (`??`),
and the result screen says how much of the card is partial.

Every wrong key costs a few milliseconds on the I2C bus the PN532 shares with
the battery gauge, so a big dictionary against a card that opens with none of
the keys can take minutes. **Back** stops the run within a fraction of a second
and returns to the menu.

### Save

When the read ends, the result screen shows the type, the UID, ATQA and SAK, how
much of the card was read, and the first NDEF record if there is one. Press the
select key to save. The suggested name is the type and the UID, for example
`NTAG215_04A1B2C3D4E5F6`; you can edit it with the keyboard, or with the
on-screen keyboard on a board that has none. Only letters, digits, `_` and `-`
are kept, up to 32 characters. If the name exists, a number is added.

The file goes to `/sd/nfc/<name>.nfc`.

## Saved cards

**Saved** lists `/sd/nfc`. Open a card to see its fields. The select key opens
the actions:

- **NDEF** shows the NDEF records of a tag that holds some: URLs, text and
  Wi-Fi credentials. A Wi-Fi record shows its network key on the screen and
  nowhere else; the app logs nothing.
- **Rename** edits the name. A name that is already taken is refused.
- **Delete** asks for a confirmation first.

## What a PN532 cannot do

Some Flipper Zero features are out of reach of this reader, and the app does
not pretend otherwise:

- ISO15693 (vicinity) cards, such as SLIX, and 125 kHz cards, such as EM4100 and
  HID, cannot be read. The PN532 works at 13.56 MHz and has no ISO15693 mode.
- MIFARE Classic and NTAG cannot be emulated: the PN532 has no Crypto1 in target
  mode, and its target mode is built around ISO14443-4.
- A UID cannot be emulated either: the chip forces the first byte to `08` and
  only makes 4-byte UIDs of the form `08 xx xx xx`.
- No key-recovery attack runs on the device. A known-key session from a PC goes
  through the [NFC USB relay](../nfc-usb-relay.md) and libnfc.

The app is meant for cards you own.
