# PN532 USB-CDC relay (`nfc_bridge`)

`nfc_bridge` turns the board's PN532 reader into a serial PN532 the operator's
PC can drive with [libnfc](https://github.com/nfc-tools/libnfc). It is a
transparent relay: it carries PN532 *information frames* verbatim between the
host (over USB-CDC, HSU framing) and the chip (over I2C), translating only the
two wire differences — the I2C status byte and the HSU wake preamble — in
`sdk/nfc/libpn532_hsu.c`.

**Legitimacy.** This relays a reader the operator physically holds, over a
wired link, to the operator's own PC, for work the operator is authorised to
run. It exposes nothing the physically-present reader cannot already do.

## What this is, and is not

`nfc_bridge` is **not** the NFC-01 read library (`sdk/nfc/libpn532.c`). That one
is deliberately read-only and refuses `InDataExchange`/`InCommunicateThru`
before they reach the bus. The relay carries its **own** raw-frame transport
(`sdk/nfc/libpn532_hsu.c`) with **no command whitelist**, because a transport
must pass whatever the host sends. The whitelist stays confined to the read
library.

## Operations table — what the relay can and cannot do

The relay adds USB-CDC latency + I2C @ 100 kHz + the 5 ms status-byte poll
(`pn532.h` `PN532_POLL_MS`) to every host↔reader↔card round-trip. That jitter
decides the table below (Risk R1 of the spec).

| Operation | libnfc / tool | Over this relay |
| --- | --- | --- |
| Read firmware version | `nfc-list`, `nfc-scan-device` | **Supported** |
| Enumerate a tag's UID (ISO14443A) | `nfc-list` | **Supported** |
| Read/write a block with a **known** key | `nfc-mfclassic`, `InDataExchange` | **Supported** (slow, but the attack has no timing loop) |
| APDU relay to an ISO14443-4 card | `InDataExchange` / `InCommunicateThru` | **Supported** for commands that tolerate latency |
| `mfoc` — nested-key recovery | `mfoc` | **NOT reliable** — the nested attack times card nonces on a tight host→reader→card loop that CDC+I2C+poll jitter breaks |
| `mfcuk` — darkside recovery | `mfcuk` | **NOT reliable** — same timing reason |

The relay is scoped to the achievable set. It is **not** a Proxmark-class
nested-attack platform; the command bytes pass, but the timing those attacks
need does not survive the bridge.

## Mutual exclusion with `usb_shell`

The board exposes a **single** USB-CDC node, `/dev/ttyUSB0`, shared with
`usb_shell` (ADR 009). Two readers on one CDC fd steal each other's bytes
(a known DuneOS pitfall). **Stop `usb_shell` before running the relay.** On a
board whose boot services start `usb_shell` with `restart: always`, remove it
from that board's `init.yaml` (or run the relay on a board image that does not
start it) for the duration of a relay session. `nfc_bridge` prints this
reminder at start, and refuses (exit 1) when `/dev/ttyUSB0` cannot be opened at
all — e.g. on a board with no CDC node.

## Wiring

The PN532 is on the board's I2C bus (`/dev/i2c-N`, address `0x24`) with its
`RSTPDN` reset line on `/dev/gpiochip0`; `nfc_bridge` reads all of these from
`<duneos/board.h>` (`DUNEOS_NFC_I2C_DEV`, `DUNEOS_NFC_ADDR`,
`DUNEOS_NFC_RESET_PIN`), so there is nothing to configure in the app. On the
host side, connect the board's USB-CDC port to the PC; it enumerates as a
serial port, typically `/dev/ttyACM0` on Linux.

## Host: libnfc `pn532_uart`

The relay is transparent, so libnfc's **stock** `pn532_uart` transport drives
it directly — no custom host binary. `acr122_usb` is a USB-CCID protocol and is
**not** targetable by a serial bridge; do not use it.

Device connection string (host port is the relay's CDC port):

```
pn532_uart:/dev/ttyACM0
```

Either put it in `~/.config/libnfc/devices.conf` (or `/etc/nfc/libnfc.conf`):

```
device.name = "DuneOS PN532 relay"
device.connstring = "pn532_uart:/dev/ttyACM0"
```

or pass it inline for a single run:

```
LIBNFC_DEFAULT_DEVICE="pn532_uart:/dev/ttyACM0" nfc-list
```

### Running `nfc-list`

With `nfc_bridge` running on the board and `usb_shell` stopped:

```
nfc-list                 # lists the reader and any present ISO14443A tag's UID
nfc-list -v              # adds the firmware version and SENS_RES/SEL_RES
```

A present MIFARE Classic tag prints its UID (e.g. `04  de ad be ef`), ATQA and
SAK. To read a block with a key you already have, `nfc-mfclassic` over the same
device string works (slowly).

## Hardware status — end-to-end validation is deferred

As of this writing **no single board declares both a PN532 and a USB-CDC node**
(spec Risk R2): the one board with the reader (`lilygo-t-embed-cc1101`) uses
`console: usb_jtag` and declares no `usb:` CDC section, and the one board with
CDC (`m5stack-cardputer`) has no reader. `nfc_bridge` therefore builds and is
gated by capability today, but the end-to-end host run (`nfc-list` reads the
firmware + a tag UID; `InDataExchange` of a known-key block) is **deferred to a
hardware follow-up** (spec AC11/AC12). Standing it up on the T-Embed means
adding a `usb:` CDC section there, which must first resolve how TinyUSB CDC
(USB-OTG) coexists with the board's `console: usb_jtag` on the one USB-C port —
they share the D+/D- pins — and which flips the board's derived safe-mode
console shell. That board-config decision (spec Q1) is intentionally left to the
follow-up; the relay software, its host test and this document do not depend on
it.
