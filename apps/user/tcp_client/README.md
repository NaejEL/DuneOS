# tcp_client

Fetches a page from `example.com` and prints it: an example of a network connection for app authors.

## Example

```text
$ tcp_client
```

It says what it does at each step: it waits up to 15 seconds for the network, looks up the address of `example.com`,
connects, sends its request and prints the first 2 KiB of the answer. The board must be on a network, see
[`wpa_cli`](../../system/bin/wpa_cli/README.md).

If a step fails, it says which one and ends with status 1. This makes it a quick test of the way to the internet, name
lookup included.

It takes no argument, and always asks the same server. To download something, use
[`wget`](../../system/bin/wget/README.md).

The source is [tcp_client.c](tcp_client.c). [Writing an app](../../../docs/dev/writing-an-app.md#sockets) has the rules
for sockets.
