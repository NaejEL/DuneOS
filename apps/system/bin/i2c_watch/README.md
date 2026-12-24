# i2c_watch

```
$ i2c_watch -w16 0 0x5a 0xd000 4 20 5
```

`i2c_watch [-w16] BUS ADDR [REG [COUNT [INTERVAL_MS [SECONDS]]]]` polls one address and prints only the changes, with their time (`t=<ms> ACK <bytes>`, `t=<ms> NACK`), to find a loose wire.

DuneOS tool, not part of i2c-tools. The closest on Linux is `watch -n 0.1 i2cget ...`, which starts a program at each poll and keeps no history.
