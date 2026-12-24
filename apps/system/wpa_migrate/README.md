# wpa_migrate

Moves the WiFi networks saved by an old version of DuneOS to the file the board uses now.

It runs by itself, once: when [wpa_supplicant](../wpa_supplicant/README.md) starts, finds no
`wpa_supplicant.conf` in `/data/wpa_supplicant` and finds the old list, `/data/wifi/known.yaml`. A new board never
needs it.

## Example

To do it yourself:

```text
$ wpa_migrate
migrated 3 networks from known.yaml
```

It never prints a password. A network whose name or password is not valid is left out, and it says how many.

## Usage

```text
wpa_migrate [-c FILE]
```

`-c FILE` writes to this file instead of `/data/wpa_supplicant/wpa_supplicant.conf`. A file that already exists is
never changed: `wpa_migrate` then does nothing and ends with status 0.

The old list is not deleted, and nothing reads it afterwards. It still holds your passwords, so remove it when
you have checked that the board joins its network:

```text
$ rm /data/wifi/known.yaml
```

`wpa_supplicant` also uses this program, with `-w`, to save its list.

If the new file cannot be written, the old one stays as it was and the move is tried again later.
