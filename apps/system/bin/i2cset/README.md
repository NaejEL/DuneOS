# i2cset

```
$ i2cset -y 0 0x34 0x10 0xff
$ i2cset -y 0 0x34 0x10 0x1234 w
```

`i2cset [-f] [-y] [-a] BUS ADDR REG [VALUE...] [MODE]`, modes `c`, `b`, `w`, `i`. It prints nothing on success; a failed write prints `Error: Write failed` and ends with 1.

Deviations: as `i2cget`.
