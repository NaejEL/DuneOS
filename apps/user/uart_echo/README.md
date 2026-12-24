# uart_echo

Sends back everything it receives on the serial port, to check a cable or an adapter.

## Example

On a board whose serial port is `/dev/uart0`, start it, then type in the terminal at the other end of the wire. Each
character comes back:

```text
$ uart_echo
```

Ctrl-C ends it.

## Check the port against itself

The CardPuter has no `/dev/uart0`. There, `uart_echo` tests the port of its Grove connector, `/dev/uart1`, alone:

1. Unplug what is on the connector.
2. Join its two signal pins, G1 and G2, with a wire.
3. Type `uart_echo`.

It sends a few bytes at 9600, 115200 and 256000 bauds, and says `ok` or `FAIL` for each speed. The status is 0 when all
three came back.

It takes no argument.
