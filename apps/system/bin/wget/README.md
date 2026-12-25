# wget

Downloads a file or a page from the network.

## Example

```text
$ wget http://192.168.4.1/notes.txt
saved to notes.txt
$ wget -q -O - http://192.168.4.1/
```

The first line saves the file in the current folder, under its own name. The second prints the page on
the screen instead.

> **Warning:** a file of the same name is replaced without asking, and it can be lost even when the
> download fails.

## Usage

```text
wget [-q] [-O FILE] [-T SECONDS] URL
```

| Option | What it does |
| --- | --- |
| `-q` | Quiet: no `saved to` line |
| `-O FILE` | Save under this name. `-O -` prints it instead |
| `-T SECONDS` | Give up after this long, connection included: 1 to 3600, 30 by default |

Without `-O`, the name is the last part of the address, or `index.html` when there is none.

Only `http://` works: `https://` is refused, a redirection counts as an error, and there is one address
per call.

## When it fails

The status is 0 when the server answered with the file and 1 otherwise. A file that was only partly
downloaded is removed.

| Message | Meaning |
| --- | --- |
| `server returned error: 404` | The server answered, but not with the file |
| `can't connect to remote host (HOST): ...` | Nobody answers there. Check the address and [the network](../ping/README.md) |
| `download timed out` | It took longer than `-T` |
| `only http:// is supported` | The address starts with something else |
