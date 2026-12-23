# wget

`wget` fetches one `http://` URL to a file or to the terminal. It takes BusyBox's name and flags, as a subset.

```text
wget [-q] [-O <file>|-O -] [-T <sec>] <url>
```

| Flag | Meaning |
| --- | --- |
| `-q` | quiet: no `saved to` line |
| `-O <file>` | write the body to `<file>`; `-O -` writes it to the terminal |
| `-T <sec>` | total timeout in seconds, 1 to 3600, connect included. The default is 30. |

Without `-O` the file is the last path component of the URL, with any query or fragment dropped, or `index.html` when the URL ends in `/` or has no path.

The host is a dotted IPv4 address or a name `getaddrinfo` resolves, with an optional port (`http://192.168.5.1:8080/`).

## Exit status

| Status | When |
| --- | --- |
| 0 | the server answered 2xx |
| 1 | any other answer, a failure, or a wrong command line |

On failure stderr carries one line: `wget: server returned error: <code>` for an HTTP answer, or the cause (`wget: download timed out`, `wget: can't connect to remote host (<host>): Connection refused` as BusyBox prints it, with the libc text of a refused, unreachable or down network, `wget: only http:// is supported`, `wget: bad URL`, or the libc text of another failure, such as `wget: Connection reset by peer`). A file the transfer had started is removed.

## Differences from BusyBox wget

No TLS (`https://` is refused), no redirects, no resume, no proxy, no authentication, one URL per call, and only `-q`, `-O` and `-T`. Any other flag is refused.

## Example

```text
wget -q -O - http://192.168.4.1/
```

It needs the `NET` permission to connect and `FS_WRITE` to write the file.
