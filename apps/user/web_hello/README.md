# web_hello

Serves a small web page from the board, to check that the network works.

## Example

```text
$ web_hello
web_hello: serving on port 80
```

Open `http://` and the address of the board in the browser of a phone or a computer on the same network. The page says
`DuneOS web OK`. [`ifconfig`](../../system/bin/ifconfig/README.md) shows the address. Ctrl-C stops it.

## Usage

```text
web_hello [-p [ADDRESS|INTERFACE:]PORT]
```

| You write | It answers on |
| --- | --- |
| `web_hello` | Every network the board is on, port 80 |
| `web_hello -p 8080` | Port 8080 |
| `web_hello -p ap0:80` | Only the board's own network |
| `web_hello -p 10.0.0.5:80` | Only that address of the board |

With the name of an interface that has no address yet, it says `(waiting for an address)` and starts answering when it
gets one.

A port that another program holds is refused, with status 1. It does not start any network: join one first, or
[open your own](../../system/hostapd/README.md).

It is also a short example for your own server: see
[Serving the network from an app](../../../docs/dev/serving-the-network.md).
