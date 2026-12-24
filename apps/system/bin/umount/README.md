# umount

Releases the SD card, so that you can take it out without losing data.

## Example

```text
$ umount /sd
```

It prints nothing when it worked, and you can pull the card out. To use it again, put it back and type
`mount /sd`.

## Usage

```text
umount /sd
```

`/sd` is the only storage you can release.

It refuses while something uses the card, and says what: `busy:` followed by the number of open files,
an open file transfer session with a PC, or the USB host that owns the card. Close the app or
disconnect the PC, then try again. A shell whose current folder is on the card does not hold it.

A refusal ends with status 1.

See also: [mount](../mount/README.md), [The SD card](../../../../docs/user/sd-card.md).
