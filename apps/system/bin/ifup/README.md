# ifup

Brings a network interface up with the address you wrote in the `interfaces` file.

## Example

Give the board's own network, `ap0`, a fixed address:

```text
$ mkdir /data/network
$ echo iface ap0 inet static > /data/network/interfaces
$ echo address 192.168.5.1/24 >> /data/network/interfaces
$ ifup ap0
```

It prints nothing when it worked. [`ifconfig`](../ifconfig/README.md) shows the result.

## Usage

```text
ifup [-a] [-n] [-v] [-f] [-i FILE] [INTERFACE...]
```

| Option | What it does |
| --- | --- |
| `-a` | Every interface marked `auto` in the file |
| `-n` | Only print what would be done |
| `-v` | Print each step as it is done |
| `-f` | Do it even if the interface is already configured |
| `-i FILE` | Read this file instead of the usual one |

Options can be joined, as in `-nv`. Any other option is refused.

The file is `/data/network/interfaces`, or `/etc/network/interfaces` when you have not written
one. What it can hold is described in [networking](../../networking/README.md), the service that
does the same at start-up.

## When it fails

| Message | Meaning |
| --- | --- |
| `interface ap0 not found` | The board has no such interface yet. `ap0` and `wlan0` appear when the radio starts |
| `unknown interface ap0` | The file has no usable `iface ap0` stanza |
| `interface ap0 already configured` | Nothing was done, and the status is 0. Use `-f` to do it again |
| `unsupported option 'WORD' (line N)` | The file has a line this version does not know. That stanza is skipped, the others still apply |

The status is 0 when everything worked and 1 otherwise.

`ifup wlan0` sets the address side only: joining a network is the job of
[wpa_supplicant](../../wpa_supplicant/README.md). To undo it, see [ifdown](../ifdown/README.md).
